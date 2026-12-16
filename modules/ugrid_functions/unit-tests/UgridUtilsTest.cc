// -*- mode: c++; c-basic-offset:4 -*-

// This file is part of the BES ugrid_functions module.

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

// Tests for ugrid::log_clean(), which keeps dataset-supplied names from
// forging BES debug/log lines (CWE-117).

#include "config.h"

#include <cppunit/TextTestRunner.h>
#include <cppunit/extensions/TestFactoryRegistry.h>
#include <cppunit/extensions/HelperMacros.h>

#include <unistd.h>

#include <iostream>
#include <string>
#include <vector>

#include <libdap/Array.h>

#include "ugrid_utils.h"

using std::string;

namespace ugrid {

class UgridUtilsTest : public CppUnit::TestFixture {
public:
    CPPUNIT_TEST_SUITE(UgridUtilsTest);

    CPPUNIT_TEST(log_clean_plain_text_unchanged);
    CPPUNIT_TEST(log_clean_empty);
    CPPUNIT_TEST(log_clean_newline_cannot_forge_line);
    CPPUNIT_TEST(log_clean_other_controls);
    CPPUNIT_TEST(log_clean_high_bytes_unchanged);

    CPPUNIT_TEST_SUITE_END();

    void log_clean_plain_text_unchanged()
    {
        CPPUNIT_ASSERT_EQUAL(string("nMesh2_node 'a' \\b |&| x"), log_clean("nMesh2_node 'a' \\b |&| x"));
    }

    void log_clean_empty()
    {
        CPPUNIT_ASSERT_EQUAL(string(""), log_clean(""));
    }

    void log_clean_newline_cannot_forge_line()
    {
        const string evil = "node\n2026-12-16T00:00:00 UTC|&|-|&|1|&|-|&|error|&|forged\r\n";
        const string clean = log_clean(evil);
        CPPUNIT_ASSERT(clean.find('\n') == string::npos);
        CPPUNIT_ASSERT(clean.find('\r') == string::npos);
        CPPUNIT_ASSERT_EQUAL(string("node\\n2026-12-16T00:00:00 UTC|&|-|&|1|&|-|&|error|&|forged\\r\\n"), clean);
    }

    void log_clean_other_controls()
    {
        CPPUNIT_ASSERT_EQUAL(string("a\\tb\\x1b[31m\\x00c\\x7f"), log_clean(string("a\tb\x1b[31m\0c\x7f", 11)));
    }

    void log_clean_high_bytes_unchanged()
    {
        // UTF-8 (and any byte >= 0x80) passes through; plain char may be signed.
        const string utf8 = "temp\xc3\xa9rature";
        CPPUNIT_ASSERT_EQUAL(utf8, log_clean(utf8));
    }
};

CPPUNIT_TEST_SUITE_REGISTRATION(UgridUtilsTest);

} // namespace ugrid

int main(int argc, char *argv[])
{
    int option_char;
    while ((option_char = getopt(argc, argv, "h")) != -1)
        switch (option_char) {
        case 'h': {
            std::cerr << "Usage: UgridUtilsTest has the following tests:" << std::endl;
            const std::vector<CppUnit::Test *> &tests = ugrid::UgridUtilsTest::suite()->getTests();
            unsigned int prefix_len = ugrid::UgridUtilsTest::suite()->getName().append("::").size();
            for (auto t: tests)
                std::cerr << t->getName().replace(0, prefix_len, "") << std::endl;
            return 0;
        }
        default:
            break;
        }

    argc -= optind;
    argv += optind;

    CppUnit::TextTestRunner runner;
    runner.addTest(CppUnit::TestFactoryRegistry::getRegistry().makeTest());

    bool wasSuccessful = true;
    if (argc == 0) {
        wasSuccessful = runner.run("");
    }
    else {
        for (int i = 0; i < argc; ++i) {
            string test = ugrid::UgridUtilsTest::suite()->getName().append("::").append(argv[i]);
            wasSuccessful = runner.run(test) && wasSuccessful;
        }
    }

    return wasSuccessful ? 0 : 1;
}
