#!/bin/sh
#
# tests-run.sh: import the pinned shared-rules bundle when needed, then run
# every test in tests/ and common.in/tests/ in lexical order by basename and
# report a summary.
# Invoked by `npm test`, which the top-level Makefile calls via `make test`.
#
# Every test runs even when an earlier one fails, so one failure cannot mask
# the others; the runner exits nonzero when any test failed.
#
# Every run mirrors its transcript into a timestamped log file:
#   logs/YYYY-MM-DD-HH-MM-SS-test-run.log
set -eu

DIRECTORY_SCRIPT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPOSITORY_ROOT=$(CDPATH= cd -- "$DIRECTORY_SCRIPT/.." && pwd)

mkdir -p "$REPOSITORY_ROOT/logs"
TIMESTAMP_RUN=$(date +%Y-%m-%d-%H-%M-%S)
FILE_LOG="$REPOSITORY_ROOT/logs/$TIMESTAMP_RUN-test-run.log"
echo "tests-run: log: $FILE_LOG" | tee -a "$FILE_LOG"

if [ -f "$REPOSITORY_ROOT/rules.lock" ] && [ -f "$REPOSITORY_ROOT/scripts/rules-import.sh" ]; then
    if ! output_import=$(sh "$REPOSITORY_ROOT/scripts/rules-import.sh" "$REPOSITORY_ROOT" --quiet 2>&1); then
        printf '%s\n' "$output_import" | tee -a "$FILE_LOG" >&2
        echo 'tests-run: FAILED (could not import shared rules into common.in/)' | tee -a "$FILE_LOG" >&2
        exit 1
    fi
fi

# The guidance bundle does not reject extra files on its fast path, so force the
# import here to clear a stray file left by an interrupted run.
if [ -f "$REPOSITORY_ROOT/guidance.lock" ] && [ -f "$REPOSITORY_ROOT/scripts/guidance-import.sh" ]; then
    if ! output_import=$(sh "$REPOSITORY_ROOT/scripts/guidance-import.sh" "$REPOSITORY_ROOT" --force --quiet 2>&1); then
        printf '%s\n' "$output_import" | tee -a "$FILE_LOG" >&2
        echo 'tests-run: FAILED (could not import writing guidance into guidance.in/)' | tee -a "$FILE_LOG" >&2
        exit 1
    fi
fi

LIST_TESTS=$(
    for candidate in "$REPOSITORY_ROOT"/tests/*.sh "$REPOSITORY_ROOT"/common.in/tests/*.sh; do
        [ -f "$candidate" ] || continue
        printf '%s\t%s\n' "$(basename -- "$candidate")" "$candidate"
    done | LC_ALL=C sort -k1,1 | cut -f2
)

status_run=0
for file_test in $LIST_TESTS; do
    name_test=$(basename "$file_test")
    echo "=== $name_test" | tee -a "$FILE_LOG"
    if output_test=$(sh "$file_test" 2>&1); then
        status_test=0
    else
        status_test=$?
    fi
    if [ -n "$output_test" ]; then
        printf '%s\n' "$output_test" | tee -a "$FILE_LOG"
    fi
    if [ "$status_test" -eq 0 ]; then
        echo "PASS $name_test" | tee -a "$FILE_LOG"
        # A passing test removes its working directory (common.in/prompts/01-contract.md section 7).
        name_stem=$(basename "$file_test" .sh)
        if [ -e "$REPOSITORY_ROOT/tests.out/$name_stem" ]; then
            echo "tests-run: $name_test passed but left tests.out/$name_stem" | tee -a "$FILE_LOG" >&2
            status_run=1
        fi
    else
        echo "FAIL $name_test" | tee -a "$FILE_LOG"
        status_run=1
    fi
done

# Working directories: tests.out/ may hold only one subdirectory per test, named
# after that test (common.in/prompts/01-contract.md section 7).
for entry_output in "$REPOSITORY_ROOT"/tests.out/*/; do
    [ -d "$entry_output" ] || continue
    name_output=$(basename "$entry_output")
    if [ ! -f "$REPOSITORY_ROOT/tests/$name_output.sh" ] \
            && [ ! -f "$REPOSITORY_ROOT/common.in/tests/$name_output.sh" ]; then
        echo "tests-run: tests.out/$name_output has no test $name_output.sh" | tee -a "$FILE_LOG" >&2
        status_run=1
    fi
done

if [ "$status_run" -ne 0 ]; then
    echo 'tests-run: FAILED' | tee -a "$FILE_LOG" >&2
    exit 1
fi

echo 'tests-run: all tests passed' | tee -a "$FILE_LOG"
exit 0
