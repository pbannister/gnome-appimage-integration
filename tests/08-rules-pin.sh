#!/bin/sh
#
# Rules-pin test: this project pins a shared-rules bundle in rules.lock, imports
# it into common.in/ (gitignored), and passes common.in/scripts/rules-check.sh.
#
# Tier: repository state.
set -eu

DIRECTORY_SCRIPT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPOSITORY_ROOT=$(CDPATH= cd -- "$DIRECTORY_SCRIPT/.." && pwd)

fail() {
    echo "08-rules-pin: $1" >&2
    exit 1
}

FILE_LOCK="$REPOSITORY_ROOT/rules.lock"
SCRIPT_IMPORT="$REPOSITORY_ROOT/scripts/rules-import.sh"
SCRIPT_CHECK="$REPOSITORY_ROOT/common.in/scripts/rules-check.sh"

# 1. The pin and the importer exist, and importing populates the gate.
[ -f "$FILE_LOCK" ] || fail 'no rules.lock: this project does not pin a shared-rules bundle'
[ -f "$SCRIPT_IMPORT" ] || fail 'no scripts/rules-import.sh: cannot import the pinned bundle'

sh "$SCRIPT_IMPORT" "$REPOSITORY_ROOT" --quiet \
    || fail 'scripts/rules-import.sh failed'
[ -f "$SCRIPT_CHECK" ] || fail 'no common.in/scripts/rules-check.sh after import'

# 2. The pin is a version of the shape 00-project-rules issues (<date>.<counter>),
#    with bundle and manifest SHA-256 digests.
version=$(sed -n 's/^version = //p' "$FILE_LOCK" | head -n 1 | tr -d '[:space:]')
[ -n "$version" ] || fail 'rules.lock declares no version'
printf '%s\n' "$version" | grep -Eq '^[0-9]{4}-[0-9]{2}-[0-9]{2}\.[1-9][0-9]*$' \
    || fail "rules.lock version is not <date>.<counter>: $version"

# 3. The gate agrees, and confirms the version it checked.
output=$(sh "$SCRIPT_CHECK" "$REPOSITORY_ROOT" </dev/null) \
    || fail "rules-check failed: $output"
printf '%s\n' "$output" | grep -qF "ok (v$version" \
    || fail "rules-check did not confirm v$version: $output"

echo "08-rules-pin: ok ($version)"
exit 0
