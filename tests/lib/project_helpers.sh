#!/bin/sh
#
# project_helpers.sh: this project's additions to tests/lib/test_helpers.sh.
#
# tests/lib/test_helpers.sh is vendored and must not be edited; it sources this
# file when present. Everything here survived this project's adoption only
# because it was moved out of the vendored file: the vendor had replaced the
# extended helper with the shared one, and nineteen tests failed at once.
set -eu

# The repository root, resolved from this file's caller: a test under tests/
# sits one level down, a shared test under common.in/tests/ two. Deriving it
# from $0 alone breaks for the shared tests, which source this file through
# common.in/tests/lib/test_helpers.sh.
REPOSITORY_ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
case "$REPOSITORY_ROOT" in
    */common.in/tests) REPOSITORY_ROOT=$(CDPATH= cd -- "$REPOSITORY_ROOT/../.." && pwd) ;;
    *) REPOSITORY_ROOT=$(CDPATH= cd -- "$REPOSITORY_ROOT/.." && pwd) ;;
esac
DIRECTORY_BUILD="$REPOSITORY_ROOT/dataflow.out/build"

# test_output_directory: this test's own working directory under tests.out/,
# named after the test, cleared before the run (contract section 7: a test
# writes only under tests.out/<test-name>/ and never to /tmp).
test_output_directory() {
    if [ -n "${PROJECT_ROOT:-}" ]; then
        directory_repository=$PROJECT_ROOT
    else
        directory_repository=$REPOSITORY_ROOT
    fi
    name_test=$(basename -- "$0" .sh)
    directory_test="$directory_repository/tests.out/$name_test"
    rm -rf "$directory_test"
    mkdir -p "$directory_test"
    printf '%s\n' "$directory_test"
}

# test_output_cleanup: remove the working directory; call it only after the test
# passes, so a failing test leaves its files for inspection.
test_output_cleanup() {
    rm -rf "$1"
}

# fail_test: the shared helper takes TEST_NAME MESSAGE, but this project's
# existing tests also use fail_test MESSAGE. Preserve both forms so a failure
# reports the assertion rather than expanding an unset $2 under set -u.
fail_test() {
    case $# in
        1)
            printf '%s\n' "$1" >&2
            ;;
        *)
            printf '%s: %s\n' "$1" "$2" >&2
            ;;
    esac
    exit 1
}

build_program() {
    sh "$REPOSITORY_ROOT/scripts/program-build.sh" >/dev/null
}

build_synthetic_appimage() {
    file_elf=$1
    directory_payload=$2
    file_output=$3
    compression_image=${4:-gzip}
    prebuilt_squashfs=${5:-}
    file_squashfs="$file_output.squashfs"

    if [ -n "$prebuilt_squashfs" ]; then
        file_squashfs="$prebuilt_squashfs"
    else
        mksquashfs "$directory_payload" "$file_squashfs" -comp "$compression_image" -noappend -quiet >/dev/null
    fi

    offset_section_headers=$(od -An -tu8 -j 40 -N 8 "$file_elf" | tr -d ' \n')
    size_section_header=$(od -An -tu2 -j 58 -N 2 "$file_elf" | tr -d ' \n')
    count_section_headers=$(od -An -tu2 -j 60 -N 2 "$file_elf" | tr -d ' \n')
    offset_last_header=$((offset_section_headers + size_section_header * (count_section_headers - 1)))
    end_last_section=$(( $(od -An -tu8 -j $((offset_last_header + 24)) -N 8 "$file_elf" | tr -d ' \n') + $(od -An -tu8 -j $((offset_last_header + 32)) -N 8 "$file_elf" | tr -d ' \n') ))
    end_section_table=$((offset_section_headers + size_section_header * count_section_headers))
    if [ "$end_section_table" -gt "$end_last_section" ]; then
        size_elf=$end_section_table
    else
        size_elf=$end_last_section
    fi

    cp "$file_elf" "$file_output"
    printf '\101\111\002' | dd of="$file_output" bs=1 seek=8 conv=notrunc 2>/dev/null
    size_current=$(wc -c < "$file_output")
    if [ "$size_current" -lt "$size_elf" ]; then
        dd if=/dev/zero bs=1 count=$((size_elf - size_current)) >> "$file_output" 2>/dev/null
    fi
    cat "$file_squashfs" >> "$file_output"
    if [ -z "$prebuilt_squashfs" ]; then
        rm -f "$file_squashfs"
    fi
}

# Build a type 1 AppImage: an ELF runtime followed by an ISO 9660 (Rock Ridge)
# payload, with the type 1 magic at offset 8.
build_type1_appimage() {
    file_elf=$1
    directory_payload=$2
    file_output=$3
    compression_mode=${4:-uncompressed}
    file_iso="$file_output.iso"
    if [ "$compression_mode" = "zisofs" ]; then
        genisoimage -z -R -o "$file_iso" "$directory_payload" >/dev/null 2>&1 \
            || mkisofs -z -R -o "$file_iso" "$directory_payload" >/dev/null 2>&1
    else
        genisoimage -R -o "$file_iso" "$directory_payload" >/dev/null 2>&1 \
            || mkisofs -R -o "$file_iso" "$directory_payload" >/dev/null 2>&1
    fi
    cp "$file_elf" "$file_output"
    cat "$file_iso" >> "$file_output"
    printf '\101\111\001' | dd of="$file_output" bs=1 seek=8 conv=notrunc 2>/dev/null
    rm -f "$file_iso"
}
