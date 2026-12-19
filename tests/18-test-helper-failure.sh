#!/bin/sh
#
# Check the project-local fail_test compatibility forms.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

fail() {
    echo "18-test-helper-failure: $1" >&2
    exit 1
}

if output_failure=$(fail_test 'single-argument failure' 2>&1); then
    fail 'fail_test accepted its one-argument failure form'
fi
[ "$output_failure" = 'single-argument failure' ] \
    || fail "one-argument form printed unexpected output: $output_failure"

if output_failure=$(fail_test 'named test' 'two-argument failure' 2>&1); then
    fail 'fail_test accepted its two-argument failure form'
fi
[ "$output_failure" = 'named test: two-argument failure' ] \
    || fail "two-argument form printed unexpected output: $output_failure"

echo '18-test-helper-failure: ok'
exit 0
