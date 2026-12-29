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

// GeoDmrToDmrpp.h
//
// Declarations for the GeoDmrToDmrpp tool, which builds a DMR++ for a GeoTIFF
// from the DMR that GeotiffToDmr wrote for it. See GeoDmrToDmrpp.cc for how a
// file is processed. Everything is declared here so it can be unit-tested
// (unit-tests/GeoDmrToDmrppTest.cc).

#ifndef GEO_DMR_TO_DMRPP_H_
#define GEO_DMR_TO_DMRPP_H_

#include <iostream>
#include <memory>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

// A chunk source factory returns a unique_ptr<GeoChunkSource>, which needs
// the complete type wherever the factory is used.
#include "GeoChunkSource.h"

#include <libdap/Type.h>

// LoadedInputs holds a DMRpp and its type factory.
#include "DMRpp.h"
#include "DmrppTypeFactory.h"

namespace geo_dmr_to_dmrpp {

extern const char *const kVersion;

/// What GeoDmrToDmrpp does with a variable whose TIFF layout a DMR++ cannot
/// describe (a ExitCode::kUnsupported problem). false (the default): leave the variable
/// out of the DMR++, log a warning and carry on. true: fail the whole file.
/// Set at build time: configure --enable-geodmrtodmrpp-fail-on-unsupported
/// (or -DGEODMRTODMRPP_FAIL_ON_UNSUPPORTED=1). See apply_unsupported_policy().
extern const bool kFailOnUnsupported;

// ---------------------------------------------------------------------------
// Exit codes and errors
// ---------------------------------------------------------------------------

/// Exit codes, in increasing order of severity. When a run finds several
/// problems, it exits with the highest code (see worst_code()).
enum class ExitCode : int {
    kOk = 0,          ///< DMR++ written (unsupported variables may have been skipped)
    kBadInput = 1,    ///< bad arguments; input missing, unreadable or not a TIFF/DMR
    kUnsupported = 2, ///< unsupported TIFF layout: in fail mode, or every band was skipped
    kMismatch = 3,    ///< the DMR does not describe this TIFF (never skipped)
    kInternal = 4,    ///< libtiff, GDAL, libdap or dmrpp failure; not implemented
};

/// The process exit status for 'code'.
inline int exit_status(ExitCode code) { return static_cast<int>(code); }

/// Writes the exit status, e.g. for CppUnit's messages.
std::ostream &operator<<(std::ostream &os, ExitCode code);

/// One reason a file, or some of its variables, cannot be turned into a
/// DMR++. Only 'reason' is required; empty fields are not printed.
struct Problem {
    ExitCode code = ExitCode::kInternal;
    std::vector<std::string> variables; ///< the DMR variables affected, e.g. {"band_1", "band_2"}
    std::string reason;                 ///< what is wrong, naming the TIFF tag and its value
    std::string detail;                 ///< why that cannot be represented
    std::string supported;              ///< what would be accepted instead
    std::string fix;                    ///< how the user can fix the file, e.g. a gdal_translate command
};

/// The highest code in 'problems' (ExitCode::kOk if empty).
ExitCode worst_code(const std::vector<Problem> &problems);

/// Format one problem as the block GeoDmrToDmrpp prints on stderr when it
/// fails:
///
///     GeoDmrToDmrpp: error: cannot build a DMR++ for '<file>'
///       Variable:  band_1, band_2, band_3
///       Reason:    ...
///       Detail:    ...
///       Supported: ...
///       Fix:       ...
///
/// A value that holds newlines continues on lines indented under the value.
std::string format_problem(const std::string &file, const Problem &problem);

/// Format one problem as the warning GeoDmrToDmrpp logs when it skips the
/// problem's variables (see apply_unsupported_policy()). Same fields as
/// format_problem(), under a different first line, plus a Result line:
///
///     GeoDmrToDmrpp: warning: skipped variables in the DMR++ for '<file>'
///       Variable:  band_1, band_2, band_3
///       Reason:    ...
///       ...
///       Result:    left out of the DMR++; build with
///                  --enable-geodmrtodmrpp-fail-on-unsupported to fail instead
std::string format_skipped(const std::string &file, const Problem &problem);

/// The error GeoDmrToDmrpp throws. Either a single message (usage and
/// internal errors) or a list of Problems for one file. what() returns the
/// complete text to print, every line starting with or indented under
/// "GeoDmrToDmrpp: error:".
class GeoDmrToDmrppError : public std::runtime_error {
public:
    /// A one-line error, printed as "GeoDmrToDmrpp: error: <message>".
    GeoDmrToDmrppError(ExitCode code, const std::string &message);

    /// Every problem found in 'file'. The exit code is worst_code(problems).
    GeoDmrToDmrppError(const std::string &file, const std::vector<Problem> &problems);

    ExitCode code() const { return d_code; }
    const std::string &file() const { return d_file; }
    const std::vector<Problem> &problems() const { return d_problems; }

private:
    ExitCode d_code;
    std::string d_file;
    std::vector<Problem> d_problems;
};

/// The name of a TIFF Compression tag value, as GDAL's -co COMPRESS= spells
/// it ("LZW", "Deflate", "JPEG", ...), or "unknown (<value>)".
std::string compression_name(unsigned int compression);

/// One line describing 'layout', for -v and for error messages.
std::string describe_layout(const TiffLayout &layout);

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------

/// The command line. Flags follow build_dmrpp where they apply.
struct CmdArgs {
    std::string tiff_file;                ///< -f: the GeoTIFF the DMR was built from
    std::string dmr_file;                 ///< -r: the DMR GeotiffToDmr wrote for it
    std::string href;                     ///< -u: the dmrpp:href value (URL of the TIFF)
    std::string bes_conf;                 ///< -c: bes.conf used to build the DMR (provenance, BES log)
    std::string output;                   ///< -o: output file; empty or "-" means stdout
    std::string invocation;               ///< the command line, for -M (set by parse_args())
    bool add_production_metadata = false; ///< -M
    bool verbose = false;                 ///< -v
    bool debug = false;                   ///< -d: BES debug output for the dmrpp code
    bool show_help = false;               ///< -h, --help
    bool show_version = false;            ///< -V, --version
};

/// Turn -v logging on or off (main() sets it from -v), and read it.
void set_verbose(bool on);
bool verbose();

/// Log 'msg' to stderr when -v was given.
void log_verbose(const std::string &msg);

void print_usage(std::ostream &os);
void print_version(std::ostream &os);

/// Parse the command line. Throws GeoDmrToDmrppError(ExitCode::kBadInput) for usage
/// errors. -f and -r are required unless -h or -V is given.
CmdArgs parse_args(int argc, char **argv);

// ---------------------------------------------------------------------------
// Steps
// ---------------------------------------------------------------------------

/// Load the bes.conf given with -c (if any) and make sure the BES log has
/// somewhere to go, which the dmrpp code needs (as build_dmrpp does).
/// TheBESKeys reads its file once per process, the first time it is used, so
/// only the first call's -c value has any effect. Throws
/// GeoDmrToDmrppError(ExitCode::kBadInput) if that file cannot be read.
void setup_bes_keys(const CmdArgs &args);

/// Check the TIFF: exists, regular, readable, TIFF or BigTIFF magic bytes.
/// Returns the canonical path. Throws GeoDmrToDmrppError(ExitCode::kBadInput).
std::string qc_input_file(const std::string &tiff_file);

/// Check the DMR file: exists, regular, readable. Returns the canonical path.
/// Throws GeoDmrToDmrppError(ExitCode::kBadInput).
std::string qc_dmr_file(const std::string &dmr_file);

/// Read the DMR file into 'dmrpp', an in-memory object whose variables are
/// the dmrpp_module's types (made by 'factory', which must outlive 'dmrpp').
/// Throws GeoDmrToDmrppError(ExitCode::kBadInput) if the DMR cannot be parsed.
void ingest_dmr(const std::string &dmr_file, dmrpp::DMRpp &dmrpp, dmrpp::DmrppTypeFactory &factory);

/// The band number of a DMR variable named "band_<N>" (N >= 1), or 0 for any
/// other name. The only place that knows the GDAL handler's band naming.
unsigned int band_number(const std::string &name);

/// Names of the band_N variables in the root group of 'dmrpp', in DMR order.
std::vector<std::string> band_variable_names(dmrpp::DMRpp &dmrpp);

/// Every reason 'source' cannot be described by the DMR++ for 'dmrpp' (the
/// rows of the roadmap's error table), all at once:
///   ExitCode::kUnsupported: Compression other than none/LZW/Deflate; pixel-interleaved
///     bands; Predictor other than 1, 2, 3; an element type the GDAL handler
///     does not keep (it serves those as Float64): 8-bit signed, 64-bit
///     integer, complex, or a bit depth other than 8, 16, 32, 64. These list
///     every band variable, since they hold for the whole IFD.
///   ExitCode::kMismatch: the DMR's band count differs from GDAL's; a band_N's type
///     differs from the TIFF's (only checked when the TIFF type is supported);
///     the DMR is not the flat set of band_N [ImageLength][ImageWidth] arrays
///     and Float64 northing/easting maps GeotiffToDmr makes for this TIFF.
std::vector<Problem> find_problems(const GeoChunkSource &source, dmrpp::DMRpp &dmrpp);

/// Act on find_problems() for 'file'. Problems other than ExitCode::kUnsupported always
/// fail: throws GeoDmrToDmrppError(file, problems). ExitCode::kUnsupported problems:
///  - fail_on_unsupported: throw GeoDmrToDmrppError(file, problems).
///  - otherwise: log format_skipped() for each to 'log', remove the
///    problem's variables from 'dmrpp', and return. If that leaves no band_N
///    variable, throw ExitCode::kUnsupported: there is nothing worth writing.
/// The program passes kFailOnUnsupported; tests pass both values.
void apply_unsupported_policy(const std::string &file, const std::vector<Problem> &problems, dmrpp::DMRpp &dmrpp,
                              bool fail_on_unsupported, std::ostream &log);

/// The values of the map 'map' ("northing" or "easting"), 'count' of them,
/// computed from 'geotransform' exactly as the GDAL handler's
/// read_map_array() does: northing[i] = gt[3] + gt[5] * i,
/// easting[j] = gt[0] + j * gt[1].
std::vector<double> map_values(const GeoTransform &geotransform, const std::string &map, unsigned long long count);

/// The dmrpp filter list for a chunk of 'layout': "" (uncompressed), "lzw" or
/// "deflate", preceded by "tiffpred:<P>:1:<chunk_cols>" when Predictor is 2
/// or 3. Filters are listed in the order they were applied when writing.
std::string tiff_filters(const TiffLayout &layout);

/// The fillValue for missing (sparse) chunks of a band of DAP type 'type':
/// GDAL's no-data value for that band if it has one, else 0, which is what
/// GDAL returns for chunks that were never written. Integers are written as
/// integers; floats with enough digits to read back exactly; NaN as "nan".
std::string fill_value_string(const BandInfo &band, libdap::Type type);

/// The DAP type the GDAL handler gives a band that GDAL reads as 'gdal_type'
/// (a GDALGetDataTypeName() name), or dods_null_c when the handler converts
/// the band to Float64 (Int8, 64-bit integers, complex, ...).
libdap::Type handler_type_for_gdal(const std::string &gdal_type);

/// Add the chunk information for every variable in 'dmrpp' from 'source':
/// band_N arrays get one chunk per TIFF strip or tile (its shape, the TIFF's
/// byte order, the tiff_filters()); chunks never written are left out and
/// fillValue (fill_value_string()) stands in for them. northing and easting
/// get their values (map_values()) embedded as dmrpp:missingdata. Call after
/// apply_unsupported_policy(). With PlanarConfiguration=2 each band_N gets the
/// chunks of its own plane.
void add_chunk_information(const GeoChunkSource &source, dmrpp::DMRpp &dmrpp);

/// The values of the build_dmrpp_metadata attribute container (-M).
struct BuildMetadata {
    std::string created;       ///< ISO 8601 UTC time, e.g. 2026-12-14T17:44:00Z
    std::string configuration; ///< bes.conf used for the DMR (-c), minus BES.module.* lines; "" to leave out
    std::string invocation;    ///< the command line; "" to leave out
};

/// Add the build_dmrpp_metadata attribute container to the dataset, as
/// build_dmrpp -M does (build_dmrpp_util's inject_build_dmrpp_metadata_worker(),
/// which this tool cannot link because it needs HDF5): created, build_dmrpp,
/// bes, libdap, configuration and invocation, plus GeoDmrToDmrpp (this tool's
/// version). A container already in the DMR is replaced.
void add_build_dmrpp_metadata(dmrpp::DMRpp &dmrpp, const BuildMetadata &metadata);

/// -M: add_build_dmrpp_metadata() with the time now, the -c configuration (if
/// -c was given) and args.invocation.
void inject_production_metadata(const CmdArgs &args, dmrpp::DMRpp &dmrpp);

/// Serialize 'dmrpp' as a DMR++ with dmrpp:href 'href' to 'output' ("" or
/// "-" for stdout). A file is written to a temporary name next to 'output'
/// and renamed, so a failed run never leaves a partial DMR++.
void write_dmrpp(dmrpp::DMRpp &dmrpp, const std::string &href, const std::string &output);

/// The default chunk source factory: a TiffChunkSource.
std::unique_ptr<GeoChunkSource> make_tiff_chunk_source(const std::string &tiff_file);

/// The steps after the DMR is in memory, for any GeoChunkSource:
/// find_problems(), apply_unsupported_policy() (with kFailOnUnsupported and
/// 'log'), add_chunk_information(), inject_production_metadata() (-M),
/// write_dmrpp().
void build_dmrpp(const CmdArgs &args, const GeoChunkSource &source, dmrpp::DMRpp &dmrpp, std::ostream &log);

/// The steps of build_dmrpp_from_dmr_file() before the chunk source is made:
/// the BES keys set (setup_bes_keys()), the TIFF and DMR checked
/// (qc_input_file(), qc_dmr_file()), and the DMR read into an in-memory DMRpp
/// (ingest_dmr()).
class LoadedInputs {
public:
    explicit LoadedInputs(const CmdArgs &args);
    ~LoadedInputs();
    LoadedInputs(const LoadedInputs &) = delete;
    LoadedInputs &operator=(const LoadedInputs &) = delete;
    LoadedInputs(LoadedInputs &&) = delete;
    LoadedInputs &operator=(LoadedInputs &&) = delete;

    /// The checked path of the TIFF.
    const std::string &tiff_file() const { return d_tiff_file; }
    dmrpp::DMRpp &dmrpp() { return d_dmrpp; }

private:
    std::string d_tiff_file;
    dmrpp::DmrppTypeFactory d_factory; // declared first: must outlive d_dmrpp
    dmrpp::DMRpp d_dmrpp;
};

/// The error for a chunk source factory that returned no source.
GeoDmrToDmrppError no_chunk_source_error(const CmdArgs &args);

/// Run every step for one TIFF and its DMR: LoadedInputs, then the chunk
/// source from 'make_source', then build_dmrpp() with log = std::cerr.
///
/// 'make_source' is any callable taking the TIFF path and returning a
/// std::unique_ptr<GeoChunkSource>. This is how the chunk reader is swapped:
/// the program uses make_tiff_chunk_source() (libtiff + GDAL); tests and
/// other readers pass their own.
template <typename ChunkSourceFactory>
void build_dmrpp_from_dmr_file(const CmdArgs &args, const ChunkSourceFactory &make_source) {
    LoadedInputs inputs(args);
    std::unique_ptr<GeoChunkSource> source = make_source(inputs.tiff_file());
    if (!source)
        throw no_chunk_source_error(args);
    build_dmrpp(args, *source, inputs.dmrpp(), std::cerr);
}

/// build_dmrpp_from_dmr_file() with make_tiff_chunk_source().
void build_dmrpp_from_dmr_file(const CmdArgs &args);

} // namespace geo_dmr_to_dmrpp

#endif // GEO_DMR_TO_DMRPP_H_
