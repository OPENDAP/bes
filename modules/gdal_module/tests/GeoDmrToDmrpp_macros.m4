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

# _AT_GEODMRTODMRPP_REMOVE_MISSING_DATA(<file>)
#
# Replace the text of every dmrpp:missingdata element in <file> with
# 'removed_missing_data'. See AT_GEODMRTODMRPP_BASELINE_TEST for why.
m4_define([_AT_GEODMRTODMRPP_REMOVE_MISSING_DATA], [dnl
  sed -e 's|<dmrpp:missingdata>[[^<]]*</dmrpp:missingdata>|<dmrpp:missingdata>removed_missing_data</dmrpp:missingdata>|g' < $1 > $1.sed
  mv $1.sed $1
])

# AT_GEODMRTODMRPP_BASELINE_TEST(<tiff in data/>, <DMR, relative to modules/gdal_module>)
#
# Run 'GeoDmrToDmrpp -f data/<tiff> -r <DMR> -u OPeNDAP_DMRpp_DATA_ACCESS_URL'
# and diff the DMR++ against GeoDmrToDmrpp/<tiff>.dmrpp.baseline (versions
# removed). OPeNDAP_DMRpp_DATA_ACCESS_URL is the href placeholder get_dmrpp and
# the NGAP services replace. With --baselines=yes, write <baseline>.tmp instead.
#
# The contents of dmrpp:missingdata (the northing/easting values, zlib
# compressed and base64 encoded) are blanked before the diff: zlib and zlib-ng
# compress the same bytes differently, so the text depends on the host's zlib.
# The values are checked by AT_GEODMRTODMRPP_DATA_TEST, which reads them back
# through the dmrpp handler and compares them with the GDAL handler's.
m4_define([AT_GEODMRTODMRPP_BASELINE_TEST], [dnl

    AT_SETUP([GeoDmrToDmrpp DMR++: $1])
    AT_KEYWORDS([GeoDmrToDmrpp dmrpp baseline])

    _AT_GEODMRTODMRPP_VARS
    baseline=$abs_srcdir/GeoDmrToDmrpp/$1.dmrpp.baseline

    AT_CHECK([$GeoDmrToDmrpp -f $gdd_module/data/$1 -r $gdd_module/$2 -u OPeNDAP_DMRpp_DATA_ACCESS_URL], [0], [stdout])
    REMOVE_VERSIONS([stdout])
    _AT_GEODMRTODMRPP_REMOVE_MISSING_DATA([stdout])
    AS_IF([test -n "$baselines" -a x$baselines = xyes],
        [AT_CHECK([mv stdout $baseline.tmp])],
        [AT_CHECK([diff -b -B $baseline stdout])])

    AT_CLEANUP
])

# AT_GEODMRTODMRPP_DATA_TEST(<title>, <tiff in data/>, <DMR, relative to modules/gdal_module>, [<constraints>])
#
# The roadmap's data-equality test. In the test's working directory: copy the
# GeoTIFF, build its DMR++ with a file:// href to that copy, and write a
# bes.conf (GeoDmrToDmrpp/bes.conf.in) whose catalog root is that directory.
# Then, for each DAP4 constraint in the space-separated list <constraints>
# (default: "/band_1 /northing /easting", i.e. every variable, whole), ask
# besstandalone for the DAP4 data response once from the GDAL handler (the
# .tif) and once from the dmrpp handler (the .dmrpp), and require the same
# values: getdap4 -D -M -s prints both, and the text after "The data:" must
# match. The DMRs are not compared: the DMR++ carries the input DMR, whose
# attributes can differ in order from what this GDAL version writes.
#
# One variable per request: with several variables in one request, libdap's
# threaded DAP4 writer (D4StreamMarshaller with USE_POSIX_THREADS) sometimes
# corrupts the response, whichever handler made the data. See the roadmap's
# Phase 2 notes.
#
# Write '[' and ']' in a constraint as @<:@ and @:>@.
#
# Needs the dmrpp module (built with the BES) and getdap4 (from libdap) on the
# PATH; skipped without them.
m4_define([AT_GEODMRTODMRPP_DATA_TEST], [dnl

    AT_SETUP([GeoDmrToDmrpp data: $1])
    AT_KEYWORDS([GeoDmrToDmrpp data])

    _AT_GEODMRTODMRPP_VARS
    AT_SKIP_IF([test ! -f $abs_top_builddir/modules/dmrpp_module/.libs/libdmrpp_module.so])
    AT_SKIP_IF([! command -v getdap4 > /dev/null 2>&1])

    root=`pwd`
    AT_CHECK([cp $gdd_module/data/$2 .])
    AT_CHECK([$GeoDmrToDmrpp -f $2 -r $gdd_module/$3 -u file://$root/$2 -o $2.dmrpp])
    AT_CHECK([sed -e "s|@ROOT@|$root|g" -e "s|@BUILD@|$abs_top_builddir|g" $gdd_module/tests/GeoDmrToDmrpp/bes.conf.in > bes.conf])

    constraints="$4"
    test -z "$constraints" && constraints="/band_1 /northing /easting"
    set -f # constraints hold [ and ]; do not let the shell expand them
    for ce in $constraints; do
        for f in $2 $2.dmrpp; do
            sed -e "s|@FILE@|$f|" -e "s|@CE@|$ce|" $gdd_module/tests/GeoDmrToDmrpp/data.bescmd.in > $f.bescmd
            $abs_top_builddir/standalone/besstandalone -c bes.conf -i $f.bescmd > $f.dap 2> /dev/null
            getdap4 -D -M -s $f.dap | sed -n '/^The data:/,$p' >> $f.txt
        done
    done
    set +f
    AT_CHECK([grep -q ' = {' $2.txt])
    AT_CHECK([diff $2.txt $2.dmrpp.txt])

    AT_CLEANUP
])

# _AT_GET_DMRPP_GEOTIFF_VARS: shell variables for the get_dmrpp_geotiff tests.
# The script is run from the source tree (it is not built); it finds the two
# tools through GEOTIFFTODMR and GEODMRTODMRPP, and gets besstandalone and the
# BES configuration (module paths) as the GeotiffToDmr tests do.
m4_define([_AT_GET_DMRPP_GEOTIFF_VARS], [dnl
    _AT_GEODMRTODMRPP_VARS
    gdg=$abs_top_srcdir/modules/gdal_module/get_dmrpp_geotiff
    GEOTIFFTODMR=$abs_top_builddir/modules/gdal_module/GeotiffToDmr
    GEODMRTODMRPP=$GeoDmrToDmrpp
    export GEOTIFFTODMR GEODMRTODMRPP
    gdg_besstandalone=$abs_top_builddir/standalone/besstandalone
    gdg_conf=$abs_builddir/$bes_conf
])

# AT_GET_DMRPP_GEOTIFF_SAME_AS_TWO_STEPS(<fixture in ../data>)
#
# The one-step script writes the same DMR++ (and, with --dmr, the same DMR)
# as running GeotiffToDmr and then GeoDmrToDmrpp by hand.
m4_define([AT_GET_DMRPP_GEOTIFF_SAME_AS_TWO_STEPS], [dnl

    AT_SETUP([get_dmrpp_geotiff: same as the two steps: $1])
    AT_KEYWORDS([GeoDmrToDmrpp get_dmrpp_geotiff])
    _AT_GET_DMRPP_GEOTIFF_VARS

    AT_CHECK([cp $gdd_module/data/$1 .])
    AT_CHECK([$GEOTIFFTODMR --besstandalone $gdg_besstandalone --bes-conf $gdg_conf -o two.dmr $1])
    AT_CHECK([$GEODMRTODMRPP -f $1 -r two.dmr -u https://example.com/$1 -c $gdg_conf -o two.dmrpp])
    AT_CHECK([$gdg -f $1 --besstandalone $gdg_besstandalone -c $gdg_conf -u https://example.com/$1 --dmr one.dmr -o one.dmrpp])
    AT_CHECK([diff two.dmr one.dmr])
    AT_CHECK([diff two.dmrpp one.dmrpp])

    AT_CLEANUP
])
