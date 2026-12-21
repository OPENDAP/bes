
# Automake file for the gdal_module
#
# Updated to include the gdal-based file responses. jhrg 6/10/22
# 1/11/12 jhrg
#

AUTOMAKE_OPTIONS = foreign subdir-objects

SUBDIRS = reader writer . unit-tests tests

# Set the module version here, in the spec file and in configure.ac
M_NAME=gdal_module
M_VER=1.1.0

AM_CPPFLAGS = $(GDAL_CFLAGS) $(DAP_CFLAGS) -I$(top_srcdir) -I$(top_srcdir)/dap -I$(top_srcdir)/dispatch
AM_CXXFLAGS = $(CXXFLAGS)
LIBADD = $(DAP_SERVER_LIBS) $(DAP_CLIENT_LIBS) -lgdal_reader -lgdal_writer

AM_CPPFLAGS += -DMODULE_NAME=\"$(M_NAME)\" -DMODULE_VERSION=\"$(M_VER)\"

if COMPILER_IS_GCC
AM_CXXFLAGS += -Wall -W -Wcast-align
endif

# These are not used by automake but are often useful for certain types of
# debugging. The best way to use these is to run configure as:
#     export CXXFLAGS='...'; ./configure --disable-shared
# the --disable-shared is not required, but it seems to help with debuggers.
CXXFLAGS_DEBUG = -g3 -O0 -Wall -W -Wcast-align 

include $(top_srcdir)/coverage.mk

CLEANFILES = *~ gdal.conf

lib_besdir=$(libdir)/bes
lib_bes_LTLIBRARIES = libgdal_module.la

GDAL_SRCS = GDALModule.cc GDALRequestHandler.cc

GDAL_HDRS = GDALModule.h GDALRequestHandler.h

libgdal_module_la_SOURCES = $(GDAL_SRCS) $(GDAL_HDRS)
# XML2_LDFLAGS pins the real system libxml2 ahead of the -L path GDAL_LDFLAGS
# injects below, which can otherwise hijack the bare -lxml2 in DAP_*_LIBS on
# macOS. See configure.ac. jhrg 9/3/26
libgdal_module_la_LDFLAGS = -avoid-version -module -L$(builddir)/reader -L$(builddir)/writer $(AM_LDFLAGS) $(XML2_LDFLAGS) $(GDAL_LDFLAGS)
libgdal_module_la_LIBADD = $(LIBADD)

# GeotiffToDmr: command-line tool that returns the DAP4 DMR for a GeoTIFF by
# running besstandalone with this module (see GeotiffToDmr.cc; unit tests in
# unit-tests/, which link GeotiffToDmr-GeotiffToDmr.o). It does not link
# against the BES or libdap, only GDAL (to validate inputs). The install
# locations of besstandalone and the BES modules are compiled in as defaults.
bin_PROGRAMS = GeotiffToDmr

GeotiffToDmr_SOURCES = GeotiffToDmr.cc GeotiffToDmr.h GeotiffToDmrMain.cc
GeotiffToDmr_CPPFLAGS = $(GDAL_CFLAGS) -DGEOTIFFTODMR_WITH_GDAL \
    -DGEOTIFFTODMR_DEFAULT_BESSTANDALONE=\"$(bindir)/besstandalone\" \
    -DGEOTIFFTODMR_DEFAULT_BES_LIB_DIR=\"$(lib_besdir)\"
GeotiffToDmr_LDFLAGS = $(AM_LDFLAGS) $(XML2_LDFLAGS)
GeotiffToDmr_LDADD = $(GDAL_PROG_LDFLAGS)

# GeoDmrToDmrpp: command-line tool that builds a DMR++ for a GeoTIFF from the
# DMR that GeotiffToDmr wrote. It reads the DMR into an in-memory DMRpp object,
# reads the location of each TIFF strip or tile with libtiff and the
# geotransform with GDAL, and writes the DMR++ with the dmrpp_module's own
# serializer. Built only when configure finds libtiff (BUILD_GEODMRTODMRPP).
#
# Like build_dmrpp and build_dmrpp_h4, it compiles the dmrpp_module sources
# itself rather than linking the installed module. They, the tool's own code
# and TiffChunkSource go into a libtool convenience library so the program and
# its unit tests (unit-tests/GeoDmrToDmrppTest) link exactly the same code.
# libngap and libbes_aws are linked through their .la files so that a rebuilt
# library relinks this program (see TASK-004).
if BUILD_GEODMRTODMRPP

bin_PROGRAMS += GeoDmrToDmrpp

# get_dmrpp_geotiff: shell script that runs GeotiffToDmr, then GeoDmrToDmrpp.
dist_bin_SCRIPTS = get_dmrpp_geotiff
noinst_LTLIBRARIES = libgeodmrtodmrpp.la

GEODMRTODMRPP_INCLUDES = $(AM_CPPFLAGS) $(TIFF_CFLAGS) -I$(top_srcdir)/xmlcommand -I$(top_srcdir)/http \
    -I$(top_srcdir)/modules/dmrpp_module -I$(top_srcdir)/modules/dmrpp_module/ngap_container \
    -I$(top_srcdir)/pugixml/src -I$(top_srcdir)/aws $(OPENSSL_INC)

# The dmrpp_module sources GeoDmrToDmrpp needs: its BES_SRCS and BES_HDRS
# (modules/dmrpp_module/Makefile.am) plus DmrppRequestHandler.
GEODMRTODMRPP_DMRPP_SRCS = ../dmrpp_module/DMRpp.cc ../dmrpp_module/DmrppCommon.cc ../dmrpp_module/Chunk.cc \
    ../dmrpp_module/CurlHandlePool.cc ../dmrpp_module/DmrppByte.cc ../dmrpp_module/DmrppArray.cc \
    ../dmrpp_module/DmrppFloat32.cc ../dmrpp_module/DmrppFloat64.cc ../dmrpp_module/DmrppInt16.cc \
    ../dmrpp_module/DmrppInt32.cc ../dmrpp_module/DmrppInt64.cc ../dmrpp_module/DmrppInt8.cc \
    ../dmrpp_module/DmrppUInt16.cc ../dmrpp_module/DmrppUInt32.cc ../dmrpp_module/DmrppUInt64.cc \
    ../dmrpp_module/DmrppStr.cc ../dmrpp_module/DmrppStructure.cc ../dmrpp_module/DmrppUrl.cc \
    ../dmrpp_module/DmrppD4Enum.cc ../dmrpp_module/DmrppD4Group.cc ../dmrpp_module/DmrppD4Opaque.cc \
    ../dmrpp_module/DmrppD4Sequence.cc ../dmrpp_module/DmrppTypeFactory.cc \
    ../dmrpp_module/DmrppMetadataStore.cc ../dmrpp_module/SuperChunk.cc ../dmrpp_module/DMZ.cc \
    ../dmrpp_module/vlsa_util.cc ../dmrpp_module/float_byteswap.cc ../dmrpp_module/lzw_util.cc \
    ../dmrpp_module/DmrppRequestHandler.cc

GEODMRTODMRPP_DMRPP_HDRS = ../dmrpp_module/DMRpp.h ../dmrpp_module/DmrppCommon.h ../dmrpp_module/Chunk.h \
    ../dmrpp_module/CurlHandlePool.h ../dmrpp_module/DmrppByte.h ../dmrpp_module/DmrppArray.h \
    ../dmrpp_module/DmrppFloat32.h ../dmrpp_module/DmrppFloat64.h ../dmrpp_module/DmrppInt16.h \
    ../dmrpp_module/DmrppInt32.h ../dmrpp_module/DmrppInt64.h ../dmrpp_module/DmrppInt8.h \
    ../dmrpp_module/DmrppUInt16.h ../dmrpp_module/DmrppUInt32.h ../dmrpp_module/DmrppUInt64.h \
    ../dmrpp_module/DmrppStr.h ../dmrpp_module/DmrppStructure.h ../dmrpp_module/DmrppUrl.h \
    ../dmrpp_module/DmrppD4Enum.h ../dmrpp_module/DmrppD4Group.h ../dmrpp_module/DmrppD4Opaque.h \
    ../dmrpp_module/DmrppD4Sequence.h ../dmrpp_module/DmrppTypeFactory.h \
    ../dmrpp_module/DmrppMetadataStore.h ../dmrpp_module/DmrppNames.h ../dmrpp_module/byteswap_compat.h \
    ../dmrpp_module/SuperChunk.h ../dmrpp_module/Base64.h ../dmrpp_module/DMZ.h \
    ../dmrpp_module/DmrppChunkOdometer.h ../dmrpp_module/UnsupportedTypeException.h \
    ../dmrpp_module/vlsa_util.h ../dmrpp_module/float_byteswap.h ../dmrpp_module/ThreadCount.h \
    ../dmrpp_module/lzw_util.h ../dmrpp_module/DmrppRequestHandler.h

libgeodmrtodmrpp_la_SOURCES = GeoDmrToDmrpp.cc GeoDmrToDmrpp.h GeoChunkSource.h \
    TiffChunkSource.cc TiffChunkSource.h $(GEODMRTODMRPP_DMRPP_SRCS) $(GEODMRTODMRPP_DMRPP_HDRS)
libgeodmrtodmrpp_la_CPPFLAGS = $(GEODMRTODMRPP_INCLUDES)

# Everything a program that links libgeodmrtodmrpp.la needs. The BES dap
# module (BES_DAP_LIB_LDFLAGS, linked statically) is for DmrppRequestHandler,
# as in build_dmrpp_h4. unit-tests/Makefile.am repeats this list for
# GeoDmrToDmrppTest; keep the two in step.
GEODMRTODMRPP_LIBS = libgeodmrtodmrpp.la $(top_builddir)/modules/dmrpp_module/ngap_container/libngap.la \
    $(BES_DAP_LIB_LDFLAGS) \
    $(BES_DISPATCH_LIB) $(BES_HTTP_LIB) $(DAP_SERVER_LIBS) $(DAP_CLIENT_LIBS) \
    $(top_builddir)/aws/libbes_aws.la $(aws_libs) $(OPENSSL_LDFLAGS) $(OPENSSL_LIBS) \
    $(XML2_LIBS) $(BYTESWAP_LIBS) $(TIFF_LIBS) $(GDAL_PROG_LDFLAGS) -lz

# The AWS SDK libraries are found at run time through an rpath, as in
# modules/dmrpp_module/Makefile.am. configure leaves aws_libdir and
# aws_libdir64 empty when they do not apply (aws_libdir64 is set only on
# 64-bit Linux); addprefix adds nothing for an empty directory, where a plain
# '-L$(aws_libdir)' would become a bare '-L' that swallows the next flag.
GEODMRTODMRPP_AWS_DIRS = $(aws_libdir) $(aws_libdir64)
GEODMRTODMRPP_RPATH_FLAG = -Wl,-rpath,
GEODMRTODMRPP_LINK_OPTIONS = $(AM_LDFLAGS) $(XML2_LDFLAGS) $(addprefix -L,$(GEODMRTODMRPP_AWS_DIRS)) \
    $(addprefix $(GEODMRTODMRPP_RPATH_FLAG),$(GEODMRTODMRPP_AWS_DIRS))

GeoDmrToDmrpp_SOURCES = GeoDmrToDmrppMain.cc
GeoDmrToDmrpp_CPPFLAGS = $(GEODMRTODMRPP_INCLUDES)
GeoDmrToDmrpp_LDFLAGS = $(GEODMRTODMRPP_LINK_OPTIONS)
GeoDmrToDmrpp_LDADD = $(GEODMRTODMRPP_LIBS)

endif

moduledir = $(sysconfdir)/bes/modules
module_DATA = gdal.conf

gdal.conf: gdal.conf.in $(top_builddir)/config.status
	sed -e "s%[@]bes_modules_dir[@]%${lib_besdir}%" $< > gdal.conf

EXTRA_DIST = data gdal.conf.in README get_dmrpp_geotiff

# Sample data primaries for install
sample_datadir = $(datadir)/hyrax/data/gdal
sample_data_DATA = data/README \
    data/Atlantic.wind.grb.bz2 \
    data/Caribbean.wind.grb.bz2 \
    data/EastAtlantic.wind.grb.bz2 \
    data/CentralAtlantic.wind.grb.bz2 \
    data/cea.tif \
    data/cea.txt \
    data/DIGEST_Example_2.20120926112517.tif \
    data/SP27GTIF.TIF \
    data/SP27GTIF.lgo \
    data/DIGEST_Example_2.20120926112501.jp2
