/////////////////////////////////////////////////////////////////////////////
//  This file is part of the hdf5 data handler for the OPeNDAP data server.
//
// Author:   Kent Yang <myang6@hdfgroup.org>
// Copyright (c) 2010-2012 The HDF Group

#ifndef HDF5_DATA_MEM_CACHE_H_
#define HDF5_DATA_MEM_CACHE_H_


#include <libdap/DapObj.h>
#include <libdap/InternalErr.h>
#include<vector>
#include<string>

class HDF5DataMemCache : public libdap::DapObj {
private:
    std::vector <char>  databuf;
public:
    HDF5DataMemCache() = default;
    size_t get_var_buf_size() const {return databuf.size();}
    void* get_var_buf() { return databuf.data();}
    void set_databuf(const std::vector<char> &buf){databuf = buf;}
    ~HDF5DataMemCache() override = default;
    void dump(std::ostream &strm) const override;
    
};

#endif



