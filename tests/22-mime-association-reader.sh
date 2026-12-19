#!/bin/sh
#
# Portable test: MIME association reader unit tests.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

if ! "$DIRECTORY_BUILD/mime-association-reader-test" "$DIRECTORY_TEMP"; then
    fail_test "mime association reader unit tests"
fi

pass_test "mime association reader"
