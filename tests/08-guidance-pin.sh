#!/bin/sh
#
# Guidance-pin test: this project pins a shared writing-guidance bundle in
# guidance.lock, imports it into guidance.in/ (gitignored), and passes
# guidance.in/scripts/guidance-check.sh.
#
# Tier: repository state.
set -eu

DIRECTORY_SCRIPT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPOSITORY_ROOT=$(CDPATH= cd -- "$DIRECTORY_SCRIPT/.." && pwd)

fail() {
    echo "08-guidance-pin: $1" >&2
    exit 1
}

FILE_LOCK="$REPOSITORY_ROOT/guidance.lock"
SCRIPT_IMPORT="$REPOSITORY_ROOT/scripts/guidance-import.sh"
SCRIPT_CHECK="$REPOSITORY_ROOT/guidance.in/scripts/guidance-check.sh"

# 1. The pin and the importer exist, and importing populates the gate.
[ -f "$FILE_LOCK" ] || fail 'no guidance.lock: this project does not pin shared writing guidance'
[ -f "$SCRIPT_IMPORT" ] || fail 'no scripts/guidance-import.sh: cannot import the pinned bundle'

sh "$SCRIPT_IMPORT" "$REPOSITORY_ROOT" --quiet \
    || fail 'scripts/guidance-import.sh failed'
[ -f "$SCRIPT_CHECK" ] || fail 'no guidance.in/scripts/guidance-check.sh after import'

# 2. The pin is a version of the shape 00-guidance-writing issues
#    (<date>.<counter>), with bundle and manifest SHA-256 digests.
version=$(sed -n 's/^version = //p' "$FILE_LOCK" | head -n 1 | tr -d '[:space:]')
[ -n "$version" ] || fail 'guidance.lock declares no version'
printf '%s\n' "$version" | grep -Eq '^[0-9]{4}-[0-9]{2}-[0-9]{2}\.[1-9][0-9]*$' \
    || fail "guidance.lock version is not <date>.<counter>: $version"

# 3. The gate agrees, and confirms the version it checked.
output=$(sh "$SCRIPT_CHECK" "$REPOSITORY_ROOT" </dev/null) \
    || fail "guidance-check failed: $output"
printf '%s\n' "$output" | grep -qF "ok (v$version" \
    || fail "guidance-check did not confirm v$version: $output"

echo "08-guidance-pin: ok ($version)"
exit 0
