
AUTOMAKE_OPTIONS = foreign

TESTSUITE = $(srcdir)/testsuite

EXTRA_DIST = $(TESTSUITE).at $(TESTSUITE) $(srcdir)/package.m4		\
atlocal.in $(BES_CONF_IN) gdal GeotiffToDmr_macros.m4 GeotiffToDmr \
GeoDmrToDmrpp_macros.m4 GeoDmrToDmrpp

noinst_DATA = bes.conf

CLEANFILES = bes.conf

DISTCLEANFILES = atconfig

BES_CONF_IN = bes.conf.in

# Build the bes.conf used for testing so that the value substituted for
# @abs_top_srcdir@ does not contain '../'. This happens when using 
# configure's value for the parameter when running the distcheck target.
bes.conf: $(BES_CONF_IN) $(top_srcdir)/configure.ac
	@clean_abs_top_srcdir=`${PYTHON} -c "import os.path; print(os.path.abspath('${abs_top_srcdir}'))"`; \
	sed -e "s%[@]abs_top_srcdir[@]%$$clean_abs_top_srcdir%" \
		-e "s%[@]abs_top_builddir[@]%${abs_top_builddir}%" $< > bes.conf

# Use the missing script for better error checking on autom4te run.

AUTOM4TE = $(SHELL) $(top_srcdir)/conf/missing --run autom4te

check-local: atconfig atlocal $(TESTSUITE) $(srcdir)/package.m4
	$(SHELL) '$(TESTSUITE)' $(TESTSUITEFLAGS)

clean-local:
	test ! -f '$(TESTSUITE)' || $(SHELL) '$(TESTSUITE)' --clean
	-rm -rf $(builddir)/mds_for_tests

AUTOTEST = $(AUTOM4TE) --language=autotest

$(TESTSUITE): $(TESTSUITE).at $(srcdir)/package.m4 $(top_srcdir)/modules/common/handler_tests_macros.m4 \
	$(srcdir)/GeotiffToDmr_macros.m4 $(srcdir)/GeoDmrToDmrpp_macros.m4

% : %.at
	$(AUTOTEST) -I '$(srcdir)' -o $@ $@.at

# The `:;' works around a Bash 3.2 bug when the output is not writable.
$(srcdir)/package.m4: $(top_srcdir)/configure.ac Makefile.am
	:;{ \
	echo '# Signature of the current package.' && \
	echo 'm4_define([AT_PACKAGE_NAME],      [@PACKAGE_NAME@])' && \
	echo 'm4_define([AT_PACKAGE_TARNAME],   [@PACKAGE_TARNAME@])' && \
	echo 'm4_define([AT_PACKAGE_VERSION],   [@PACKAGE_VERSION@])' && \
	echo 'm4_define([AT_PACKAGE_STRING],    [@PACKAGE_STRING@])' && \
	echo 'm4_define([AT_PACKAGE_BUGREPORT], [@PACKAGE_BUGREPORT@])'; \
	echo 'm4_define([AT_TOP_SRCDIR],        [@top_srcdir@])'; \
	} >'$(srcdir)/package.m4'
