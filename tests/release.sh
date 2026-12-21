#!/usr/bin/env bash
# Tests for bin/release: version schema acceptance, pkgver mapping and the guard checks.
# The script under test runs against throwaway git repositories in a temp dir; nothing is
# pushed and no real repository or tag is ever touched.
set -uo pipefail
cd "$(dirname "$0")/.."
RELEASE=$PWD/bin/release

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
declare -a FAILED=()
pass=0

# setup_repo <dir>: main with VERSION 0.1.4, pkgbuild/PKGBUILD and tag v0.1.4;
# experimental one commit ahead of main. src/changelog.json carries an entry for every
# version the checks below release, so the notes guard (issue #92) passes unless a test
# deliberately removes it.
setup_repo() {
    local dir=$1
    mkdir -p "$dir/bin" "$dir/pkgbuild" "$dir/src"
    git init -q -b main "$dir"
    git -C "$dir" config user.email release-tests@example.invalid
    git -C "$dir" config user.name "Release Tests"
    git -C "$dir" config commit.gpgsign false
    git -C "$dir" config tag.gpgsign false
    cp "$RELEASE" "$dir/bin/release"
    printf '0.1.4\n' >"$dir/VERSION"
    printf 'pkgver=0.1.4\npkgrel=3\n' >"$dir/pkgbuild/PKGBUILD"
    cat >"$dir/src/changelog.json" <<'JSON'
{
  "releases": [
    { "version": "0.3.0", "date": "2026-01-01", "prerelease": false,
      "items": { "de": ["Hinweis"], "en": ["Note"] } },
    { "version": "0.3.0-experimental.4", "date": "2025-12-01", "prerelease": true,
      "items": { "de": ["Hinweis"], "en": ["Note"] } },
    { "version": "0.2.0", "date": "2025-11-01", "prerelease": false,
      "items": { "de": ["Hinweis"], "en": ["Note"] } },
    { "version": "0.2.0-rc1", "date": "2025-10-01", "prerelease": true,
      "items": { "de": ["Hinweis"], "en": ["Note"] } },
    { "version": "0.1.7-rc1", "date": "2025-09-01", "prerelease": true,
      "items": { "de": ["Hinweis"], "en": ["Note"] } },
    { "version": "0.1.6-experimental.3", "date": "2025-08-01", "prerelease": true,
      "items": { "de": ["Hinweis"], "en": ["Note"] } },
    { "version": "0.1.6-rc1", "date": "2025-07-01", "prerelease": true,
      "items": { "de": ["Hinweis"], "en": ["Note"] } },
    { "version": "0.1.5", "date": "2025-06-01", "prerelease": false,
      "items": { "de": ["Hinweis"], "en": ["Note"] } },
    { "version": "0.1.4", "date": "2025-05-01", "prerelease": false,
      "items": { "de": ["Hinweis"], "en": ["Note"] } }
  ]
}
JSON
    git -C "$dir" add -A && git -C "$dir" commit -q -m "seed main" && git -C "$dir" tag v0.1.4
    git -C "$dir" checkout -q -b experimental
    printf '0.1.5-experimental.1\n' >"$dir/VERSION"
    git -C "$dir" add VERSION && git -C "$dir" commit -q -m "bump experimental"
}

run_release() { # <dir> [args...] -> sets out and status
    local dir=$1
    shift
    out=$( (cd "$dir" && ./bin/release "$@") 2>&1 )
    status=$?
}

expect() { # <name> <expected-status> [substring...] against out/status from run_release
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

# --- rc schema is accepted from experimental ----------------------------------------
T=$TMP/rc-dry; setup_repo "$T"
run_release "$T" --dry-run 0.1.6-rc1
expect "rc dry run" 0 "pkgver  -> 0.1.6rc1 (pkgrel=1)" "tag     -> v0.1.6-rc1 on experimental" "dry run: nothing changed"
[[ $(cat "$T/VERSION") == "0.1.5-experimental.1" && -z $(git -C "$T" tag --list 'v0.1.6*') ]] \
    || FAILED+=("rc dry run changes nothing")

# --- the old experimental schema keeps working --------------------------------------
run_release "$T" --dry-run 0.1.6-experimental.3
expect "experimental dry run" 0 "pkgver  -> 0.1.6rc3 (pkgrel=1)" "tag     -> v0.1.6-experimental.3 on experimental"

# --- stable schema still releases from main ------------------------------------------
T=$TMP/stable-dry; setup_repo "$T"
git -C "$T" checkout -q main
run_release "$T" --dry-run 0.1.5
expect "stable dry run" 0 "pkgver  -> 0.1.5 (pkgrel=1)" "tag     -> v0.1.5 on main"

# --- wrong branch for the schema ------------------------------------------------------
git -C "$T" checkout -q experimental
run_release "$T" --dry-run 0.1.6
expect "stable version rejected from experimental" 1 "must be released from 'main'"
git -C "$T" checkout -q main
run_release "$T" --dry-run 0.1.6-rc1
expect "rc version rejected from main" 1 "must be released from 'experimental'"

# --- malformed versions are rejected --------------------------------------------------
for bad in 0.1.6-RC1 0.1.6-rc0 0.1.6-rc1.2 0.1.6-rc 0.1.6-rc01 v0.1.6-rc1 0.6-rc1 0.1.6- \
           0.1.6-experimental.0 0.1.6-experimental.rc banana 0.1.5.1; do
    run_release "$T" --dry-run "$bad"
    expect "rejects $bad" 2 "invalid version: $bad"
done

# --- rc must be newer than the newest stable tag --------------------------------------
T=$TMP/rc-stable; setup_repo "$T"
git -C "$T" tag v0.1.6
run_release "$T" --dry-run 0.1.6-rc1
expect "rc of current stable rejected" 1 "newer than stable 0.1.6"
run_release "$T" --dry-run 0.1.7-rc1
expect "rc above current stable accepted" 0 "pkgver  -> 0.1.7rc1 (pkgrel=1)"

# --- existing guards keep firing for rc releases --------------------------------------
T=$TMP/rc-dirty; setup_repo "$T"
printf 'dirt\n' >"$T/dirty.txt"
run_release "$T" --dry-run 0.1.6-rc1
expect "dirty tree rejected" 1 "working tree is not clean"

T=$TMP/rc-tagged; setup_repo "$T"
git -C "$T" tag v0.1.7-rc1
run_release "$T" --dry-run 0.1.7-rc1
expect "existing rc tag rejected" 1 "tag v0.1.7-rc1 already exists"

# --- a real rc release writes VERSION, PKGBUILD and an annotated tag ------------------
T=$TMP/rc-real; setup_repo "$T"
run_release "$T" 0.1.6-rc1
expect "real rc release" 0 "created v0.1.6-rc1"
[[ $(cat "$T/VERSION") == "0.1.6-rc1" ]] || FAILED+=("real rc release VERSION content")
grep -qx 'pkgver=0.1.6rc1' "$T/pkgbuild/PKGBUILD" || FAILED+=("real rc release pkgver")
grep -qx 'pkgrel=1' "$T/pkgbuild/PKGBUILD" || FAILED+=("real rc release pkgrel")
[[ $(git -C "$T" tag --points-at HEAD) == "v0.1.6-rc1" ]] || FAILED+=("real rc release tag points at HEAD")
[[ $(git -C "$T" cat-file -t v0.1.6-rc1) == "tag" ]] || FAILED+=("real rc release tag is annotated")
[[ $(git -C "$T" log -1 --format=%s) == "CHORE: release v0.1.6-rc1" ]] || FAILED+=("real rc release commit message")
[[ -z $(git -C "$T" status --porcelain) ]] || FAILED+=("real rc release clean tree")

# --- stable releases must not be older than an existing rc base ------------------------
T=$TMP/rc-preview; setup_repo "$T"
run_release "$T" 0.2.0-rc1
git -C "$T" checkout -q main
run_release "$T" --dry-run 0.1.9
expect "stable below rc preview rejected" 1 "at least 0.2.0"
run_release "$T" --dry-run 0.2.0
expect "stable matching rc preview accepted" 0 "pkgver  -> 0.2.0 (pkgrel=1)"

# --- the same guard for the old experimental schema keeps working ----------------------
T=$TMP/exp-preview; setup_repo "$T"
run_release "$T" 0.3.0-experimental.4
git -C "$T" checkout -q main
run_release "$T" --dry-run 0.2.9
expect "stable below experimental preview rejected" 1 "at least 0.3.0"
run_release "$T" --dry-run 0.3.0
expect "stable matching experimental preview accepted" 0 "pkgver  -> 0.3.0 (pkgrel=1)"

# --- a release without a changelog entry is rejected (issue #92) -----------------------
T=$TMP/rc-no-notes; setup_repo "$T"
cat >"$T/src/changelog.json" <<'JSON'
{ "releases": [ { "version": "0.1.4", "date": "2025-05-01", "prerelease": false,
  "items": { "de": ["Hinweis"], "en": ["Note"] } } ] }
JSON
git -C "$T" commit -qam "drop future notes"
run_release "$T" --dry-run 0.1.6-rc1
expect "rc without a changelog entry rejected" 1 "no entry for 0.1.6-rc1"

# --- the same guard covers stable releases from main ------------------------------------
git -C "$T" checkout -q main   # main still carries the full seed — drop it here too
cat >"$T/src/changelog.json" <<'JSON'
{ "releases": [ { "version": "0.1.4", "date": "2025-05-01", "prerelease": false,
  "items": { "de": ["Hinweis"], "en": ["Note"] } } ] }
JSON
git -C "$T" commit -qam "drop future notes (main)"
run_release "$T" --dry-run 0.1.5
expect "stable without a changelog entry rejected" 1 "no entry for 0.1.5"

# --- a missing file is an error, not a silent pass ---------------------------------------
rm -rf "$T/src"
git -C "$T" commit -qam "drop changelog"
run_release "$T" --dry-run 0.1.5
expect "missing src/changelog.json rejected" 1 "src/changelog.json is missing"

# --- entries must match exactly: prerelease notes do not cover the stable release -------
T=$TMP/rc-prefix-only; setup_repo "$T"   # has 0.1.6-rc1 and 0.1.6-experimental.3, no plain 0.1.6
git -C "$T" checkout -q main
run_release "$T" --dry-run 0.1.6
expect "prerelease entries do not cover stable" 1 "no entry for 0.1.6"

echo
if ((${#FAILED[@]})); then
    echo "release.sh: ${#FAILED[@]} of $((pass + ${#FAILED[@]})) checks failed: ${FAILED[*]}"
    exit 1
fi
echo "release.sh: all $pass checks passed."
