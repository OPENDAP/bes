// NgapOwnedContainer.cc

// -*- mode: c++; c-basic-offset:4 -*-

// This file is part of ngap_module, A C++ module that can be loaded in to
// the OPeNDAP Back-End Server (BES) and is able to handle remote requests.

// Copyright (c) 2020, 2024 OPeNDAP, Inc.
// Author: Nathan Potter <ndp@opendap.org>
//         James Gallagher <jgallagher@opendap.org>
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
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
//
// You can contact OPeNDAP, Inc. at PO Box 112, Saunderstown, RI. 02874-0112.
// Authors:
//      ndp Nathan Potter <ndp@opendap.org>
//      jhrg James Gallagher <jgallagher@opendap.org>

#include "config.h"

#include <sys/stat.h>
#include <unistd.h>

#include <sstream>
#include <string>
#include <vector>

#include "BESContextManager.h"
#include "BESDebug.h"
#include "BESForbiddenError.h"
#include "BESLog.h"
#include "BESNotFoundError.h"
#include "BESStopWatch.h"
#include "BESSyntaxUserError.h"
#include "BESUtil.h"
#include "CurlUtils.h"
#include "HttpError.h"
#include "TheBESKeys.h"
#include "BESSyntaxUserError.h"
#include "BESDebug.h"
#include "EffectiveUrlCache.h"
#include "SignedUrlCache.h"

#include "NgapNames.h"
#include "NgapOwnedContainer.h"
#include "NgapServiceChaining.h"

#define PUGIXML_NO_XPATH
#define PUGIXML_HEADER_ONLY
#include <pugixml.hpp>

#define prolog std::string("NgapOwnedContainer::").append(__func__).append("() - ")

// CACHE_LOG is defined separately from INFO_LOG so that we can turn it off easily. jhrg 11/19/23
#ifndef NDEBUG
#define CACHE_LOG(x) INFO_LOG(x)
#else
#define CACHE_LOG(x)
#define INFO_LOG(x) VERBOSE(x)
#endif

using namespace std;
using namespace bes;
using http::EffectiveUrlCache;
using bes::SignedUrlCache;
using namespace pugi;

namespace ngap {

// This is a flag that can be set in the unit tests to enable reading DMR++ files from the local file system. jhrg
// 3/11/26
bool NgapOwnedContainer::d_enable_dmrpp_local_files_for_testing = false;

// The data source location is used as a prefix for the REST path to build the full URL to the DMR++ file.
// See build_dmrpp_url_to_local_path(). This is primarily for testing purposes. jhrg 3/12/26
std::string NgapOwnedContainer::d_data_source_location = "";
bool NgapOwnedContainer::d_support_source_prefix = true;

bool NgapOwnedContainer::d_inject_data_url = true;

// CMR caching
int NgapOwnedContainer::d_cmr_cache_size_items = 100; // Entries, not size in bytes, MB, etc.
int NgapOwnedContainer::d_cmr_cache_purge_items = 20;

bool NgapOwnedContainer::d_use_cmr_cache = false;
MemoryCache<NgapApi::DataAccessUrls> NgapOwnedContainer::d_cmr_mem_cache_urls;

// DMR++ caching
int NgapOwnedContainer::d_dmrpp_mem_cache_size_items = 100;
int NgapOwnedContainer::d_dmrpp_mem_cache_purge_items = 20;

bool NgapOwnedContainer::d_use_dmrpp_cache = false;
MemoryCache<std::string> NgapOwnedContainer::d_dmrpp_mem_cache;

long long NgapOwnedContainer::d_dmrpp_file_cache_size_mb = 10'000;      // 10,000 MB ~= 10GB, roughly
long long NgapOwnedContainer::d_dmrpp_file_cache_purge_size_mb = 2'000; // 2,000 MB ~= 2GB
string NgapOwnedContainer::d_dmrpp_file_cache_dir = "/tmp/hyrax_dmrpp_cache";

FileCache NgapOwnedContainer::d_dmrpp_file_cache;

#ifdef ENABLE_REDIS_CACHE
RedisCache NgapOwnedContainer::d_dmrpp_redis_cache;
#endif

/**
 * @brief Creates an instance of NgapOwnedContainer with a symbolic name
 * and a real name.
 *
 * The real_name is the remote request URL.
 *
 * @param sym_name symbolic name representing this remote container
 * @param real_name The NGAP REST path.
 * @throws BESSyntaxUserError if the url does not validate
 * @see NgapUtils
 */
NgapOwnedContainer::NgapOwnedContainer(const string &sym_name, const string &real_name, const string &)
    : BESContainer(sym_name, real_name, "owned-ngap"), d_ngap_path(real_name) {
    NgapOwnedContainer::d_support_source_prefix =
        TheBESKeys::read_bool_key(USE_OPENDAP_BUCKET, NgapOwnedContainer::d_support_source_prefix);
    NgapOwnedContainer::d_inject_data_url =
        TheBESKeys::read_bool_key(NGAP_INJECT_DATA_URL_KEY, NgapOwnedContainer::d_inject_data_url);
    NgapOwnedContainer::d_enable_dmrpp_local_files_for_testing = TheBESKeys::read_bool_key(
        NGAP_ENABLE_DMRPP_LOCAL_FILES_FOR_TESTING, NgapOwnedContainer::d_enable_dmrpp_local_files_for_testing);

    if (d_enable_dmrpp_local_files_for_testing)
        NgapOwnedContainer::d_data_source_location = TheBESKeys::read_string_key(
            "BES.Catalog.catalog.RootDirectory", NgapOwnedContainer::d_data_source_location);

    // Read BES keys to determine if the caches should be used. jhrg 9/22/23
    NgapOwnedContainer::d_use_cmr_cache = TheBESKeys::read_bool_key(USE_CMR_CACHE, NgapOwnedContainer::d_use_cmr_cache);
    if (NgapOwnedContainer::d_use_cmr_cache) {
        NgapOwnedContainer::d_cmr_cache_size_items =
            TheBESKeys::read_int_key(CMR_CACHE_THRESHOLD, NgapOwnedContainer::d_cmr_cache_size_items);
        NgapOwnedContainer::d_cmr_cache_purge_items =
            TheBESKeys::read_int_key(CMR_CACHE_SPACE, NgapOwnedContainer::d_cmr_cache_purge_items);
        if (!d_cmr_mem_cache_urls.initialize(d_cmr_cache_size_items, d_cmr_cache_purge_items)) {
            ERROR_LOG("NgapOwnedContainer::NgapOwnedContainer() - failed to initialize CMR cache for data urls");
        }
    }

    NgapOwnedContainer::d_use_dmrpp_cache =
        TheBESKeys::read_bool_key(USE_DMRPP_CACHE, NgapOwnedContainer::d_use_dmrpp_cache);
    if (NgapOwnedContainer::d_use_dmrpp_cache) {
        NgapOwnedContainer::d_dmrpp_mem_cache_size_items =
            TheBESKeys::read_int_key(DMRPP_CACHE_THRESHOLD, NgapOwnedContainer::d_dmrpp_mem_cache_size_items);
        NgapOwnedContainer::d_dmrpp_mem_cache_purge_items =
            TheBESKeys::read_int_key(DMRPP_CACHE_SPACE, NgapOwnedContainer::d_dmrpp_mem_cache_purge_items);
        if (!d_dmrpp_mem_cache.initialize(d_dmrpp_mem_cache_size_items, d_dmrpp_mem_cache_purge_items)) {
            ERROR_LOG("NgapOwnedContainer::NgapOwnedContainer() - failed to initialize DMR++ cache");
        }

        // Now set up the file cache. Note that the sizes in the bes.conf file are in MB,
        // so convert them to bytes. jhrg 11/14/23
        NgapOwnedContainer::d_dmrpp_file_cache_size_mb =
            MEGABYTE *
            TheBESKeys::read_ulong_key(DMRPP_FILE_CACHE_THRESHOLD, NgapOwnedContainer::d_dmrpp_file_cache_size_mb);
        NgapOwnedContainer::d_dmrpp_file_cache_purge_size_mb =
            MEGABYTE *
            TheBESKeys::read_ulong_key(DMRPP_FILE_CACHE_SPACE, NgapOwnedContainer::d_dmrpp_file_cache_purge_size_mb);

        // Set up the redis cache if it is enabled. kln 10/27/26
#ifdef ENABLE_REDIS_CACHE
        const std::string redis_host = TheBESKeys::read_string_key("BES.RedisCache.Host", "127.0.0.1");
        const std::string redis_cache_dir = TheBESKeys::read_string_key("BES.RedisCache.Directory", "/mnt/shared/bes-cache");
        const std::int redis_port = TheBESKeys::read_int_key("BES.RedisCache.Port", 6379);
        const std::int redis_db = TheBESKeys::read_int_key("BES.RedisCache.Database", 7);
        const std::string redis_namespace = TheBESKeys::read_string_key("BES.RedisCache.Namespace", "ngap-dmrpp")
        const std::long long dmrpp_cache_size_mb = TheBESKeys::read_ulong_key("BES.RedisCache.FileCacheSize", 1'000'000)
        const std::long long dmrpp_purge_size_mb = TheBESKeys::read_ulong_key("BES.RedisCache.PurgeSize", 10'000)

        // TODO Fix this so that the redis cache size, purge size, etc., are read from the bes.conf file. jhrg 12/4/26
        if (!NgapOwnedContainer::d_dmrpp_redis_cache.initialize(
                redis_cache_dir,
                redis_host,
                redis_port,
                redis_db,
                redis_namespace,
                dmrpp_cache_size_mb,
                dmrpp_purge_size_mb)) {

            ERROR_LOG("NgapOwnedContainer::NgapOwnedContainer() - failed to initialize DMR++ Redis cache");
        }

        // Setup the file cache if redis is NOT enabled. kln 10/27/26
#endif
        NgapOwnedContainer::d_dmrpp_file_cache_dir =
            TheBESKeys::read_string_key(DMRPP_FILE_CACHE_DIR, NgapOwnedContainer::d_dmrpp_file_cache_dir);

        if (BESUtil::mkdir_p(NgapOwnedContainer::d_dmrpp_file_cache_dir, 0775) != 0) {
            ERROR_LOG("DMR++ file cache directory '" +
            NgapOwnedContainer::d_dmrpp_file_cache_dir +
            "' error: " + strerror(errno));
        }

        if (!NgapOwnedContainer::d_dmrpp_file_cache.initialize(
                NgapOwnedContainer::d_dmrpp_file_cache_dir,
                NgapOwnedContainer::d_dmrpp_file_cache_size_mb,
                NgapOwnedContainer::d_dmrpp_file_cache_purge_size_mb)) {

            ERROR_LOG("NgapOwnedContainer::NgapOwnedContainer() - failed to initialize DMR++ file cache");
        }
    }
}

void NgapOwnedContainer::_duplicate(BESContainer &dest) {
    BESContainer::_duplicate(dest);
    auto ngap_dset = dynamic_cast<NgapOwnedContainer *>(&dest);
    if (!ngap_dset) {
        throw BESInternalError("Expected a NgapOwnedContainer.", __FILE__, __LINE__);
    }
    ngap_dset->d_ngap_path = d_ngap_path;
    // BESContainer::_duplicate(dest);
}
#if 1
/**
 * @brief Read data from a file descriptor into a string.
 * @param fd The file descriptor to read from.
 * @param content The string to read the data into.
 * @return True if all the bytes were read, false otherwise.
 */
bool NgapOwnedContainer::file_to_string(int fd, string &content) {
    // The file size is needed later; this doubles as a check that the file in open.
    struct stat statbuf = {};
    if (fstat(fd, &statbuf) < 0) {
        ERROR_LOG("NgapOwnedContainer::file_to_string() - failed to get file descriptor status\n");
        return false;
    }

    // read the data in 4k chunks
    vector<char> buffer(4096);
    ssize_t bytes_read;
    while ((bytes_read = read(fd, buffer.data(), buffer.size())) > 0) {
        content.append(buffer.data(), bytes_read);
    }

    // did we get it all
    if (statbuf.st_size != content.size()) {
        ERROR_LOG("NgapOwnedContainer::file_to_string() - failed to read all bytes from file cache\n");
        return false;
    }

    return true;
}
#endif
/**
 * @brief Set the real name of the container using the CMR or cache.
 *
 * This uses CMR to translate a REST path to a true NGAP URL for the granule.
 * Once this is done, the result is cached in an unordered_map keyed using the
 * REST path and the UID. The REST path is initially the value of the
 * real_name property of the Container, but the action of performing the translation
 * changes the name of the real_name property to the true NGAP URL. The REST
 * path is stored in the d_ngap_path property of the NgapContainer instance.
 *
 * @note: The cache is global to the NgapOwnedContainer class. This is a per-process
 * cache and it is not thread-safe.
 */
NgapApi::DataAccessUrls NgapOwnedContainer::build_data_urls_to_daac_bucket(const string &rest_path) {
    BES_MODULE_TIMING(prolog + rest_path);

    bool found;
    string uid = BESContextManager::TheManager()->get_context(UID_CONTEXT_KEY, found);
    BESDEBUG(MODULE, prolog << "UID_CONTEXT_KEY(" << UID_CONTEXT_KEY << "): " << uid << endl);

    NgapApi::DataAccessUrls data_access_urls;

    // If using the cache, look there. Note that the UID is part of the key to the cached data.
    string url_key = rest_path + ':' + uid;
    if (NgapOwnedContainer::d_use_cmr_cache) {
        if (NgapOwnedContainer::d_cmr_mem_cache_urls.get(url_key, data_access_urls)) {
            CACHE_LOG(prolog + "CMR Cache hit, translated https URL: " + get<0>(data_access_urls) +
                      ", translated s3 URL: " + get<1>(data_access_urls) +
                      ", s3credentials URL: " + get<2>(data_access_urls) + '\n');
            return data_access_urls;
        } else {
            CACHE_LOG(prolog + "CMR Cache miss, REST path: " + url_key + '\n');
        }
    }

    // Not cached or not using the cache; ask CMR. Throws on lookup failure, HTTP failure. jhrg 1/24/25
    data_access_urls = NgapApi::convert_ngap_resty_path_to_data_access_urls(rest_path);

    // If using the CMR cache, cache the response.
    if (NgapOwnedContainer::d_use_cmr_cache) {
        NgapOwnedContainer::d_cmr_mem_cache_urls.put(url_key, data_access_urls);
        CACHE_LOG(prolog + "CMR Cache put, translated https URL: " + get<0>(data_access_urls) +
                  ", translated s3 URL: " + get<1>(data_access_urls) +
                  ", s3credentials URL: " + get<2>(data_access_urls) + '\n');
    }

    return data_access_urls;
}

/**
 * @brief Build a URL to the granule in an OPeNDAP S3 bucket or other HTTPS location.
 * @param rest_path The REST path of the granule: '/source/<https source>/<path/object-key>'
 * @param data_source The protocol and host name part of the URL
 * @return The URL to the item in a S3 bucket
 */
string NgapOwnedContainer::build_dmrpp_url_to_owned_bucket(const string &rest_path) {
    BES_MODULE_TIMING(prolog + rest_path);
    auto parts = BESUtil::split(rest_path, '/');
    if (parts.empty() || parts[0] != "source") {
        throw BESSyntaxUserError("Invalid OpeNDAP 'source' path: " + rest_path, __FILE__, __LINE__);
    }

    auto path_pos = rest_path.find(parts[1]) + parts[1].size();
    string dmrpp_name = rest_path.substr(path_pos);

    // https://<source>/<object-key>
    // Change so the first part is read from a configuration file.
    // That way it can be a file:// URL for testing, and later can be set
    // in other ways. jhrg 5/1/24
    string dmrpp_url_str = "https://" + parts[1] + dmrpp_name;

    if (dmrpp_url_str.find(".dmrpp") == string::npos)
        dmrpp_url_str.append(".dmrpp");

    return dmrpp_url_str;
}
/**
 * @brief Build the local filesystem path to a DMR++ document.
 *
 * This helper exists to support tests that exercise `NgapOwnedContainer`
 * using locally stored DMR++ files instead of fetching them remotely.
 * Production use should prefer the normal remote access path; if DMR++
 * files are meant to be served directly from disk, use a `FileContainer`
 * created with `<setContainer storage="catalog">`.
 *
 * @param rest_path The granule path relative to `BES.Data.RootDirectory`.
 * @return The absolute path to the DMR++ file in the local filesystem.
 * @exception BESInternalError Thrown if local DMR++ file access is not enabled.
 */
string NgapOwnedContainer::build_dmrpp_url_to_local_path(const string &rest_path) {
    if (!d_enable_dmrpp_local_files_for_testing)
        throw BESInternalError("Testing local files for DMR++ is not enabled.", __FILE__, __LINE__);
    if (NgapOwnedContainer::get_data_source_location().find("../") != string::npos)
        throw BESForbiddenError("Path traversal is not allowed in local DMR++ root: " +
                                    NgapOwnedContainer::get_data_source_location(),
                                __FILE__, __LINE__);
    if (rest_path.find("../") != string::npos)
        throw BESForbiddenError("Path traversal is not allowed in local DMR++ path: " + rest_path, __FILE__,
                                __LINE__);

    if (rest_path.find(".dmrpp") == string::npos)
        return NgapOwnedContainer::get_data_source_location() + rest_path + ".dmrpp";
    else
        return NgapOwnedContainer::get_data_source_location() + rest_path;
}

bool NgapOwnedContainer::get_item_from_dmrpp_cache(string &dmrpp_string) const {
    // Read the cache entry if it exists. jhrg 4/29/24
    if (NgapOwnedContainer::d_dmrpp_mem_cache.get(get_real_name(), dmrpp_string)) {
        CACHE_LOG(prolog + "Memory Cache hit, DMR++: " + get_real_name() + '\n');
        return true;
    } else {
        CACHE_LOG(prolog + "Memory Cache miss, DMR++: " + get_real_name() + '\n');
    }

 #ifdef ENABLE_REDIS_CACHE
    RedisCache::Item item;

    if (NgapOwnedContainer::d_dmrpp_redis_cache.get(RedisCache::hash_key(get_real_name()), item)) {
        CACHE_LOG(prolog + "Redis Cache hit, DMR++: " + get_real_name() + '\n');

        if (file_to_string(item.get_fd(), dmrpp_string)) {
            NgapOwnedContainer::d_dmrpp_mem_cache.put(get_real_name(), dmrpp_string);
            CACHE_LOG(prolog + "Memory Cache put, DMR++: " + get_real_name() + '\n');
            return true;
        }

        ERROR_LOG(prolog + "Failed to read DMR++ from Redis cache\n");
        return false;
    }

    CACHE_LOG(prolog + "Redis Cache miss, DMR++: " + get_real_name() + '\n');
#else
    // Before going over the network to get the DMR++, look in the FileCache.
    // If found, put it in the memory cache and return it as a string.
    FileCache::Item item;
    if (NgapOwnedContainer::d_dmrpp_file_cache.get(FileCache::hash_key(get_real_name()), item)) { // got it
        // read data from the file into the string.
        CACHE_LOG(prolog + "File Cache hit, DMR++: " + get_real_name() + '\n');
        if (file_to_string(item.get_fd(), dmrpp_string)) {
            // put it in the memory cache
            NgapOwnedContainer::d_dmrpp_mem_cache.put(get_real_name(), dmrpp_string);
            CACHE_LOG(prolog + "Memory Cache put, DMR++: " + get_real_name() + '\n');
            return true;
        } else {
            ERROR_LOG(prolog + "Failed to read DMR++ from file cache\n");
            return false;
        }
    } else {
        CACHE_LOG(prolog + "File Cache miss, DMR++: " + get_real_name() + '\n');
    }
#endif

    return false;
}

bool NgapOwnedContainer::put_item_in_dmrpp_cache(const std::string &dmrpp_string) const {
    // Use Redis Cache if enabled, otherwise default to File Cache put
#ifdef ENABLE_REDIS_CACHE
    const std::string key = RedisCache::hash_key(get_real_name());

    if (NgapOwnedContainer::d_dmrpp_redis_cache.put_data(key, dmrpp_string)) {
        CACHE_LOG(prolog + "Redis Cache put, DMR++: " + get_real_name() + '\n');
    } else {
        CACHE_LOG(prolog + "Failed to put DMR++ in Redis cache\n");
        return false;
    }

    if (!NgapOwnedContainer::d_dmrpp_redis_cache.purge()) {
        ERROR_LOG(prolog + "Call to RedisCache::purge() failed\n");
    }
#else
    const std::string key = FileCache::hash_key(get_real_name());

    if (NgapOwnedContainer::d_dmrpp_file_cache.put_data(key, dmrpp_string)) {
        CACHE_LOG(prolog + "File Cache put, DMR++: " + get_real_name() + '\n');
    } else {
        CACHE_LOG(prolog + "Failed to put DMR++ in file cache\n");
        return false;
    }

    if (!NgapOwnedContainer::d_dmrpp_file_cache.purge()) {
        ERROR_LOG(prolog + "Call to FileCache::purge() failed\n");
    }
#endif

    // Both backends also put the DMR++ in this process's memory cache.
    NgapOwnedContainer::d_dmrpp_mem_cache.put(get_real_name(), dmrpp_string);
    CACHE_LOG(prolog + "Memory Cache put, DMR++: " + get_real_name() + '\n');

    return true;
}

/**
 * @brief Filter the cached resource. Each key in content_filters is replaced with its associated map value.
 *
 * WARNING: Does not lock cache. This method assumes that the process has already
 * acquired an exclusive lock on the cache file.
 *
 * WARNING: This method will overwrite the cached data with the filtered result.
 *
 * @param content_filters A map of key value pairs which define the filter operation. Each key found in the
 * resource will be replaced with its associated value.
 * @param content A reference to the C++ string to filter
 */
void NgapOwnedContainer::filter_response(const map<string, string, std::less<>> &content_filters, string &content) {
    for (const auto &filter : content_filters) {
        unsigned int replace_count = BESUtil::replace_all(content, filter.first, filter.second);
        BESDEBUG(MODULE, prolog << "Replaced " << replace_count << " instance(s) of template(" << filter.first
                                << ") with " << filter.second << " in cached RemoteResource" << endl);
    }
}

/**
 * Build the content filters if needed
 *
 * The filters replace the template hrefs a DAAC's DMR++ may contain with URLs built from
 * the granule's data URLs (HYRAX-2338, jhrg, 11/24/26):
 * - OPeNDAP_DMRpp_DATA_ACCESS_URL with the data URL;
 * - OPeNDAP_DMRpp_MISSING_DATA_ACCESS_URL (get_dmrpp -M/-m) with the data URL + '.missing';
 * - OPeNDAP_DMRpp_SC_DATA_ACCESS_URL (gen_dmrpp_side_car) with the data URL + '_mvs.h5'.
 *
 * @note If the filters are built, clear the content_filters value/result parameter first.
 * @param content_filters Value-result parameter
 * @return True if the filters were built, false otherwise
 */
bool NgapOwnedContainer::get_daac_content_filters(const NgapApi::DataAccessUrls &data_urls,
                                                  map<string, string, std::less<>> &content_filters) {
    string data_url;
    string data_s3_url;
    string tea_endpoint_url;
    tie(data_url, data_s3_url, tea_endpoint_url) = data_urls;
    // data_url was get_real_name(). jhrg 8/9/24

    if (NgapOwnedContainer::d_inject_data_url) {
        const string href = R"(href=")";
        const string trusted_url_hack = R"(dmrpp:trust="true")";

        /*
        Desired output string, where <suffix> is empty for the data file itself:
        href=\"<data_url><suffix>\" dmrpp:s3=\"<data_s3_url><suffix>\" dmrpp:s3credentials=\"<tea_endpoint_url>\"
        dmrpp:trust=\"true\"
        */
        auto access_urls = [&](const string &suffix) {
            // An empty S3 URL stays empty; there's no S3 object to name.
            const string s3_url = data_s3_url.empty() ? "" : data_s3_url + suffix;
            return href + data_url + suffix + "\" dmrpp:s3=\"" + s3_url + "\" dmrpp:s3credentials=\"" +
                   tea_endpoint_url + "\" " + trusted_url_hack;
        };

        content_filters.clear();
        // The granule's data file.
        content_filters.emplace(href + DATA_ACCESS_URL_KEY + "\"", access_urls(""));
        // Sidecar files that hold 'missing' variables. Both conventions are in use in DAAC
        // holdings, so both must be replaced.  HYRAX-2338, jhrg 11/24/26
        content_filters.emplace(href + MISSING_DATA_ACCESS_URL_KEY + "\"", access_urls(MISSING_DATA_ACCESS_URL_SUFFIX));
        content_filters.emplace(href + SIDECAR_DATA_ACCESS_URL_KEY + "\"", access_urls(SIDECAR_DATA_ACCESS_URL_SUFFIX));
        return true;
    }

    return false;
}

/**
 * @brief Get the content filters for the OPeNDAP-owned DMR++.
 * Build filters to use the BESUtils::replace_all() method to insert the 'dmrpp:trust="true"'
 * XML attribute. Adding this means that we do not have to add the strange cloudfront host names
 * to the BES AllowedHosts list.
 * @param content_filters Value-result parameter that is the map of values to replace in the DMR++
 * @return True if the filters were built, false otherwise
 */
bool NgapOwnedContainer::get_opendap_content_filters(map<string, string, std::less<>> &content_filters) {
    if (NgapOwnedContainer::d_inject_data_url) { // Hmmm, this is a bit of a hack. jhrg 8/22/24

        const string version_attribute = "dmrpp:version";
        const string trusted_attribute = R"(dmrpp:trust="true" )";
        // The 'trust' attribute is inserted _before_ the 'version' attribute. jhrg 8/22/24
        const string trusted_and_version = trusted_attribute + version_attribute;

        content_filters.clear();
        content_filters.insert(pair<string, string>(version_attribute, trusted_and_version));

        return true;
    }

    return false;
}

/**
 * @brief Read the DMR++ from the OPeNDAP S3 bucket
 * @param dmrpp_string value-result parameter for the DMR++ doc as a string
 * @exception http::HttpError if the DMR++ cannot be read. A 50x response is
 * reported as a Service Chaining Error.
 */
void NgapOwnedContainer::dmrpp_read_from_opendap_bucket(string &dmrpp_string) const {
    BES_MODULE_TIMING(prolog + get_real_name());

    string dmrpp_url_str = build_dmrpp_url_to_owned_bucket(get_real_name());
    INFO_LOG(prolog + "Look in the OPeNDAP-bucket for the DMRpp for: " + dmrpp_url_str);
    try {
        // @TODO - Is this even the right idea to look for S3 creds in CredentialsManager for this call??
        curl::http_get(dmrpp_url_str, dmrpp_string,curl::sign_url_for_s3_if_possible(dmrpp_url_str, nullptr));
    } catch (http::HttpError &http_error) {
        if (is_http_5xx(http_error.http_status()))
            add_service_chaining_message(http_error, prolog, "attempting to read the DMR++ from the OPeNDAP bucket.");
        throw;
    }
    map<string, string, std::less<>> content_filters;
    if (!get_opendap_content_filters(content_filters)) {
        throw BESInternalError("Could not build opendap content filters for DMR++", __FILE__, __LINE__);
    }
    filter_response(content_filters, dmrpp_string);
    INFO_LOG(prolog + "Found the DMRpp in the OPeNDAP-bucket for: " + dmrpp_url_str);
}

/**
 * @brief Read a DMR++ document from the local filesystem.
 *
 * This method is used only by tests that enable local DMR++ file access.
 * It resolves the current container's real name against
 * `BES.Data.RootDirectory`, reads the file contents, and then applies the
 * standard OPeNDAP-owned DMR++ content filters.
 *
 * @param dmrpp_string Value-result parameter that receives the DMR++ text.
 * @exception BESInternalError Thrown if the OPeNDAP content filters cannot be built.
 */
void NgapOwnedContainer::dmrpp_read_from_local_path(string &dmrpp_string) const {
    string dmrpp_file = build_dmrpp_url_to_local_path(get_real_name());
    INFO_LOG(prolog + "Look in the local file system for the DMRpp for: " + dmrpp_file);
    dmrpp_string = BESUtil::file_to_string(dmrpp_file);

    map<string, string, std::less<>> content_filters;
    if (!get_opendap_content_filters(content_filters)) {
        throw BESInternalError("Could not build opendap content filters for DMR++", __FILE__, __LINE__);
    }
    filter_response(content_filters, dmrpp_string);
}

/**
 * @brief Read the DMR++ from a DAAC S3 bucket
 * @param dmrpp_string value-result parameter for the DMR++ doc as a string
 * @exception http::HttpError if the granule is not found
 */
void NgapOwnedContainer::dmrpp_read_from_daac_bucket(string &dmrpp_string) const {
    BES_MODULE_TIMING(prolog + get_real_name());
    // This code may ask CMR and will throw exceptions that mention CMR on error. jhrg 1/24/25
    auto data_access_urls = build_data_urls_to_daac_bucket(get_real_name());

    // Construct `dmrpp_url_str` from the https data url. NgapApi never returns a data url
    // that ends in .dmrpp (FR-007), so always add the extension, as for the s3 url (FR-011).
    string dmrpp_url_str = get<0>(data_access_urls);
    dmrpp_url_str.append(".dmrpp"); // This is the URL to the DMR++ in the DAAC-owned bucket. jhrg 8/9/24
    string dmrpp_s3uri_str(get<1>(data_access_urls));
    if (!dmrpp_s3uri_str.empty()) {
        dmrpp_s3uri_str.append(".dmrpp");
    }
    INFO_LOG(prolog + "Look in the DAAC-bucket for the DMRpp for: " + dmrpp_url_str);

    // To sign the dmrpp locally, we will need to access the TEA endpoint for generating
    // EDL-user-specific STS credentials; cache those prerequisites so we'll have access to them
    // when we attempt to sign...
    SignedUrlCache::TheCache()->cache_prerequisites_for_url_signing(dmrpp_url_str, dmrpp_s3uri_str, get<2>(data_access_urls));

    // ...and sign!
    std::shared_ptr<http::EffectiveUrl> presigned_url = SignedUrlCache::TheCache()->get_presigned_s3_url(make_shared<http::url>(dmrpp_url_str));

    try {
        // If the url signing fails for any reason---nonexistent or bad short-term credentials, being
        // called from a region other than us-west-2, etc---it will return a nullptr, so that we can fall
        // back on using the TEA service to sign our urls through a series of redirects
        if (presigned_url == nullptr) {
            BES_DBG_PROFILE_TIMING(string("SERVICE CHAIN WARNING! Falling back to request DMR++ from DAAC bucket - ") + dmrpp_url_str);
            curl::http_get(dmrpp_url_str, dmrpp_string,curl::add_edl_auth_headers(nullptr));
        } else {
            BES_DBG_PROFILE_TIMING(string("Request presigned DMRpp from DAAC bucket - ") + presigned_url->str());
            curl::http_get(presigned_url->str(), dmrpp_string, nullptr);
        }

        // filter the DMRPP from the DAAC's bucket to replace the template href with the data_access_urls,
        // so that downstream users of this fetched [and potentially cached-on-disk] DMR++ will be able
        // to access (and presign) the granules it references
        map<string, string, std::less<>> content_filters;
        if (!get_daac_content_filters(data_access_urls, content_filters)) {
            throw BESInternalError("Could not build content filters for DMR++", __FILE__, __LINE__);
        }
        filter_response(content_filters, dmrpp_string);
        INFO_LOG(prolog + "Found the DMRpp in the DAAC-bucket for: " + dmrpp_url_str);
    } catch (http::HttpError &http_error) {
        if (is_http_5xx(http_error.http_status()))
            add_service_chaining_message(http_error, prolog, " attempting to read the DMR++ from the DAAC bucket.");
        http_error.set_message( "Failed to read the DMR++ from S3. " + http_error.get_message());
        throw;
    }
}

/**
 * @brief Get the DMR++ from a remote source or a cache
 *
 * This method will try to read a DMR++ from an S3 bucket if that DMR++ cannot be found in the
 * DMR++ cache. If the DMR++ cannot be read from a S3 bucket or is empty, it will throw an exception. The
 * method returns false if the DMR++ was read but for some reason could not be cached.
 *
 * @param dmrpp_string Value-result parameter that will contain the DMR++ as a string
 *
 * @return True if the DMR++ was found and no caching issues were encountered, false if there
 * was a failure of the caching system. Error messages are logged if there is a caching issue.
 * Note that if this methods cannot get the DMR++ from the remote source, it will throw an exception.
 *
 * @exception http::HttpError if there is a problem making the remote request if one is needed.
 * @exception bes::BESNotFoundError if the container's name cannot be parsed into a DMR++ URI
 * @exception bes::BESInternalError if the resultant DMR++ is empty
 */
bool NgapOwnedContainer::get_dmrpp_from_cache_or_remote_source(string &dmrpp_string) const {
    BES_MODULE_TIMING(prolog + get_real_name());

    // If the DMR++ is cached, return it. NB: This cache holds OPeNDAP- and DAAC-owned DMR++ documents.
    if (NgapOwnedContainer::d_use_dmrpp_cache && get_item_from_dmrpp_cache(dmrpp_string)) {
        if (dmrpp_string.empty()) {
            throw BESInternalError("Expected a non-empty cached dmrpp_string for `" + get_real_name() + "`", __FILE__, __LINE__);
        }
        return true;
    }

    // If the server is set up to try the OPeNDAP bucket, look there first...
    if (NgapOwnedContainer::d_support_source_prefix && get_real_name().find("source/") == 0) {
        // If we get the DMR++ from the OPeNDAP bucket, set dmrpp_read to true so
        // we don't also try the DAAC bucket.
        dmrpp_read_from_opendap_bucket(dmrpp_string);
    }
    // ...or try a DAAC bucket, if indicated by the path prefix...
    else if (get_real_name().find("collections/") == 0 || get_real_name().find("providers/") == 0) {
        dmrpp_read_from_daac_bucket(dmrpp_string);
    }
    // ...or try to read from the local file system, if supported.
    else if (NgapOwnedContainer::d_enable_dmrpp_local_files_for_testing) {
        dmrpp_read_from_local_path(dmrpp_string);
    }
    else {
        throw BESNotFoundError("Unable to formulate DMR++ URI for `" + get_real_name() + "`", __FILE__, __LINE__);
    }

    // In all cases, ending up with an empty dmr++ indicates that something has gone horribly wrong, either during caching or (more likely) at the dmr++ generation stage
    if (dmrpp_string.empty()) {
        throw BESInternalError("Expected a non-empty dmrpp_string for `" + get_real_name() + "`", __FILE__, __LINE__);
    }

    // if we get here, the DMR++ has been pulled over the network. Put it in both caches.
    // The memory cache is for use by this process, the file cache for other processes/VMs
    if (NgapOwnedContainer::d_use_dmrpp_cache && !put_item_in_dmrpp_cache(dmrpp_string)) {
        return false;
    }

    return true;
}

static inline bool is_eq(const char *value, const char *key) {
    return strcmp(value, key) == 0;
}

/**
 * @brief parse a DMR++ to retrieve the tuple of urls required for NGAP's
 * S3 data access.
 *
 * Implementation adapted from `DMZ::process_dataset`.
 * @param dmrpp_string DMR++
 */
NgapApi::DataAccessUrls NgapOwnedContainer::extract_s3_data_urls_from_dmrpp(const string &dmrpp_string) {
    // If the dmrpp is invalid, we will have hit a failure before now---so we can assume
    // it's generally safe---so do basically no additional safety checking
    string href_attr;
    string s3_attr;
    string s3credentials_attr;

    // Load the xml document
    pugi::xml_document result_xml_doc;
    pugi::xml_parse_result result = result_xml_doc.load_string(dmrpp_string.c_str(), pugi::parse_default | pugi::parse_ws_pcdata_single);
    if (!result) {
        // It would be SO surprising to end up here! Nonetheless, if we do, handle it gracefully.
        return tie(href_attr, s3_attr, s3credentials_attr);
    }
    auto xml_root_node = result_xml_doc.first_child();

    // Pull the expected data values from the xml
    for (xml_attribute attr = xml_root_node.first_attribute(); attr; attr = attr.next_attribute()) {
        if (is_eq(attr.name(), "dmrpp:href")) {
            href_attr = attr.value();
        }
        else if (is_eq(attr.name(), "dmrpp:s3")) {
            s3_attr = attr.value();
        }
        else if (is_eq(attr.name(), "dmrpp:s3credentials")) {
            s3credentials_attr = attr.value();
        }
        if (!href_attr.empty() && !s3_attr.empty() && !s3credentials_attr.empty()) {
            break;
        }
    }

    if (s3_attr.empty()) {
        BESDEBUG(MODULE, prolog << "DMR++ XML dataset element dmrpp:s3 is missing" << endl);
    }
    if (s3_attr.empty()) {
        BESDEBUG(MODULE, prolog << "DMR++ XML dataset element dmrpp:s3credentials is missing" << endl);
    }
    return tie(href_attr, s3_attr, s3credentials_attr);
}

/**
 * @brief Get the DMR++ from a remote source or a local cache
 *
 * @note The Container::access() methods are called by the framework when it
 * runs execute_commands() and then, often, a second time in the RequestHandler
 * code when it is looking for data.
 *
 * @return The DMR++ as a string.
 * @throws BESError if there is a problem making the remote request
 */
string NgapOwnedContainer::access() {
    // Originally, this was either hard-coded (as it is now) or was set using the 'extension'
    // on the URL. But it's always a DMR++. jhrg 11/16/23
    set_container_type("dmrpp");

    return "";
}

/**
 * @brief alternate version of ::access() that get the DMR++
 *
 * @note alternate version of ::access() that retrieve the dmrpp data,
 * used in the RequestHandler
 *
 * @return The DMR++ as a string.
 * @throws BESError if there is a problem making the remote request
 */
string NgapOwnedContainer::alt_access() {
    string dmrpp_string;

    // Get the DMR++ from the S3 bucket or the cache.
    // get_dmrpp...() returns false for various caching errors, but throws if it cannot
    // get the remote DMR++. jhrg 4/29/24
    get_dmrpp_from_cache_or_remote_source(dmrpp_string);

    // To sign urls locally, we need access to the credential info that has been previously
    // injected into the dmrpp. Extract that now, in preparation for upcoming url signing.
    auto urls = extract_s3_data_urls_from_dmrpp(dmrpp_string);
    SignedUrlCache::TheCache()->cache_prerequisites_for_url_signing(get<0>(urls), get<1>(urls), get<2>(urls));

    set_attributes("as-string");    // This means access() returns a string. jhrg 10/19/23

    return dmrpp_string;
}

/** @brief dumps information about this object
 *
 * Displays the pointer value of this instance along with information about
 * this container.
 *
 * @param strm C++ i/o stream to dump the information to
 */
void NgapOwnedContainer::dump(ostream &strm) const {
    strm << BESIndent::LMarg << "NgapOwnedContainer::dump - (" << (void *)this << ")\n";
    BESIndent::Indent();
    BESContainer::dump(strm);
    BESIndent::UnIndent();
}

} // namespace ngap
