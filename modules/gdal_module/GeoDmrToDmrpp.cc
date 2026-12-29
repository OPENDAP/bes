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

// GeoDmrToDmrpp.cc
//
// Implementation of the GeoDmrToDmrpp tool (declarations in GeoDmrToDmrpp.h,
// main() in GeoDmrToDmrppMain.cc, unit tests in unit-tests/).
//
// Build a DMR++ for a GeoTIFF from the DMR that GeotiffToDmr wrote for it.
// Two design decisions shape the code:
//  - The DMR is read into an in-memory dmrpp::DMRpp, whose variables are
//    dmrpp_module types; every later step changes that object, and the DMR++
//    is that object serialized. The DMR is never edited as text.
//  - All TIFF access goes through the abstract GeoChunkSource. The program
//    makes a TiffChunkSource (libtiff for layout and chunks, GDAL for the
//    geotransform) with make_tiff_chunk_source(); build_dmrpp_from_dmr_file()
//    takes any chunk source factory (a callable), and build_dmrpp() any
//    GeoChunkSource, so the reader can be swapped or faked.
//
// For one TIFF and its DMR the tool:
//   1. Checks the inputs (qc_input_file(), qc_dmr_file()).
//   2. Reads the DMR into an in-memory DMRpp (ingest_dmr()).
//   3. Makes the chunk source for the TIFF (the chunk source factory).
//   4. Finds every reason the TIFF cannot be described (find_problems()) and
//      applies the policy (apply_unsupported_policy()): a variable with an
//      unsupported layout is skipped (removed from the DMRpp, with a warning)
//      or, when built with --enable-geodmrtodmrpp-fail-on-unsupported, fails
//      the file. A DMR that does not match the TIFF always fails.
//   5. Adds each remaining variable's chunks (add_chunk_information()):
//      band_N arrays get their strips or tiles; northing/easting, which the
//      GDAL handler computes from the geotransform, get their values embedded.
//   6. Writes the DMR++ with DMRpp::print_dmrpp() (write_dmrpp()).
//
// Status: roadmap Phase 3. Every step works for GeoTIFFs with one band, or
// several bands in separate planes (PlanarConfiguration=2), stripped or
// tiled, uncompressed or LZW or Deflate (with or without predictor 2 or 3),
// either byte order, classic TIFF or BigTIFF, with or without sparse chunks;
// -M adds the build_dmrpp_metadata provenance. Pixel-interleaved bands are
// skipped (roadmap Phase 5).
//
// Exit codes: 0 DMR++ written (variables may have been skipped), 1 bad
// input/usage, 2 unsupported TIFF layout (fail mode, or every band skipped),
// 3 DMR does not match the TIFF, 4 internal error.

#include "config.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include <libdap/Array.h>
#include <libdap/BaseType.h>
#include <libdap/D4Attributes.h>
#include <libdap/D4Group.h>
#include <libdap/D4ParserSax2.h>
#include <libdap/Error.h>
#include <libdap/Type.h>
#include <libdap/XMLWriter.h>
#include <libdap/util.h>

#include "BESDebug.h"
#include "BESError.h"
#include "TheBESKeys.h"

#include "DMRpp.h"
#include "DmrppArray.h"
#include "DmrppTypeFactory.h"

#include "GeoChunkSource.h"
#include "GeoDmrToDmrpp.h"
#include "TiffChunkSource.h"

using namespace std;

namespace geo_dmr_to_dmrpp {

const char *const kVersion = "0.5.0";

// configure --enable-geodmrtodmrpp-fail-on-unsupported defines this in config.h.
#ifndef GEODMRTODMRPP_FAIL_ON_UNSUPPORTED
#define GEODMRTODMRPP_FAIL_ON_UNSUPPORTED 0
#endif
const bool kFailOnUnsupported = GEODMRTODMRPP_FAIL_ON_UNSUPPORTED != 0;

namespace {
bool &verbose_flag() {
    static bool on = false;
    return on;
}
} // namespace

void set_verbose(bool on) { verbose_flag() = on; }

bool verbose() { return verbose_flag(); }

// ---------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------

ostream &operator<<(ostream &os, ExitCode code) { return os << exit_status(code); }

ExitCode worst_code(const vector<Problem> &problems) {
    ExitCode worst = ExitCode::kOk;
    for (const auto &p : problems)
        worst = max(worst, p.code);
    return worst;
}

namespace {

const char *const kErrorPrefix = "GeoDmrToDmrpp: error: ";
const char *const kWarningPrefix = "GeoDmrToDmrpp: warning: ";

string join(const vector<string> &words, const string &sep) {
    string out;
    for (const auto &w : words)
        out += (out.empty() ? "" : sep) + w;
    return out;
}

// Width of the field labels in a problem block ("Supported: " is the longest).
const size_t kLabelWidth = 11;

// 'text' with control characters other than tab written as \xNN, so text
// from the DMR or the TIFF cannot add lines or terminal escapes to a report.
string printable(const string &text) {
    string out;
    out.reserve(text.size());
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if ((std::iscntrl(c) && c != '\t') || u == 0x7f) {
            const char *const hex = "0123456789abcdef";
            out += "\\x";
            out += hex[u >> 4];
            out += hex[u & 0x0f];
        } else {
            out += c;
        }
    }
    return out;
}

// Append "  <label><value>" to 'os'. Lines after the first in 'value' are
// indented to line up under it. Nothing is written for an empty value.
void add_field(ostringstream &os, const string &label, const string &value) {
    if (value.empty())
        return;

    // Split on '\n' as getline() would: a trailing newline adds no empty line.
    size_t start = 0;
    while (start < value.size()) {
        size_t end = value.find('\n', start);
        if (end == string::npos)
            end = value.size();
        const string line = printable(value.substr(start, end - start));
        if (start == 0)
            os << "  " << left << setw(static_cast<int>(kLabelWidth)) << label << line << '\n';
        else
            os << "  " << string(kLabelWidth, ' ') << line << '\n';
        start = end + 1;
    }
}

string problems_message(const string &file, const vector<Problem> &problems) {
    if (problems.empty())
        return string(kErrorPrefix) + "internal error: an error for '" + file + "' was raised with no problems listed";

    string msg;
    for (const auto &p : problems) {
        if (!msg.empty())
            msg += '\n';
        msg += format_problem(file, p);
    }
    // what() is printed with a trailing newline; drop the block's own.
    if (!msg.empty() && msg.back() == '\n')
        msg.pop_back();
    return msg;
}

void add_problem_fields(ostringstream &os, const Problem &problem) {
    add_field(os, "Variable:", join(problem.variables, ", "));
    add_field(os, "Reason:", problem.reason);
    add_field(os, "Detail:", problem.detail);
    add_field(os, "Supported:", problem.supported);
    add_field(os, "Fix:", problem.fix);
}

} // namespace

string format_problem(const string &file, const Problem &problem) {
    ostringstream os;
    os << kErrorPrefix << "cannot build a DMR++ for '" << file << "'\n";
    add_problem_fields(os, problem);
    return os.str();
}

string format_skipped(const string &file, const Problem &problem) {
    ostringstream os;
    os << kWarningPrefix << "skipped variables in the DMR++ for '" << file << "'\n";
    add_problem_fields(os, problem);
    add_field(
        os, "Result:", "left out of the DMR++; build with\n--enable-geodmrtodmrpp-fail-on-unsupported to fail instead");
    return os.str();
}

GeoDmrToDmrppError::GeoDmrToDmrppError(ExitCode code, const string &message)
    : runtime_error(string(kErrorPrefix) + message), d_code(code) {}

GeoDmrToDmrppError::GeoDmrToDmrppError(const string &file, const vector<Problem> &problems)
    : runtime_error(problems_message(file, problems)), d_code(problems.empty() ? ExitCode::kInternal : worst_code(problems)),
      d_file(file), d_problems(problems) {}

string compression_name(unsigned int compression) {
    // TIFF Compression tag values (TIFF 6.0 and the registered extensions
    // GDAL writes). The names are those GDAL uses for -co COMPRESS=.
    static const map<unsigned int, string> names = {
        {1, "none"},           {2, "CCITT RLE"},    {3, "CCITT Group 3"}, {4, "CCITT Group 4"}, {5, "LZW"},
        {6, "old-style JPEG"}, {7, "JPEG"},         {8, "Deflate"},       {32773, "PackBits"},  {32946, "Deflate"},
        {34676, "SGILOG"},     {34677, "SGILOG24"}, {34712, "JPEG 2000"}, {34887, "LERC"},      {34925, "LZMA"},
        {50000, "ZSTD"},       {50001, "WebP"},     {50002, "JPEG XL"},
    };
    auto it = names.find(compression);
    if (it != names.end())
        return it->second;
    return "unknown (" + to_string(compression) + ")";
}

string describe_layout(const TiffLayout &layout) {
    ostringstream os;
    os << layout.width << " x " << layout.height << " pixels, ";
    if (layout.tiled)
        os << layout.chunk_rows << " x " << layout.chunk_cols << " tiles";
    else
        os << "strips of " << layout.chunk_rows << " rows";
    os << ", " << layout.samples_per_pixel << " sample(s) per pixel of " << layout.bits_per_sample
       << " bits (SampleFormat=" << layout.sample_format << ")" << ", PlanarConfiguration=" << layout.planar_config
       << ", Compression=" << layout.compression << " (" << compression_name(layout.compression) << ")"
       << ", Predictor=" << layout.predictor << ", " << (layout.big_endian ? "big" : "little") << "-endian" << ", "
       << (layout.big_tiff ? "BigTIFF" : "classic TIFF") << ", GDAL bands=" << layout.band_count;
    return os.str();
}

// ---------------------------------------------------------------------------
// Logging and usage
// ---------------------------------------------------------------------------

void log_verbose(const string &msg) {
    if (verbose())
        cerr << "GeoDmrToDmrpp: " << msg << '\n';
}

void print_usage(ostream &os) {
    os << "Usage: GeoDmrToDmrpp -f TIFF -r DMR [options]\n"
          "\n"
          "Build a DMR++ for a GeoTIFF from the DMR that GeotiffToDmr wrote for it.\n"
          "\n"
          "Required:\n"
          "  -f TIFF        The GeoTIFF the DMR was built from\n"
          "  -r DMR         The DMR for that GeoTIFF (from GeotiffToDmr)\n"
          "\n"
          "Options:\n"
          "  -u URL         Value of dmrpp:href, the URL of the GeoTIFF (default: none;\n"
          "                 the DMR++ then has no dmrpp:href)\n"
          "  -o FILE        Write the DMR++ to FILE ('-' or omitted = stdout). FILE is\n"
          "                 written only if the whole run succeeds\n"
          "  -c BES_CONF    The BES configuration file used to build the DMR\n"
          "  -M             Add production metadata (build_dmrpp_metadata) to the DMR++\n"
          "  -v             Log progress to stderr\n"
          "  -d             Turn on BES debug output for the dmrpp code\n"
          "  -h, --help     Show this help\n"
          "  -V, --version  Show version\n"
          "\n"
          "Variables whose TIFF layout a DMR++ cannot describe (e.g. JPEG\n"
          "compression, pixel-interleaved bands) are "
       << (kFailOnUnsupported ? "an error: the whole file fails.\n"
                              : "left out of the DMR++ with a warning;\n"
                                "if that leaves no band, no DMR++ is written.\n")
       << "This copy was built to " << (kFailOnUnsupported ? "fail" : "skip")
       << " (configure --enable-geodmrtodmrpp-fail-on-unsupported\n"
          "selects fail). A DMR that does not match the TIFF always fails.\n"
          "\n"
          "Exit codes: 0 DMR++ written, 1 bad input/usage, 2 unsupported TIFF\n"
          "layout, 3 DMR does not match the TIFF, 4 internal error.\n";
}

void print_version(ostream &os) {
    os << "GeoDmrToDmrpp " << kVersion << " (bes-" << CVER << ", " << libdap::libdap_name() << "-"
       << libdap::libdap_version() << "; unsupported layouts: " << (kFailOnUnsupported ? "fail" : "skip") << ")\n";
}

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------

namespace {

using ValueSetter = void (*)(CmdArgs &, const string &);
using FlagSetter = void (*)(CmdArgs &);

// Options that take a value.
const map<string, ValueSetter, less<>> &value_options() {
    static const map<string, ValueSetter, less<>> options = {
        {"-f", [](CmdArgs &a, const string &v) { a.tiff_file = v; }},
        {"-r", [](CmdArgs &a, const string &v) { a.dmr_file = v; }},
        {"-u", [](CmdArgs &a, const string &v) { a.href = v; }},
        {"-c", [](CmdArgs &a, const string &v) { a.bes_conf = v; }},
        {"-o", [](CmdArgs &a, const string &v) { a.output = v; }},
    };
    return options;
}

// Options without a value, by every spelling.
const map<string, FlagSetter, less<>> &flag_options() {
    static const map<string, FlagSetter, less<>> options = {
        {"-M", [](CmdArgs &a) { a.add_production_metadata = true; }},
        {"-v", [](CmdArgs &a) { a.verbose = true; }},
        {"-d", [](CmdArgs &a) { a.debug = true; }},
        {"-h", [](CmdArgs &a) { a.show_help = true; }},
        {"--help", [](CmdArgs &a) { a.show_help = true; }},
        {"-V", [](CmdArgs &a) { a.show_version = true; }},
        {"--version", [](CmdArgs &a) { a.show_version = true; }},
    };
    return options;
}

} // namespace

CmdArgs parse_args(int argc, char **argv) {
    CmdArgs args;
    deque<string> rest;
    for (int i = 1; i < argc; ++i)
        rest.emplace_back(argv[i]);

    // As build_dmrpp records it for -M: the words joined by spaces.
    for (int i = 0; i < argc; ++i)
        args.invocation += (i > 0 ? " " : "") + string(argv[i]);

    while (!rest.empty()) {
        string word = rest.front();
        rest.pop_front();

        auto flag = flag_options().find(word);
        if (flag != flag_options().end()) {
            flag->second(args);
            continue;
        }

        auto option = value_options().find(word);
        if (option != value_options().end()) {
            if (rest.empty())
                throw GeoDmrToDmrppError(ExitCode::kBadInput, "missing value for " + word + " (see --help)");
            option->second(args, rest.front());
            rest.pop_front();
            continue;
        }

        if (!word.empty() && word[0] == '-' && word != "-")
            throw GeoDmrToDmrppError(ExitCode::kBadInput, "unknown option: " + word + " (see --help)");
        throw GeoDmrToDmrppError(ExitCode::kBadInput, "unexpected argument '" + word +
                                                "'; give the TIFF with -f and the DMR with -r (see --help)");
    }

    if (args.show_help || args.show_version)
        return args;

    if (args.tiff_file.empty())
        throw GeoDmrToDmrppError(ExitCode::kBadInput, "no TIFF file given; use -f TIFF (see --help)");
    if (args.dmr_file.empty())
        throw GeoDmrToDmrppError(ExitCode::kBadInput, "no DMR file given; use -r DMR (see --help)");

    return args;
}

// ---------------------------------------------------------------------------
// Steps
// ---------------------------------------------------------------------------

void setup_bes_keys(const CmdArgs &args) {
    if (args.debug)
        BESDebug::SetUp("cerr,dmrpp");

    // INFO_LOG and friends in the dmrpp code create the BES log, which needs
    // BES.LogName. This tool normally runs without a bes.conf, so load the -c
    // file (if any) and, when no log name is configured, send the log to
    // /dev/null. Same as build_dmrpp.
    try {
        if (!args.bes_conf.empty())
            TheBESKeys::ConfigFile = args.bes_conf;
        bool found = false;
        string log_name;
        TheBESKeys::TheKeys()->get_value("BES.LogName", log_name, found);
        if (!found || log_name.empty())
            TheBESKeys::TheKeys()->set_key("BES.LogName", "/dev/null");
    } catch (const BESError &e) {
        throw GeoDmrToDmrppError(ExitCode::kBadInput,
                                 "cannot read the BES configuration '" + args.bes_conf + "': " + e.get_message());
    }
}

namespace {

// Canonical path of an existing, regular, readable file; 'what' names it in
// messages ("TIFF", "DMR").
string checked_regular_file(const string &file, const string &what) {
    array<char, PATH_MAX> resolved{};
    if (!::realpath(file.c_str(), resolved.data())) {
        if (errno == ENOENT)
            throw GeoDmrToDmrppError(ExitCode::kBadInput, what + " file '" + file + "': no such file");
        throw GeoDmrToDmrppError(ExitCode::kBadInput, what + " file '" + file + "': " + strerror(errno));
    }
    string path = resolved.data();

    struct stat st {};
    if (::stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
        throw GeoDmrToDmrppError(ExitCode::kBadInput, what + " file '" + file + "': not a regular file");
    if (::access(path.c_str(), R_OK) != 0)
        throw GeoDmrToDmrppError(ExitCode::kBadInput, what + " file '" + file + "': not readable");
    return path;
}

string hex_bytes(const unsigned char *bytes, size_t n) {
    ostringstream os;
    for (size_t i = 0; i < n; ++i)
        os << (i ? " " : "") << "0x" << hex << setw(2) << setfill('0') << static_cast<unsigned int>(bytes[i]);
    return os.str();
}

} // namespace

string qc_input_file(const string &tiff_file) {
    string path = checked_regular_file(tiff_file, "TIFF");

    // TIFF magic: "II*\0" / "MM\0*" (classic) or "II+\0" / "MM\0+" (BigTIFF).
    array<unsigned char, 4> m{};
    {
        ifstream in(path, ios::binary);
        in.read(reinterpret_cast<char *>(m.data()), m.size());
        if (in.gcount() != 4)
            throw GeoDmrToDmrppError(ExitCode::kBadInput, "TIFF file '" + tiff_file + "': too short to be a TIFF (" +
                                                    to_string(in.gcount()) + " bytes)");
    }
    bool le = m[0] == 'I' && m[1] == 'I' && (m[2] == 42 || m[2] == 43) && m[3] == 0;
    bool be = m[0] == 'M' && m[1] == 'M' && m[2] == 0 && (m[3] == 42 || m[3] == 43);
    if (!le && !be)
        throw GeoDmrToDmrppError(ExitCode::kBadInput, "TIFF file '" + tiff_file + "': not a TIFF; its first four bytes are " +
                                                hex_bytes(m.data(), m.size()) +
                                                ", expected II*\\0 or MM\\0* (TIFF) or II+\\0 or MM\\0+ (BigTIFF)");
    return path;
}

string qc_dmr_file(const string &dmr_file) { return checked_regular_file(dmr_file, "DMR"); }

void ingest_dmr(const string &dmr_file, dmrpp::DMRpp &dmrpp, dmrpp::DmrppTypeFactory &factory) {
    ifstream in(dmr_file);
    if (!in)
        throw GeoDmrToDmrppError(ExitCode::kBadInput, "DMR file '" + dmr_file + "': cannot open: " + strerror(errno));

    dmrpp.set_factory(&factory);
    try {
        libdap::D4ParserSax2 parser;
        parser.intern(in, &dmrpp, false);
    } catch (const libdap::Error &e) {
        throw GeoDmrToDmrppError(ExitCode::kBadInput,
                                 "DMR file '" + dmr_file + "': not a valid DAP4 DMR: " + e.get_error_message());
    }
}

// ---------------------------------------------------------------------------
// Problems and the skip/fail policy
// ---------------------------------------------------------------------------

unsigned int band_number(const string &name) {
    const string prefix = "band_";
    if (name.size() <= prefix.size() || name.compare(0, prefix.size(), prefix) != 0)
        return 0;
    const string digits = name.substr(prefix.size());
    if (digits[0] == '0' || digits.find_first_not_of("0123456789") != string::npos || digits.size() > 9)
        return 0;
    return static_cast<unsigned int>(stoul(digits));
}

vector<string> band_variable_names(dmrpp::DMRpp &dmrpp) {
    vector<string> names;
    libdap::D4Group *root = dmrpp.root();
    for (auto i = root->var_begin(), e = root->var_end(); i != e; ++i) {
        if (band_number((*i)->name()) > 0)
            names.push_back((*i)->name());
    }
    return names;
}

libdap::Type handler_type_for_gdal(const string &gdal_type) {
    // The types the GDAL handler (reader/gdal_utils.cc) keeps; it reads every
    // other type into Float64.
    static const map<string, libdap::Type, less<>> kept = {
        {"Byte", libdap::dods_byte_c},       {"UInt16", libdap::dods_uint16_c},   {"Int16", libdap::dods_int16_c},
        {"UInt32", libdap::dods_uint32_c},   {"Int32", libdap::dods_int32_c},     {"Float32", libdap::dods_float32_c},
        {"Float64", libdap::dods_float64_c},
    };
    const auto i = kept.find(gdal_type);
    return i == kept.end() ? libdap::dods_null_c : i->second;
}

namespace {

string sample_format_name(unsigned int format) {
    switch (format) {
    case 1:
        return "unsigned integer";
    case 2:
        return "signed integer";
    case 3:
        return "IEEE floating point";
    case 4:
        return "undefined";
    case 5:
        return "complex signed integer";
    case 6:
        return "complex IEEE floating point";
    default:
        return "unknown";
    }
}

// The DAP type the GDAL handler (reader/gdal_utils.cc) gives a band with
// these TIFF samples, when the handler serves the samples as they are stored.
// For any other samples the handler declares Float64 and converts, which a
// DMR++ (raw bytes from the file) cannot do; then this returns dods_null_c.
libdap::Type handler_type_for(unsigned int bits, unsigned int format) {
    const bool unsigned_int = format == 1 || format == 4; // GDAL reads "undefined" as unsigned
    if (unsigned_int && bits == 8)
        return libdap::dods_byte_c;
    if (unsigned_int && bits == 16)
        return libdap::dods_uint16_c;
    if (unsigned_int && bits == 32)
        return libdap::dods_uint32_c;
    if (format == 2 && bits == 16)
        return libdap::dods_int16_c;
    if (format == 2 && bits == 32)
        return libdap::dods_int32_c;
    if (format == 3 && bits == 32)
        return libdap::dods_float32_c;
    if (format == 3 && bits == 64)
        return libdap::dods_float64_c;
    return libdap::dods_null_c;
}

string samples_text(const TiffLayout &l) {
    return "BitsPerSample=" + to_string(l.bits_per_sample) + ", SampleFormat=" + to_string(l.sample_format) + " (" +
           sample_format_name(l.sample_format) + ")";
}

const char *const kRegenerateDmr = "Regenerate the DMR from this TIFF: GeotiffToDmr <in>.tif";

Problem unsupported_compression(const TiffLayout &l, const vector<string> &bands) {
    Problem p;
    p.code = ExitCode::kUnsupported;
    p.variables = bands;
    p.reason = "Compression=" + to_string(l.compression) + " (" + compression_name(l.compression) + ")";
    p.detail = "the DMR++ reader (dmrpp_module) cannot decompress " + compression_name(l.compression) + " data";
    p.supported = "Compression=1 (none), 5 (LZW), 8 or 32946 (Deflate)";
    p.fix = "gdal_translate -co COMPRESS=DEFLATE <in>.tif <out>.tif (or COMPRESS=LZW)";
    return p;
}

Problem interleaved_bands(const TiffLayout &l, const vector<string> &bands) {
    Problem p;
    p.code = ExitCode::kUnsupported;
    p.variables = bands;
    p.reason =
        "pixel-interleaved samples (PlanarConfiguration=1, SamplesPerPixel=" + to_string(l.samples_per_pixel) + ")";
    p.detail = string("each ") + (l.tiled ? "tile" : "strip") + " stores all " + to_string(l.samples_per_pixel) +
               " bands interleaved; a DMR++ chunk must hold\nvalues of one variable only";
    p.supported = "PlanarConfiguration=2 (separate planes), or SamplesPerPixel=1";
    p.fix = "gdal_translate -co INTERLEAVE=BAND <in>.tif <out>.tif";
    return p;
}

Problem unsupported_predictor(const TiffLayout &l, const vector<string> &bands) {
    Problem p;
    p.code = ExitCode::kUnsupported;
    p.variables = bands;
    p.reason = "Predictor=" + to_string(l.predictor);
    p.detail = "the DMR++ reader undoes only horizontal (2) and floating-point (3) prediction";
    p.supported = "Predictor=1 (none), 2 or 3";
    p.fix = "gdal_translate -co COMPRESS=DEFLATE -co PREDICTOR=2 <in>.tif <out>.tif (PREDICTOR=3 for\nfloating point)";
    return p;
}

Problem unsupported_samples(const TiffLayout &l, const vector<string> &bands) {
    Problem p;
    p.code = ExitCode::kUnsupported;
    p.variables = bands;
    p.reason = samples_text(l);
    const bool complex = l.sample_format == 5 || l.sample_format == 6;
    const bool whole_bytes =
        l.bits_per_sample == 8 || l.bits_per_sample == 16 || l.bits_per_sample == 32 || l.bits_per_sample == 64;
    if (complex)
        p.detail = "the GDAL handler serves complex samples as Float64; the bytes in the file\nare not Float64 values";
    else if (!whole_bytes)
        p.detail = "the DMR++ reader reads only whole 8, 16, 32 and 64-bit values";
    else
        p.detail = "the GDAL handler serves these samples as Float64; the bytes in the file\nare not Float64 values";
    p.supported = "8-bit unsigned; 16 or 32-bit signed or unsigned integer; 32 or 64-bit\nIEEE floating point";
    p.fix = complex ? "None in this tool; serve the file with the GDAL handler"
                    : "gdal_translate -ot <Byte|UInt16|Int16|UInt32|Int32|Float32|Float64> <in>.tif <out>.tif";
    return p;
}

Problem band_count_mismatch(const TiffLayout &l, const vector<string> &bands) {
    Problem p;
    p.code = ExitCode::kMismatch;
    p.variables = bands;
    p.reason = "the DMR has " + to_string(bands.size()) + " band_N variable(s); GDAL finds " + to_string(l.band_count) +
               " band(s) in the TIFF";
    p.detail = "the DMR was not made from this TIFF, or the TIFF changed after it was";
    p.fix = kRegenerateDmr;
    return p;
}

Problem band_type_mismatch(const string &band, const string &dmr_type, libdap::Type tiff_type, const TiffLayout &l) {
    Problem p;
    p.code = ExitCode::kMismatch;
    p.variables = {band};
    p.reason = band + " is " + dmr_type + " in the DMR, but the TIFF holds " + libdap::type_name(tiff_type) +
               " samples (" + samples_text(l) + ")";
    p.detail = "the DMR was not made from this TIFF, or the TIFF changed after it was";
    p.fix = kRegenerateDmr;
    return p;
}

Problem gdal_reads_other_type(const string &band, const BandInfo &info, libdap::Type tiff_type, const TiffLayout &l) {
    const libdap::Type served = handler_type_for_gdal(info.gdal_type);
    Problem p;
    p.code = ExitCode::kUnsupported;
    p.variables = {band};
    p.reason = "GDAL reads " + band + " as " + info.gdal_type + ", but the file stores " +
               libdap::type_name(tiff_type) + " samples (" + samples_text(l) + ")";
    p.detail = "the GDAL handler serves GDAL's values (as " +
               string(served == libdap::dods_null_c ? "Float64" : libdap::type_name(served)) +
               "); a DMR++ serves the bytes as stored,\nso the two would differ";
    p.supported = "bands GDAL reads as the samples the file stores";
    p.fix = "gdal_translate -ot <Byte|UInt16|Int16|UInt32|Int32|Float32|Float64> <in>.tif <out>.tif";
    return p;
}

Problem structure_mismatch(const vector<string> &variables, const string &reason) {
    Problem p;
    p.code = ExitCode::kMismatch;
    p.variables = variables;
    p.reason = reason;
    p.detail = "GeotiffToDmr makes a flat DMR of band_N arrays [northing][easting] and the\n"
               "Float64 maps northing and easting, sized to the TIFF";
    p.fix = kRegenerateDmr;
    return p;
}

// The shape of 'btp' as "a x b", or "" if it is not an array.
string shape_of(libdap::BaseType *btp) {
    auto *a = dynamic_cast<libdap::Array *>(btp);
    if (!a)
        return "";
    string shape;
    for (auto d = a->dim_begin(), e = a->dim_end(); d != e; ++d)
        shape += (shape.empty() ? "" : " x ") + to_string(a->dimension_size_ll(d, false));
    return shape;
}

// "not an array" or the shape, for messages.
string shape_for_message(const string &shape) { return shape.empty() ? string("not an array") : shape; }

// band_N must be ImageLength x ImageWidth.
void check_band_shape(const string &name, const string &shape, const string &image, vector<Problem> &problems) {
    if (shape != image)
        problems.push_back(structure_mismatch({name}, name + " is " + shape_for_message(shape) + " in the DMR; the TIFF is " +
                                                          image + " (ImageLength x ImageWidth)"));
}

// northing (ImageLength values) and easting (ImageWidth values) must be
// Float64 arrays.
void check_map_variable(const TiffLayout &l, libdap::BaseType *btp, const string &shape, vector<Problem> &problems) {
    const string &name = btp->name();
    const string want = to_string(name == "northing" ? l.height : l.width);
    const libdap::BaseType *element = btp->type() == libdap::dods_array_c ? btp->var() : nullptr;
    const bool float64 = element != nullptr && element->type() == libdap::dods_float64_c;
    if (!float64 || shape != want)
        problems.push_back(structure_mismatch({name}, name + " is " + shape_for_message(shape) +
                                                          (float64 ? "" : ", not Float64,") +
                                                          " in the DMR; expected Float64 of " + want));
}

// Both maps must be there.
void check_maps_present(libdap::D4Group *root, vector<Problem> &problems) {
    for (const char *map_name : {"northing", "easting"}) {
        if (root->var(map_name) == nullptr)
            problems.push_back(structure_mismatch({}, string("the DMR has no '") + map_name + "' variable"));
    }
}

// Per band: GDAL must read the band as the samples the file stores
// ('tiff_type'), or the GDAL handler and a DMR++ would serve different
// values (unsupported). Then the DMR must declare that type (mismatch).
void add_band_type_problems(const GeoChunkSource &source, dmrpp::DMRpp &dmrpp, const vector<string> &bands,
                            libdap::Type tiff_type, vector<Problem> &problems) {
    const TiffLayout &l = source.layout();
    for (const auto &band : bands) {
        const unsigned int number = band_number(band);
        if (number <= l.band_count) {
            const BandInfo info = source.band_info(number);
            if (handler_type_for_gdal(info.gdal_type) != tiff_type) {
                problems.push_back(gdal_reads_other_type(band, info, tiff_type, l));
                continue;
            }
        }
        libdap::BaseType *btp = dmrpp.root()->var(band);
        const bool is_array = btp && btp->type() == libdap::dods_array_c && btp->var();
        const libdap::Type dmr_type = is_array ? btp->var()->type() : libdap::dods_null_c;
        if (dmr_type != tiff_type)
            problems.push_back(
                band_type_mismatch(band, is_array ? libdap::type_name(dmr_type) : string("not an array"), tiff_type, l));
    }
}

// The DMR's structure against the TIFF's size: what the GDAL handler makes
// for a GeoTIFF and nothing else, so every variable gets chunks or values.
void add_structure_problems(const TiffLayout &l, dmrpp::DMRpp &dmrpp, vector<Problem> &problems) {
    libdap::D4Group *root = dmrpp.root();
    if (root->grp_begin() != root->grp_end())
        problems.push_back(structure_mismatch({}, "the DMR has groups; a GeoTIFF DMR has none"));

    const string image = to_string(l.height) + " x " + to_string(l.width);
    for (auto i = root->var_begin(), e = root->var_end(); i != e; ++i) {
        libdap::BaseType *btp = *i;
        const string &name = btp->name();
        const string shape = shape_of(btp);

        if (band_number(name) > 0)
            check_band_shape(name, shape, image, problems);
        else if (name == "northing" || name == "easting")
            check_map_variable(l, btp, shape, problems);
        else
            problems.push_back(structure_mismatch({name}, "the DMR has a variable named '" + name +
                                                              "'; a GeoTIFF DMR has only band_N, northing "
                                                              "and easting"));
    }
    check_maps_present(root, problems);
}

} // namespace

vector<Problem> find_problems(const GeoChunkSource &source, dmrpp::DMRpp &dmrpp) {
    const TiffLayout &l = source.layout();
    const vector<string> bands = band_variable_names(dmrpp);
    vector<Problem> problems;

    // Layouts a DMR++ cannot describe. Each holds for the whole IFD, so for
    // every band.
    const unsigned int c = l.compression;
    if (c != 1 && c != 5 && c != 8 && c != 32946)
        problems.push_back(unsupported_compression(l, bands));
    if (l.samples_per_pixel > 1 && l.planar_config == 1)
        problems.push_back(interleaved_bands(l, bands));
    if (l.predictor != 1 && l.predictor != 2 && l.predictor != 3)
        problems.push_back(unsupported_predictor(l, bands));
    const libdap::Type tiff_type = handler_type_for(l.bits_per_sample, l.sample_format);
    if (tiff_type == libdap::dods_null_c)
        problems.push_back(unsupported_samples(l, bands));

    // A DMR that does not describe this TIFF.
    if (bands.size() != l.band_count)
        problems.push_back(band_count_mismatch(l, bands));
    if (tiff_type != libdap::dods_null_c)
        add_band_type_problems(source, dmrpp, bands, tiff_type, problems);
    add_structure_problems(l, dmrpp, problems);

    return problems;
}

void apply_unsupported_policy(const string &file, const vector<Problem> &problems, dmrpp::DMRpp &dmrpp,
                              bool fail_on_unsupported, ostream &log) {
    if (problems.empty())
        return;

    // Anything but an unsupported layout always fails; so does an unsupported
    // layout in fail mode. Report every problem either way.
    const bool only_unsupported =
        all_of(problems.begin(), problems.end(), [](const Problem &p) { return p.code == ExitCode::kUnsupported; });
    if (!only_unsupported || fail_on_unsupported)
        throw GeoDmrToDmrppError(file, problems);

    // Skip: log each problem and take its variables out of the DMR++.
    libdap::D4Group *root = dmrpp.root();
    for (const auto &p : problems) {
        log << format_skipped(file, p) << flush;
        for (const auto &name : p.variables) {
            if (root->var(name)) {
                root->del_var(name);
                log_verbose("removed " + name + " from the DMR++ for '" + file + "'");
            }
        }
    }

    if (band_variable_names(dmrpp).empty()) {
        Problem nothing_left;
        nothing_left.code = ExitCode::kUnsupported;
        nothing_left.reason = "every band_N variable was skipped (see the warnings above)";
        nothing_left.detail = "a DMR++ without band data would serve nothing but coordinates";
        throw GeoDmrToDmrppError(file, {nothing_left});
    }
}

// ---------------------------------------------------------------------------
// Chunks and output
// ---------------------------------------------------------------------------

namespace {

dmrpp::DmrppArray &dmrpp_array(libdap::BaseType *btp) {
    if (btp == nullptr)
        throw GeoDmrToDmrppError(ExitCode::kInternal, "a DMR variable is missing (null)");
    auto *da = dynamic_cast<dmrpp::DmrppArray *>(btp);
    if (da == nullptr)
        throw GeoDmrToDmrppError(ExitCode::kInternal, "the DMR variable '" + btp->name() + "' is not a dmrpp array");
    return *da;
}

// band_N: one dmrpp:chunk per TIFF strip or tile, shaped like it, with the
// TIFF's byte order and filters. A last strip may be short (fewer rows, fewer
// bytes); the dmrpp reader reads nBytes and copies only the rows inside the
// array (LZW and Deflate output that ends early is zero-filled). Edge tiles
// reach past the array; the reader copies only the part inside it. Chunks
// that were never written are left out, and the reader fills their place
// with fillValue, as GDAL returns its no-data value (or 0) for them.
void add_band_chunks(const GeoChunkSource &source, unsigned int band, dmrpp::DmrppArray &da) {
    const TiffLayout &l = source.layout();
    const string byte_order = l.big_endian ? "BE" : "LE";
    const vector<ChunkRecord> chunks = source.chunks_for_band(band);

    da.set_chunk_dimension_sizes({l.chunk_rows, l.chunk_cols});
    da.set_byte_order(byte_order);
    const string filters = tiff_filters(l);
    if (!filters.empty())
        da.set_filter(filters);

    size_t sparse = 0;
    for (const auto &c : chunks) {
        if (c.is_sparse())
            ++sparse;
        else
            da.add_chunk(byte_order, c.nbytes, c.offset, c.position);
    }
    if (sparse > 0) {
        da.set_uses_fill_value(true);
        da.set_fill_value_string(fill_value_string(source.band_info(band), da.var()->type()));
    }

    log_verbose(da.name() + ": " + to_string(chunks.size() - sparse) + " " + (l.tiled ? "tile" : "strip") + "(s) of " +
                to_string(l.chunk_rows) + " x " + to_string(l.chunk_cols) +
                (filters.empty() ? "" : ", filters '" + filters + "'") +
                (sparse ? ", " + to_string(sparse) + " never written (fillValue " + da.get_fill_value() + ")" : ""));
}

} // namespace

string tiff_filters(const TiffLayout &layout) {
    string compression;
    if (layout.compression == 5)
        compression = "lzw";
    else if (layout.compression == 8 || layout.compression == 32946)
        compression = "deflate";
    else
        return ""; // none; libtiff applies a predictor only inside LZW, Deflate and the like

    // The predictor is applied before compression when writing, so it comes
    // first: the dmrpp reader undoes the filters in reverse order. Each chunk
    // row has chunk_cols samples, one sample per pixel (a single band, or one
    // plane of a planar-separate file).
    if (layout.predictor == 2 || layout.predictor == 3)
        return "tiffpred:" + to_string(layout.predictor) + ":1:" + to_string(layout.chunk_cols) + " " + compression;
    return compression;
}

string fill_value_string(const BandInfo &band, libdap::Type type) {
    const double v = band.has_nodata ? band.nodata : 0.0;
    switch (type) {
    case libdap::dods_float32_c:
    case libdap::dods_float64_c: {
        if (std::isnan(v))
            return "nan";
        // Enough digits that stof()/stod() give back the same value.
        ostringstream os;
        os << setprecision(type == libdap::dods_float32_c ? 9 : 17) << v;
        return os.str();
    }
    default:
        // Integer types: the dmrpp reader parses the value with stoi()/stoll().
        // GDAL keeps an integer band's no-data value as a double holding an
        // integer.
        return to_string(std::llround(v));
    }
}

vector<double> map_values(const GeoTransform &geotransform, const string &map, unsigned long long count) {
    // The same expressions, in the same order, as the GDAL handler's
    // read_map_array(), so the values are identical to the last bit.
    const auto &gt = geotransform.gt;
    vector<double> values(count);
    for (unsigned long long i = 0; i < count; ++i) {
        const auto n = static_cast<double>(i);
        values[i] = map == "northing" ? gt[3] + gt[5] * n : gt[0] + n * gt[1];
    }
    return values;
}

void add_chunk_information(const GeoChunkSource &source, dmrpp::DMRpp &dmrpp) {
    const TiffLayout &l = source.layout();
    const GeoTransform gt = source.geotransform();
    libdap::D4Group *root = dmrpp.root();
    for (auto i = root->var_begin(), e = root->var_end(); i != e; ++i) {
        const string &name = (*i)->name();
        const unsigned int band = band_number(name);
        if (band > 0) {
            add_band_chunks(source, band, dmrpp_array(*i));
        } else if (name == "northing" || name == "easting") {
            // Not stored in the TIFF: the GDAL handler computes these from
            // the geotransform. Embed them as dmrpp:missingdata.
            dmrpp::DmrppArray &da = dmrpp_array(*i);
            vector<double> values = map_values(gt, name, name == "northing" ? l.height : l.width);
            da.set_value(values.data(), static_cast<int>(values.size()));
            da.set_missing_data(true);
            da.set_read_p(true);
            log_verbose(name + ": " + to_string(values.size()) + " values from the geotransform" +
                        (gt.from_file ? "" : " (none in the file; GDAL's default)"));
        } else {
            // find_problems() reports these as ExitCode::kMismatch, which always fails.
            throw GeoDmrToDmrppError(ExitCode::kInternal, "no chunk information for the DMR variable '" + name + "'");
        }
    }
}

namespace {

void add_string_attribute(libdap::D4Attribute &container, const string &name, const string &value) {
    auto attribute = make_unique<libdap::D4Attribute>(name, attr_str_c);
    attribute->add_value(value);
    container.attributes()->add_attribute_nocopy(attribute.release());
}

// ISO 8601 UTC, as build_dmrpp_util's what_time_is_it().
string utc_now() {
    const time_t now = chrono::system_clock::to_time_t(chrono::system_clock::now());
    tm utc{};
    gmtime_r(&now, &utc);
    ostringstream os;
    os << put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    return os.str();
}

// The -c configuration without the BES.module.* lines (library paths), as
// build_dmrpp records it; "" without -c.
string configuration_for_provenance(const CmdArgs &args) {
    if (args.bes_conf.empty())
        return "";
    istringstream lines(TheBESKeys::TheKeys()->get_as_config());
    string line;
    string kept;
    while (getline(lines, line)) {
        if (line.find("BES.module.") == string::npos)
            kept += line + "\n";
    }
    return kept;
}

} // namespace

void add_build_dmrpp_metadata(dmrpp::DMRpp &dmrpp, const BuildMetadata &metadata) {
    const char *const name = "build_dmrpp_metadata";
    libdap::D4Attributes *attributes = dmrpp.root()->attributes();
    // get(), not find(): find() searches depth first and gives up after the
    // first container (the DMR's GLOBAL), so it misses later top-level ones.
    if (attributes->get(name))
        attributes->erase_named_attribute(name);

    auto container = make_unique<libdap::D4Attribute>(name, attr_container_c);
    add_string_attribute(*container, "created", metadata.created);
    add_string_attribute(*container, "build_dmrpp", CVER);
    add_string_attribute(*container, "bes", CVER);
    add_string_attribute(*container, "libdap", string(libdap::libdap_name()) + "-" + libdap::libdap_version());
    add_string_attribute(*container, "GeoDmrToDmrpp", kVersion);
    if (!metadata.configuration.empty())
        add_string_attribute(*container, "configuration", metadata.configuration);
    if (!metadata.invocation.empty())
        add_string_attribute(*container, "invocation", metadata.invocation);
    attributes->add_attribute_nocopy(container.release());
}

void inject_production_metadata(const CmdArgs &args, dmrpp::DMRpp &dmrpp) {
    BuildMetadata metadata;
    metadata.created = utc_now();
    metadata.configuration = configuration_for_provenance(args);
    metadata.invocation = args.invocation;
    add_build_dmrpp_metadata(dmrpp, metadata);
    log_verbose("added build_dmrpp_metadata (-M)");
}

void write_dmrpp(dmrpp::DMRpp &dmrpp, const string &href, const string &output) {
    libdap::XMLWriter writer;
    dmrpp.print_dmrpp(writer, href);
    const string doc = writer.get_doc();

    if (output.empty() || output == "-") {
        cout << doc;
        cout.flush();
        if (!cout)
            throw GeoDmrToDmrppError(ExitCode::kInternal, "error writing the DMR++ to stdout");
        return;
    }

    // Write next to the destination, then rename, so a failure never leaves
    // a partial DMR++ (as GeotiffToDmr's write_output() does).
    const string tmp = output + ".tmp." + to_string(::getpid());
    {
        ofstream out(tmp, ios::binary | ios::trunc);
        if (!out)
            throw GeoDmrToDmrppError(ExitCode::kInternal, "cannot write '" + tmp + "': " + strerror(errno));
        out << doc;
        out.close();
        if (!out) {
            ::remove(tmp.c_str());
            throw GeoDmrToDmrppError(ExitCode::kInternal, "error writing '" + tmp + "'");
        }
    }
    if (::rename(tmp.c_str(), output.c_str()) != 0) {
        int e = errno;
        ::remove(tmp.c_str());
        throw GeoDmrToDmrppError(ExitCode::kInternal, "cannot write '" + output + "': " + strerror(e));
    }
}

// ---------------------------------------------------------------------------
// Driver
// ---------------------------------------------------------------------------

unique_ptr<GeoChunkSource> make_tiff_chunk_source(const string &tiff_file) {
    return make_unique<TiffChunkSource>(tiff_file);
}

void build_dmrpp(const CmdArgs &args, const GeoChunkSource &source, dmrpp::DMRpp &dmrpp, ostream &log) {
    // Name the file in messages as the user gave it.
    const string &file = args.tiff_file.empty() ? source.file_name() : args.tiff_file;
    log_verbose("TIFF layout: " + describe_layout(source.layout()));

    apply_unsupported_policy(file, find_problems(source, dmrpp), dmrpp, kFailOnUnsupported, log);

    add_chunk_information(source, dmrpp);

    // Mark the DMR++ with this BES version (dmrpp:version), as build_dmrpp
    // does. Without it the dmrpp reader treats the file as an old-style DMR++
    // and reorders filters into HDF5 order (DmrppCommon::set_filter()), which
    // would break TIFF filter chains such as "tiffpred:2:1:256 lzw".
    dmrpp.set_version(CVER);

    if (args.add_production_metadata)
        inject_production_metadata(args, dmrpp);

    write_dmrpp(dmrpp, args.href, args.output);
    if (!args.output.empty() && args.output != "-")
        log_verbose("wrote " + args.output);
}

LoadedInputs::LoadedInputs(const CmdArgs &args) {
    setup_bes_keys(args);

    d_tiff_file = qc_input_file(args.tiff_file);
    const string dmr = qc_dmr_file(args.dmr_file);
    log_verbose("TIFF: " + d_tiff_file);
    log_verbose("DMR: " + dmr);

    ingest_dmr(dmr, d_dmrpp, d_factory);
    log_verbose("read the DMR for dataset '" + d_dmrpp.name() + "'");
}

LoadedInputs::~LoadedInputs() = default;

GeoDmrToDmrppError no_chunk_source_error(const CmdArgs &args) {
    return GeoDmrToDmrppError(ExitCode::kInternal, "no chunk source for '" + args.tiff_file + "'");
}

void build_dmrpp_from_dmr_file(const CmdArgs &args) { build_dmrpp_from_dmr_file(args, make_tiff_chunk_source); }

} // namespace geo_dmr_to_dmrpp
