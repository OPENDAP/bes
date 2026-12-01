#
# Autotest macros for the GeoDmrToDmrpp command-line tool (../GeoDmrToDmrpp.cc).
#
# These follow the conventions of GeotiffToDmr_macros.m4 and must be included
# after modules/common/handler_tests_macros.m4:
#
#     m4_include(AT_TOP_SRCDIR/modules/common/handler_tests_macros.m4)
#     m4_include([GeoDmrToDmrpp_macros.m4])
#
# GeoDmrToDmrpp is built only when configure finds libtiff; every test is
# skipped (exit 77) when the program is not in the build tree.
#
# Inputs are named relative to modules/gdal_module (e.g. data/SP27GTIF.TIF,
# tests/GeotiffToDmr/SP27GTIF.TIF.dmr.baseline). DMR++ baselines will live in
# GeoDmrToDmrpp/ (roadmap Phase 1).
#
# Exit codes: 0 DMR++ written, 1 bad input/usage, 2 unsupported TIFF layout, 3 DMR does
# not match the TIFF, 4 internal error.

# _AT_GEODMRTODMRPP_VARS: shell variables every GeoDmrToDmrpp test uses, and
# the skip when the program was not built.
m4_define([_AT_GEODMRTODMRPP_VARS], [dnl
    GeoDmrToDmrpp=$abs_top_builddir/modules/gdal_module/GeoDmrToDmrpp
    gdd_module=$abs_top_srcdir/modules/gdal_module
    AT_SKIP_IF([test ! -x $GeoDmrToDmrpp])
])

# AT_GEODMRTODMRPP_STDOUT_TEST(<title>, <arguments>, <exit status>, <message>)
#
# Run 'GeoDmrToDmrpp <arguments>'; require <exit status> and that stdout
# contains the fixed string <message> (for --help and --version).
m4_define([AT_GEODMRTODMRPP_STDOUT_TEST], [dnl

    AT_SETUP([GeoDmrToDmrpp: $1])
    AT_KEYWORDS([GeoDmrToDmrpp usage])

    _AT_GEODMRTODMRPP_VARS

    AT_CHECK([$GeoDmrToDmrpp $2], [$3], [stdout], [ignore])
    AT_CHECK([grep -F -e "$4" stdout], [0], [ignore])

    AT_CLEANUP
])

# AT_GEODMRTODMRPP_ERROR_TEST(<title>, <arguments>, <exit status>, <message>, [<checks>])
#
# Run 'GeoDmrToDmrpp <arguments>' in the test's working directory. Require
# <exit status>, that stdout is empty (no partial DMR++), and that stderr
# contains the fixed string <message>; then run <checks>. Use $gdd_module to
# name files under modules/gdal_module.
m4_define([AT_GEODMRTODMRPP_ERROR_TEST], [dnl

    AT_SETUP([GeoDmrToDmrpp error: $1])
    AT_KEYWORDS([GeoDmrToDmrpp error])

    _AT_GEODMRTODMRPP_VARS

    AS_IF([test -z "$at_verbose"], [echo "COMMAND: GeoDmrToDmrpp $2"])

    AT_CHECK([$GeoDmrToDmrpp $2], [$3], [], [stderr])
    AT_CHECK([grep -F -e "$4" stderr], [0], [ignore])
    $5

    AT_CLEANUP
])
