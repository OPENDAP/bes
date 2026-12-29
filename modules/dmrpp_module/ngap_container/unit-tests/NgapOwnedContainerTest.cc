// -*- mode: c++; c-basic-offset:4 -*-

// This file is part of the BES component of the Hyrax Data Server.

// Copyright (c) 2023 OPeNDAP, Inc.
// Author: James Gallagher <jgallagher@opendap.org>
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

#include "config.h"

#include <memory>

#include "BESContextManager.h"
#include "BESError.h"
#include "BESInternalError.h"
#include "BESNotFoundError.h"
#include "BESSyntaxUserError.h"
#include "BESUtil.h"
#include "HttpError.h"
#include "TheBESKeys.h"

#include "NgapOwnedContainer.h"
#include "NgapNames.h"

#include "run_tests_cppunit.h"
#include "test_config.h"

using namespace std;

const auto DMRPP_TEST_BUCKET_OPENDAP_AWS = "s3.amazonaws.com/cloudydap";
// const auto TEST_DATA_LOCATION = string("file://") + TEST_SRC_DIR;
const auto TEST_DATA_LOCATION = TEST_SRC_DIR;

#define TEST_NAME DBG(cerr << __PRETTY_FUNCTION__ << "()\n")
#define prolog string("NgapOwnedContainerTest::").append(__func__).append("() - ")

namespace ngap {

class NgapOwnedContainerTest : public CppUnit::TestFixture {
    string d_cache_dir = string(TEST_BUILD_DIR) + "/owned-cache";

public:
    // Called once before everything gets tested
    NgapOwnedContainerTest() = default;
    ~NgapOwnedContainerTest() override = default;
    NgapOwnedContainerTest(const NgapOwnedContainerTest &src) = delete;
    const NgapOwnedContainerTest &operator=(const NgapOwnedContainerTest &rhs) = delete;

    static void set_bes_keys() {
        TheBESKeys::TheKeys()->set_key("BES.LogName", "./bes.log");
        TheBESKeys::TheKeys()->set_key("BES.Catalog.catalog.RootDirectory", "/tmp"); // any dir that exists will do
        TheBESKeys::TheKeys()->set_key("BES.Catalog.catalog.TypeMatch", "any-value:will-do");
        TheBESKeys::TheKeys()->set_key("AllowedHosts", ".*");
        // Use the env var creds for real access to DMR++ in S3. This works
        // only for a given URL. On my machine that is https://s3.amazonaws.com/cloudydap.
        // jhrg 5/17/24
        TheBESKeys::TheKeys()->set_key("CredentialsManager.config", "ENV_CREDS");
    }

    void configure_ngap_handler() const {
        NgapOwnedContainer::d_use_dmrpp_cache = true;
        NgapOwnedContainer::d_dmrpp_file_cache_dir = d_cache_dir;             // This is made if it doesn't exist
        NgapOwnedContainer::d_dmrpp_file_cache_size_mb = 100 * MEGABYTE;      // MB
        NgapOwnedContainer::d_dmrpp_file_cache_purge_size_mb = 20 * MEGABYTE; // MB
        NgapOwnedContainer::d_dmrpp_file_cache.initialize(NgapOwnedContainer::d_dmrpp_file_cache_dir,
                                                          NgapOwnedContainer::d_dmrpp_file_cache_size_mb,
                                                          NgapOwnedContainer::d_dmrpp_file_cache_purge_size_mb);
        NgapOwnedContainer::d_dmrpp_mem_cache.initialize(100, 20);
    }

    void setUp() override {
        set_bes_keys();
        configure_ngap_handler();
        NgapOwnedContainer::d_enable_dmrpp_local_files_for_testing = false;
        NgapOwnedContainer::d_data_source_location = "";
        NgapOwnedContainer::d_inject_data_url = true;
    }

    // Delete the cache dir after each test; really only needed for the
    // tests toward the end of the suite that test the FileCache.
    void tearDown() override {
        NgapOwnedContainer::d_dmrpp_file_cache.clear();
        NgapOwnedContainer::d_dmrpp_mem_cache.clear();
        NgapOwnedContainer::d_enable_dmrpp_local_files_for_testing = false;
        NgapOwnedContainer::d_data_source_location = "";
    }

    void test_file_to_string() {
        TEST_NAME;
        string content;
        string file_name = string(TEST_SRC_DIR) + "/data/chunked_enum.h5.dmrpp";
        int fd = open(file_name.c_str(), O_RDONLY);
        CPPUNIT_ASSERT_MESSAGE("The file " + file_name + " should be open", fd != -1);
        CPPUNIT_ASSERT_MESSAGE("The file should be read", NgapOwnedContainer::file_to_string(fd, content));
        CPPUNIT_ASSERT_MESSAGE("The file should be closed", close(fd) == 0);
        CPPUNIT_ASSERT_MESSAGE("The file should have content", !content.empty());
        DBG2(cerr << "Content length : " << content.size() << '\n');
        CPPUNIT_ASSERT_MESSAGE("The file should be > 1k (was" + to_string(content.size()) + ").",
                               content.size() > 1'000);
    }

    void test_file_to_string_bigger_than_buffer() {
        TEST_NAME;
        string content;
        string file_name = string(TEST_SRC_DIR) + "/NgapApiTest.cc"; // ~16k while the buffer is 4k
        int fd = open(file_name.c_str(), O_RDONLY);
        CPPUNIT_ASSERT_MESSAGE("The file " + file_name + " should be open", fd != -1);
        CPPUNIT_ASSERT_MESSAGE("The file should be read", NgapOwnedContainer::file_to_string(fd, content));
        CPPUNIT_ASSERT_MESSAGE("The file should be closed", close(fd) == 0);
        CPPUNIT_ASSERT_MESSAGE("The file should have content", !content.empty());
        DBG2(cerr << "Content length : " << content.size() << '\n');
        CPPUNIT_ASSERT_MESSAGE("The file should be > 16k (was " + to_string(content.size()) + ").",
                               content.size() > 15'000);
    }

    void test_file_to_string_file_not_open() {
        TEST_NAME;
        string content;
        int fd = -1;
        CPPUNIT_ASSERT_MESSAGE("The file descriptor should be -1", fd == -1);
        CPPUNIT_ASSERT_MESSAGE("The function should return false", !NgapOwnedContainer::file_to_string(fd, content));
        CPPUNIT_ASSERT_MESSAGE("The string should be empty", content.empty());
    }

    void test_build_dmrpp_url_to_owned_bucket() {
        TEST_NAME;
        string rest_path = "source/xyz.opendap.org/stuff.nc.dmrpp";
        string expected = "https://xyz.opendap.org/stuff.nc.dmrpp";
        string actual = NgapOwnedContainer::build_dmrpp_url_to_owned_bucket(rest_path);
        CPPUNIT_ASSERT_MESSAGE("The URL should be built (got: " + actual + " expected: " + expected + ").",
                               actual == expected);
    }

    void test_build_dmrpp_url_to_owned_bucket_2() {
        TEST_NAME;
        string rest_path = "source/xyz.opendap.org/opendap/data/nc/stuff.nc.dmrpp";
        string expected = "https://xyz.opendap.org/opendap/data/nc/stuff.nc.dmrpp";
        string actual = NgapOwnedContainer::build_dmrpp_url_to_owned_bucket(rest_path);
        CPPUNIT_ASSERT_MESSAGE("The URL should be built (got: " + actual + " expected: " + expected + ").",
                               actual == expected);
    }

    void test_build_dmrpp_url_to_owned_bucket_bad_path() {
        TEST_NAME;
        string rest_path = "collections/C1996541017-GHRC_DAAC/granules/amsua15_2020.028_12915_1139_1324_WI.nc/extra";
        CPPUNIT_ASSERT_THROW_MESSAGE("The function should throw",
                                     NgapOwnedContainer::build_dmrpp_url_to_owned_bucket(rest_path),
                                     BESSyntaxUserError);
    }

    void test_build_dmrpp_url_to_owned_bucket_bad_path_2() {
        TEST_NAME;
        string rest_path = "C1996541017-GHRC_DAAC/granules/amsua15_2020.028_12915_1139_1324_WI.nc";
        CPPUNIT_ASSERT_THROW_MESSAGE("The function should throw",
                                     NgapOwnedContainer::build_dmrpp_url_to_owned_bucket(rest_path),
                                     BESSyntaxUserError);
    }

    void test_build_dmrpp_url_to_owned_bucket_bad_path_4() {
        TEST_NAME;
        string rest_path = "C1996541017-GHRC_DAAC/amsua15_2020.028_12915_1139_1324_WI.nc";
        CPPUNIT_ASSERT_THROW_MESSAGE("The function should throw",
                                     NgapOwnedContainer::build_dmrpp_url_to_owned_bucket(rest_path),
                                     BESSyntaxUserError);
    }

    void test_build_dmrpp_url_to_owned_bucket_bad_path_5() {
        TEST_NAME;
        string rest_path = "";
        CPPUNIT_ASSERT_THROW_MESSAGE("The function should throw",
                                     NgapOwnedContainer::build_dmrpp_url_to_owned_bucket(rest_path),
                                     BESSyntaxUserError);
    }

    void test_build_dmrpp_url_to_local_path() {
        TEST_NAME;
        NgapOwnedContainer::set_data_source_location(TEST_DATA_LOCATION);

        string rest_path = "/data/d_int.h5";
        string expected = string(TEST_DATA_LOCATION) + "/data/d_int.h5.dmrpp";
        string actual = NgapOwnedContainer::build_dmrpp_url_to_local_path(rest_path);

        CPPUNIT_ASSERT_MESSAGE("The local DMR++ path should be built (got: " + actual + " expected: " + expected + ").",
                               actual == expected);
    }

    void test_build_dmrpp_url_to_local_path_keeps_extension() {
        TEST_NAME;
        NgapOwnedContainer::set_data_source_location(TEST_DATA_LOCATION);

        string rest_path = "/data/d_int.h5.dmrpp";
        string expected = string(TEST_DATA_LOCATION) + "/data/d_int.h5.dmrpp";
        string actual = NgapOwnedContainer::build_dmrpp_url_to_local_path(rest_path);

        CPPUNIT_ASSERT_MESSAGE("The local DMR++ path should preserve the extension.",
                               actual == expected);
    }

    void test_build_dmrpp_url_to_local_path_requires_enable_flag() {
        TEST_NAME;
        string rest_path = "/data/d_int.h5";
        CPPUNIT_ASSERT_THROW_MESSAGE("The function should throw when local file testing is disabled",
                                     NgapOwnedContainer::build_dmrpp_url_to_local_path(rest_path),
                                     BESInternalError);
    }

    void test_build_dmrpp_url_to_local_path_rejects_parent_segments() {
        TEST_NAME;
        NgapOwnedContainer::set_data_source_location(TEST_DATA_LOCATION);

        string rest_path = "/data/../d_int.h5";
        CPPUNIT_ASSERT_THROW_MESSAGE("The function should reject local paths containing '../'",
                                     NgapOwnedContainer::build_dmrpp_url_to_local_path(rest_path), BESError);
    }

    void test_build_dmrpp_url_to_local_path_rejects_parent_segments_in_data_source_location() {
        TEST_NAME;
        NgapOwnedContainer::set_data_source_location(string(TEST_DATA_LOCATION) + "/../unsafe-root");

        string rest_path = "/data/d_int.h5";
        CPPUNIT_ASSERT_THROW_MESSAGE("The function should reject a data source location containing '../'",
                                     NgapOwnedContainer::build_dmrpp_url_to_local_path(rest_path), BESError);
    }

    void test_build_dmrpp_url_to_s3() {
        TEST_NAME;
        NgapOwnedContainer::set_data_source_location(TEST_DATA_LOCATION);

        string rest_path = "/s3/opendap.test/data/dmrpp/chunked_oneD.h5";
        string expected = "https://opendap.test/data/dmrpp/chunked_oneD.h5.dmrpp";
        string actual = NgapOwnedContainer::build_dmrpp_url_to_s3_bucket(rest_path);

        CPPUNIT_ASSERT_EQUAL_MESSAGE(
            "The S3 DMR++ path should be built.",
            actual, expected);
    }

    void test_build_dmrpp_url_to_s3_path_keeps_extension() {
        TEST_NAME;
        NgapOwnedContainer::set_data_source_location(TEST_DATA_LOCATION);

        string rest_path = "/s3/opendap.test/data/dmrpp/chunked_oneD.h5.dmrpp";
        string expected = "https://opendap.test/data/dmrpp/chunked_oneD.h5.dmrpp";
        string actual = NgapOwnedContainer::build_dmrpp_url_to_s3_bucket(rest_path);

        CPPUNIT_ASSERT_EQUAL_MESSAGE(
            "The D3 DMR++ path should preserve the extension.",
            actual, expected);
    }

    void test_dmrpp_read_from_local_path() {
        TEST_NAME;
        NgapOwnedContainer container;
        container.set_real_name("/data/d_int.h5");
        container.set_data_source_location(TEST_DATA_LOCATION);

        string expected = BESUtil::file_to_string(string(TEST_DATA_LOCATION) + "/data/d_int.h5.dmrpp");
        string dmrpp_string;
        CPPUNIT_ASSERT_NO_THROW_MESSAGE("Reading a local DMR++ file should not throw",
                                        container.dmrpp_read_from_local_path(dmrpp_string));

        CPPUNIT_ASSERT_MESSAGE("The local DMR++ file should be read", !dmrpp_string.empty());
        CPPUNIT_ASSERT_MESSAGE("The local DMR++ should match the fixture content for this dataset",
                               dmrpp_string == expected);
        CPPUNIT_ASSERT_MESSAGE("The local DMR++ should still describe the expected dataset",
                               dmrpp_string.find("d_int.h5") != string::npos);
    }

    void test_item_in_cache() {
        TEST_NAME;
        string dmrpp_string;
        NgapOwnedContainer container;
        container.set_real_name("/data/dmrpp/a2_local_twoD.h5");
        CPPUNIT_ASSERT_MESSAGE("The item should not be in the cache",
                               !container.get_item_from_dmrpp_cache(dmrpp_string));
        CPPUNIT_ASSERT_MESSAGE("The item should empty", dmrpp_string.empty());
    }

    void test_cache_item() {
        TEST_NAME;
        string dmrpp_string = "cached DMR++";
        NgapOwnedContainer container;
        container.set_real_name("/data/dmrpp/a2_local_twoD.h5");
        CPPUNIT_ASSERT_MESSAGE("The item should be added to the cache",
                               container.put_item_in_dmrpp_cache(dmrpp_string));
        string cached_value;
        CPPUNIT_ASSERT_MESSAGE("The item should be in the cache", container.get_item_from_dmrpp_cache(cached_value));
        CPPUNIT_ASSERT_MESSAGE("The item should be the same", cached_value == dmrpp_string);
    }

    void test_cache_item_stomp() {
        TEST_NAME;
        string dmrpp_string = "cached DMR++";
        NgapOwnedContainer container;
        container.set_real_name("/data/dmrpp/a2_local_twoD.h5");
        CPPUNIT_ASSERT_MESSAGE("The item should be added to the cache",
                               container.put_item_in_dmrpp_cache(dmrpp_string));
        string cached_value;
        CPPUNIT_ASSERT_MESSAGE("The item should be in the cache", container.get_item_from_dmrpp_cache(cached_value));
        CPPUNIT_ASSERT_MESSAGE("The item should be the same", cached_value == dmrpp_string);

        // now 'stomp' on the cached item
        CPPUNIT_ASSERT_MESSAGE("The item should not be added to the cache",
                               !container.put_item_in_dmrpp_cache("Over-written cache item"));
        CPPUNIT_ASSERT_MESSAGE("The item should be in the cache", container.get_item_from_dmrpp_cache(cached_value));
        DBG2(cerr << "Cached value: " << cached_value << '\n');
        CPPUNIT_ASSERT_MESSAGE("The item should be the same", cached_value == dmrpp_string);
    }

    void test_get_dmrpp_from_cache_or_remote_source() {
        TEST_NAME;
        string dmrpp_string;
        NgapOwnedContainer container;
        // The REST path will become TEST_DATA_LOCATION/data/d_int.h5
        container.set_real_name("/data/d_int.h5");
        // Set the location of the data as a file for this test.
        container.set_data_source_location(TEST_DATA_LOCATION);
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be found",
                               container.get_dmrpp_from_cache_or_remote_source(dmrpp_string));
        DBG2(cerr << "DMR++: " << dmrpp_string << '\n');
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be in the string", !dmrpp_string.empty());
    }

    void test_get_dmrpp_from_cache_or_remote_source_cache_consistency() {
        TEST_NAME;
        string dmrpp_string;
        NgapOwnedContainer container;
        // The REST path will become TEST_DATA_LOCATION/data/d_int.h5
        string real_name = "/data/d_int.h5";
        container.set_real_name(real_name);
        // Set the location of the data as a file for this test.
        container.set_data_source_location(TEST_DATA_LOCATION);

        string cache_value;
        int status = container.get_item_from_dmrpp_cache(cache_value);
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should not be in the cache (found: " + cache_value + ").", !status);

        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be found",
                               container.get_dmrpp_from_cache_or_remote_source(dmrpp_string));
        DBG2(cerr << "DMR++: " << dmrpp_string << '\n');
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be in the string", !dmrpp_string.empty());

        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be in the cache", container.get_item_from_dmrpp_cache(cache_value));
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be in the cached value", !cache_value.empty());
    }

    void test_get_dmrpp_from_cache_or_remote_source_test_both_caches() {
        TEST_NAME;
        string dmrpp_string;
        NgapOwnedContainer container;
        // The REST path will become TEST_DATA_LOCATION/data/d_int.h5
        string real_name = "/data/d_int.h5";
        container.set_real_name(real_name);
        // Set the location of the data as a file for this test.
        container.set_data_source_location(TEST_DATA_LOCATION);

        string key = FileCache::hash_key(real_name);
        FileCache::Item item;
        bool result = NgapOwnedContainer::d_dmrpp_file_cache.get(key, item, LOCK_SH);
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should not be in the file cache.", !result);

        string cache_value;
        result = NgapOwnedContainer::d_dmrpp_mem_cache.get(real_name, cache_value);
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should not be in the memory cache.", !result);

        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be found",
                               container.get_dmrpp_from_cache_or_remote_source(dmrpp_string));
        DBG2(cerr << "DMR++: " << dmrpp_string << '\n');
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be in the string", !dmrpp_string.empty());

        result = NgapOwnedContainer::d_dmrpp_file_cache.get(key, item, LOCK_SH);
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should not be in the file cache.", result);

        result = NgapOwnedContainer::d_dmrpp_mem_cache.get(real_name, cache_value);
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should not be in the memory cache.", result);
    }

    void test_get_dmrpp_from_cache_or_remote_source_test_cache_use() {
        TEST_NAME;
        string dmrpp_string;
        NgapOwnedContainer container;
        // The REST path will become TEST_DATA_LOCATION/data/d_int.h5
        container.set_real_name("/data/d_int.h5");
        // Set the location of the data as a file for this test.
        container.set_data_source_location(TEST_DATA_LOCATION);

        string cached_value;
        int status = container.get_item_from_dmrpp_cache(cached_value);
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should not be in the cache (found: " + cached_value + ").", !status);
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should not be in the cached value", cached_value.empty());

        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be found",
                               container.get_dmrpp_from_cache_or_remote_source(dmrpp_string));
        DBG2(cerr << "DMR++: " << dmrpp_string << '\n');
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be in the string", !dmrpp_string.empty());

        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be in the cache",
                               container.get_dmrpp_from_cache_or_remote_source(cached_value));
        DBG2(cerr << "DMR++: " << cached_value << '\n');
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be in the cached value", !cached_value.empty());
    }

    void test_get_dmrpp_from_cache_or_remote_source_empty_dmrpp() {
        TEST_NAME;
        string dmrpp_string = "";
        NgapOwnedContainer container;
        container.set_real_name("/data/dmrpp/empty.h5");
        container.put_item_in_dmrpp_cache(dmrpp_string);

        string retrieved_dmrpp_string = "";
        CPPUNIT_ASSERT_THROW_MESSAGE("The function should throw when the resultant dmrpp_string is empty",
                                     container.get_dmrpp_from_cache_or_remote_source(retrieved_dmrpp_string),
                                     BESInternalError);
    }

    void test_get_dmrpp_from_cache_or_remote_source_no_uri() {
        TEST_NAME;
        NgapOwnedContainer container;
        string dmrpp_string = "";

        container.set_real_name("this/is/not/a/recognized/path/format");
        CPPUNIT_ASSERT_THROW_MESSAGE("The function should throw when container name cannot be mapped to DMR++ URI",
                                     container.get_dmrpp_from_cache_or_remote_source(dmrpp_string),
                                     BESNotFoundError);

        container.set_real_name("collections/foo/granules/bar.nc");
        CPPUNIT_ASSERT_THROW_MESSAGE("The function should find a DMR++ URI that it attempts to fetch from a DAAC, such that it does not throw a BESNotFoundError. It should later throw an error only when failing to fetch the (nonexistant) DMR++.",
                                     container.get_dmrpp_from_cache_or_remote_source(dmrpp_string),
                                     http::HttpError);
        }

    void test_get_dmrpp_from_cache_or_remote_source_legacy_restified_path_format() {
        NgapOwnedContainer container;

        string legacy_cmr_path;
        try {
            legacy_cmr_path ="providers/POCLOUD/collections/ECCO Ocean Temperature and Salinity - Monthly Mean llc90 Grid (Version 4 Release 4)/granules/OCEAN_TEMPERATURE_SALINITY_mon_mean_2017-12_ECCO_V4r4_native_llc0090";
            DBG(cerr << prolog + "Testing unescaped legacy restified path: '" + legacy_cmr_path +"'");
            container.set_real_name(legacy_cmr_path);
            string dmrpp_string = "";
            container.get_dmrpp_from_cache_or_remote_source(dmrpp_string);
        } catch (const http::HttpError &e) {
            // If we fail with an HttpError, that's fine---we're already past the "DRM++ URI generation" we cared about.
            // The downstream HTTP request to FETCH the DMR++ may fail, depending on the credentials of the test runner and the
            // current CMR status. This is fine!
        } catch (std::exception &e) {
            CPPUNIT_FAIL("DMR++ URI generation should succeed for legacy URL containing url encoding`" + container.get_real_name() + "`. Error message: " + std::string(e.what()));
        }

        try {
            legacy_cmr_path="providers/POCLOUD/collections/ECCO%20Ocean%20Temperature%20and%20Salinity%20-%20Monthly%20Mean%20llc90%20Grid%20(Version%204%20Release%204)/granules/OCEAN_TEMPERATURE_SALINITY_mon_mean_2017-12_ECCO_V4r4_native_llc0090";
            DBG(cerr << prolog + "Testing escaped legacy restified path: '" + legacy_cmr_path +"'");
            container.set_real_name(legacy_cmr_path);
            string dmrpp_string = "";
            container.get_dmrpp_from_cache_or_remote_source(dmrpp_string);
        } catch (const http::HttpError &e) {
            // If we fail with an HttpError, that's fine---we're already past the "DRM++ URI generation" we cared about.
            // The downstream HTTP request to FETCH the DMR++ may fail, depending on the credentials of the test runner and the
            // current CMR status. This is fine!
        } catch (std::exception &e) {
            CPPUNIT_FAIL("DMR++ URI generation should succeed for legacy URL containing url encoding`" + container.get_real_name() + "`. Error message: " + std::string(e.what()));
        }
    }

    void test_access() {
        TEST_NAME;

        NgapOwnedContainer container;
        // The REST path will become TEST_DATA_LOCATION/data/d_int.h5
        container.set_real_name("/data/d_int.h5");
        // Set the location of the data as a file for this test.
        container.set_data_source_location(TEST_DATA_LOCATION);

        string dmrpp = container.access();
        // .access() changed to only set the container type, SBL 1.23.26
        // DBG2(cerr << "DMR++: " << dmrpp << '\n');
        // CPPUNIT_ASSERT_MESSAGE("The DMR++ should be in the string", !dmrpp.empty());

        // string attrs = container.get_attributes();
        // CPPUNIT_ASSERT_MESSAGE("The container attributes should be 'as-string'", attrs == "as-string");

        CPPUNIT_ASSERT_MESSAGE("The container type should be 'dmrpp'", container.get_container_type() == "dmrpp");
    }

    void test_alt_access() {
        TEST_NAME;

        NgapOwnedContainer container;
        // The REST path will become /data/d_int.h5
        container.set_real_name("/data/d_int.h5");
        // Set the location of the data as a file for this test.
        container.set_data_source_location(TEST_DATA_LOCATION);

        CPPUNIT_ASSERT_MESSAGE("The container type should be 'dmrpp'",
                               container.access() == "" && container.get_container_type() == "dmrpp");

        string dmrpp = container.alt_access();
        DBG2(cerr << "DMR++: " << dmrpp << '\n');
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be in the string", !dmrpp.empty());

        string attrs = container.get_attributes();
        CPPUNIT_ASSERT_MESSAGE("The container attributes should be 'as-string'", attrs == "as-string");
    }

    void test_access_s3() {
        TEST_NAME;

        auto cmac_url_c_str = getenv("CMAC_URL");
        if (cmac_url_c_str == nullptr) {
            DBG(cerr << "Skipping test_access_s3 because CMAC_URL is not set.\n");
            return;
        }

        string cmac_url(cmac_url_c_str);
        if (getenv("CMAC_ID") == nullptr || cmac_url.find(DMRPP_TEST_BUCKET_OPENDAP_AWS) == string::npos) {
            DBG(cerr << "Skipping test_access_s3 because CMAC_ID (AWS_ACCESS_KEY_ID) is not set.\n");
            return;
        }

        NgapOwnedContainer container;
        // The REST path will become ngap_owned/d_int.h5. This exists in the S3 bucket
        // s3-module-test-bucket that DMRPP_TEST_BUCKET_OPENDAP_AWS points toward. jhrg 5/17/24
        container.set_real_name("source/" + string(DMRPP_TEST_BUCKET_OPENDAP_AWS) + "/ngap_owned/d_int.h5");
        // Set the location of the data as a file:// URL for this test.
        // FIXME jhrg container.set_data_source_location(DMRPP_TEST_BUCKET_OPENDAP_AWS);

        CPPUNIT_ASSERT_MESSAGE("The container type should be 'dmrpp'",
                               container.access() == "" && container.get_container_type() == "dmrpp");

        string dmrpp;
        CPPUNIT_ASSERT_NO_THROW_MESSAGE("This should not throw an exception", dmrpp = container.alt_access());
        DBG2(cerr << "DMR++: " << dmrpp << '\n');
        CPPUNIT_ASSERT_MESSAGE("The response should not be empty", !dmrpp.empty());
        string dmrpp_str = R"(dmrpp:href="https://s3.amazonaws.com/cloudydap/ngap_owned/d_int.h5")";
        CPPUNIT_ASSERT_MESSAGE("The response should be a DMR++ XML document", dmrpp.find(dmrpp_str) != string::npos);

        string attrs = container.get_attributes();
        CPPUNIT_ASSERT_MESSAGE("The container attributes should be 'as-string'", attrs == "as-string");
    }

    void test_access_s3_direct() {
        TEST_NAME;

        auto cmac_url_c_str = getenv("CMAC_URL");
        if (cmac_url_c_str == nullptr) {
            DBG(cerr << "Skipping test_access_s3 because CMAC_URL is not set.\n");
            return;
        }

        string cmac_url(cmac_url_c_str);
        if (getenv("CMAC_ID") == nullptr || cmac_url.find(DMRPP_TEST_BUCKET_OPENDAP_AWS) == string::npos) {
            DBG(cerr << "Skipping test_access_s3 because CMAC_ID (AWS_ACCESS_KEY_ID) is not set.\n");
            return;
        }

        NgapOwnedContainer container;
        // The REST path will become ngap_owned/d_int.h5. This exists in the S3 bucket
        // s3-module-test-bucket that DMRPP_TEST_BUCKET_OPENDAP_AWS points toward. jhrg 5/17/24
        container.set_real_name("/s3/" + string(DMRPP_TEST_BUCKET_OPENDAP_AWS) + "/ngap_owned/d_int.h5");
        // Set the location of the data as a file:// URL for this test.
        // FIXME jhrg container.set_data_source_location(DMRPP_TEST_BUCKET_OPENDAP_AWS);

        CPPUNIT_ASSERT_MESSAGE("The container type should be 'dmrpp'",
                               container.access() == "" && container.get_container_type() == "dmrpp");

        string dmrpp;
        CPPUNIT_ASSERT_NO_THROW_MESSAGE("This should not throw an exception", dmrpp = container.alt_access());
        DBG2(cerr << "DMR++: " << dmrpp << '\n');
        CPPUNIT_ASSERT_MESSAGE("The response should not be empty", !dmrpp.empty());
        string dmrpp_str = R"(dmrpp:href="https://s3.amazonaws.com/cloudydap/ngap_owned/d_int.h5")";
        CPPUNIT_ASSERT_MESSAGE("The response should be a DMR++ XML document", dmrpp.find(dmrpp_str) != string::npos);

        string attrs = container.get_attributes();
        CPPUNIT_ASSERT_MESSAGE("The container attributes should be 'as-string'", attrs == "as-string");
    }


    void test_access_s3_direct_disabled() {
        TEST_NAME;

        bool saved_d_support_s3_prefix = NgapOwnedContainer::d_support_s3_prefix;
        NgapOwnedContainer::d_support_s3_prefix = false;

        NgapOwnedContainer container;
        // The REST path will become ngap_owned/d_int.h5. This exists in the S3 bucket
        // s3-module-test-bucket that DMRPP_TEST_BUCKET_OPENDAP_AWS points toward. jhrg 5/17/24
        container.set_real_name("/s3/" + string(DMRPP_TEST_BUCKET_OPENDAP_AWS) + "/ngap_owned/d_int.h5");

        CPPUNIT_ASSERT_MESSAGE("The container type should be 'dmrpp'",
                               container.access() == "" && container.get_container_type() == "dmrpp");

        string dmrpp;
        CPPUNIT_ASSERT_THROW_MESSAGE(
            "This should throw an exception",
            dmrpp = container.alt_access(),
            BESNotFoundError);

        NgapOwnedContainer::d_support_s3_prefix = saved_d_support_s3_prefix;
    }

    void test_filter_response_injects_s3_data_urls() {
        TEST_NAME;

        NgapOwnedContainer container;
        // The REST path will become TEST_DATA_LOCATION/data/ATL08_20200716202251.h5
        string real_name = "/data/ATL08_20200716202251.h5";
        container.set_real_name(real_name);
        // Set the location of the data as a file for this test.
        container.set_data_source_location(TEST_DATA_LOCATION);

        string dmrpp_string;
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be found",
                               container.get_dmrpp_from_cache_or_remote_source(dmrpp_string));
        CPPUNIT_ASSERT_MESSAGE("The DMR++ should be in the string", !dmrpp_string.empty());

        // Create filters
        NgapApi::DataAccessUrls data_urls("foo", "bar", "bat");
        map<string, string, std::less<>> content_filters;
        CPPUNIT_ASSERT_MESSAGE("The content filters should be created from the urls",
                               NgapOwnedContainer::get_daac_content_filters(data_urls, content_filters));
        CPPUNIT_ASSERT_MESSAGE("Three content filters should have been created", content_filters.size() == 3);

        // Test that filters are applied correctly
        NgapOwnedContainer::filter_response(content_filters, dmrpp_string);
        string expected_str = "dmrpp:href=\"foo\" dmrpp:s3=\"bar\" dmrpp:s3credentials=\"bat\" dmrpp:trust=\"true\"";
        CPPUNIT_ASSERT_MESSAGE("All data urls should be in the DMR++ string; did not find `" + expected_str +
                                   "` in:\n" + dmrpp_string,
                               dmrpp_string.find(expected_str) != string::npos);
    }

    void test_filter_response_injects_s3_data_urls_even_if_empty() {
        TEST_NAME;

        NgapOwnedContainer container;
        // The REST path will become TEST_DATA_LOCATION/data/ATL08_20200716202251.h5
        string real_name = "/data/ATL08_20200716202251.h5";
        container.set_real_name(real_name);
        // Set the location of the data as a file:// URL for this test.
        container.set_data_source_location(TEST_DATA_LOCATION);

        string dmrpp_string;
        container.get_dmrpp_from_cache_or_remote_source(dmrpp_string);

        // Create filters
        NgapApi::DataAccessUrls data_urls("foo", "", "");
        map<string, string, std::less<>> content_filters;
        CPPUNIT_ASSERT_MESSAGE("The content filters should be created from the urls",
                               NgapOwnedContainer::get_daac_content_filters(data_urls, content_filters));

        // Test that filters are applied correctly
        NgapOwnedContainer::filter_response(content_filters, dmrpp_string);
        string expected_str = "dmrpp:href=\"foo\" dmrpp:s3=\"\" dmrpp:s3credentials=\"\" dmrpp:trust=\"true\"";
        CPPUNIT_ASSERT_MESSAGE("All data urls should be in the DMR++ string; did not find `" + expected_str +
                                   "` in:\n" + dmrpp_string,
                               dmrpp_string.find(expected_str) != string::npos);
    }

    // A DMR++ fragment with the three template hrefs a DAAC DMR++ may contain: the dataset
    // href and chunk hrefs for variables held in each of the two kinds of sidecar file.
    const string template_dmrpp = R"(<Dataset dmrpp:href="OPeNDAP_DMRpp_DATA_ACCESS_URL" dmrpp:version="3.21.1">)"
                                  R"(<dmrpp:chunk offset="0" nBytes="8" href="OPeNDAP_DMRpp_MISSING_DATA_ACCESS_URL"/>)"
                                  R"(<dmrpp:chunk offset="8" nBytes="8" href="OPeNDAP_DMRpp_SC_DATA_ACCESS_URL"/>)"
                                  R"(</Dataset>)";

    // The next three functions are helpers for the five tests that follow. jhrg 11/24/26
    void apply_daac_filters(const NgapApi::DataAccessUrls &data_urls, string &dmrpp) {
        map<string, string, std::less<>> content_filters;
        CPPUNIT_ASSERT_MESSAGE("The content filters should be created from the urls",
                               NgapOwnedContainer::get_daac_content_filters(data_urls, content_filters));
        NgapOwnedContainer::filter_response(content_filters, dmrpp);
    }

    void assert_contains(const string &dmrpp, const string &expected) {
        CPPUNIT_ASSERT_MESSAGE("Did not find `" + expected + "` in:\n" + dmrpp, dmrpp.find(expected) != string::npos);
    }

    void assert_lacks(const string &dmrpp, const string &unexpected) {
        CPPUNIT_ASSERT_MESSAGE("Found `" + unexpected + "` in:\n" + dmrpp, dmrpp.find(unexpected) == string::npos);
    }

    void test_get_daac_content_filters_not_built_when_injection_disabled() {
        TEST_NAME;
        NgapOwnedContainer::d_inject_data_url = false;
        NgapApi::DataAccessUrls data_urls("foo", "bar", "bat");
        map<string, string, std::less<>> content_filters;
        bool built = NgapOwnedContainer::get_daac_content_filters(data_urls, content_filters);
        NgapOwnedContainer::d_inject_data_url = true;
        CPPUNIT_ASSERT_MESSAGE("No filters should be built when NGAP.inject_data_urls is false", !built);
        CPPUNIT_ASSERT_MESSAGE("No filters should be built when NGAP.inject_data_urls is false", content_filters.empty());
    }

    void test_filter_response_replaces_data_access_url() {
        TEST_NAME;
        string dmrpp = template_dmrpp;
        apply_daac_filters(NgapApi::DataAccessUrls("https://daac/g.h5", "s3://bucket/g.h5", "https://daac/s3credentials"), dmrpp);
        assert_contains(dmrpp, R"(dmrpp:href="https://daac/g.h5" dmrpp:s3="s3://bucket/g.h5" )"
                               R"(dmrpp:s3credentials="https://daac/s3credentials" dmrpp:trust="true" dmrpp:version)");
        assert_lacks(dmrpp, "OPeNDAP_DMRpp_DATA_ACCESS_URL");
    }

    // Regression test for BUG-006: DMR++ files built by 'get_dmrpp -M/-m' hold chunk hrefs of
    // OPeNDAP_DMRpp_MISSING_DATA_ACCESS_URL, which the NGAP container stopped replacing, so
    // Hyrax read them as local paths and rejected them.
    void test_filter_response_replaces_missing_data_access_url() {
        TEST_NAME;
        string dmrpp = template_dmrpp;
        apply_daac_filters(NgapApi::DataAccessUrls("https://daac/g.h5", "s3://bucket/g.h5", "https://daac/s3credentials"), dmrpp);
        assert_contains(dmrpp, R"(nBytes="8" href="https://daac/g.h5.missing" dmrpp:s3="s3://bucket/g.h5.missing" )"
                               R"(dmrpp:s3credentials="https://daac/s3credentials" dmrpp:trust="true"/>)");
        assert_lacks(dmrpp, "OPeNDAP_DMRpp_MISSING_DATA_ACCESS_URL");
    }

    void test_filter_response_replaces_sidecar_data_access_url() {
        TEST_NAME;
        string dmrpp = template_dmrpp;
        apply_daac_filters(NgapApi::DataAccessUrls("https://daac/g.h5", "s3://bucket/g.h5", "https://daac/s3credentials"), dmrpp);
        assert_contains(dmrpp, R"(nBytes="8" href="https://daac/g.h5_mvs.h5" dmrpp:s3="s3://bucket/g.h5_mvs.h5" )"
                               R"(dmrpp:s3credentials="https://daac/s3credentials" dmrpp:trust="true"/>)");
        assert_lacks(dmrpp, "OPeNDAP_DMRpp_SC_DATA_ACCESS_URL");
    }

    void test_filter_response_replaces_missing_data_access_url_with_empty_s3_urls() {
        TEST_NAME;
        string dmrpp = template_dmrpp;
        apply_daac_filters(NgapApi::DataAccessUrls("https://daac/g.h5", "", ""), dmrpp);
        assert_contains(dmrpp, R"(href="https://daac/g.h5.missing" dmrpp:s3="" dmrpp:s3credentials="" dmrpp:trust="true"/>)");
        assert_lacks(dmrpp, "OPeNDAP_DMRpp_MISSING_DATA_ACCESS_URL");
    }

    CPPUNIT_TEST_SUITE(NgapOwnedContainerTest);

    CPPUNIT_TEST(test_file_to_string);
    CPPUNIT_TEST(test_file_to_string_bigger_than_buffer);
    CPPUNIT_TEST(test_file_to_string_file_not_open);

    CPPUNIT_TEST(test_build_dmrpp_url_to_owned_bucket);
    CPPUNIT_TEST(test_build_dmrpp_url_to_owned_bucket_2);
    CPPUNIT_TEST(test_build_dmrpp_url_to_owned_bucket_bad_path);
    CPPUNIT_TEST(test_build_dmrpp_url_to_owned_bucket_bad_path_2);
    CPPUNIT_TEST(test_build_dmrpp_url_to_owned_bucket_bad_path_4);
    CPPUNIT_TEST(test_build_dmrpp_url_to_owned_bucket_bad_path_5);
    CPPUNIT_TEST(test_build_dmrpp_url_to_local_path);
    CPPUNIT_TEST(test_build_dmrpp_url_to_local_path_keeps_extension);
    CPPUNIT_TEST(test_build_dmrpp_url_to_local_path_requires_enable_flag);
    CPPUNIT_TEST(test_build_dmrpp_url_to_local_path_rejects_parent_segments);
    CPPUNIT_TEST(test_build_dmrpp_url_to_local_path_rejects_parent_segments_in_data_source_location);
    CPPUNIT_TEST(test_build_dmrpp_url_to_s3);
    CPPUNIT_TEST(test_build_dmrpp_url_to_s3_path_keeps_extension);
    CPPUNIT_TEST(test_dmrpp_read_from_local_path);

    CPPUNIT_TEST(test_item_in_cache);
    CPPUNIT_TEST(test_cache_item);
    CPPUNIT_TEST(test_cache_item_stomp);

    CPPUNIT_TEST(test_get_dmrpp_from_cache_or_remote_source);
    CPPUNIT_TEST(test_get_dmrpp_from_cache_or_remote_source_cache_consistency);
    CPPUNIT_TEST(test_get_dmrpp_from_cache_or_remote_source_test_both_caches);
    CPPUNIT_TEST(test_get_dmrpp_from_cache_or_remote_source_test_cache_use);
    CPPUNIT_TEST(test_get_dmrpp_from_cache_or_remote_source_empty_dmrpp);
    CPPUNIT_TEST(test_get_dmrpp_from_cache_or_remote_source_no_uri);
    CPPUNIT_TEST(test_get_dmrpp_from_cache_or_remote_source_legacy_restified_path_format);

    CPPUNIT_TEST(test_access);
    CPPUNIT_TEST(test_alt_access);
    CPPUNIT_TEST(test_access_s3);
    CPPUNIT_TEST(test_access_s3_direct);
    CPPUNIT_TEST(test_access_s3_direct_disabled);

    CPPUNIT_TEST(test_filter_response_injects_s3_data_urls);
    CPPUNIT_TEST(test_filter_response_injects_s3_data_urls_even_if_empty);
    CPPUNIT_TEST(test_get_daac_content_filters_not_built_when_injection_disabled);
    CPPUNIT_TEST(test_filter_response_replaces_data_access_url);
    CPPUNIT_TEST(test_filter_response_replaces_missing_data_access_url);
    CPPUNIT_TEST(test_filter_response_replaces_sidecar_data_access_url);
    CPPUNIT_TEST(test_filter_response_replaces_missing_data_access_url_with_empty_s3_urls);

    CPPUNIT_TEST_SUITE_END();
};

CPPUNIT_TEST_SUITE_REGISTRATION(NgapOwnedContainerTest);

} // namespace ngap

int main(int argc, char *argv[]) {
    bool status = bes_run_tests<ngap::NgapOwnedContainerTest>(argc, argv, "cerr,ngap,cache");

    return status ? 0 : 1;
}
