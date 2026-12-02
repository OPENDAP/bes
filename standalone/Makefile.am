
# Build besstandalone, part of the BES code.

AUTOMAKE_OPTIONS = foreign subdir-objects

AM_CPPFLAGS = -I$(top_srcdir)/xmlcommand -I$(top_srcdir)/cmdln -I$(top_srcdir)/dispatch $(XML2_CFLAGS)
AM_LDFLAGS = $(AM_LD_FLAGS)

if BES_DEVELOPER
AM_CPPFLAGS += -DBES_DEVELOPER
endif

# AM_LDFLAGS is set to an initial value in configure.ac that will enable linking to
# the hyrax-dependencies when they are built as shared/dynamic libraries. To retain
# those linker flags, AM_LDFLAGS should only be _appended_ to. A straight assignment
# will override the values set by configure. In many cases, that's what you want, but
# here we want besstandalone to link up with the shared dependencies. jhrg 1/8/26

AM_CXXFLAGS = $(AM_CXX_FLAGS) 
include $(top_srcdir)/coverage.mk

EXTRA_DIST = response-split.py

noinst_SCRIPTS = response-split.py

bin_PROGRAMS = besstandalone

besstandalone_SOURCES = besstandalone.cc StandAloneApp.cc StandAloneClient.cc \
    StandAloneApp.h StandAloneClient.h

# This depends on building in bes/cmdln first. It's not a good way to write
# the Makefile.am, but I cannot get distcheck to work otherwise. jhrg 9/8/23

# Linking to the .la files (not -lbes_dispatch, etc.) lets libtool build
# standalone/besstandalone as a wrapper script that runs .libs/besstandalone
# with the uninstalled libraries from this build tree. 'make install' installs
# the real binary, which loads the installed libraries. Running .libs/besstandalone
# directly (e.g., in a debugger) loads the *installed* libraries. In lldb on macOS,
# 'libtool --mode=execute' does not help (SIP strips DYLD_* vars); instead use
# 'settings set target.env-vars DYLD_LIBRARY_PATH=<bes>/dispatch/.libs:<bes>/xmlcommand/.libs'.
besstandalone_LDADD = $(top_builddir)/cmdln/CmdTranslation.o \
    $(top_builddir)/dispatch/libbes_dispatch.la \
    $(top_builddir)/xmlcommand/libbes_xml_command.la \
    $(READLINE_LIBS) $(XML2_LIBS)
