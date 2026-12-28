/////////////////////////////////////////////////////////////////////////////
//  This file is part of the hdf5 data handler for the OPeNDAP data server.
//
// Author:   Hyo-Kyung Lee <hyoklee@hdfgroup.org>
//
// Copyright (c) 2007-2023 The HDF Group, Inc. and OPeNDAP, Inc.
//
// This is free software; you can redistribute it and/or modify it under the
// terms of the GNU Lesser General Public License as published by the Free
// Software Foundation; either version 2.1 of the License, or (at your
// option) any later version.
//
// This software is distributed in the hope that it will be useful, but
// WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
// or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public
// License for more details.
//
// You should have received a copy of the GNU Lesser General Public
// License along with this library; if not, write to the Free Software
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
//
// You can contact OPeNDAP, Inc. at PO Box 112, Saunderstown, RI. 02874-0112.
// You can contact The HDF Group, Inc. at 410 E University Ave,
// Suite 200, Champaign, IL 61820  

#include "HE5Parser.h"
#include <libdap/InternalErr.h>
#include <HDF5CFUtil.h>
#include <stdlib.h>

using namespace std;

HE5Parser::HE5Parser() = default;

HE5Parser::~HE5Parser() = default;


void HE5Parser::add_projparams(const string & st_str) {

    string projparms = "ProjParams=(";
    char parms_end_marker = ')';
    size_t parms_spos = st_str.find(projparms);
    int grid_index = 0;
    while(parms_spos!=string::npos) {
        size_t parms_epos = st_str.find(parms_end_marker,parms_spos);
        if(parms_epos == string::npos) {
            string msg = "HDF-EOS5 Grid ProjParms syntax error: ProjParams doesn't end with ')'. ";
            throw libdap::InternalErr(__FILE__,__LINE__, msg);
        }
        string projparms_raw_values = st_str.substr(parms_spos+projparms.size(),parms_epos-parms_spos-projparms.size());
        vector<string> projparms_values;
        HDF5CFUtil::Split(projparms_raw_values.c_str(),',',projparms_values);

        for(unsigned int i = 0; i<projparms_values.size();i++) {
            grid_list[grid_index].param[i] = strtod(projparms_values[i].c_str(),nullptr);
        }
        parms_spos = st_str.find(projparms,parms_epos);
        grid_index++;
    }

}
