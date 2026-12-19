# Automake file for ngap-specific code
#
# 07/25/18
#
AUTOMAKE_OPTIONS = foreign

ACLOCAL_AMFLAGS = -I conf

AM_CPPFLAGS = -I$(top_srcdir) -I$(top_srcdir)/dispatch -I$(top_srcdir)/dap -I$(top_srcdir)/xmlcommand \
-I$(top_srcdir)/http -I$(top_srcdir)/pugixml/src -I$(top_srcdir)/aws $(DAP_CFLAGS)

LIBADD =

# RedisCache is built, and hiredis linked, only for --enable-redis-cache.
if ENABLE_REDIS_CACHE
REDIS_SRC = RedisCache.cc
LIBADD += $(HIREDIS_LIBS)
else
REDIS_SRC =
endif

AM_CXXFLAGS=
include $(top_srcdir)/coverage.mk

SUBDIRS = . unit-tests

noinst_LTLIBRARIES = libngap.la
libngap_la_SOURCES = $(NGAP_SRC) $(NGAP_HDR)
libngap_la_LDFLAGS =
libngap_la_LIBADD = $(LIBADD)

NGAP_SRC = NgapOwnedContainer.cc NgapOwnedContainerStorage.cc  NgapApi.cc NgapServiceChaining.cc \
    $(REDIS_SRC)

NGAP_HDR = NgapNames.h NgapOwnedContainer.h NgapOwnedContainerStorage.h \
    NgapApi.h MemoryCache.h NgapServiceChaining.h RedisCache.h

EXTRA_DIST = ngap.conf.in

moduledir = $(sysconfdir)/bes/modules
module_DATA = ngap.conf

%.conf: %.conf.in $(top_builddir)/config.status
	sed -e "s%[@]bes_modules_dir[@]%${lib_besdir}%" $< > $@

CLEANFILES = *~ *.gcda *.gcno *.gcov ngap.conf

C4_DIR=./cccc
.PHONY: cccc
cccc:	
	cccc --outdir=$(C4_DIR) $(NGAP_SRC) $(NGAP_HDR)
