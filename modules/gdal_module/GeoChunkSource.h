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

// GeoChunkSource.h
//
// The interface GeoDmrToDmrpp uses to learn how a GeoTIFF is laid out and
// where each band's chunks (TIFF strips or tiles) are. TiffChunkSource is the
// real implementation (libtiff for chunks, GDAL for the geotransform); the
// unit tests use a fake so the TIFF-to-DMR++ mapping can be tested without
// TIFF files.

#ifndef GEO_CHUNK_SOURCE_H_
#define GEO_CHUNK_SOURCE_H_

#include <array>
#include <string>
#include <vector>

namespace geo_dmr_to_dmrpp {

/// The location of one TIFF strip or tile in the file.
struct ChunkRecord {
    unsigned long long offset = 0; ///< bytes from the start of the file
    unsigned long long nbytes = 0; ///< size of the stored (possibly compressed) chunk
    /// Position of the chunk's first element in the band, {row, column}.
    std::vector<unsigned long long> position;

    /// TIFF marks a chunk that was never written (a sparse file) with offset 0 and size 0.
    bool is_sparse() const { return offset == 0 && nbytes == 0; }
};

/// What GeoDmrToDmrpp needs to know about IFD 0 of a TIFF. Values are the raw
/// TIFF tag values (with libtiff's defaults applied), so error messages can
/// quote them. NB: A GeoTIFF’s IFD (Image File Directory) is the internal metadata header inherited from 
/// the underlying TIFF 6.0 file format that acts as a table of contents for the image.
struct TiffLayout {
    bool big_endian = false; ///< header is "MM"
    bool big_tiff = false;   ///< BigTIFF (64-bit offsets)
    bool tiled = false;      ///< TileWidth/TileLength present
    unsigned int width = 0;  ///< ImageWidth
    unsigned int height = 0; ///< ImageLength
    /// Chunk shape in elements: TileLength x TileWidth, or RowsPerStrip
    /// (clamped to ImageLength) x ImageWidth.
    unsigned int chunk_rows = 0;
    unsigned int chunk_cols = 0;
    unsigned int samples_per_pixel = 1; ///< SamplesPerPixel
    unsigned int bits_per_sample = 0;   ///< BitsPerSample (of the first sample)
    unsigned int sample_format = 1;     ///< SampleFormat: 1 uint, 2 int, 3 IEEE float, 5/6 complex
    unsigned int planar_config = 1;     ///< PlanarConfiguration: 1 contiguous, 2 separate
    unsigned int compression = 1;       ///< Compression tag value
    unsigned int predictor = 1;         ///< Predictor tag value
    unsigned int band_count = 0;        ///< bands GDAL reports (what the DMR's band_N are built from)
};

/// What GDAL reports for one band. The GDAL handler builds and serves band_N
/// from these, so they can differ from band to band (a .aux.xml sidecar can
/// give each band its own no-data value) and from what libtiff says the file
/// stores (GDAL can read 8-bit samples as Int8, for example).
struct BandInfo {
    std::string gdal_type; ///< GDALGetDataTypeName() of the band, e.g. "Byte", "Int16"
    bool has_nodata = false;
    double nodata = 0.0; ///< GDAL's no-data value, if has_nodata
};

/// GDAL's six-term affine geotransform. The default is the one the GDAL
/// handler uses (reader/gdal_utils.cc, read_map_array()) when a file has none.
struct GeoTransform {
    std::array<double, 6> gt{{0.0, 1.0, 0.0, 0.0, 0.0, 1.0}};
    bool from_file = false; ///< false when the default above is used
};

/// Source of TIFF layout and chunk locations for one file.
class GeoChunkSource {
public:
    virtual ~GeoChunkSource() = default;

    /// The file this source reads (as given, for messages).
    virtual const std::string &file_name() const = 0;

    /// Layout of IFD 0.
    virtual const TiffLayout &layout() const = 0;

    /// The chunks that hold band 'band' (1-based, as in the DMR's band_N), in
    /// TIFF order. Sparse chunks are included; see ChunkRecord::is_sparse().
    /// With PlanarConfiguration=2 each band is one plane of chunks.
    virtual std::vector<ChunkRecord> chunks_for_band(unsigned int band) const = 0;

    /// What GDAL reports for band 'band' (1-based).
    virtual BandInfo band_info(unsigned int band) const = 0;

    /// The geotransform, as GDAL reports it.
    virtual GeoTransform geotransform() const = 0;
};

} // namespace geo_dmr_to_dmrpp

#endif // GEO_CHUNK_SOURCE_H_
