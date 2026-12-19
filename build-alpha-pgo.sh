#!/bin/bash
# Profile-guided optimization (PGO) of BIN/alpha.
#
# make alpha uses a compatible local profile in pgo-profile/.
# Use this script to generate a profile or rebuild with it:
#
#   ./build-alpha-pgo.sh gen    build an instrumented BIN/alpha (slower).
#                               Run it on a typical workload (boot VMS, run
#                               some programs, then exit SIMH normally: the
#                               profile is written at exit).  The previous
#                               profile is kept in pgo-profile.old/.
#   ./build-alpha-pgo.sh        rebuild BIN/alpha with the profile
#
# The profile does not depend on where this folder is.  Functions changed
# since the profile was made are compiled without profile data for them.

set -e
cd "$(dirname "$0")"
PROF="$PWD/pgo-profile"

if [ "$1" = "gen" ]; then
    rm -rf "$PROF.old"
    if [ -d "$PROF" ]; then mv "$PROF" "$PROF.old"; fi
    mkdir -p "$PROF"
    rm -f BIN/alpha
    make alpha PGO=0 TESTS=0 OPTIMIZE="-O2 -DNDEBUG=1 -fprofile-generate=$PROF -fprofile-prefix-path=$PWD -fprofile-update=single"
else
    rm -f BIN/alpha
    make alpha TESTS=0
fi
