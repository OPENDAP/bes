// -*- mode: c++; c-basic-offset:4 -*-

// This file is part of the BES

// Copyright (c) 2026 OPeNDAP, Inc.
// Author: Samuel Lloyd <slloyd@opendap.org>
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
#include <array>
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
    array<char, 4> h{};
    ifstream in(file, ios::binary);
    if (!in.read(h.data(), h.size()))
        return false;
    const auto byte = [&h](size_t i) { return static_cast<unsigned int>(static_cast<unsigned char>(h[i])); };
    const unsigned int version = (h[0] == 'M') ? (byte(2) << 8 | byte(3)) : (byte(3) << 8 | byte(2));
    return version == 43;
}

// libtiff calls the handlers below from C, so they must not throw. They
// format into fixed buffers and write with C stdio, which do not allocate or
// throw, rather than catching and dropping exceptions.
using TiffMessage = array<char, 1024>;

// The last libtiff error, empty if none.
TiffMessage &last_tiff_error_buffer() {
    static TiffMessage message{};
    return message;
}

// "<module>: <message>", truncated to fit. 'fmt' and 'ap' come from libtiff.
__attribute__((format(printf, 3, 0))) void format_tiff_message(TiffMessage &out, const char *tiff_module,
                                                               const char *fmt, va_list ap) {
    size_t used = 0;
    if (tiff_module && *tiff_module) {
        const int n = snprintf(out.data(), out.size(), "%s: ", tiff_module);
        used = n < 0 ? 0 : min(static_cast<size_t>(n), out.size() - 1);
    }
    vsnprintf(out.data() + used, out.size() - used, fmt, ap);
}

__attribute__((format(printf, 2, 0))) void tiff_error_handler(const char *tiff_module, const char *fmt, va_list ap) {
    format_tiff_message(last_tiff_error_buffer(), tiff_module, fmt, ap);
}

// Same format as log_verbose().
__attribute__((format(printf, 2, 0))) void tiff_warning_handler(const char *tiff_module, const char *fmt,
                                                                va_list ap) {
    if (!verbose())
        return;
    TiffMessage message{};
    format_tiff_message(message, tiff_module, fmt, ap);
    fputs("GeoDmrToDmrpp: libtiff warning: ", stderr);
    fputs(message.data(), stderr);
    fputc('\n', stderr);
}

string last_tiff_error() { return string(last_tiff_error_buffer().data()); }

// Install the handlers above for as long as one of these exists.
class TiffHandlerScope {
public:
    TiffHandlerScope() { last_tiff_error_buffer()[0] = '\0'; }
    ~TiffHandlerScope() {
        TIFFSetErrorHandler(d_old_error);
        TIFFSetWarningHandler(d_old_warning);
    }
    TiffHandlerScope(const TiffHandlerScope &) = delete;
    TiffHandlerScope &operator=(const TiffHandlerScope &) = delete;
    TiffHandlerScope(TiffHandlerScope &&) = delete;
    TiffHandlerScope &operator=(TiffHandlerScope &&) = delete;

private:
    TIFFErrorHandler d_old_error = TIFFSetErrorHandler(tiff_error_handler);
    TIFFErrorHandler d_old_warning = TIFFSetWarningHandler(tiff_warning_handler);
};

string tiff_error_or(const string &fallback) {
    string error = last_tiff_error();
    return error.empty() ? fallback : error;
}

// Owns a GDAL dataset handle and closes it.
class GdalDataset {
public:
    explicit GdalDataset(const string &file) : d_handle(GDALOpen(file.c_str(), GA_ReadOnly)) {}
    ~GdalDataset() {
        if (d_handle)
            GDALClose(d_handle);
    }
    GdalDataset(const GdalDataset &) = delete;
    GdalDataset &operator=(const GdalDataset &) = delete;
    GdalDataset(GdalDataset &&) = delete;
    GdalDataset &operator=(GdalDataset &&) = delete;

    GDALDatasetH get() const { return d_handle; }

private:
    GDALDatasetH d_handle;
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
        throw GeoDmrToDmrppError(ExitCode::kBadInput, "TIFF file '" + d_file +
                                                "': libtiff cannot open it: " + tiff_error_or("no reason given"));
    TIFF *tif = d_tiff.get();

    uint32_t width = 0;
    uint32_t height = 0;
    if (!TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width) || !TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height))
        throw GeoDmrToDmrppError(ExitCode::kBadInput, "TIFF file '" + d_file + "': IFD 0 has no ImageWidth or ImageLength");

    // Tags with a default in the TIFF specification.
    uint16_t bits_per_sample = 1;
    uint16_t samples_per_pixel = 1;
    uint16_t sample_format = SAMPLEFORMAT_UINT;
    uint16_t planar_config = PLANARCONFIG_CONTIG;
    uint16_t compression = COMPRESSION_NONE;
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
        uint32_t tile_width = 0;
        uint32_t tile_length = 0;
        if (!TIFFGetField(tif, TIFFTAG_TILEWIDTH, &tile_width) || !TIFFGetField(tif, TIFFTAG_TILELENGTH, &tile_length))
            throw GeoDmrToDmrppError(ExitCode::kBadInput,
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
    const GdalDataset ds(d_file);
    CPLPopErrorHandler();

    if (!ds.get()) {
        const char *why = CPLGetLastErrorMsg();
        throw GeoDmrToDmrppError(ExitCode::kBadInput, "TIFF file '" + d_file +
                                                "': GDAL cannot open it: " + ((why && *why) ? why : "no reason given"));
    }
    GDALDatasetH h = ds.get();

    const string driver = GDALGetDriverShortName(GDALGetDatasetDriver(h));
    if (driver != "GTiff")
        throw GeoDmrToDmrppError(ExitCode::kBadInput,
                                 "TIFF file '" + d_file + "': GDAL reads it with its " + driver + " driver, not GTiff");

    d_layout.band_count = static_cast<unsigned int>(GDALGetRasterCount(h));

    // Same source, and same default, as the GDAL handler's read_map_array().
    if (GDALGetGeoTransform(h, d_geotransform.gt.data()) == CE_None) {
        d_geotransform.from_file = true;
    } else {
        d_geotransform = GeoTransform();
    }

    // Each band's type and no-data value, as the GDAL handler sees them
    // (including any .aux.xml sidecar GDAL reads).
    d_bands.clear();
    for (unsigned int b = 1; b <= d_layout.band_count; ++b) {
        GDALRasterBandH band = GDALGetRasterBand(h, static_cast<int>(b));
        BandInfo info;
        info.gdal_type = GDALGetDataTypeName(GDALGetRasterDataType(band));
        int has_nodata = 0;
        const double nodata = GDALGetRasterNoDataValue(band, &has_nodata);
        info.has_nodata = has_nodata != 0;
        info.nodata = info.has_nodata ? nodata : 0.0;
        d_bands.push_back(info);
    }
}

BandInfo TiffChunkSource::band_info(unsigned int band) const {
    if (band < 1 || band > d_bands.size())
        throw GeoDmrToDmrppError(ExitCode::kInternal, "band " + to_string(band) + " does not exist in '" + d_file +
                                                          "' (" + to_string(d_bands.size()) + " band(s))");
    return d_bands[band - 1];
}

vector<ChunkRecord> TiffChunkSource::chunks_for_band(unsigned int band) const {
    if (band < 1 || band > d_layout.band_count)
        throw GeoDmrToDmrppError(ExitCode::kInternal, "band " + to_string(band) + " does not exist in '" + d_file + "' (" +
                                                to_string(d_layout.band_count) + " band(s))");
    // One band per plane: SamplesPerPixel is 1, or PlanarConfiguration is 2
    // and each sample (band) is stored as its own plane of chunks. Pixel-
    // interleaved samples (find_problems() reports them) have no per-band
    // chunks.
    const unsigned int planes = d_layout.planar_config == PLANARCONFIG_SEPARATE ? d_layout.samples_per_pixel : 1;
    if (d_layout.samples_per_pixel != 1 && planes == 1)
        throw GeoDmrToDmrppError(ExitCode::kInternal, "TIFF file '" + d_file +
                                                          "': its bands are pixel-interleaved; no chunk holds only band " +
                                                          to_string(band));
    if (band > planes)
        throw GeoDmrToDmrppError(ExitCode::kBadInput, "TIFF file '" + d_file + "': GDAL reports " +
                                                          to_string(d_layout.band_count) + " bands, but the file stores " +
                                                          to_string(planes) + " plane(s)");
    if (d_layout.chunk_rows == 0 || d_layout.chunk_cols == 0)
        throw GeoDmrToDmrppError(ExitCode::kBadInput,
                                 "TIFF file '" + d_file + "': the image or its tiles have no rows or columns");

    TiffHandlerScope handlers;
    TIFF *tif = d_tiff.get();

    // Strips are a column of chunks RowsPerStrip x ImageWidth; tiles a grid
    // of TileLength x TileWidth chunks, row by row. Tiles at the right and
    // bottom edges are stored full size and reach past the image; a last
    // strip may be stored with only the rows that remain. With separate
    // planes the offset table holds plane 1's chunks, then plane 2's, ...
    const char *what = d_layout.tiled ? "tiles" : "strips";
    const uint64_t across = (uint64_t{d_layout.width} + d_layout.chunk_cols - 1) / d_layout.chunk_cols;
    const uint64_t down = (uint64_t{d_layout.height} + d_layout.chunk_rows - 1) / d_layout.chunk_rows;
    const uint64_t count = d_layout.tiled ? TIFFNumberOfTiles(tif) : TIFFNumberOfStrips(tif);
    if (count != across * down * planes)
        throw GeoDmrToDmrppError(
            ExitCode::kBadInput, "TIFF file '" + d_file + "': has " + to_string(count) + " " + what + ", but the image (" +
                           to_string(d_layout.height) + " x " + to_string(d_layout.width) + ") and " + what + " (" +
                           to_string(d_layout.chunk_rows) + " x " + to_string(d_layout.chunk_cols) + ") call for " +
                           to_string(across * down * planes) +
                           (planes > 1 ? " (" + to_string(planes) + " planes of " + to_string(across * down) + ")" : ""));

    // libtiff 4 returns 64-bit offsets and byte counts for TIFF and BigTIFF.
    const uint32_t offsets_tag = d_layout.tiled ? TIFFTAG_TILEOFFSETS : TIFFTAG_STRIPOFFSETS;
    const uint32_t counts_tag = d_layout.tiled ? TIFFTAG_TILEBYTECOUNTS : TIFFTAG_STRIPBYTECOUNTS;
    uint64_t *offsets = nullptr;
    uint64_t *byte_counts = nullptr;
    if (!TIFFGetField(tif, offsets_tag, &offsets) || !offsets || !TIFFGetField(tif, counts_tag, &byte_counts) ||
        !byte_counts)
        throw GeoDmrToDmrppError(
            ExitCode::kBadInput, "TIFF file '" + d_file + "': cannot read the " +
                           (d_layout.tiled ? "TileOffsets or TileByteCounts" : "StripOffsets or StripByteCounts") +
                           ": " + tiff_error_or("no reason given"));

    const uint64_t per_plane = across * down;
    const uint64_t first = (band - 1) * per_plane; // band 1 when there is one plane
    vector<ChunkRecord> chunks;
    chunks.reserve(per_plane);
    for (uint64_t k = 0; k < per_plane; ++k) {
        ChunkRecord c;
        c.offset = offsets[first + k];
        c.nbytes = byte_counts[first + k];
        c.position = {(k / across) * d_layout.chunk_rows, (k % across) * d_layout.chunk_cols};
        chunks.push_back(c);
    }
    return chunks;
}

} // namespace geo_dmr_to_dmrpp
