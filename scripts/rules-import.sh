#!/bin/sh
#
# rules-import.sh: import the versioned shared-rules bundle pinned in rules.lock
# into common.in/ (a non-version-controlled directory).
#
# Usage: rules-import.sh [PROJECT_DIR] [--force] [--quiet]
#
# Environment overrides:
#   RULES_BUNDLE     use this local .tar.gz file instead of searching or fetching
#   RULES_CACHE_DIR  host cache directory (default: ${XDG_CACHE_HOME:-$HOME/.cache}/project-rules)
#   RULES_STORE_DIR  local bundle store (default: <project>/../00-project-rules/bundles.out)
#   RULES_URL        base URL holding <asset> (default: GitHub release v<version> of repository)
#
# Verifies both the archive SHA-256 and MANIFEST.sha256 against rules.lock before
# replacing common.in/. Never reads standard input; fails closed.
set -eu
LC_ALL=C
export LC_ALL

usage() {
    echo 'usage: rules-import.sh [PROJECT_DIR] [--force] [--quiet]' >&2
    exit 2
}

fail() {
    echo "rules-import: $1" >&2
    exit 1
}

project_arg=''
force=0
quiet=0
for arg in "$@"; do
    case "$arg" in
        --force) force=1 ;;
        --quiet) quiet=1 ;;
        -h|--help) usage ;;
        -*) usage ;;
        *)
            [ -z "$project_arg" ] || usage
            project_arg=$arg
            ;;
    esac
done

DIRECTORY_SCRIPT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH= cd -- "${project_arg:-"$DIRECTORY_SCRIPT/.."}" && pwd)
FILE_LOCK="$PROJECT_ROOT/rules.lock"
DIRECTORY_RULES="$PROJECT_ROOT/common.in"

[ -f "$FILE_LOCK" ] || fail "no rules.lock in $PROJECT_ROOT"

if command -v sha256sum >/dev/null 2>&1; then
    hash_file() { sha256sum -- "$1" | cut -d' ' -f1; }
elif command -v shasum >/dev/null 2>&1; then
    hash_file() { shasum -a 256 -- "$1" | cut -d' ' -f1; }
else
    fail 'no sha256sum or shasum on PATH'
fi

for tool_name in tar gzip; do
    command -v "$tool_name" >/dev/null 2>&1 || fail "missing required tool: $tool_name"
done

version=$(sed -n 's/^version = //p' "$FILE_LOCK" | head -n 1 | tr -d '[:space:]')
repository=$(sed -n 's/^repository = //p' "$FILE_LOCK" | head -n 1 | tr -d '[:space:]')
asset=$(sed -n 's/^asset = //p' "$FILE_LOCK" | head -n 1 | tr -d '[:space:]')
sha256_expected=$(sed -n 's/^sha256 = //p' "$FILE_LOCK" | head -n 1 | tr -d '[:space:]')
manifest_expected=$(sed -n 's/^manifest_sha256 = //p' "$FILE_LOCK" | head -n 1 | tr -d '[:space:]')

[ -n "$version" ] || fail 'rules.lock declares no version'
[ -n "$repository" ] || repository='pbannister/00-project-rules'
[ -n "$asset" ] || asset="project-rules-v$version.tar.gz"
case "$asset" in
    /*|*..*|*/*) fail "rules.lock contains an unsafe asset name: $asset" ;;
esac
printf '%s\n' "$sha256_expected" | grep -Eq '^[0-9a-f]{64}$' \
    || fail 'rules.lock declares no valid 64-hex sha256 (convert legacy locks with tools/rules-pin.sh --convert)'
printf '%s\n' "$manifest_expected" | grep -Eq '^[0-9a-f]{64}$' \
    || fail 'rules.lock declares no valid 64-hex manifest_sha256'

# Fast path: common.in/ is already unpacked at the locked bundle and manifest,
# and every file listed in MANIFEST.sha256 is present on disk with its digest.
is_current() {
    [ -f "$DIRECTORY_RULES/VERSION" ] || return 1
    [ "$(tr -d '[:space:]' < "$DIRECTORY_RULES/VERSION")" = "$version" ] || return 1
    [ -f "$DIRECTORY_RULES/.bundle-sha256" ] || return 1
    [ "$(tr -d '[:space:]' < "$DIRECTORY_RULES/.bundle-sha256")" = "$sha256_expected" ] || return 1
    [ -f "$DIRECTORY_RULES/MANIFEST.sha256" ] || return 1
    [ "$(hash_file "$DIRECTORY_RULES/MANIFEST.sha256")" = "$manifest_expected" ] || return 1
    listed_count=0
    while read -r digest rel; do
        [ -n "$rel" ] || continue
        [ -f "$DIRECTORY_RULES/$rel" ] || return 1
        [ "$(hash_file "$DIRECTORY_RULES/$rel")" = "$digest" ] || return 1
        listed_count=$((listed_count + 1))
    done < "$DIRECTORY_RULES/MANIFEST.sha256"
    actual_count=$(find "$DIRECTORY_RULES" \( -type f -o -type l \) \
        ! -name .gitkeep ! -name VERSION ! -name .bundle-sha256 \
        ! -name MANIFEST.sha256 | wc -l | tr -d ' ')
    [ "$listed_count" -eq "$actual_count" ] || return 1
    if ! (
        cd "$DIRECTORY_RULES" || exit 1
        find . -mindepth 1 -type d | while IFS= read -r directory; do
            rel_dir=${directory#./}
            if ! awk -v prefix="  $rel_dir/" \
                'index($0, prefix) > 0 { found = 1 } END { exit found ? 0 : 1 }' \
                MANIFEST.sha256; then
                exit 1
            fi
        done
    ); then
        return 1
    fi
    return 0
}

if [ "$force" -eq 0 ] && is_current; then
    [ "$quiet" -eq 1 ] || echo "rules-import: current (v$version)"
    exit 0
fi

fetch_url() {
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL --proto =https,http --proto-redir =https,http "$1" -o "$2"
    elif command -v wget >/dev/null 2>&1; then
        wget -q -O "$2" "$1"
    else
        fail 'neither curl nor wget is available to download the rules bundle'
    fi
}

DIRECTORY_TEMP=$(mktemp -d)
trap 'rm -rf "$DIRECTORY_TEMP"' EXIT HUP INT TERM

DIRECTORY_CACHE=${RULES_CACHE_DIR:-"${XDG_CACHE_HOME:-$HOME/.cache}/project-rules"}
DIRECTORY_STORE=${RULES_STORE_DIR:-"$PROJECT_ROOT/../00-project-rules/bundles.out"}
FILE_BUNDLE=''
source_label=''

if [ -n "${RULES_BUNDLE:-}" ]; then
    [ -f "$RULES_BUNDLE" ] || fail "RULES_BUNDLE does not exist: $RULES_BUNDLE"
    actual_digest=$(hash_file "$RULES_BUNDLE")
    [ "$actual_digest" = "$sha256_expected" ] \
        || fail "RULES_BUNDLE digest mismatch: expected $sha256_expected, got $actual_digest"
    FILE_BUNDLE=$RULES_BUNDLE
    source_label='RULES_BUNDLE'
elif [ -f "$DIRECTORY_CACHE/$asset" ] && [ "$(hash_file "$DIRECTORY_CACHE/$asset")" = "$sha256_expected" ]; then
    FILE_BUNDLE="$DIRECTORY_CACHE/$asset"
    source_label='cache'
elif [ -f "$DIRECTORY_STORE/v$version/$asset" ] && [ "$(hash_file "$DIRECTORY_STORE/v$version/$asset")" = "$sha256_expected" ]; then
    FILE_BUNDLE="$DIRECTORY_STORE/v$version/$asset"
    source_label='local-store'
else
    base_url=${RULES_URL:-"https://github.com/$repository/releases/download/v$version"}
    FILE_DOWNLOAD="$DIRECTORY_TEMP/$asset"
    fetch_url "$base_url/$asset" "$FILE_DOWNLOAD" \
        || fail "could not fetch $base_url/$asset (check network, RULES_CACHE_DIR, or RULES_STORE_DIR)"
    actual_digest=$(hash_file "$FILE_DOWNLOAD")
    [ "$actual_digest" = "$sha256_expected" ] \
        || fail "downloaded bundle digest mismatch: expected $sha256_expected, got $actual_digest"
    FILE_BUNDLE="$FILE_DOWNLOAD"
    source_label="$base_url"
fi

# Populate the host cache when writable; inside a read-only home sandbox this
# silently skips without failing the import.
if [ "$source_label" != 'cache' ]; then
    if mkdir -p "$DIRECTORY_CACHE" 2>/dev/null && [ -w "$DIRECTORY_CACHE" ]; then
        cp "$FILE_BUNDLE" "$DIRECTORY_CACHE/$asset.tmp.$$" 2>/dev/null \
            && mv -f "$DIRECTORY_CACHE/$asset.tmp.$$" "$DIRECTORY_CACHE/$asset" 2>/dev/null \
            || rm -f "$DIRECTORY_CACHE/$asset.tmp.$$" 2>/dev/null || true
    fi
fi

DIRECTORY_UNPACK="$DIRECTORY_TEMP/unpacked"
mkdir -p "$DIRECTORY_UNPACK"
members_bundle=$(tar -tzf "$FILE_BUNDLE") || fail 'cannot list the bundle archive'
if printf '%s\n' "$members_bundle" | grep -Eq '(^|/)\.\.(/|$)|^/'; then
    fail 'the bundle archive contains an unsafe path'
fi
verbose_members=$(tar -tvzf "$FILE_BUNDLE") || fail 'cannot list the bundle archive'
if printf '%s\n' "$verbose_members" \
    | awk '$1 !~ /^[-d]/ { found = 1 } END { exit found ? 0 : 1 }'; then
    fail 'the bundle archive contains an unsafe member type'
fi
tar -xzf "$FILE_BUNDLE" -C "$DIRECTORY_UNPACK"

[ -f "$DIRECTORY_UNPACK/VERSION" ] || fail 'bundle archive has no VERSION file'
[ "$(tr -d '[:space:]' < "$DIRECTORY_UNPACK/VERSION")" = "$version" ] \
    || fail 'bundle archive VERSION does not match rules.lock'
[ -f "$DIRECTORY_UNPACK/MANIFEST.sha256" ] || fail 'bundle archive has no MANIFEST.sha256'
[ "$(hash_file "$DIRECTORY_UNPACK/MANIFEST.sha256")" = "$manifest_expected" ] \
    || fail 'bundle archive MANIFEST.sha256 does not match rules.lock manifest_sha256'

while read -r expected_entry rel_entry; do
    [ -n "$rel_entry" ] || continue
    case "$rel_entry" in
        /*|*..*|'') fail "bundle MANIFEST.sha256 contains an unsafe path: $rel_entry" ;;
    esac
    [ -f "$DIRECTORY_UNPACK/$rel_entry" ] || fail "bundle is missing declared file: $rel_entry"
    [ "$(hash_file "$DIRECTORY_UNPACK/$rel_entry")" = "$expected_entry" ] \
        || fail "bundle file digest mismatch: $rel_entry"
done < "$DIRECTORY_UNPACK/MANIFEST.sha256"

mkdir -p "$DIRECTORY_RULES"
for existing in "$DIRECTORY_RULES"/* "$DIRECTORY_RULES"/.[!.]* "$DIRECTORY_RULES"/..?*; do
    [ -e "$existing" ] || continue
    [ "$(basename -- "$existing")" = '.gitkeep' ] && continue
    rm -rf "$existing"
done

cp -R "$DIRECTORY_UNPACK/." "$DIRECTORY_RULES/"
printf '%s\n' "$sha256_expected" > "$DIRECTORY_RULES/.bundle-sha256"
[ -f "$DIRECTORY_RULES/.gitkeep" ] || : > "$DIRECTORY_RULES/.gitkeep"

[ "$quiet" -eq 1 ] || echo "rules-import: imported v$version into $DIRECTORY_RULES ($source_label)"
exit 0
