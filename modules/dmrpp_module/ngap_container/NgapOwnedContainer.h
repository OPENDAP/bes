// -*- mode: c++; c-basic-offset:4 -*-

// This file is part of ngap_module, A C++ module that can be loaded in to
// the OPeNDAP Back-End Server (BES) and is able to handle remote requests.

// Copyright (c) 2020, 2024 OPeNDAP, Inc.
// Author: Nathan Potter <ndp@opendap.org>,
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
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
//
// You can contact OPeNDAP, Inc. at PO Box 112, Saunderstown, RI. 02874-0112.

#ifndef NgapOwnedContainer_h_
#define NgapOwnedContainer_h_ 1

#include <map>
#include <memory>
#include <string>

#include "BESContainer.h"
#include "FileCache.h"
#include "MemoryCache.h"
#include "NgapApi.h"

// ENABLE_REDIS_CACHE comes from config.h (configure --enable-redis-cache). Every file
// that includes this header must include config.h first.
#ifdef ENABLE_REDIS_CACHE
#include "RedisCache.h"
#endif

namespace http {
class RemoteResource;
}

namespace ngap {

/**
 * @brief Container representing a data resource that is 'owned' by NGAP/EDC/NASA
 * but that is described by a DMR++ that OPeNDAP 'owns.'
 *
 * This container nominally stores the 'restified' URL to a NASA granule.
 * The container handles the operation needed to access a DMR++ file
 * that can _then_ be used to read data from that granule.
 *
 * This operation is to retrieve that DMR++ file and store it in
 * a cache as text (DMR++ files are XML).
 *
 * The NgapOwnedContainer::access() method performs this operation the first
 * time it is called. Subsequent calls to NgapOwnedContainer::access() will return
 * cached XML text. Like NgapContainer::access(), this object uses the container
 * attributes to indicate that access() may return a string that holds the
 * DMR++ XML text.
 *
 * @see NgapOwnedContainerStorage
 */
class NgapOwnedContainer : public BESContainer {

    std::string d_ngap_path;                            // The (in)famous REST path
    static bool d_enable_dmrpp_local_files_for_testing; // per instance flag for testing.

    static std::string d_data_source_location;
    static bool d_support_source_prefix;
    static bool d_inject_data_url;

    static int d_cmr_cache_size_items;  // max number of entries
    static int d_cmr_cache_purge_items; // remove this many during purge

    static bool d_use_cmr_cache;
    static MemoryCache<NgapApi::DataAccessUrls> d_cmr_mem_cache_urls;

    static int d_dmrpp_mem_cache_size_items;  // max number of entries
    static int d_dmrpp_mem_cache_purge_items; // remove this many during purge

    static bool d_use_dmrpp_cache;
    static MemoryCache<std::string> d_dmrpp_mem_cache;

    static long long d_dmrpp_file_cache_size_mb;
    static long long d_dmrpp_file_cache_purge_size_mb;
    static std::string d_dmrpp_file_cache_dir;

    static FileCache d_dmrpp_file_cache;    // TODO Move this into the #ifdef below jhrg 12/4/26
#ifdef ENABLE_REDIS_CACHE
    static RedisCache d_dmrpp_redis_cache;
#endif

    bool get_dmrpp_from_cache_or_remote_source(std::string &dmrpp_string) const;
    static NgapApi::DataAccessUrls extract_s3_data_urls_from_dmrpp(const std::string &dmrpp_string);

    // I made these statics so that they will be in the class' namespace but still
    // easy to test in the unit tests. jhrg 4/29/24
    static bool file_to_string(int fd, std::string &content);

    static bool get_daac_content_filters(const NgapApi::DataAccessUrls &data_urls,
                                         std::map<std::string, std::string, std::less<>> &content_filters);
    static bool get_opendap_content_filters(std::map<std::string, std::string, std::less<>> &content_filters);
    static void filter_response(const std::map<std::string, std::string, std::less<>> &content_filters,
                                std::string &content);

    static std::string build_dmrpp_url_to_owned_bucket(const std::string &rest_path);
    static NgapApi::DataAccessUrls build_data_urls_to_daac_bucket(const std::string &rest_path);
    static std::string build_dmrpp_url_to_local_path(const std::string &rest_path);

    void dmrpp_read_from_opendap_bucket(std::string &dmrpp_string) const;
    void dmrpp_read_from_daac_bucket(std::string &dmrpp_string) const;
    void dmrpp_read_from_local_path(std::string &dmrpp_string) const;

    bool get_item_from_dmrpp_cache(std::string &dmrpp_string) const;
    bool put_item_in_dmrpp_cache(const std::string &dmrpp_string) const;

    friend class NgapOwnedContainerTest;

protected:
    void _duplicate(BESContainer &dest) override;

public:
    NgapOwnedContainer() = default;
    NgapOwnedContainer(const NgapOwnedContainer &copy_from) = default;
    NgapOwnedContainer(NgapOwnedContainer &&move_from) = default;
    NgapOwnedContainer &operator=(const NgapOwnedContainer &rhs) = default;
    NgapOwnedContainer &operator=(NgapOwnedContainer &&rhs) = default;

    ~NgapOwnedContainer() override = default;

    NgapOwnedContainer(const std::string &sym_name, const std::string &real_name, const std::string &);

    BESContainer *ptr_duplicate() override {
        auto container = std::make_unique<NgapOwnedContainer>();
        _duplicate(*container);
        return container.release();
    }

    void set_ngap_path(const std::string &ngap_path) { d_ngap_path = ngap_path; }
    std::string get_ngap_path() const { return d_ngap_path; }

    /// @brief Set the S3 bucket used for 'owned' DMR++ documents.
    static void set_data_source_location(const std::string &data_source_location) {
        d_enable_dmrpp_local_files_for_testing = true;
        d_data_source_location = data_source_location;
    }
    static std::string get_data_source_location() { return d_data_source_location; }

    std::string access() override;
    std::string alt_access();

    bool release() override { return true; }

    void dump(std::ostream &strm) const override;
};

} // namespace ngap

#endif // NgapOwnedContainer_h_
