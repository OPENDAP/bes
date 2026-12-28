// -*- mode: c++; c-basic-offset:4 -*-

// This file is part of the BES

// Copyright (c) 2026 OPeNDAP, Inc.
// Author: Samuel Lloyd <slloyd@opendap.org>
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

// GeoDmrToDmrppTest.cc
//
// CppUnit tests for ../GeoDmrToDmrpp.cc and ../TiffChunkSource.cc. The tests
// link libgeodmrtodmrpp.la, the same code the GeoDmrToDmrpp program links.
//
// GeoDmrToDmrppTest covers the command line, the error-message format, the
// input checks, reading a DMR into an in-memory DMRpp, the layout checks and
// skip/fail policy, the strip and tile chunks, filters, sparse chunks and
// embedded map values (roadmap Phases 1 and 2), and writing a DMR++. It uses FakeChunkSource where a
// GeoChunkSource is needed.
//
// TiffChunkSourceTest opens the sample GeoTIFFs in ../data with libtiff and
// GDAL in one process (roadmap Phase 0: prove the two libraries link and run
// together) and checks the layout and geotransform it reads.
//
// Run all tests:   ./GeoDmrToDmrppTest
// List tests:      ./GeoDmrToDmrppTest -h
// Run some:        ./GeoDmrToDmrppTest test_format_problem_all_fields
// (bes_run_tests() runs both fixtures, but -h and test names cover only
// GeoDmrToDmrppTest.)

#include "config.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <libdap/BaseType.h>
#include <libdap/D4Attributes.h>
#include <libdap/D4Group.h>
#include <libdap/util.h>

#include "DMRpp.h"
#include "DmrppArray.h"
#include "DmrppCommon.h"
#include "DmrppTypeFactory.h"

#include "run_tests_cppunit.h"
#include "test_config.h"

#include "GeoChunkSource.h"
#include "GeoDmrToDmrpp.h"
#include "TiffChunkSource.h"

using namespace std;

namespace geo_dmr_to_dmrpp {

// A GeoChunkSource with a layout set by the test and no file behind it.
class FakeChunkSource : public GeoChunkSource {
public:
    explicit FakeChunkSource(const TiffLayout &layout, const string &name = "fake.tif")
        : d_name(name), d_layout(layout) {}

    const string &file_name() const override { return d_name; }
    const TiffLayout &layout() const override { return d_layout; }
    // d_band_chunks[band] if set, else d_chunks for every band.
    vector<ChunkRecord> chunks_for_band(unsigned int band) const override {
        const auto i = d_band_chunks.find(band);
        return i == d_band_chunks.end() ? d_chunks : i->second;
    }
    // d_band_info[band] if set, else GDAL's type for the layout's samples and
    // no no-data value.
    BandInfo band_info(unsigned int band) const override {
        const auto i = d_band_info.find(band);
        if (i != d_band_info.end())
            return i->second;
        BandInfo info;
        info.gdal_type = gdal_type_for(d_layout);
        return info;
    }
    GeoTransform geotransform() const override { return d_gt; }

    vector<ChunkRecord> d_chunks;
    map<unsigned int, vector<ChunkRecord>> d_band_chunks;
    map<unsigned int, BandInfo> d_band_info;
    GeoTransform d_gt;

    // The GDAL type name GDAL gives these samples when it reads them as stored.
    static string gdal_type_for(const TiffLayout &l) {
        const unsigned int b = l.bits_per_sample;
        const unsigned int f = l.sample_format;
        if (f == 3)
            return b == 32 ? "Float32" : "Float64";
        if (b == 8)
            return f == 2 ? "Int8" : "Byte";
        if (b == 16)
            return f == 2 ? "Int16" : "UInt16";
        if (b == 32)
            return f == 2 ? "Int32" : "UInt32";
        return "Float64";
    }

private:
    string d_name;
    TiffLayout d_layout;
};

// ---------------------------------------------------------------------------
// Helpers shared by both fixtures
// ---------------------------------------------------------------------------

static const string kData = string(TEST_SRC_DIR) + "/../data";
static const string kDmrBaseline = string(TEST_SRC_DIR) + "/../tests/GeotiffToDmr/SP27GTIF.TIF.dmr.baseline";
// Three Byte bands (band_1..band_3).
static const string kDigestDmr =
    string(TEST_SRC_DIR) + "/../tests/GeotiffToDmr/DIGEST_Example_2.20120926112517.tif.dmr.baseline";

// A DMR read into an in-memory DMRpp, with the factory it needs.
struct LoadedDmr {
    explicit LoadedDmr(const string &file) { ingest_dmr(file, dmrpp, factory); }
    dmrpp::DmrppTypeFactory factory;
    dmrpp::DMRpp dmrpp;
};

// A layout every check accepts: 8-bit unsigned, uncompressed strips of 11
// rows, 'bands' bands in separate planes. The default size is SP27GTIF.TIF's;
// pass 1024 x 1024 for the DIGEST DMR.
static TiffLayout supported_layout(unsigned int bands = 1, unsigned int width = 699, unsigned int height = 929) {
    TiffLayout l;
    l.width = width;
    l.height = height;
    l.chunk_rows = 11;
    l.chunk_cols = width;
    l.bits_per_sample = 8;
    l.sample_format = 1;
    l.samples_per_pixel = bands;
    l.planar_config = bands > 1 ? 2 : 1;
    l.band_count = bands;
    return l;
}

// The strips of 'l', stored back to back from byte 8: every strip holds
// chunk_rows full rows, except a shorter last one.
static vector<ChunkRecord> back_to_back_strips(const TiffLayout &l) {
    vector<ChunkRecord> strips;
    unsigned long long offset = 8;
    for (unsigned long long row = 0; row < l.height; row += l.chunk_rows) {
        ChunkRecord c;
        c.offset = offset;
        c.nbytes = min<unsigned long long>(l.chunk_rows, l.height - row) * l.width;
        c.position = {row, 0};
        strips.push_back(c);
        offset += c.nbytes;
    }
    return strips;
}

// Require that f() throws GeoDmrToDmrppError with this code and a message
// that contains 'needle'.
static void assert_error(const function<void()> &f, ExitCode code, const string &needle) {
    try {
        f();
    } catch (const GeoDmrToDmrppError &e) {
        DBG(cerr << "Caught expected error: " << e.what() << endl);
        CPPUNIT_ASSERT_EQUAL_MESSAGE(string("exit code for: ") + e.what(), static_cast<int>(code),
                                     static_cast<int>(e.code()));
        CPPUNIT_ASSERT_MESSAGE(string("'") + needle + "' not in: " + e.what(),
                               string(e.what()).find(needle) != string::npos);
        return;
    }
    CPPUNIT_FAIL("Expected GeoDmrToDmrppError containing '" + needle + "'");
}

static CmdArgs parse(const vector<string> &words) {
    vector<string> storage = {"GeoDmrToDmrpp"};
    storage.insert(storage.end(), words.begin(), words.end());
    vector<char *> argv;
    for (auto &w : storage)
        argv.push_back(&w[0]);
    argv.push_back(nullptr);
    return parse_args(static_cast<int>(storage.size()), argv.data());
}

static bool file_exists(const string &p) {
    struct stat st {};
    return ::stat(p.c_str(), &st) == 0;
}

static string read_file(const string &p) {
    ifstream in(p, ios::binary);
    ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static void write_bytes(const string &p, const string &bytes) {
    ofstream out(p, ios::binary | ios::trunc);
    out << bytes;
}

// A per-test scratch directory under the build directory.
class ScratchDir {
public:
    ScratchDir() {
        string tmpl = string(TEST_BUILD_DIR) + "/geodmrtodmrpp-XXXXXX";
        vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        if (!::mkdtemp(buf.data()))
            throw runtime_error(string("mkdtemp failed: ") + strerror(errno));
        d_path = buf.data();
    }
    ~ScratchDir() {
        // Remove everything the tests wrote, whatever its name, so the build
        // directory is clean for 'make distcheck'. Tests make only files and
        // empty directories (test_qc_input_file_not_regular), which remove()
        // deletes.
        if (DIR *dir = ::opendir(d_path.c_str())) {
            while (const struct dirent *entry = ::readdir(dir)) {
                const string name = entry->d_name;
                if (name != "." && name != "..")
                    ::remove((d_path + "/" + name).c_str());
            }
            ::closedir(dir);
        }
        ::rmdir(d_path.c_str());
    }
    string file(const string &name) const { return d_path + "/" + name; }

private:
    string d_path;
};

// ---------------------------------------------------------------------------
// GeoDmrToDmrppTest
// ---------------------------------------------------------------------------

class GeoDmrToDmrppTest : public CppUnit::TestFixture {
public:
    void setUp() override {
        set_verbose(false);
        // The dmrpp code logs through the BES log, which needs BES.LogName.
        CmdArgs args;
        setup_bes_keys(args);
    }

    // ---- command line ----------------------------------------------------

    void test_parse_args_minimal() {
        CmdArgs a = parse({"-f", "x.tif", "-r", "x.dmr"});
        CPPUNIT_ASSERT_EQUAL(string("x.tif"), a.tiff_file);
        CPPUNIT_ASSERT_EQUAL(string("x.dmr"), a.dmr_file);
        CPPUNIT_ASSERT(a.href.empty());
        CPPUNIT_ASSERT(a.output.empty());
        CPPUNIT_ASSERT(!a.add_production_metadata);
        CPPUNIT_ASSERT(!a.verbose);
        CPPUNIT_ASSERT(!a.show_help);
        CPPUNIT_ASSERT(!a.show_version);
    }

    void test_parse_args_all_options() {
        CmdArgs a = parse({"-f", "x.tif", "-r", "x.dmr", "-u", "https://h/x.tif", "-c", "bes.conf", "-o", "out.dmrpp",
                           "-M", "-v", "-d"});
        CPPUNIT_ASSERT_EQUAL(string("https://h/x.tif"), a.href);
        CPPUNIT_ASSERT_EQUAL(string("bes.conf"), a.bes_conf);
        CPPUNIT_ASSERT_EQUAL(string("out.dmrpp"), a.output);
        CPPUNIT_ASSERT(a.add_production_metadata);
        CPPUNIT_ASSERT(a.verbose);
        CPPUNIT_ASSERT(a.debug);
        CPPUNIT_ASSERT_EQUAL(string("GeoDmrToDmrpp -f x.tif -r x.dmr -u https://h/x.tif -c bes.conf -o out.dmrpp -M -v -d"),
                             a.invocation);
    }

    void test_parse_args_help_and_version_need_no_files() {
        CPPUNIT_ASSERT(parse({"-h"}).show_help);
        CPPUNIT_ASSERT(parse({"--help"}).show_help);
        CPPUNIT_ASSERT(parse({"-V"}).show_version);
        CPPUNIT_ASSERT(parse({"--version"}).show_version);
    }

    void test_parse_args_errors() {
        assert_error([] { parse({}); }, ExitCode::kBadInput, "no TIFF file given; use -f TIFF");
        assert_error([] { parse({"-f", "x.tif"}); }, ExitCode::kBadInput, "no DMR file given; use -r DMR");
        assert_error([] { parse({"-f"}); }, ExitCode::kBadInput, "missing value for -f");
        assert_error([] { parse({"-f", "x.tif", "-r", "x.dmr", "-x"}); }, ExitCode::kBadInput, "unknown option: -x");
        assert_error([] { parse({"x.tif"}); }, ExitCode::kBadInput, "unexpected argument 'x.tif'");
    }

    void test_usage_and_version_text() {
        ostringstream usage, version;
        print_usage(usage);
        print_version(version);
        CPPUNIT_ASSERT(usage.str().find("Usage: GeoDmrToDmrpp -f TIFF -r DMR") == 0);
        CPPUNIT_ASSERT(usage.str().find("Exit codes: 0 DMR++ written, 1 bad input/usage, 2 unsupported TIFF") !=
                       string::npos);
        CPPUNIT_ASSERT(version.str().find(string("GeoDmrToDmrpp ") + kVersion) == 0);
    }

    // ---- errors ----------------------------------------------------------

    void test_format_problem_all_fields() {
        Problem p;
        p.code = ExitCode::kUnsupported;
        p.variables = {"band_1", "band_2", "band_3"};
        p.reason = "pixel-interleaved samples (PlanarConfiguration=1, SamplesPerPixel=3)";
        p.detail = "each strip stores all 3 bands interleaved; a DMR++ chunk must hold\nvalues of one variable only";
        p.supported = "PlanarConfiguration=2 (separate planes), or SamplesPerPixel=1";
        p.fix = "gdal_translate -co INTERLEAVE=BAND <in>.tif <out>.tif";

        const string expected = "GeoDmrToDmrpp: error: cannot build a DMR++ for 'DIGEST.tif'\n"
                                "  Variable:  band_1, band_2, band_3\n"
                                "  Reason:    pixel-interleaved samples (PlanarConfiguration=1, SamplesPerPixel=3)\n"
                                "  Detail:    each strip stores all 3 bands interleaved; a DMR++ chunk must hold\n"
                                "             values of one variable only\n"
                                "  Supported: PlanarConfiguration=2 (separate planes), or SamplesPerPixel=1\n"
                                "  Fix:       gdal_translate -co INTERLEAVE=BAND <in>.tif <out>.tif\n";
        CPPUNIT_ASSERT_EQUAL(expected, format_problem("DIGEST.tif", p));
    }

    void test_format_problem_skips_empty_fields() {
        Problem p;
        p.reason = "Compression=7 (JPEG)";
        const string expected = "GeoDmrToDmrpp: error: cannot build a DMR++ for 'x.tif'\n"
                                "  Reason:    Compression=7 (JPEG)\n";
        CPPUNIT_ASSERT_EQUAL(expected, format_problem("x.tif", p));
    }

    // Text from the DMR or TIFF cannot add escapes or carriage returns to the
    // report; tabs are kept and newlines still start indented lines.
    void test_format_problem_escapes_control_characters() {
        Problem p;
        p.variables = {"band_1\x1b[31m"};
        p.reason = "bad\rname\twith tab\x7f";
        const string expected = "GeoDmrToDmrpp: error: cannot build a DMR++ for 'x.tif'\n"
                                "  Variable:  band_1\\x1b[31m\n"
                                "  Reason:    bad\\x0dname\twith tab\\x7f\n";
        CPPUNIT_ASSERT_EQUAL(expected, format_problem("x.tif", p));
    }

    // Lines split as getline() splits them: a blank line is kept, a trailing
    // newline adds nothing.
    void test_format_problem_line_splitting() {
        Problem p;
        p.reason = "first\n\nthird\n";
        const string expected = "GeoDmrToDmrpp: error: cannot build a DMR++ for 'x.tif'\n"
                                "  Reason:    first\n"
                                "             \n"
                                "             third\n";
        CPPUNIT_ASSERT_EQUAL(expected, format_problem("x.tif", p));
    }

    void test_error_with_problems() {
        Problem unsupported;
        unsupported.code = ExitCode::kUnsupported;
        unsupported.reason = "Compression=7 (JPEG)";
        Problem mismatch;
        mismatch.code = ExitCode::kMismatch;
        mismatch.reason = "the DMR has 1 band_N variable; the TIFF has 3 bands";

        GeoDmrToDmrppError e("x.tif", {unsupported, mismatch});
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(ExitCode::kMismatch), static_cast<int>(e.code()));
        CPPUNIT_ASSERT_EQUAL(string("x.tif"), e.file());
        CPPUNIT_ASSERT_EQUAL(size_t(2), e.problems().size());

        const string what = e.what();
        // Both problems are reported, each with its own header line, and the
        // text does not end with a newline (main() adds one).
        CPPUNIT_ASSERT(what.find("Compression=7 (JPEG)") != string::npos);
        CPPUNIT_ASSERT(what.find("the TIFF has 3 bands") != string::npos);
        const string header = "GeoDmrToDmrpp: error: cannot build a DMR++ for 'x.tif'";
        CPPUNIT_ASSERT(what.find(header) == 0);
        CPPUNIT_ASSERT(what.find(header, 1) != string::npos);
        CPPUNIT_ASSERT(what.back() != '\n');
    }

    void test_error_simple_and_empty() {
        GeoDmrToDmrppError simple(ExitCode::kBadInput, "something");
        CPPUNIT_ASSERT_EQUAL(string("GeoDmrToDmrpp: error: something"), string(simple.what()));
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(ExitCode::kBadInput), static_cast<int>(simple.code()));

        GeoDmrToDmrppError empty("x.tif", vector<Problem>{});
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(ExitCode::kInternal), static_cast<int>(empty.code()));
    }

    void test_worst_code() {
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(ExitCode::kOk), static_cast<int>(worst_code({})));
        Problem a, b;
        a.code = ExitCode::kUnsupported;
        b.code = ExitCode::kBadInput;
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(ExitCode::kUnsupported), static_cast<int>(worst_code({a, b})));
    }

    void test_compression_name() {
        CPPUNIT_ASSERT_EQUAL(string("none"), compression_name(1));
        CPPUNIT_ASSERT_EQUAL(string("LZW"), compression_name(5));
        CPPUNIT_ASSERT_EQUAL(string("JPEG"), compression_name(7));
        CPPUNIT_ASSERT_EQUAL(string("Deflate"), compression_name(8));
        CPPUNIT_ASSERT_EQUAL(string("Deflate"), compression_name(32946));
        CPPUNIT_ASSERT_EQUAL(string("PackBits"), compression_name(32773));
        CPPUNIT_ASSERT_EQUAL(string("ZSTD"), compression_name(50000));
        CPPUNIT_ASSERT_EQUAL(string("unknown (12345)"), compression_name(12345));
    }

    void test_describe_layout() {
        TiffLayout l;
        l.width = 514;
        l.height = 515;
        l.chunk_rows = 15;
        l.chunk_cols = 514;
        l.bits_per_sample = 8;
        l.band_count = 1;
        const string d = describe_layout(l);
        CPPUNIT_ASSERT(d.find("514 x 515 pixels, strips of 15 rows") == 0);
        CPPUNIT_ASSERT(d.find("Compression=1 (none)") != string::npos);
        CPPUNIT_ASSERT(d.find("little-endian, classic TIFF") != string::npos);
    }

    // ---- input checks ----------------------------------------------------

    void test_qc_input_file_ok() {
        const string p = qc_input_file(kData + "/cea.tif");
        CPPUNIT_ASSERT(p.size() > 7 && p.compare(p.size() - 7, 7, "cea.tif") == 0);
        CPPUNIT_ASSERT(p[0] == '/');
    }

    void test_qc_input_file_bigtiff_magic() {
        ScratchDir dir;
        write_bytes(dir.file("big.tif"), string("II+\0\x08\0\0\0", 8));
        CPPUNIT_ASSERT_NO_THROW(qc_input_file(dir.file("big.tif")));
        write_bytes(dir.file("big.tif"), string("MM\0+\0\x08\0\0", 8));
        CPPUNIT_ASSERT_NO_THROW(qc_input_file(dir.file("big.tif")));
    }

    void test_qc_input_file_errors() {
        ScratchDir dir;
        assert_error([&] { qc_input_file(dir.file("missing.tif")); }, ExitCode::kBadInput, "no such file");

        ::mkdir(dir.file("a_dir").c_str(), 0755);
        assert_error([&] { qc_input_file(dir.file("a_dir")); }, ExitCode::kBadInput, "not a regular file");

        write_bytes(dir.file("short.tif"), "II");
        assert_error([&] { qc_input_file(dir.file("short.tif")); }, ExitCode::kBadInput, "too short to be a TIFF (2 bytes)");

        write_bytes(dir.file("bad.tif"), "GIF89a");
        assert_error([&] { qc_input_file(dir.file("bad.tif")); }, ExitCode::kBadInput,
                     "not a TIFF; its first four bytes are 0x47 0x49 0x46 0x38");
    }

    void test_qc_dmr_file() {
        CPPUNIT_ASSERT_NO_THROW(qc_dmr_file(kDmrBaseline));
        assert_error([] { qc_dmr_file("/no/such/file.dmr"); }, ExitCode::kBadInput, "DMR file '/no/such/file.dmr': no such file");
    }

    // ---- DMR in memory, DMR++ out ----------------------------------------

    // Decision 1: the DMR becomes an in-memory DMRpp whose variables are
    // dmrpp_module types, ready to take chunk information.
    void test_ingest_dmr() {
        dmrpp::DmrppTypeFactory factory;
        dmrpp::DMRpp dmrpp;
        ingest_dmr(kDmrBaseline, dmrpp, factory);

        CPPUNIT_ASSERT_EQUAL(string("SP27GTIF.TIF"), dmrpp.name());
        for (const char *name : {"northing", "easting", "band_1"}) {
            libdap::BaseType *btp = dmrpp.root()->var(name);
            CPPUNIT_ASSERT_MESSAGE(string("no variable ") + name, btp != nullptr);
            CPPUNIT_ASSERT_MESSAGE(string(name) + " is not a dmrpp type",
                                   dynamic_cast<dmrpp::DmrppCommon *>(btp) != nullptr);
        }
    }

    void test_ingest_dmr_invalid() {
        ScratchDir dir;
        write_bytes(dir.file("bad.dmr"), "<Dataset>not a DMR");
        dmrpp::DmrppTypeFactory factory;
        dmrpp::DMRpp dmrpp;
        assert_error([&] { ingest_dmr(dir.file("bad.dmr"), dmrpp, factory); }, ExitCode::kBadInput, "not a valid DAP4 DMR");
    }

    void test_write_dmrpp_file() {
        ScratchDir dir;
        dmrpp::DmrppTypeFactory factory;
        dmrpp::DMRpp dmrpp;
        ingest_dmr(kDmrBaseline, dmrpp, factory);

        write_dmrpp(dmrpp, "https://example.com/SP27GTIF.TIF", dir.file("out.dmrpp"));

        const string doc = read_file(dir.file("out.dmrpp"));
        CPPUNIT_ASSERT(doc.find("dmrpp:href=\"https://example.com/SP27GTIF.TIF\"") != string::npos);
        CPPUNIT_ASSERT(doc.find("name=\"band_1\"") != string::npos);
        // The temporary file was renamed, not left behind.
        CPPUNIT_ASSERT(!file_exists(dir.file("out.dmrpp") + ".tmp." + to_string(::getpid())));
    }

    void test_write_dmrpp_unwritable() {
        dmrpp::DmrppTypeFactory factory;
        dmrpp::DMRpp dmrpp;
        ingest_dmr(kDmrBaseline, dmrpp, factory);
        assert_error([&] { write_dmrpp(dmrpp, "", "/no/such/dir/out.dmrpp"); }, ExitCode::kInternal,
                     "cannot write '/no/such/dir/out.dmrpp.tmp.");
        CPPUNIT_ASSERT(!file_exists("/no/such/dir/out.dmrpp"));
    }

    // ---- chunks and map values (Phase 1) ---------------------------------

    void test_map_values() {
        GeoTransform gt;
        gt.gt = {{681480.0, 32.8, 0.0, 1913050.0, 0.0, -32.8}};
        const vector<double> northing = map_values(gt, "northing", 929);
        const vector<double> easting = map_values(gt, "easting", 699);
        CPPUNIT_ASSERT_EQUAL(size_t(929), northing.size());
        CPPUNIT_ASSERT_EQUAL(size_t(699), easting.size());
        // Bit for bit what read_map_array() computes.
        for (int i : {0, 1, 500, 928})
            CPPUNIT_ASSERT_EQUAL(gt.gt[3] + gt.gt[5] * i, northing.at(i));
        for (int j : {0, 1, 300, 698})
            CPPUNIT_ASSERT_EQUAL(gt.gt[0] + j * gt.gt[1], easting.at(j));

        // No geotransform in the file: GDAL's default, pixel and line numbers.
        const vector<double> plain = map_values(GeoTransform(), "northing", 3);
        CPPUNIT_ASSERT(plain == vector<double>({0.0, 1.0, 2.0}));
    }

    void test_add_chunk_information() {
        LoadedDmr dmr(kDmrBaseline);
        const TiffLayout l = supported_layout();
        FakeChunkSource src(l);
        src.d_chunks = back_to_back_strips(l);
        src.d_gt.gt = {{100.0, 2.0, 0.0, 500.0, 0.0, -3.0}};
        src.d_gt.from_file = true;

        add_chunk_information(src, dmr.dmrpp);

        // band_1: one chunk per strip, as the source listed them.
        auto *band = dynamic_cast<dmrpp::DmrppArray *>(dmr.dmrpp.root()->var("band_1"));
        CPPUNIT_ASSERT(band);
        CPPUNIT_ASSERT(band->get_chunk_dimension_sizes() == vector<unsigned long long>({11, 699}));
        CPPUNIT_ASSERT_EQUAL(string("LE"), band->get_byte_order());
        const auto &chunks = band->get_immutable_chunks();
        CPPUNIT_ASSERT_EQUAL(size_t(85), chunks.size());
        CPPUNIT_ASSERT_EQUAL(8ULL, chunks.front()->get_offset());
        CPPUNIT_ASSERT_EQUAL(7689ULL, chunks.front()->get_size());
        CPPUNIT_ASSERT(chunks.back()->get_position_in_array() == vector<unsigned long long>({924, 0}));
        CPPUNIT_ASSERT_EQUAL(3495ULL, chunks.back()->get_size()); // the short last strip: 5 rows
        CPPUNIT_ASSERT(!band->is_missing_data());

        // northing and easting: values embedded, computed from the geotransform.
        for (const char *name : {"northing", "easting"}) {
            auto *map = dynamic_cast<dmrpp::DmrppArray *>(dmr.dmrpp.root()->var(name));
            CPPUNIT_ASSERT(map);
            CPPUNIT_ASSERT(map->is_missing_data());
            CPPUNIT_ASSERT(map->read_p());
            CPPUNIT_ASSERT_EQUAL(size_t(0), map->get_chunk_count());
            const auto *values = reinterpret_cast<const double *>(map->get_buf());
            const bool northing = string(name) == "northing";
            const vector<double> want = map_values(src.d_gt, name, northing ? 929 : 699);
            CPPUNIT_ASSERT_EQUAL(want.front(), values[0]);
            CPPUNIT_ASSERT_EQUAL(want.back(), values[want.size() - 1]);
        }
    }

    void test_add_chunk_information_big_endian() {
        LoadedDmr dmr(kDmrBaseline);
        TiffLayout l = supported_layout();
        l.big_endian = true;
        FakeChunkSource src(l);
        src.d_chunks = back_to_back_strips(l);
        add_chunk_information(src, dmr.dmrpp);
        auto *band = dynamic_cast<dmrpp::DmrppArray *>(dmr.dmrpp.root()->var("band_1"));
        CPPUNIT_ASSERT_EQUAL(string("BE"), band->get_byte_order());
    }

    // ---- Phase 3: separate planes, per-band information, -M ---------------

    // Each band_N gets its own plane's chunks, and its own fillValue from its
    // own no-data value; only bands with sparse chunks get one.
    void test_add_chunk_information_planes() {
        LoadedDmr d(kDigestDmr); // band_1..band_3, Byte [1024][1024]
        const TiffLayout l = supported_layout(3, 1024, 1024);
        FakeChunkSource src(l);
        for (unsigned int b = 1; b <= 3; ++b) {
            vector<ChunkRecord> strips = back_to_back_strips(l);
            for (auto &c : strips)
                c.offset += 1000000ULL * b; // band b's plane starts at b MB
            src.d_band_chunks[b] = strips;
        }
        src.d_band_chunks[2].at(5) = ChunkRecord{0, 0, {55, 0}}; // never written
        src.d_band_info[2] = {"Byte", true, 9};
        src.d_band_info[3] = {"Byte", true, 200}; // no sparse chunks: no fillValue

        add_chunk_information(src, d.dmrpp);

        for (unsigned int b = 1; b <= 3; ++b) {
            auto *band = dynamic_cast<dmrpp::DmrppArray *>(d.dmrpp.root()->var("band_" + to_string(b)));
            const auto &chunks = band->get_immutable_chunks();
            CPPUNIT_ASSERT_EQUAL(1000000ULL * b + 8, chunks.at(0)->get_offset());
            CPPUNIT_ASSERT_EQUAL(size_t(b == 2 ? 93 : 94), chunks.size()); // 1024 rows / 11 per strip
            CPPUNIT_ASSERT_EQUAL(b == 2, band->get_uses_fill_value());
        }
        auto *band_2 = dynamic_cast<dmrpp::DmrppArray *>(d.dmrpp.root()->var("band_2"));
        CPPUNIT_ASSERT_EQUAL(string("9"), band_2->get_fill_value());
    }

    // GDAL must read a band as the samples the file stores; otherwise the
    // GDAL handler and a DMR++ serve different values. That is unsupported
    // (skipped), not a DMR from another file.
    void test_find_problems_gdal_reads_other_type() {
        LoadedDmr dmr(kDigestDmr); // Byte bands
        FakeChunkSource src(supported_layout(3, 1024, 1024));
        src.d_band_info[2].gdal_type = "Int8"; // e.g. an old PIXELTYPE=SIGNEDBYTE file
        auto problems = find_problems(src, dmr.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(1), problems.size());
        const Problem &p = problems.at(0);
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(ExitCode::kUnsupported), static_cast<int>(p.code));
        CPPUNIT_ASSERT(p.variables == vector<string>({"band_2"}));
        CPPUNIT_ASSERT_EQUAL(string("GDAL reads band_2 as Int8, but the file stores Byte samples (BitsPerSample=8, "
                                    "SampleFormat=1 (unsigned integer))"),
                             p.reason);
        CPPUNIT_ASSERT(p.detail.find("serves GDAL's values (as Float64)") != string::npos);
    }

    void test_handler_type_for_gdal() {
        CPPUNIT_ASSERT_EQUAL(libdap::dods_byte_c, handler_type_for_gdal("Byte"));
        CPPUNIT_ASSERT_EQUAL(libdap::dods_int16_c, handler_type_for_gdal("Int16"));
        CPPUNIT_ASSERT_EQUAL(libdap::dods_float64_c, handler_type_for_gdal("Float64"));
        // The handler converts these to Float64.
        CPPUNIT_ASSERT_EQUAL(libdap::dods_null_c, handler_type_for_gdal("Int8"));
        CPPUNIT_ASSERT_EQUAL(libdap::dods_null_c, handler_type_for_gdal("UInt64"));
        CPPUNIT_ASSERT_EQUAL(libdap::dods_null_c, handler_type_for_gdal("CInt16"));
    }

    // The build_dmrpp_metadata container, with build_dmrpp's names.
    void test_add_build_dmrpp_metadata() {
        LoadedDmr dmr(kDmrBaseline);
        BuildMetadata m;
        m.created = "2026-12-14T17:44:00Z";
        m.configuration = "BES.LogName=/dev/null\n";
        m.invocation = "GeoDmrToDmrpp -f a.tif -r a.dmr -M";
        add_build_dmrpp_metadata(dmr.dmrpp, m);
        add_build_dmrpp_metadata(dmr.dmrpp, m); // replaces, does not add a second

        libdap::D4Attributes *attrs = dmr.dmrpp.root()->attributes();
        size_t containers = 0;
        for (auto i = attrs->attribute_begin(), e = attrs->attribute_end(); i != e; ++i)
            containers += (*i)->name() == "build_dmrpp_metadata" ? 1 : 0;
        CPPUNIT_ASSERT_EQUAL(size_t(1), containers);

        libdap::D4Attribute *c = attrs->get("build_dmrpp_metadata");
        CPPUNIT_ASSERT(c && c->type() == attr_container_c);
        auto value = [c](const string &name) {
            libdap::D4Attribute *a = c->attributes()->get(name);
            return a ? a->value(0) : string("(missing)");
        };
        CPPUNIT_ASSERT_EQUAL(m.created, value("created"));
        CPPUNIT_ASSERT_EQUAL(string(CVER), value("build_dmrpp"));
        CPPUNIT_ASSERT_EQUAL(string(CVER), value("bes"));
        CPPUNIT_ASSERT_EQUAL(string(libdap::libdap_name()) + "-" + libdap::libdap_version(), value("libdap"));
        CPPUNIT_ASSERT_EQUAL(string(kVersion), value("GeoDmrToDmrpp"));
        CPPUNIT_ASSERT_EQUAL(m.configuration, value("configuration"));
        CPPUNIT_ASSERT_EQUAL(m.invocation, value("invocation"));

        // Empty configuration and invocation are left out.
        LoadedDmr bare(kDmrBaseline);
        add_build_dmrpp_metadata(bare.dmrpp, BuildMetadata{"2026-12-14T17:44:00Z", "", ""});
        libdap::D4Attribute *b = bare.dmrpp.root()->attributes()->get("build_dmrpp_metadata");
        CPPUNIT_ASSERT(b->attributes()->get("configuration") == nullptr);
        CPPUNIT_ASSERT(b->attributes()->get("invocation") == nullptr);
    }

    // -M: the time now (ISO 8601 UTC), the command line, and no configuration
    // without -c.
    void test_inject_production_metadata() {
        LoadedDmr dmr(kDmrBaseline);
        CmdArgs args = parse({"-f", "a.tif", "-r", "a.dmr", "-M"});
        inject_production_metadata(args, dmr.dmrpp);
        libdap::D4Attribute *c = dmr.dmrpp.root()->attributes()->get("build_dmrpp_metadata");
        CPPUNIT_ASSERT(c != nullptr);
        const string created = c->attributes()->get("created")->value(0);
        CPPUNIT_ASSERT_EQUAL(size_t(20), created.size()); // YYYY-MM-DDTHH:MM:SSZ
        CPPUNIT_ASSERT(created[4] == '-' && created[10] == 'T' && created[19] == 'Z');
        CPPUNIT_ASSERT_EQUAL(string("GeoDmrToDmrpp -f a.tif -r a.dmr -M"),
                             c->attributes()->get("invocation")->value(0));
        CPPUNIT_ASSERT(c->attributes()->get("configuration") == nullptr);
    }

    // ---- Phase 2: filters, tiles, sparse chunks ----------------------------

    void test_tiff_filters() {
        TiffLayout l = supported_layout(1, 300, 301);
        CPPUNIT_ASSERT_EQUAL(string(""), tiff_filters(l));
        l.compression = 5;
        CPPUNIT_ASSERT_EQUAL(string("lzw"), tiff_filters(l));
        l.compression = 8;
        CPPUNIT_ASSERT_EQUAL(string("deflate"), tiff_filters(l));
        l.compression = 32946;
        CPPUNIT_ASSERT_EQUAL(string("deflate"), tiff_filters(l));

        // The predictor comes first (applied before compression when writing);
        // each row of a chunk has chunk_cols samples.
        l.compression = 5;
        l.predictor = 2;
        CPPUNIT_ASSERT_EQUAL(string("tiffpred:2:1:300 lzw"), tiff_filters(l));
        l.compression = 8;
        l.predictor = 3;
        l.tiled = true;
        l.chunk_rows = 128;
        l.chunk_cols = 128;
        CPPUNIT_ASSERT_EQUAL(string("tiffpred:3:1:128 deflate"), tiff_filters(l));

        // A predictor without compression is ignored, as libtiff does.
        l.compression = 1;
        CPPUNIT_ASSERT_EQUAL(string(""), tiff_filters(l));
    }

    void test_fill_value_string() {
        BandInfo l;
        CPPUNIT_ASSERT_EQUAL(string("0"), fill_value_string(l, libdap::dods_int16_c)); // no no-data: GDAL gives 0
        CPPUNIT_ASSERT_EQUAL(string("0"), fill_value_string(l, libdap::dods_float32_c));
        l.has_nodata = true;
        l.nodata = -9999;
        CPPUNIT_ASSERT_EQUAL(string("-9999"), fill_value_string(l, libdap::dods_int16_c));
        l.nodata = 255;
        CPPUNIT_ASSERT_EQUAL(string("255"), fill_value_string(l, libdap::dods_byte_c));
        l.nodata = -1.5;
        CPPUNIT_ASSERT_EQUAL(string("-1.5"), fill_value_string(l, libdap::dods_float32_c));
        l.nodata = std::nan("");
        CPPUNIT_ASSERT_EQUAL(string("nan"), fill_value_string(l, libdap::dods_float64_c));
        // Floats read back exactly with stof()/stod(), as the dmrpp reader does.
        l.nodata = 0.1;
        CPPUNIT_ASSERT_EQUAL(0.1, stod(fill_value_string(l, libdap::dods_float64_c)));
        CPPUNIT_ASSERT_EQUAL(0.1f, stof(fill_value_string(l, libdap::dods_float32_c)));
        l.nodata = 3.4028234663852886e38; // FLT_MAX, a common Float32 no-data value
        CPPUNIT_ASSERT_EQUAL(3.4028234663852886e38f, stof(fill_value_string(l, libdap::dods_float32_c)));
    }

    // Tiles on a grid, with filters, and two tiles that were never written.
    void test_add_chunk_information_tiles_and_sparse() {
        LoadedDmr dmr(kDmrBaseline); // band_1 is Byte [929][699]
        TiffLayout l = supported_layout();
        l.tiled = true;
        l.chunk_rows = 256;
        l.chunk_cols = 256;
        l.compression = 8;
        l.predictor = 2;
        FakeChunkSource src(l);
        src.d_band_info[1].gdal_type = "Byte";
        src.d_band_info[1].has_nodata = true;
        src.d_band_info[1].nodata = 7;
        // 3 across (699 / 256) x 4 down (929 / 256) = 12 tiles, row by row.
        for (unsigned long long k = 0; k < 12; ++k) {
            ChunkRecord c;
            c.offset = k == 4 || k == 9 ? 0 : 1000 + 100 * k;
            c.nbytes = k == 4 || k == 9 ? 0 : 50 + k;
            c.position = {(k / 3) * 256, (k % 3) * 256};
            src.d_chunks.push_back(c);
        }

        add_chunk_information(src, dmr.dmrpp);

        auto *band = dynamic_cast<dmrpp::DmrppArray *>(dmr.dmrpp.root()->var("band_1"));
        CPPUNIT_ASSERT(band->get_chunk_dimension_sizes() == vector<unsigned long long>({256, 256}));
        CPPUNIT_ASSERT_EQUAL(string("tiffpred:2:1:256 deflate"), band->get_filters());
        const auto &chunks = band->get_immutable_chunks();
        CPPUNIT_ASSERT_EQUAL(size_t(10), chunks.size()); // the two sparse tiles are left out
        CPPUNIT_ASSERT(chunks.at(4)->get_position_in_array() == vector<unsigned long long>({256, 512}));
        CPPUNIT_ASSERT_EQUAL(1500ULL, chunks.at(4)->get_offset());
        CPPUNIT_ASSERT(band->get_uses_fill_value());
        CPPUNIT_ASSERT_EQUAL(string("7"), band->get_fill_value());
    }

    // Without sparse chunks no fillValue is written.
    void test_no_fill_value_without_sparse_chunks() {
        LoadedDmr dmr(kDmrBaseline);
        TiffLayout l = supported_layout();
        FakeChunkSource src(l);
        src.d_band_info[1] = {"Byte", true, 7};
        src.d_chunks = back_to_back_strips(l);
        add_chunk_information(src, dmr.dmrpp);
        auto *band = dynamic_cast<dmrpp::DmrppArray *>(dmr.dmrpp.root()->var("band_1"));
        CPPUNIT_ASSERT(!band->get_uses_fill_value());
        CPPUNIT_ASSERT(band->is_filters_empty());
    }

    // The DMR must be the one GeotiffToDmr makes for this TIFF.
    void test_find_problems_structure() {
        // A TIFF one column wider than the DMR: band_1 and easting are both off.
        LoadedDmr dmr(kDmrBaseline);
        auto problems = find_problems(FakeChunkSource(supported_layout(1, 700, 929)), dmr.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(2), problems.size());
        for (const auto &p : problems)
            CPPUNIT_ASSERT_EQUAL(static_cast<int>(ExitCode::kMismatch), static_cast<int>(p.code));
        CPPUNIT_ASSERT_EQUAL(string("easting is 699 in the DMR; expected Float64 of 700"), problems.at(0).reason);
        CPPUNIT_ASSERT_EQUAL(string("band_1 is 929 x 699 in the DMR; the TIFF is 929 x 700 (ImageLength x ImageWidth)"),
                             problems.at(1).reason);

        // A variable GeotiffToDmr never makes.
        ScratchDir dir;
        string doc = read_file(kDmrBaseline);
        doc.insert(doc.rfind("</Dataset>"), "    <Int32 name=\"extra\"/>\n");
        write_bytes(dir.file("bad.dmr"), doc);
        LoadedDmr extra(dir.file("bad.dmr"));
        problems = find_problems(FakeChunkSource(supported_layout()), extra.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(1), problems.size());
        CPPUNIT_ASSERT(problems.at(0).variables == vector<string>({"extra"}));
        CPPUNIT_ASSERT(problems.at(0).reason.find("a variable named 'extra'") != string::npos);
    }

    // The whole program on a real file: SP27GTIF.TIF (uncompressed strips).
    void test_build_writes_dmrpp() {
        ScratchDir dir;
        CmdArgs args = parse({"-f", kData + "/SP27GTIF.TIF", "-r", kDmrBaseline, "-u",
                              "https://example.com/SP27GTIF.TIF", "-o", dir.file("out.dmrpp")});
        build_dmrpp_from_dmr_file(args);

        const string doc = read_file(dir.file("out.dmrpp"));
        CPPUNIT_ASSERT(doc.find("dmrpp:href=\"https://example.com/SP27GTIF.TIF\"") != string::npos);
        CPPUNIT_ASSERT(doc.find(string("dmrpp:version=\"") + CVER + "\"") != string::npos);
        CPPUNIT_ASSERT(doc.find("<dmrpp:chunkDimensionSizes>11 699</dmrpp:chunkDimensionSizes>") != string::npos);
        CPPUNIT_ASSERT(doc.find("<dmrpp:chunk offset=\"645884\" nBytes=\"3495\" chunkPositionInArray=\"[924,0]\"/>") !=
                       string::npos);
        size_t missing = 0;
        for (size_t at = doc.find("<dmrpp:missingdata>"); at != string::npos;
             at = doc.find("<dmrpp:missingdata>", at + 1))
            ++missing;
        CPPUNIT_ASSERT_EQUAL(size_t(2), missing); // northing and easting
    }

    // ---- band naming -----------------------------------------------------

    void test_band_number() {
        CPPUNIT_ASSERT_EQUAL(1u, band_number("band_1"));
        CPPUNIT_ASSERT_EQUAL(12u, band_number("band_12"));
        for (const char *name : {"band_0", "band_01", "band_", "band_x", "band_1a", "northing", "Band_1"})
            CPPUNIT_ASSERT_EQUAL_MESSAGE(name, 0u, band_number(name));
    }

    void test_band_variable_names() {
        LoadedDmr sp27(kDmrBaseline);
        CPPUNIT_ASSERT(band_variable_names(sp27.dmrpp) == vector<string>({"band_1"}));
        LoadedDmr digest(kDigestDmr);
        CPPUNIT_ASSERT(band_variable_names(digest.dmrpp) == vector<string>({"band_1", "band_2", "band_3"}));
    }

    // ---- find_problems() with a fake chunk source --------------------------

    void test_find_problems_none() {
        LoadedDmr dmr(kDmrBaseline);
        CPPUNIT_ASSERT(find_problems(FakeChunkSource(supported_layout()), dmr.dmrpp).empty());

        // LZW and Deflate with predictors 2 and 3 are supported too.
        TiffLayout l = supported_layout();
        l.compression = 5;
        l.predictor = 2;
        CPPUNIT_ASSERT(find_problems(FakeChunkSource(l), dmr.dmrpp).empty());
        l.compression = 32946;
        CPPUNIT_ASSERT(find_problems(FakeChunkSource(l), dmr.dmrpp).empty());
    }

    void test_find_problems_compression() {
        LoadedDmr dmr(kDmrBaseline);
        TiffLayout l = supported_layout();
        l.compression = 7;
        auto problems = find_problems(FakeChunkSource(l), dmr.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(1), problems.size());
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(ExitCode::kUnsupported), static_cast<int>(problems.at(0).code));
        CPPUNIT_ASSERT(problems.at(0).variables == vector<string>({"band_1"}));
        CPPUNIT_ASSERT_EQUAL(string("Compression=7 (JPEG)"), problems.at(0).reason);
        CPPUNIT_ASSERT(problems.at(0).fix.find("-co COMPRESS=DEFLATE") != string::npos);
    }

    void test_find_problems_interleaved() {
        LoadedDmr dmr(kDigestDmr);
        TiffLayout l = supported_layout(3, 1024, 1024);
        l.planar_config = 1;
        auto problems = find_problems(FakeChunkSource(l), dmr.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(1), problems.size());
        CPPUNIT_ASSERT(problems.at(0).variables == vector<string>({"band_1", "band_2", "band_3"}));
        CPPUNIT_ASSERT_EQUAL(string("pixel-interleaved samples (PlanarConfiguration=1, SamplesPerPixel=3)"),
                             problems.at(0).reason);
        CPPUNIT_ASSERT_EQUAL(string("gdal_translate -co INTERLEAVE=BAND <in>.tif <out>.tif"), problems.at(0).fix);
    }

    void test_find_problems_predictor() {
        LoadedDmr dmr(kDmrBaseline);
        TiffLayout l = supported_layout();
        l.compression = 8;
        l.predictor = 34892; // a predictor GDAL can write but dmr++ cannot undo
        auto problems = find_problems(FakeChunkSource(l), dmr.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(1), problems.size());
        CPPUNIT_ASSERT_EQUAL(string("Predictor=34892"), problems.at(0).reason);
    }

    void test_find_problems_samples() {
        LoadedDmr dmr(kDmrBaseline);

        // Complex: the handler serves Float64. No type mismatch is reported
        // on top: the type is already unsupported.
        TiffLayout l = supported_layout();
        l.bits_per_sample = 64;
        l.sample_format = 6;
        auto problems = find_problems(FakeChunkSource(l), dmr.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(1), problems.size());
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(ExitCode::kUnsupported), static_cast<int>(problems.at(0).code));
        CPPUNIT_ASSERT(problems.at(0).reason.find("SampleFormat=6 (complex IEEE floating point)") != string::npos);
        CPPUNIT_ASSERT(problems.at(0).fix.find("serve the file with the GDAL handler") != string::npos);

        l = supported_layout();
        l.bits_per_sample = 12;
        problems = find_problems(FakeChunkSource(l), dmr.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(1), problems.size());
        CPPUNIT_ASSERT(problems.at(0).detail.find("whole 8, 16, 32 and 64-bit values") != string::npos);

        l = supported_layout();
        l.sample_format = 2; // signed 8-bit: the handler serves Float64
        problems = find_problems(FakeChunkSource(l), dmr.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(1), problems.size());
        CPPUNIT_ASSERT(problems.at(0).detail.find("serves these samples as Float64") != string::npos);
    }

    void test_find_problems_band_count_mismatch() {
        LoadedDmr dmr(kDmrBaseline);
        auto problems = find_problems(FakeChunkSource(supported_layout(3)), dmr.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(1), problems.size());
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(ExitCode::kMismatch), static_cast<int>(problems.at(0).code));
        CPPUNIT_ASSERT_EQUAL(string("the DMR has 1 band_N variable(s); GDAL finds 3 band(s) in the TIFF"),
                             problems.at(0).reason);
    }

    void test_find_problems_type_mismatch() {
        LoadedDmr dmr(kDmrBaseline); // band_1 is Byte
        TiffLayout l = supported_layout();
        l.bits_per_sample = 16;
        l.sample_format = 2;
        auto problems = find_problems(FakeChunkSource(l), dmr.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(1), problems.size());
        CPPUNIT_ASSERT_EQUAL(static_cast<int>(ExitCode::kMismatch), static_cast<int>(problems.at(0).code));
        CPPUNIT_ASSERT(problems.at(0).reason.find("band_1 is Byte in the DMR, but the TIFF holds Int16") == 0);
    }

    // ---- the skip/fail policy -------------------------------------------

    static Problem unsupported_problem(const vector<string> &vars) {
        Problem p;
        p.code = ExitCode::kUnsupported;
        p.variables = vars;
        p.reason = "Compression=7 (JPEG)";
        return p;
    }

    void test_format_skipped() {
        Problem p = unsupported_problem({"band_2"});
        const string expected = "GeoDmrToDmrpp: warning: skipped variables in the DMR++ for 'x.tif'\n"
                                "  Variable:  band_2\n"
                                "  Reason:    Compression=7 (JPEG)\n"
                                "  Result:    left out of the DMR++; build with\n"
                                "             --enable-geodmrtodmrpp-fail-on-unsupported to fail instead\n";
        CPPUNIT_ASSERT_EQUAL(expected, format_skipped("x.tif", p));
    }

    void test_policy_no_problems() {
        LoadedDmr dmr(kDigestDmr);
        ostringstream log;
        apply_unsupported_policy("x.tif", {}, dmr.dmrpp, false, log);
        apply_unsupported_policy("x.tif", {}, dmr.dmrpp, true, log);
        CPPUNIT_ASSERT_EQUAL(size_t(3), band_variable_names(dmr.dmrpp).size());
        CPPUNIT_ASSERT(log.str().empty());
    }

    void test_policy_skip_removes_and_logs() {
        LoadedDmr dmr(kDigestDmr);
        ostringstream log;
        const Problem p = unsupported_problem({"band_2"});
        apply_unsupported_policy("x.tif", {p}, dmr.dmrpp, false, log);

        CPPUNIT_ASSERT(band_variable_names(dmr.dmrpp) == vector<string>({"band_1", "band_3"}));
        CPPUNIT_ASSERT(dmr.dmrpp.root()->var("band_2") == nullptr);
        CPPUNIT_ASSERT(dmr.dmrpp.root()->var("northing") != nullptr); // coordinates stay
        CPPUNIT_ASSERT_EQUAL(format_skipped("x.tif", p), log.str());

        // The DMR++ written from what is left has no band_2.
        ScratchDir dir;
        write_dmrpp(dmr.dmrpp, "", dir.file("out.dmrpp"));
        const string doc = read_file(dir.file("out.dmrpp"));
        CPPUNIT_ASSERT(doc.find("name=\"band_1\"") != string::npos);
        CPPUNIT_ASSERT(doc.find("name=\"band_2\"") == string::npos);
    }

    void test_policy_skip_every_band_fails() {
        LoadedDmr dmr(kDigestDmr);
        ostringstream log;
        assert_error(
            [&] {
                apply_unsupported_policy("x.tif", {unsupported_problem({"band_1", "band_2", "band_3"})}, dmr.dmrpp,
                                         false, log);
            },
            ExitCode::kUnsupported, "every band_N variable was skipped");
        // The warning came first, so the log explains the error.
        CPPUNIT_ASSERT(log.str().find("warning: skipped variables") != string::npos);
    }

    void test_policy_fail_mode() {
        LoadedDmr dmr(kDigestDmr);
        ostringstream log;
        assert_error(
            [&] { apply_unsupported_policy("x.tif", {unsupported_problem({"band_2"})}, dmr.dmrpp, true, log); },
            ExitCode::kUnsupported, "error: cannot build a DMR++ for 'x.tif'");
        CPPUNIT_ASSERT_EQUAL(size_t(3), band_variable_names(dmr.dmrpp).size()); // nothing removed
        CPPUNIT_ASSERT(log.str().empty());
    }

    void test_policy_mismatch_always_fails() {
        LoadedDmr dmr(kDigestDmr);
        ostringstream log;
        Problem mismatch;
        mismatch.code = ExitCode::kMismatch;
        mismatch.variables = {"band_1"};
        mismatch.reason = "band_1 is Byte in the DMR, but the TIFF holds Int16 samples";
        // Skip mode: the mismatch still fails, and both problems are reported.
        assert_error(
            [&] {
                apply_unsupported_policy("x.tif", {unsupported_problem({"band_2"}), mismatch}, dmr.dmrpp, false, log);
            },
            ExitCode::kMismatch, "Compression=7 (JPEG)");
        CPPUNIT_ASSERT_EQUAL(size_t(3), band_variable_names(dmr.dmrpp).size());
        CPPUNIT_ASSERT(log.str().empty());
    }

    void test_version_names_policy() {
        ostringstream version;
        print_version(version);
        const string expected = string("unsupported layouts: ") + (kFailOnUnsupported ? "fail" : "skip");
        CPPUNIT_ASSERT(version.str().find(expected) != string::npos);
    }

    // ---- swapping the chunk source ---------------------------------------

    // build_dmrpp() runs the whole pipeline on any GeoChunkSource.
    void test_build_dmrpp_with_fake_source() {
        LoadedDmr dmr(kDigestDmr);
        CmdArgs args;
        args.tiff_file = "digest.tif";
        ostringstream log;

        // Supported layout (three bands in separate planes): the whole
        // pipeline runs and writes a DMR++ with every band's chunks.
        ScratchDir dir;
        args.output = dir.file("digest.dmrpp");
        const TiffLayout planes = supported_layout(3, 1024, 1024);
        FakeChunkSource src(planes);
        src.d_chunks = back_to_back_strips(planes);
        build_dmrpp(args, src, dmr.dmrpp, log);
        const string out = read_file(args.output);
        for (const char *band : {"band_1", "band_2", "band_3"})
            CPPUNIT_ASSERT(out.find(string("<Byte name=\"") + band + "\">") != string::npos);
        CPPUNIT_ASSERT(log.str().empty()); // nothing skipped

        LoadedDmr again(kDigestDmr);
        args.output.clear();

        // JPEG: every band is unsupported, so the file fails in either mode
        // (fail mode: the JPEG error; skip mode: nothing left to write).
        TiffLayout jpeg = supported_layout(3, 1024, 1024);
        jpeg.compression = 7;
        assert_error([&] { build_dmrpp(args, FakeChunkSource(jpeg), again.dmrpp, log); }, ExitCode::kUnsupported,
                     kFailOnUnsupported ? "Compression=7 (JPEG)" : "every band_N variable was skipped");
    }

    // build_dmrpp_from_dmr_file() takes a factory, so the libtiff reader can
    // be replaced without changing the driver.
    void test_factory_replaces_tiff_reader() {
        ScratchDir dir;
        CmdArgs args = parse({"-f", kData + "/SP27GTIF.TIF", "-r", kDmrBaseline, "-o", dir.file("out.dmrpp")});
        string asked_for;
        auto fake_factory = [&](const string &tiff) {
            asked_for = tiff;
            // One chunk at an offset SP27GTIF.TIF does not have: only the fake
            // can put it in the DMR++.
            auto fake = make_unique<FakeChunkSource>(supported_layout(), "from-the-fake.tif");
            fake->d_chunks = {ChunkRecord{987654321ULL, 7689ULL, {0, 0}}};
            return unique_ptr<GeoChunkSource>(std::move(fake));
        };
        build_dmrpp_from_dmr_file(args, fake_factory);
        CPPUNIT_ASSERT(read_file(args.output).find("offset=\"987654321\"") != string::npos);
        CPPUNIT_ASSERT(asked_for.size() > 12 && asked_for.compare(asked_for.size() - 12, 12, "SP27GTIF.TIF") == 0);

        auto no_source = [](const string &) { return unique_ptr<GeoChunkSource>(); };
        assert_error([&] { build_dmrpp_from_dmr_file(args, no_source); }, ExitCode::kInternal, "no chunk source");
    }

    CPPUNIT_TEST_SUITE(GeoDmrToDmrppTest);

    CPPUNIT_TEST(test_parse_args_minimal);
    CPPUNIT_TEST(test_parse_args_all_options);
    CPPUNIT_TEST(test_parse_args_help_and_version_need_no_files);
    CPPUNIT_TEST(test_parse_args_errors);
    CPPUNIT_TEST(test_usage_and_version_text);
    CPPUNIT_TEST(test_format_problem_all_fields);
    CPPUNIT_TEST(test_format_problem_skips_empty_fields);
    CPPUNIT_TEST(test_format_problem_escapes_control_characters);
    CPPUNIT_TEST(test_format_problem_line_splitting);
    CPPUNIT_TEST(test_error_with_problems);
    CPPUNIT_TEST(test_error_simple_and_empty);
    CPPUNIT_TEST(test_worst_code);
    CPPUNIT_TEST(test_compression_name);
    CPPUNIT_TEST(test_describe_layout);
    CPPUNIT_TEST(test_qc_input_file_ok);
    CPPUNIT_TEST(test_qc_input_file_bigtiff_magic);
    CPPUNIT_TEST(test_qc_input_file_errors);
    CPPUNIT_TEST(test_qc_dmr_file);
    CPPUNIT_TEST(test_ingest_dmr);
    CPPUNIT_TEST(test_ingest_dmr_invalid);
    CPPUNIT_TEST(test_write_dmrpp_file);
    CPPUNIT_TEST(test_write_dmrpp_unwritable);
    CPPUNIT_TEST(test_map_values);
    CPPUNIT_TEST(test_add_chunk_information);
    CPPUNIT_TEST(test_add_chunk_information_big_endian);
    CPPUNIT_TEST(test_add_chunk_information_planes);
    CPPUNIT_TEST(test_find_problems_gdal_reads_other_type);
    CPPUNIT_TEST(test_handler_type_for_gdal);
    CPPUNIT_TEST(test_add_build_dmrpp_metadata);
    CPPUNIT_TEST(test_inject_production_metadata);
    CPPUNIT_TEST(test_tiff_filters);
    CPPUNIT_TEST(test_fill_value_string);
    CPPUNIT_TEST(test_add_chunk_information_tiles_and_sparse);
    CPPUNIT_TEST(test_no_fill_value_without_sparse_chunks);
    CPPUNIT_TEST(test_find_problems_structure);
    CPPUNIT_TEST(test_build_writes_dmrpp);
    CPPUNIT_TEST(test_band_number);
    CPPUNIT_TEST(test_band_variable_names);
    CPPUNIT_TEST(test_find_problems_none);
    CPPUNIT_TEST(test_find_problems_compression);
    CPPUNIT_TEST(test_find_problems_interleaved);
    CPPUNIT_TEST(test_find_problems_predictor);
    CPPUNIT_TEST(test_find_problems_samples);
    CPPUNIT_TEST(test_find_problems_band_count_mismatch);
    CPPUNIT_TEST(test_find_problems_type_mismatch);
    CPPUNIT_TEST(test_format_skipped);
    CPPUNIT_TEST(test_policy_no_problems);
    CPPUNIT_TEST(test_policy_skip_removes_and_logs);
    CPPUNIT_TEST(test_policy_skip_every_band_fails);
    CPPUNIT_TEST(test_policy_fail_mode);
    CPPUNIT_TEST(test_policy_mismatch_always_fails);
    CPPUNIT_TEST(test_version_names_policy);
    CPPUNIT_TEST(test_build_dmrpp_with_fake_source);
    CPPUNIT_TEST(test_factory_replaces_tiff_reader);

    CPPUNIT_TEST_SUITE_END();
};

CPPUNIT_TEST_SUITE_REGISTRATION(GeoDmrToDmrppTest);

// ---------------------------------------------------------------------------
// TiffChunkSourceTest: libtiff and GDAL in one process
// ---------------------------------------------------------------------------

class TiffChunkSourceTest : public CppUnit::TestFixture {
public:
    void test_cea_layout() {
        TiffChunkSource src(kData + "/cea.tif");
        const TiffLayout &l = src.layout();

        // From libtiff.
        CPPUNIT_ASSERT_EQUAL(514u, l.width);
        CPPUNIT_ASSERT_EQUAL(515u, l.height);
        CPPUNIT_ASSERT(!l.tiled);
        CPPUNIT_ASSERT_EQUAL(15u, l.chunk_rows); // RowsPerStrip; the last strip holds 5 rows
        CPPUNIT_ASSERT_EQUAL(514u, l.chunk_cols);
        CPPUNIT_ASSERT_EQUAL(8u, l.bits_per_sample);
        CPPUNIT_ASSERT_EQUAL(1u, l.samples_per_pixel);
        CPPUNIT_ASSERT_EQUAL(1u, l.sample_format);
        CPPUNIT_ASSERT_EQUAL(1u, l.planar_config);
        CPPUNIT_ASSERT_EQUAL(1u, l.compression);
        CPPUNIT_ASSERT_EQUAL(1u, l.predictor);
        CPPUNIT_ASSERT(!l.big_endian);
        CPPUNIT_ASSERT(!l.big_tiff);

        // From GDAL (gdalinfo -json data/cea.tif).
        CPPUNIT_ASSERT_EQUAL(1u, l.band_count);
        CPPUNIT_ASSERT_EQUAL(string("Byte"), src.band_info(1).gdal_type);
        CPPUNIT_ASSERT(!src.band_info(1).has_nodata);
        const GeoTransform gt = src.geotransform();
        CPPUNIT_ASSERT(gt.from_file);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(-28493.166784412522, gt.gt.at(0), 1e-9);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(60.02213698319374, gt.gt.at(1), 1e-12);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.0, gt.gt.at(2), 0.0);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(4255884.5438021915, gt.gt.at(3), 1e-9);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(0.0, gt.gt.at(4), 0.0);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(-60.02213698319374, gt.gt.at(5), 1e-12);
    }

    void test_sp27gtif_layout() {
        TiffChunkSource src(kData + "/SP27GTIF.TIF");
        const TiffLayout &l = src.layout();
        CPPUNIT_ASSERT_EQUAL(699u, l.width);
        CPPUNIT_ASSERT_EQUAL(929u, l.height);
        CPPUNIT_ASSERT_EQUAL(11u, l.chunk_rows);
        const GeoTransform gt = src.geotransform();
        CPPUNIT_ASSERT_DOUBLES_EQUAL(681480.0, gt.gt.at(0), 1e-9);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(32.8, gt.gt.at(1), 1e-12);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(1913050.0, gt.gt.at(3), 1e-9);
        CPPUNIT_ASSERT_DOUBLES_EQUAL(-32.8, gt.gt.at(5), 1e-12);
    }

    // Pixel-interleaved RGB: skipped (roadmap Phase 5 would add it).
    void test_digest_layout() {
        TiffChunkSource src(kData + "/DIGEST_Example_2.20120926112517.tif");
        const TiffLayout &l = src.layout();
        CPPUNIT_ASSERT_EQUAL(3u, l.samples_per_pixel);
        CPPUNIT_ASSERT_EQUAL(1u, l.planar_config);
        CPPUNIT_ASSERT_EQUAL(3u, l.band_count);
        for (unsigned int b = 1; b <= 3; ++b) {
            CPPUNIT_ASSERT(src.band_info(b).has_nodata);
            CPPUNIT_ASSERT_DOUBLES_EQUAL(0.0, src.band_info(b).nodata, 0.0);
        }
        // No chunk holds only one band.
        CPPUNIT_ASSERT_THROW(src.chunks_for_band(1), GeoDmrToDmrppError);
    }

    // The real reader and the checks together: DIGEST is pixel-interleaved.
    void test_digest_is_reported_interleaved() {
        unique_ptr<GeoChunkSource> src = make_tiff_chunk_source(kData + "/DIGEST_Example_2.20120926112517.tif");
        LoadedDmr dmr(kDigestDmr);
        auto problems = find_problems(*src, dmr.dmrpp);
        CPPUNIT_ASSERT_EQUAL(size_t(1), problems.size());
        CPPUNIT_ASSERT(problems.at(0).reason.find("pixel-interleaved") == 0);

        LoadedDmr sp27(kDmrBaseline);
        CPPUNIT_ASSERT(find_problems(*make_tiff_chunk_source(kData + "/SP27GTIF.TIF"), sp27.dmrpp).empty());
    }

    void test_not_a_tiff() {
        assert_error([] { TiffChunkSource src(kDmrBaseline); }, ExitCode::kBadInput, "libtiff cannot open it");
    }

    void test_strips_short_last() {
        TiffChunkSource src(kData + "/SP27GTIF.TIF");
        const vector<ChunkRecord> strips = src.chunks_for_band(1);
        CPPUNIT_ASSERT_EQUAL(size_t(85), strips.size()); // 929 rows, 11 per strip
        CPPUNIT_ASSERT_EQUAL(8ULL, strips.front().offset);
        CPPUNIT_ASSERT_EQUAL(7689ULL, strips.front().nbytes);
        for (size_t k = 0; k < strips.size(); ++k)
            CPPUNIT_ASSERT(strips.at(k).position == vector<unsigned long long>({11 * k, 0}));
        CPPUNIT_ASSERT_EQUAL(645884ULL, strips.back().offset);
        CPPUNIT_ASSERT_EQUAL(3495ULL, strips.back().nbytes); // 5 rows of 699
    }

    void test_strips_padded_last() {
        TiffChunkSource src(kData + "/cea.tif");
        const vector<ChunkRecord> strips = src.chunks_for_band(1);
        CPPUNIT_ASSERT_EQUAL(size_t(35), strips.size()); // 515 rows, 15 per strip
        // cea.tif stores its last strip (5 rows) at full size.
        for (const auto &c : strips)
            CPPUNIT_ASSERT_EQUAL(7710ULL, c.nbytes);
        CPPUNIT_ASSERT(strips.back().position == vector<unsigned long long>({510, 0}));
    }

    // Phase 2 fixtures (../data/README): 300 x 301 crops of cea.tif.
    void test_tiles_with_partial_edges() {
        TiffChunkSource src(kData + "/cea_tiled_deflate.tif");
        const TiffLayout &l = src.layout();
        CPPUNIT_ASSERT(l.tiled);
        CPPUNIT_ASSERT_EQUAL(128u, l.chunk_rows);
        CPPUNIT_ASSERT_EQUAL(128u, l.chunk_cols);
        CPPUNIT_ASSERT_EQUAL(8u, l.compression);
        const vector<ChunkRecord> tiles = src.chunks_for_band(1);
        CPPUNIT_ASSERT_EQUAL(size_t(9), tiles.size()); // 3 x 3; the last row and column are partial
        CPPUNIT_ASSERT(tiles.at(1).position == vector<unsigned long long>({0, 128}));
        CPPUNIT_ASSERT(tiles.at(3).position == vector<unsigned long long>({128, 0}));
        CPPUNIT_ASSERT(tiles.at(8).position == vector<unsigned long long>({256, 256}));
        for (const auto &t : tiles)
            CPPUNIT_ASSERT(!t.is_sparse());
    }

    // Three bands in separate planes, 16-row strips: each band is one plane of
    // 19 strips (the last short), and the planes follow one another.
    void test_planar_strips() {
        TiffChunkSource src(kData + "/cea3_planar_deflate.tif");
        const TiffLayout &l = src.layout();
        CPPUNIT_ASSERT_EQUAL(3u, l.samples_per_pixel);
        CPPUNIT_ASSERT_EQUAL(2u, l.planar_config);
        CPPUNIT_ASSERT_EQUAL(3u, l.band_count);
        vector<ChunkRecord> previous;
        for (unsigned int b = 1; b <= 3; ++b) {
            const vector<ChunkRecord> strips = src.chunks_for_band(b);
            CPPUNIT_ASSERT_EQUAL(size_t(19), strips.size());
            CPPUNIT_ASSERT(strips.at(18).position == vector<unsigned long long>({288, 0}));
            if (!previous.empty()) // this plane starts where the previous one ended
                CPPUNIT_ASSERT_EQUAL(previous.back().offset + previous.back().nbytes, strips.front().offset);
            CPPUNIT_ASSERT_EQUAL(string("Byte"), src.band_info(b).gdal_type);
            previous = strips;
        }
        CPPUNIT_ASSERT_THROW(src.chunks_for_band(4), GeoDmrToDmrppError);
    }

    // Sparse tiles are per plane: band 2 lacks tile 1, band 3 tile 6 (a
    // partial bottom tile), band 1 none.
    void test_planar_sparse_tiles() {
        TiffChunkSource src(kData + "/cea3_planar_sparse.tif");
        const vector<size_t> missing = {99, 1, 6}; // 99: none
        for (unsigned int b = 1; b <= 3; ++b) {
            const vector<ChunkRecord> tiles = src.chunks_for_band(b);
            CPPUNIT_ASSERT_EQUAL(size_t(9), tiles.size());
            for (size_t k = 0; k < tiles.size(); ++k)
                CPPUNIT_ASSERT_EQUAL(k == missing[b - 1], tiles[k].is_sparse());
            CPPUNIT_ASSERT(src.band_info(b).has_nodata);
            CPPUNIT_ASSERT_EQUAL(0.0, src.band_info(b).nodata);
        }
    }

    // A .aux.xml sidecar can give each band its own no-data value; GDAL (and
    // so the GDAL handler) uses it, and so does band_info().
    void test_band_info_from_aux_xml() {
        ScratchDir dir;
        const string tif = dir.file("planes.tif");
        write_bytes(tif, read_file(kData + "/cea3_planar_deflate.tif"));
        write_bytes(tif + ".aux.xml", "<PAMDataset>\n"
                                      "  <PAMRasterBand band=\"1\"><NoDataValue>5</NoDataValue></PAMRasterBand>\n"
                                      "  <PAMRasterBand band=\"3\"><NoDataValue>250</NoDataValue></PAMRasterBand>\n"
                                      "</PAMDataset>\n");
        TiffChunkSource src(tif);
        CPPUNIT_ASSERT(src.band_info(1).has_nodata);
        CPPUNIT_ASSERT_EQUAL(5.0, src.band_info(1).nodata);
        CPPUNIT_ASSERT(!src.band_info(2).has_nodata);
        CPPUNIT_ASSERT_EQUAL(250.0, src.band_info(3).nodata);
    }

    // The real reader and the checks together: a planar Int16 file and its
    // DMR have no problems.
    void test_planar_file_has_no_problems() {
        unique_ptr<GeoChunkSource> src = make_tiff_chunk_source(kData + "/cea3_planar_int16_be_tiled_lzw_pred2.tif");
        LoadedDmr dmr(string(TEST_SRC_DIR) + "/../tests/GeoDmrToDmrpp/cea3_planar_int16_be_tiled_lzw_pred2.tif.dmr");
        CPPUNIT_ASSERT(find_problems(*src, dmr.dmrpp).empty());
        CPPUNIT_ASSERT_EQUAL(string("Int16"), src->band_info(3).gdal_type);
    }

    void test_sparse_tiles() {
        TiffChunkSource src(kData + "/cea_int16_sparse.tif");
        CPPUNIT_ASSERT(src.band_info(1).has_nodata);
        CPPUNIT_ASSERT_EQUAL(-9999.0, src.band_info(1).nodata);
        const vector<ChunkRecord> tiles = src.chunks_for_band(1);
        CPPUNIT_ASSERT_EQUAL(size_t(49), tiles.size()); // 7 x 7 tiles of 64
        size_t sparse = 0;
        for (const auto &t : tiles)
            sparse += t.is_sparse() ? 1 : 0;
        CPPUNIT_ASSERT(sparse > 0 && sparse < 49);
        CPPUNIT_ASSERT(tiles.at(0).is_sparse()); // the top-left tile lies outside the crop
    }

    void test_big_endian_and_bigtiff() {
        TiffChunkSource be(kData + "/cea_int16_be_tiled_deflate_pred2.tif");
        CPPUNIT_ASSERT(be.layout().big_endian);
        CPPUNIT_ASSERT(!be.layout().big_tiff);
        CPPUNIT_ASSERT_EQUAL(2u, be.layout().predictor);
        CPPUNIT_ASSERT_EQUAL(16u, be.layout().bits_per_sample);

        TiffChunkSource big(kData + "/cea_bigtiff_tiled.tif");
        CPPUNIT_ASSERT(big.layout().big_tiff);
        CPPUNIT_ASSERT(!big.layout().big_endian);
        CPPUNIT_ASSERT_EQUAL(size_t(9), big.chunks_for_band(1).size());

        TiffChunkSource fp(kData + "/cea_float32_be_deflate_pred3.tif");
        CPPUNIT_ASSERT_EQUAL(3u, fp.layout().predictor);
        CPPUNIT_ASSERT_EQUAL(3u, fp.layout().sample_format);
        CPPUNIT_ASSERT(!fp.layout().tiled);
        CPPUNIT_ASSERT_EQUAL(16u, fp.layout().chunk_rows);
    }

    void test_chunks_for_band_errors() {
        TiffChunkSource src(kData + "/cea.tif");
        assert_error([&] { src.chunks_for_band(2); }, ExitCode::kInternal, "band 2 does not exist");
        assert_error([&] { src.chunks_for_band(0); }, ExitCode::kInternal, "band 0 does not exist");
    }

    CPPUNIT_TEST_SUITE(TiffChunkSourceTest);

    CPPUNIT_TEST(test_cea_layout);
    CPPUNIT_TEST(test_sp27gtif_layout);
    CPPUNIT_TEST(test_digest_layout);
    CPPUNIT_TEST(test_digest_is_reported_interleaved);
    CPPUNIT_TEST(test_not_a_tiff);
    CPPUNIT_TEST(test_strips_short_last);
    CPPUNIT_TEST(test_strips_padded_last);
    CPPUNIT_TEST(test_tiles_with_partial_edges);
    CPPUNIT_TEST(test_sparse_tiles);
    CPPUNIT_TEST(test_planar_strips);
    CPPUNIT_TEST(test_planar_sparse_tiles);
    CPPUNIT_TEST(test_band_info_from_aux_xml);
    CPPUNIT_TEST(test_planar_file_has_no_problems);
    CPPUNIT_TEST(test_big_endian_and_bigtiff);
    CPPUNIT_TEST(test_chunks_for_band_errors);

    CPPUNIT_TEST_SUITE_END();
};

CPPUNIT_TEST_SUITE_REGISTRATION(TiffChunkSourceTest);

} // namespace geo_dmr_to_dmrpp

int main(int argc, char *argv[]) {
    return bes_run_tests<geo_dmr_to_dmrpp::GeoDmrToDmrppTest>(argc, argv, "cerr") ? 0 : 1;
}
