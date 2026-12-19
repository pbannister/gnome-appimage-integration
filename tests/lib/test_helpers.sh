#!/bin/sh
#
# test_helpers.sh: delegate to the imported shared test helpers in common.in/,
# importing the pinned bundle first when running a single test in a fresh tree.
_directory_project_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if [ ! -f "$_directory_project_root/common.in/tests/lib/test_helpers.sh" ] \
        && [ -f "$_directory_project_root/scripts/rules-import.sh" ]; then
    sh "$_directory_project_root/scripts/rules-import.sh" "$_directory_project_root" --quiet
fi
. "$_directory_project_root/common.in/tests/lib/test_helpers.sh"
unset _directory_project_root
