#!/usr/bin/env bash
# Tests for bin/package-syncserver (issue #65).
#
# The relay's TLS backend loads libssl.so.3/libcrypto.so.3 per dlopen, not as
# DT_NEEDED — they never show up in an ldd closure, so the packaging script has
# to carry them into the bundle explicitly and fail loudly when it cannot
# resolve them: the artifact must run without any OpenSSL on the host.
#
# The checks run the real script against a stubbed qmake and throwaway ELF
# files (compiled here, never committed) — no Qt build is needed. Requirements:
# cc, tar with zstd, ldd; all of which the packaging script itself needs too.
set -uo pipefail
cd "$(dirname "$0")/.."
PKG=$PWD/bin/package-syncserver
ARCH=$(uname -m)

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
declare -a FAILED=()
pass=0

elf() { # <path> — a minimal real shared object so ldd has valid input
    printf 'void aion_packaging_stub(void) {}\n' | cc -x c -shared -fPIC -o "$1" -
}

# setup <dir> — fresh fixture: stub relay binary, fake Qt lib and plugin dirs
# (SQLite driver present, TLS dir empty), and a qmake stub answering the two
# queries the script asks. Cases add plugins/libs per scenario.
setup() {
    local dir=$1
    mkdir -p "$dir/build" "$dir/qtlib" "$dir/qtplugins/sqldrivers" "$dir/qtplugins/tls"
    printf 'int main(void) { return 0; }\n' | cc -x c - -o "$dir/build/aion-syncserver"
    elf "$dir/qtplugins/sqldrivers/libqsqlite.so"
    cat >"$dir/qmake" <<EOF
#!/bin/sh
case "\$2" in
    QT_INSTALL_LIBS) echo '$dir/qtlib' ;;
    QT_INSTALL_PLUGINS) echo '$dir/qtplugins' ;;
esac
EOF
    chmod +x "$dir/qmake"
}

pack() { # <dir> [VAR=value...] → sets out and status
    local dir=$1
    shift
    out=$( env QMAKE="$dir/qmake" OPENSSL_DIR= "$@" "$PKG" "$dir/build" "$dir/dist" 2>&1 )
    status=$?
}

expect() { # <name> <expected-status> [substring...] against out/status from pack
    local name=$1 want=$2 ok=0 needle
    ((status == want)) || ok=1
    shift 2
    for needle in "$@"; do [[ "$out" == *"$needle"* ]] || ok=1; done
    if ((ok)); then
        FAILED+=("$name")
        echo "FAIL: $name (exit $status, wanted $want)"
        printf '%s\n' "$out" | sed 's/^/      /'
    else
        pass=$((pass + 1))
    fi
}

bundle_tar() { # <dir> → path of the artifact that case produced
    echo "$1/dist/aion-syncserver-linux-$ARCH.tar.zst"
}

# --- an OpenSSL TLS backend drags libssl/libcrypto into the bundle -------------------
T=$TMP/with-openssl; setup "$T"
elf "$T/qtplugins/tls/libqopensslbackend.so"
elf "$T/qtlib/libssl.so.3"
elf "$T/qtlib/libcrypto.so.3"
pack "$T"
expect "bundles the dlopened OpenSSL libraries" 0
tar --zstd -tf "$(bundle_tar "$T")" | sed "s|^aion-syncserver-linux-$ARCH/||" >"$T/listing"
for f in usr/lib/libssl.so.3 usr/lib/libcrypto.so.3 usr/plugins/tls/libqopensslbackend.so; do
    grep -qx "$f" "$T/listing" || { FAILED+=("bundle is missing $f"); echo "FAIL: bundle is missing $f"; }
done
# Provenance: the copy in the bundle must be the one resolved at packaging
# time, not a leftover of some other search — byte-identical to the fake.
tar --zstd -xf "$(bundle_tar "$T")" -C "$T"
cmp -s "$T/qtlib/libssl.so.3" "$T/aion-syncserver-linux-$ARCH/usr/lib/libssl.so.3" \
    || { FAILED+=("bundled libssl is not the resolved copy"); echo "FAIL: bundled libssl is not the resolved copy"; }

# --- an unresolvable OpenSSL fails the build, no artifact ----------------------------
T=$TMP/missing-openssl; setup "$T"
elf "$T/qtplugins/tls/libqopensslbackend.so"
mkdir -p "$T/nossl"   # pinned search dir that carries neither libssl nor libcrypto
pack "$T" OPENSSL_DIR="$T/nossl"
expect "fails when OpenSSL cannot be resolved" 1 "libssl.so.3"
[[ ! -e "$(bundle_tar "$T")" ]] \
    || { FAILED+=("artifact produced despite missing OpenSSL"); echo "FAIL: artifact produced despite missing OpenSSL"; }

# --- without a TLS backend the bundle stays plain-HTTP but packages fine -------------
T=$TMP/no-tls; setup "$T"
pack "$T"
expect "plain-HTTP bundle without any TLS backend" 0 "warning"

echo
if ((${#FAILED[@]})); then
    echo "packaging.sh: ${#FAILED[@]} of $((pass + ${#FAILED[@]})) checks failed: ${FAILED[*]}"
    exit 1
fi
echo "packaging.sh: all $pass checks passed."
