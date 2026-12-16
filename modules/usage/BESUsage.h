// BESUsage.h

// This file is part of bes, A C++ back-end server implementation framework
// for the OPeNDAP Data Access Protocol.

// Copyright (c) 2004,2005 University Corporation for Atmospheric Research
// Author: Patrick West <pwest@ucar.edu> and Jose Garcia <jgarcia@ucar.edu>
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
// You can contact University Corporation for Atmospheric Research at
// 3080 Center Green Drive, Boulder, CO 80301
 
// (c) COPYRIGHT University Corporation for Atmospheric Research 2004-2005
// Please read the full copyright statement in the file COPYRIGHT_UCAR.
//
// Authors:
//      pwest       Patrick West <pwest@ucar.edu>
//      jgarcia     Jose Garcia <jgarcia@ucar.edu>

#ifndef I_BESUsage_h
#define I_BESUsage_h 1

#include "BESResponseObject.h"
#include "BESDASResponse.h"
#include "BESDDSResponse.h"

/** @brief container for a DAS and DDS needed to write out the usage
 * information for a dataset.
 *
 * This is a container for the usage response information, which needs a DAS
 * and a DDS. An instances of BESUsage takes ownership of the das and dds
 * passed to it and deletes it in the destructor.
 *
 * @see BESResponseObject
 * @see DAS
 * @see DDS
 */
class BESUsage : public BESResponseObject
{
private:
    BESDASResponse *_das ;
    BESDDSResponse *_dds ;

	BESUsage() {}

public:
    BESUsage( BESDASResponse *das, BESDDSResponse *dds )
	: _das( das ), _dds( dds ) {}
    virtual ~BESUsage() {
	   if( _das ) delete _das ;
	   if( _dds ) delete _dds ;
    }

    BESDASResponse *get_das() { return _das ; }
    BESDDSResponse *get_dds() { return _dds ; }

    /** @brief dumps information about this object
     *
     * Displays the pointer value of this instance and of the DAS and DDS
     * response objects it holds.
     *
     * The DAS and DDS contents are not written: attribute values and names
     * come from the dataset, so they are untrusted, and the dump can go to
     * the BES log or debug stream (CWE-117, log injection). To see that
     * content, dump the BESDASResponse/BESDDSResponse objects themselves.
     *
     * @param strm C++ i/o stream to dump the information to
     */
    void dump( std::ostream &strm ) const override {
        strm << BESIndent::LMarg << "BESUsage::dump - ("
             << (const void *)this << ")" << std::endl ;

        BESIndent::Indent() ;
        strm << BESIndent::LMarg << "das response: ";
        if (_das)
            strm << (const void *)_das << std::endl;
        else
            strm << "null" << std::endl;

        strm << BESIndent::LMarg << "dds response: ";
        if (_dds)
            strm << (const void *)_dds << std::endl;
        else
            strm << "null" << std::endl;
        BESIndent::UnIndent() ;
    }
} ;

#endif // I_BESUsage_h

