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

// TiffChunkSource.h
//
// GeoChunkSource for a GeoTIFF on disk. libtiff reads the layout of IFD 0 and
// the offset and size of each strip or tile; GDAL
// reads the band count, the geotransform and the no-data value, so these
// match what the GDAL handler put in the DMR.

#ifndef TIFF_CHUNK_SOURCE_H_
#define TIFF_CHUNK_SOURCE_H_

#include <memory>
#include <string>
#include <vector>

#include "GeoChunkSource.h"

// libtiff's handle, from <tiffio.h>; declared here so this header does not
// pull libtiff into every file that includes it.
using TIFF = struct tiff;

namespace geo_dmr_to_dmrpp {

class TiffChunkSource : public GeoChunkSource {
public:
    /// Open 'file' with libtiff and with GDAL and read its layout. Throws
    /// GeoDmrToDmrppError: kBadInput if either library cannot open the file
    /// or GDAL does not read it with its GTiff driver.
    explicit TiffChunkSource(const std::string &file);
    ~TiffChunkSource() override;

    TiffChunkSource(const TiffChunkSource &) = delete;
    TiffChunkSource &operator=(const TiffChunkSource &) = delete;

    const std::string &file_name() const override { return d_file; }
    const TiffLayout &layout() const override { return d_layout; }

    /// The strips or tiles of 'band' (1-based), in TIFF order, from
    /// StripOffsets/StripByteCounts or TileOffsets/TileByteCounts. A chunk
    /// that was never written (sparse) has offset 0 and size 0. Throws
    /// GeoDmrToDmrppError(kInternal) for bands in separate planes (roadmap
    /// Phase 3).
    std::vector<ChunkRecord> chunks_for_band(unsigned int band) const override;

    BandInfo band_info(unsigned int band) const override;
    GeoTransform geotransform() const override { return d_geotransform; }

private:
    struct TiffCloser {
        void operator()(TIFF *tif) const;
    };

    void read_tiff_layout();
    void read_gdal_info();

    std::string d_file;
    std::unique_ptr<TIFF, TiffCloser> d_tiff;
    TiffLayout d_layout;
    GeoTransform d_geotransform;
    std::vector<BandInfo> d_bands; ///< band_info(b) is d_bands[b - 1]
};

} // namespace geo_dmr_to_dmrpp

#endif // TIFF_CHUNK_SOURCE_H_
