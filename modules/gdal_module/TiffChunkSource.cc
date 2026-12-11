// -*- mode: c++; c-basic-offset:4 -*-

// This file is part of the BES

// Copyright (c) 2026 OPeNDAP, Inc.
//
// This library is free software; you can redistribute it and/or
// modify it under the terms of the GNU Lesser General Public
// License as published by the Free Software Foundation; either
// version 2.1 of the License, or (at your option) any later version.
//
// This library is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
// Lesser General Public License for more details.
//
// You should have received a copy of the GNU Lesser General Public
// License along with this library; if not, write to the Free Software
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
//
// You can contact OPeNDAP, Inc. at PO Box 112, Saunderstown, RI. 02874-0112.

// TiffChunkSource.cc
//
// See TiffChunkSource.h. This is the only file in GeoDmrToDmrpp that calls
// libtiff or GDAL.

#include "config.h"

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include <tiffio.h>

#include <cpl_error.h>
#include <gdal.h>

#include "GeoDmrToDmrpp.h"
#include "TiffChunkSource.h"

using namespace std;

namespace geo_dmr_to_dmrpp {

namespace {

// libtiff reports errors and warnings through process-wide C callbacks. They
// are called from C, so they must not throw. The last error is kept so a
// failed call can say why; warnings (e.g. about GeoTIFF tags libtiff does not
// know) are shown only with -v.

// True when the file starts with a BigTIFF header. libtiff has
// TIFFIsBigTIFF() only from 4.5.0, and the BES builds against libtiff 4.0 and
// later, so this reads the version word (42 classic, 43 BigTIFF) itself. The
// word is in the byte order named by the first two bytes ("II" or "MM").
bool file_is_big_tiff(const string &file) {
    unsigned char h[4] = {0, 0, 0, 0};
    ifstream in(file, ios::binary);
    if (!in.read(reinterpret_cast<char *>(h), sizeof(h)))
        return false;
    const unsigned version = (h[0] == 'M') ? (h[2] << 8 | h[3]) : (h[3] << 8 | h[2]);
    return version == 43;
}

string &last_tiff_error() {
    static string message;
    return message;
}

string format_tiff_message(const char *module, const char *fmt, va_list ap) {
    char buf[1024];
    vsnprintf(buf, sizeof buf, fmt, ap);
    string msg = (module && *module) ? string(module) + ": " : string();
    return msg + buf;
}

void tiff_error_handler(const char *module, const char *fmt, va_list ap) {
    try {
        last_tiff_error() = format_tiff_message(module, fmt, ap);
    } catch (...) {
        // Out of memory while saving the message: keep the previous one.
    }
}

void tiff_warning_handler(const char *module, const char *fmt, va_list ap) {
    try {
        if (g_verbose)
            log_verbose("libtiff warning: " + format_tiff_message(module, fmt, ap));
    } catch (...) {
        // Nothing sensible to do with a failed log message.
    }
}

// Install the handlers above for as long as one of these exists.
class TiffHandlerScope {
public:
    TiffHandlerScope()
        : d_old_error(TIFFSetErrorHandler(tiff_error_handler)),
          d_old_warning(TIFFSetWarningHandler(tiff_warning_handler)) {
        last_tiff_error().clear();
    }
    ~TiffHandlerScope() {
        TIFFSetErrorHandler(d_old_error);
        TIFFSetWarningHandler(d_old_warning);
    }
    TiffHandlerScope(const TiffHandlerScope &) = delete;
    TiffHandlerScope &operator=(const TiffHandlerScope &) = delete;

private:
    TIFFErrorHandler d_old_error;
    TIFFErrorHandler d_old_warning;
};

string tiff_error_or(const string &fallback) { return last_tiff_error().empty() ? fallback : last_tiff_error(); }

// Closes a GDAL dataset.
struct GdalCloser {
    void operator()(void *ds) const {
        if (ds)
            GDALClose(static_cast<GDALDatasetH>(ds));
    }
};

} // namespace

void TiffChunkSource::TiffCloser::operator()(TIFF *tif) const {
    if (tif)
        TIFFClose(tif);
}

TiffChunkSource::TiffChunkSource(const string &file) : d_file(file) {
    read_tiff_layout();
    read_gdal_info();
}

TiffChunkSource::~TiffChunkSource() = default;

void TiffChunkSource::read_tiff_layout() {
    TiffHandlerScope handlers;

    d_tiff.reset(TIFFOpen(d_file.c_str(), "r"));
    if (!d_tiff)
        throw GeoDmrToDmrppError(kBadInput, "TIFF file '" + d_file +
                                                "': libtiff cannot open it: " + tiff_error_or("no reason given"));
    TIFF *tif = d_tiff.get();

    uint32_t width = 0, height = 0;
    if (!TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width) || !TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height))
        throw GeoDmrToDmrppError(kBadInput, "TIFF file '" + d_file + "': IFD 0 has no ImageWidth or ImageLength");

    // Tags with a default in the TIFF specification.
    uint16_t bits_per_sample = 1, samples_per_pixel = 1, sample_format = SAMPLEFORMAT_UINT;
    uint16_t planar_config = PLANARCONFIG_CONTIG, compression = COMPRESSION_NONE;
    TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bits_per_sample);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &samples_per_pixel);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &sample_format);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PLANARCONFIG, &planar_config);
    TIFFGetFieldDefaulted(tif, TIFFTAG_COMPRESSION, &compression);

    // Predictor is known to libtiff only for codecs that use it (LZW,
    // Deflate, ZSTD, ...); for the others it stays 1 (no predictor).
    uint16_t predictor = PREDICTOR_NONE;
    TIFFGetField(tif, TIFFTAG_PREDICTOR, &predictor);

    d_layout.big_endian = TIFFIsBigEndian(tif) != 0;
    d_layout.big_tiff = file_is_big_tiff(d_file);
    d_layout.tiled = TIFFIsTiled(tif) != 0;
    d_layout.width = width;
    d_layout.height = height;
    d_layout.bits_per_sample = bits_per_sample;
    d_layout.samples_per_pixel = samples_per_pixel;
    d_layout.sample_format = sample_format;
    d_layout.planar_config = planar_config;
    d_layout.compression = compression;
    d_layout.predictor = predictor;

    if (d_layout.tiled) {
        uint32_t tile_width = 0, tile_length = 0;
        if (!TIFFGetField(tif, TIFFTAG_TILEWIDTH, &tile_width) || !TIFFGetField(tif, TIFFTAG_TILELENGTH, &tile_length))
            throw GeoDmrToDmrppError(kBadInput,
                                     "TIFF file '" + d_file + "': tiled, but has no TileWidth or TileLength");
        d_layout.chunk_rows = tile_length;
        d_layout.chunk_cols = tile_width;
    } else {
        // RowsPerStrip defaults to 2^32-1, i.e. the whole image is one strip.
        uint32_t rows_per_strip = 0;
        TIFFGetFieldDefaulted(tif, TIFFTAG_ROWSPERSTRIP, &rows_per_strip);
        d_layout.chunk_rows = min(rows_per_strip, height);
        d_layout.chunk_cols = width;
    }
}

void TiffChunkSource::read_gdal_info() {
    GDALAllRegister();

    CPLErrorReset();
    CPLPushErrorHandler(CPLQuietErrorHandler);
    unique_ptr<void, GdalCloser> ds(GDALOpen(d_file.c_str(), GA_ReadOnly));
    CPLPopErrorHandler();

    if (!ds) {
        const char *why = CPLGetLastErrorMsg();
        throw GeoDmrToDmrppError(kBadInput, "TIFF file '" + d_file +
                                                "': GDAL cannot open it: " + ((why && *why) ? why : "no reason given"));
    }
    auto h = static_cast<GDALDatasetH>(ds.get());

    const string driver = GDALGetDriverShortName(GDALGetDatasetDriver(h));
    if (driver != "GTiff")
        throw GeoDmrToDmrppError(kBadInput,
                                 "TIFF file '" + d_file + "': GDAL reads it with its " + driver + " driver, not GTiff");

    d_layout.band_count = static_cast<unsigned int>(GDALGetRasterCount(h));

    // Same source, and same default, as the GDAL handler's read_map_array().
    if (GDALGetGeoTransform(h, d_geotransform.gt.data()) == CE_None) {
        d_geotransform.from_file = true;
    } else {
        d_geotransform = GeoTransform();
    }

    if (d_layout.band_count > 0) {
        int has_nodata = 0;
        double nodata = GDALGetRasterNoDataValue(GDALGetRasterBand(h, 1), &has_nodata);
        d_layout.has_nodata = has_nodata != 0;
        d_layout.nodata = d_layout.has_nodata ? nodata : 0.0;
    }
}

vector<ChunkRecord> TiffChunkSource::chunks_for_band(unsigned int band) const {
    if (band < 1 || band > d_layout.band_count)
        throw GeoDmrToDmrppError(kInternal, "band " + to_string(band) + " does not exist in '" + d_file + "' (" +
                                                to_string(d_layout.band_count) + " band(s))");
    // Roadmap Phase 3: bands in separate planes, where band N's chunks follow
    // those of bands 1..N-1.
    if (d_layout.samples_per_pixel != 1)
        throw GeoDmrToDmrppError(kInternal, "reading bands stored in separate planes in '" + d_file +
                                                "' is not implemented yet (roadmap Phase 3)");
    if (d_layout.chunk_rows == 0 || d_layout.chunk_cols == 0)
        throw GeoDmrToDmrppError(kBadInput,
                                 "TIFF file '" + d_file + "': the image or its tiles have no rows or columns");

    TiffHandlerScope handlers;
    TIFF *tif = d_tiff.get();

    // Strips are a column of chunks RowsPerStrip x ImageWidth; tiles a grid
    // of TileLength x TileWidth chunks, row by row. Tiles at the right and
    // bottom edges are stored full size and reach past the image; a last
    // strip may be stored with only the rows that remain.
    const char *what = d_layout.tiled ? "tiles" : "strips";
    const uint64_t across = (uint64_t{d_layout.width} + d_layout.chunk_cols - 1) / d_layout.chunk_cols;
    const uint64_t down = (uint64_t{d_layout.height} + d_layout.chunk_rows - 1) / d_layout.chunk_rows;
    const uint64_t count = d_layout.tiled ? TIFFNumberOfTiles(tif) : TIFFNumberOfStrips(tif);
    if (count != across * down)
        throw GeoDmrToDmrppError(
            kBadInput, "TIFF file '" + d_file + "': has " + to_string(count) + " " + what + ", but the image (" +
                           to_string(d_layout.height) + " x " + to_string(d_layout.width) + ") and " + what + " (" +
                           to_string(d_layout.chunk_rows) + " x " + to_string(d_layout.chunk_cols) + ") call for " +
                           to_string(across * down));

    // libtiff 4 returns 64-bit offsets and byte counts for TIFF and BigTIFF.
    const uint32_t offsets_tag = d_layout.tiled ? TIFFTAG_TILEOFFSETS : TIFFTAG_STRIPOFFSETS;
    const uint32_t counts_tag = d_layout.tiled ? TIFFTAG_TILEBYTECOUNTS : TIFFTAG_STRIPBYTECOUNTS;
    uint64_t *offsets = nullptr;
    uint64_t *byte_counts = nullptr;
    if (!TIFFGetField(tif, offsets_tag, &offsets) || !offsets || !TIFFGetField(tif, counts_tag, &byte_counts) ||
        !byte_counts)
        throw GeoDmrToDmrppError(
            kBadInput, "TIFF file '" + d_file + "': cannot read the " +
                           (d_layout.tiled ? "TileOffsets or TileByteCounts" : "StripOffsets or StripByteCounts") +
                           ": " + tiff_error_or("no reason given"));

    vector<ChunkRecord> chunks;
    chunks.reserve(count);
    for (uint64_t k = 0; k < count; ++k) {
        ChunkRecord c;
        c.offset = offsets[k];
        c.nbytes = byte_counts[k];
        c.position = {(k / across) * d_layout.chunk_rows, (k % across) * d_layout.chunk_cols};
        chunks.push_back(c);
    }
    return chunks;
}

} // namespace geo_dmr_to_dmrpp
