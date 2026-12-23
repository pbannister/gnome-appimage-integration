#!/bin/sh
#
# Guidance-pin test: this project pins a shared writing-guidance bundle in
# guidance.lock, imports it into guidance.in/ (gitignored), passes
# guidance.in/scripts/guidance-check.sh, and keeps local deviations anchored.
#
# Tier: repository state.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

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

sh "$SCRIPT_IMPORT" "$REPOSITORY_ROOT" --force --quiet \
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

# 4. A modified imported file is repaired by import, and an extra file is
#    refused by the check and removed by a forced import.
FILE_CHECKLIST="$REPOSITORY_ROOT/guidance.in/checklist/writing-checklist.md"
printf '\nlocal edit\n' >> "$FILE_CHECKLIST"
if sh "$SCRIPT_CHECK" "$REPOSITORY_ROOT" >/dev/null 2>&1; then
    fail 'guidance-check accepted a modified imported file'
fi
sh "$SCRIPT_IMPORT" "$REPOSITORY_ROOT" --quiet \
    || fail 'guidance-import did not repair the modified file'
sh "$SCRIPT_CHECK" "$REPOSITORY_ROOT" </dev/null >/dev/null \
    || fail 'guidance-check still failed after repairing the modified file'

printf 'stray\n' > "$REPOSITORY_ROOT/guidance.in/stray.txt"
if sh "$SCRIPT_CHECK" "$REPOSITORY_ROOT" >/dev/null 2>&1; then
    fail 'guidance-check accepted an unexpected file in guidance.in'
fi
sh "$SCRIPT_IMPORT" "$REPOSITORY_ROOT" --force --quiet \
    || fail 'guidance-import --force did not remove the extra file'
sh "$SCRIPT_CHECK" "$REPOSITORY_ROOT" </dev/null >/dev/null \
    || fail 'guidance-check still failed after removing the extra file'

# 5. Every local deviation anchors an imported guidance line and keeps its
#    verbatim quote current.
FILE_DEVIATIONS="$REPOSITORY_ROOT/prompts/21-guidance-deviations.md"
if [ -f "$FILE_DEVIATIONS" ]; then
    awk '
        /^## DEVIATION:/ { in_block = 1; anchor = ""; next }
        in_block && /^## / { in_block = 0; next }
        in_block && /^- anchor:/ { anchor = $0; sub(/^- anchor:[ \t]*/, "", anchor); next }
        in_block && /^- quote:/ {
            quote = $0
            sub(/^- quote:[ \t]*/, "", quote)
            if (anchor == "") { print "!\t<quote before anchor>"; exit }
            print anchor "\t" quote
            next
        }
    ' "$FILE_DEVIATIONS" > "$DIRECTORY_TEMP/deviations"
    while IFS="$(printf '\t')" read -r anchor quote; do
        [ -n "$anchor" ] || continue
        case "$anchor" in
            guidance.in/*) ;;
            *) fail "deviation anchors $anchor, which is not imported guidance" ;;
        esac
        [ -f "$REPOSITORY_ROOT/$anchor" ] \
            || fail "deviation anchors missing guidance file: $anchor"
        grep -qxF -- "$quote" "$REPOSITORY_ROOT/$anchor" \
            || fail "deviation quote is stale for $anchor"
    done < "$DIRECTORY_TEMP/deviations"
fi

echo "08-guidance-pin: ok ($version)"
exit 0
