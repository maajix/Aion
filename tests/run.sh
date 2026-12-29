#!/usr/bin/env bash
# Build and run every Aion test suite with one command.
#
#   tests/run.sh              # all suites
#   tests/run.sh dates        # only one suite
#                             # (regressions | notifier | dates | backup | storage | folderopener | syncserver | packaging | release | qml)
#
# Requirements: qmake6, a C++17 compiler and Qt Test; qmltestrunner for the QML
# suite (both ship in qt6-base-dev / qt6-declarative-dev-tools on Debian/Ubuntu
# and in qt6-base / qt6-declarative on Arch). Set QMAKE to pick a specific qmake.
set -uo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD

QMAKE=${QMAKE:-}
if [[ -z "$QMAKE" ]]; then
    for candidate in qmake6 qmake; do
        if command -v "$candidate" >/dev/null 2>&1; then QMAKE=$candidate; break; fi
    done
fi
if [[ -z "$QMAKE" ]]; then
    echo "error: qmake6 not found; install Qt 6 development tools (qt6-base-dev)" >&2
    exit 1
fi

BUILD=${BUILD_DIR:-$ROOT/build-tests}
mkdir -p "$BUILD"

# Run headless when there is no display server, so CI and agents work out of the box.
if [[ -z "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]]; then
    export QT_QPA_PLATFORM=${QT_QPA_PLATFORM:-offscreen}
fi

JOBS=${JOBS:-$( (nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4) )}
FILTER=${1:-all}
declare -a FAILED=()

run_qtest_suite() { # <name> <project.pro> <binary>
    local name=$1 project=$2 binary=$3
    local dir="$BUILD/$name"
    echo "==> ${name}: building ${project}"
    mkdir -p "$dir"
    if ! (cd "$dir" && "$QMAKE" "$ROOT/$project" >/dev/null && make -j"$JOBS" >"$dir/build.log" 2>&1); then
        echo "    build failed, see $dir/build.log"
        tail -n 20 "$dir/build.log" | sed 's/^/    /'
        FAILED+=("$name (build)")
        return
    fi
    echo "==> ${name}: running"
    if ! (cd "$dir" && "./$binary" 2>&1 | tee "$dir/run.log"); then FAILED+=("$name"); fi
}

if [[ "$FILTER" == all || "$FILTER" == regressions ]]; then
    run_qtest_suite regressions tests/regressions.pro aion-regressions
fi

# Issue #88: its own binary, started without DBUS_SESSION_BUS_ADDRESS. Qt caches
# one session-bus connection per process, so this cannot live in the shared suite.
if [[ "$FILTER" == all || "$FILTER" == notifier ]]; then
    run_qtest_suite notifier tests/notifier.pro aion-notifier
fi

if [[ "$FILTER" == all || "$FILTER" == dates ]]; then
    run_qtest_suite dates tests/dates.pro aion-dates
fi

if [[ "$FILTER" == all || "$FILTER" == backup ]]; then
    run_qtest_suite backup tests/backup.pro aion-backup
fi

if [[ "$FILTER" == all || "$FILTER" == storage ]]; then
    run_qtest_suite storage tests/storage.pro aion-storage
fi

if [[ "$FILTER" == all || "$FILTER" == folderopener ]]; then
    run_qtest_suite folderopener tests/folderopener.pro aion-folderopener
fi

if [[ "$FILTER" == all || "$FILTER" == syncserver ]]; then
    run_qtest_suite syncserver tests/syncserver.pro aion-syncserver-tests
fi

if [[ "$FILTER" == all || "$FILTER" == packaging ]]; then
    echo "==> packaging: running tests/packaging.sh"
    if ! { bash tests/packaging.sh 2>&1 | tee "$BUILD/packaging-run.log"; }; then FAILED+=("packaging"); fi
fi

if [[ "$FILTER" == all || "$FILTER" == release ]]; then
    echo "==> release: running tests/release.sh"
    if ! { bash tests/release.sh 2>&1 | tee "$BUILD/release-run.log"; }; then FAILED+=("release"); fi
fi

if [[ "$FILTER" == all || "$FILTER" == qml ]]; then
    echo "==> qml: running tests/qmltests"
    QMLTEST=${QMLTESTRUNNER:-}
    if [[ -z "$QMLTEST" ]]; then
        for candidate in \
            "$( "$QMAKE" -query QT_HOST_BINS 2>/dev/null )/qmltestrunner" \
            "$( "$QMAKE" -query QT_HOST_LIBEXECS 2>/dev/null )/qmltestrunner" \
            "$( "$QMAKE" -query QT_INSTALL_BINS 2>/dev/null )/qmltestrunner"; do
            if [[ -x "$candidate" ]]; then QMLTEST=$candidate; break; fi
        done
    fi
    if [[ -z "$QMLTEST" ]] && command -v qmltestrunner >/dev/null 2>&1; then
        QMLTEST=qmltestrunner
    fi
    if [[ -z "$QMLTEST" ]]; then
        echo "    error: qmltestrunner not found (qt6-declarative-dev-tools); skipping QML suite" >&2
        FAILED+=("qml (qmltestrunner missing)")
    # src is an import path so the components under test can resolve the aion
    # module (Theme/Motion singletons) that they load through their own imports.
    elif ! { "$QMLTEST" -input tests/qmltests -import "$ROOT/src" 2>&1 | tee "$BUILD/qml-run.log"; }; then
        FAILED+=("qml")
    fi
fi

echo
if ((${#FAILED[@]})); then
    echo "FAILED suites: ${FAILED[*]}"
    exit 1
fi
echo "All test suites passed."
