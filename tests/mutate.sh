#!/usr/bin/env bash
# Run Mull mutation testing over src/planner.cpp using the dates and backup
# suites (aggregated through one SQLite report; see tests/mutate.sh below).
#
#   tests/mutate.sh                 # build instrumented + run all mutants
#   THRESHOLD=70 tests/mutate.sh    # fail below a 70% mutation score
#
# Requirements: clang whose version matches the Mull IR frontend plugin, and
# mull-runner. On Debian/Ubuntu install the "mull" and "mull-<N>" packages, or
# download both .deb files from https://github.com/mull-project/mull/releases
# and extract them without root (see docs/testing.md). Point the script at a
# local extraction with:
#
#   MULL_DIR=/path/to/extracted/mull tests/mutate.sh
#
# Individual overrides: MULL_CLANG (C++ compiler driver), MULL_PLUGIN,
# MULL_RUNNER. The mutation score threshold defaults to THRESHOLD or 35; the
# current measured score is documented in docs/testing.md.
set -uo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD

MULL_DIR=${MULL_DIR:-}
if [[ -n "$MULL_DIR" && -d "$MULL_DIR/usr/lib/aarch64-linux-gnu" ]]; then
    export LD_LIBRARY_PATH="$MULL_DIR/usr/lib/aarch64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi

BUILD=${BUILD_DIR:-$ROOT/build-tests}/mutation
REPORT=${REPORT_DIR:-$BUILD/report}
THRESHOLD=${THRESHOLD:-35}
JOBS=${JOBS:-$( (nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4) )}

find_first() { # <name> [versioned]
    local name=$1 extra=${2:-} candidates=()
    [[ -n "$MULL_DIR" ]] && candidates+=("$MULL_DIR/usr/bin/$name" "$MULL_DIR/usr/lib/$name" "$MULL_DIR/$name")
    if [[ -n "$extra" ]]; then
        [[ -n "$MULL_DIR" ]] && for v in $(seq 24 -1 15); do candidates+=("$MULL_DIR/usr/bin/${name}-${v}" "$MULL_DIR/usr/lib/${name}-${v}"); done
        for v in $(seq 24 -1 15); do
            candidates+=("/usr/bin/${name}-${v}" "/usr/lib/${name}-${v}" "/usr/lib/llvm-${v}/bin/${name}")
        done
    fi
    candidates+=("/usr/bin/$name" "/usr/lib/$name")
    local c
    for c in "${candidates[@]}"; do [[ -x "$c" || -f "$c" ]] && { echo "$c"; return; }; done
}

CC=${MULL_CLANG:-$(find_first clang++ 1)}
PLUGIN=${MULL_PLUGIN:-$(find_first mull-ir-frontend 1)}
if [[ -z "$CC" || -z "$PLUGIN" ]]; then
    echo "error: need clang++ and a matching mull-ir-frontend plugin." >&2
    echo "Install the Mull .deb packages or set MULL_DIR (see docs/testing.md)." >&2
    exit 1
fi
mkdir -p "$BUILD"
WRAPPER="$BUILD/clang-mull.sh"
printf '#!/bin/sh\nexec %q -fpass-plugin=%q "$@"\n' "$CC" "$PLUGIN" >"$WRAPPER"
chmod +x "$WRAPPER"

RUNNER=${MULL_RUNNER:-$(find_first mull-runner 1)}
if [[ -z "$RUNNER" ]]; then echo "error: mull-runner not found (see docs/testing.md)" >&2; exit 1; fi
REPORTER_TOOL=${MULL_REPORTER:-$(find_first mull-reporter 1)}
if [[ -z "$REPORTER_TOOL" ]]; then echo "error: mull-reporter not found (see docs/testing.md)" >&2; exit 1; fi

QMAKE=${QMAKE:-}
if [[ -z "$QMAKE" ]]; then
    for candidate in qmake6 qmake; do
        if command -v "$candidate" >/dev/null 2>&1; then QMAKE=$candidate; break; fi
    done
fi
[[ -z "$QMAKE" ]] && { echo "error: qmake6 not found" >&2; exit 1; }

if [[ -z "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]]; then
    export QT_QPA_PLATFORM=${QT_QPA_PLATFORM:-offscreen}
fi

export MULL_CONFIG=$ROOT/mull.yml

echo "==> building instrumented test suites for mutation"
mkdir -p "$BUILD" "$REPORT"
for SUITE in dates backup; do
    (cd "$BUILD" && mkdir -p "$SUITE" && cd "$SUITE" \
        && "$QMAKE" "$ROOT/tests/$SUITE.pro" \
            QMAKE_CXX="$WRAPPER" "QMAKE_CXXFLAGS+=-g -grecord-command-line" >/dev/null \
        && make -j"$JOBS" >build.log 2>&1) || {
        echo "    build failed, see $BUILD/$SUITE/build.log"; tail -n 20 "$BUILD/$SUITE/build.log" | sed 's/^/    /'; exit 1; }
done

# Mull re-runs the test binaries with one mutation active at a time; it needs to
# resolve the Qt libraries the same way the plain build does.
LD_PATHS=()
for dir in ${LD_LIBRARY_PATH//:/ }; do [[ -d "$dir" ]] && LD_PATHS+=(--ld-search-path "$dir"); done

# mull-runner takes exactly one test program per invocation, so each suite is
# run separately and both write into one SQLite report; mull-reporter then
# aggregates them (a mutant survives only if no suite kills it) and applies
# the score threshold. See https://mull-project.com/guides/multiple-test-targets/
echo "==> running mull-runner per suite (aggregated threshold: ${THRESHOLD}%)"
rm -f "$REPORT/aion.sqlite" "$BUILD/aion.sqlite"   # never aggregate into a stale database
for SUITE in dates backup; do
    (cd "$BUILD" && "$RUNNER" \
        --reporters SQLite --report-dir "$REPORT" --report-name aion \
        --allow-surviving \
        "${LD_PATHS[@]}" \
        "./$SUITE/aion-$SUITE") || { echo "mull-runner failed for $SUITE"; exit 1; }
done

DB=$REPORT/aion.sqlite
[[ -f "$DB" ]] || DB=$BUILD/aion.sqlite   # older mull versions ignore --report-dir for SQLite
echo "==> aggregating mutation results (threshold: ${THRESHOLD}%)"
(cd "$BUILD" && "$REPORTER_TOOL" \
    --reporters IDE --report-dir "$REPORT" \
    --mutation-score-threshold "$THRESHOLD" \
    "$DB")
STATUS=$?

echo "Report: $REPORT"
exit $STATUS
