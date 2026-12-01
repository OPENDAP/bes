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
    d_layout.big_tiff = TIFFIsBigTIFF(tif) != 0;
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
    // Roadmap Phase 1 (strips) and Phase 2 (tiles, sparse chunks): read
    // StripOffsets/StripByteCounts or TileOffsets/TileByteCounts from
    // d_tiff and compute each chunk's position.
    throw GeoDmrToDmrppError(kInternal, "reading the chunks of band " + to_string(band) + " of '" + d_file +
                                            "' is not implemented yet (roadmap Phase 1)");
}

} // namespace geo_dmr_to_dmrpp
