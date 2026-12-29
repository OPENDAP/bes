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

// GeoDmrToDmrppMain.cc
//
// main() for the GeoDmrToDmrpp tool. The work is done in GeoDmrToDmrpp.cc.
// Every error ends up here and is printed on stderr in the format described
// in GeoDmrToDmrpp.h, with the exit code that goes with it.

#include "config.h"

#include <exception>
#include <iostream>
#include <string>

#include <libdap/Error.h>

#include "BESError.h"

#include "GeoDmrToDmrpp.h"

using namespace std;
using namespace geo_dmr_to_dmrpp;

int main(int argc, char **argv) {
    try {
        CmdArgs args = parse_args(argc, argv);
        if (args.show_help) {
            print_usage(cout);
            return exit_status(ExitCode::kOk);
        }
        if (args.show_version) {
            print_version(cout);
            return exit_status(ExitCode::kOk);
        }
        set_verbose(args.verbose);

        build_dmrpp_from_dmr_file(args);
        return exit_status(ExitCode::kOk);
    } catch (const GeoDmrToDmrppError &e) {
        cerr << e.what() << '\n';
        return exit_status(e.code());
    }
    // Errors from the BES framework, the dmrpp code and libdap that the steps
    // did not turn into a GeoDmrToDmrppError are internal errors.
    catch (const BESError &e) {
        cerr << "GeoDmrToDmrpp: error: internal error: " << e.get_message() << " (" << e.get_file() << ":"
             << e.get_line() << ")\n";
        return exit_status(ExitCode::kInternal);
    } catch (const libdap::Error &e) {
        cerr << "GeoDmrToDmrpp: error: internal error: " << e.get_error_message() << '\n';
        return exit_status(ExitCode::kInternal);
    } catch (const std::exception &e) {
        cerr << "GeoDmrToDmrpp: error: internal error: " << e.what() << '\n';
        return exit_status(ExitCode::kInternal);
    } catch (...) {
        cerr << "GeoDmrToDmrpp: error: internal error: unknown exception\n";
        return exit_status(ExitCode::kInternal);
    }
}
