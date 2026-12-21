#!/bin/sh
#
# Tool-gated test: relative XDG base directories fall back to the HOME defaults and
# an explicit install directory must be absolute.
# Prerequisites: mksquashfs, od, and a 64-bit little-endian host ELF.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1; then
    echo "SKIP: mksquashfs or od is not available (tool-gated)"
    pass_test "relative XDG paths (no mksquashfs)"
    exit 0
fi

FILE_ELF=
for candidate_elf in /bin/true /bin/false /usr/bin/env; do
    if [ -f "$candidate_elf" ]; then
        FILE_ELF=$candidate_elf
        break
    fi
done
if [ -z "$FILE_ELF" ] || [ "$(od -An -tu1 -j 4 -N 1 "$FILE_ELF" | tr -d ' \n')" != "2" ]; then
    echo "SKIP: no 64-bit host ELF executable found"
    pass_test "relative XDG paths (no host ELF)"
    exit 0
fi

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

DIRECTORY_PAYLOAD="$DIRECTORY_TEMP/payload"
mkdir -p "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/48x48/apps"
printf 'png' > "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/48x48/apps/probe.png"
printf 'diricon' > "$DIRECTORY_PAYLOAD/.DirIcon"
printf '[Desktop Entry]\nType=Application\nName=Probe App\nExec=probe %%U\nIcon=probe\n' \
    > "$DIRECTORY_PAYLOAD/org.example.Probe.desktop"
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_PAYLOAD" "$DIRECTORY_TEMP/Probe.AppImage" gzip

DIRECTORY_XDG="$DIRECTORY_TEMP/xdg"
DIRECTORY_HOME="$DIRECTORY_XDG/home"
mkdir -p "$DIRECTORY_HOME" "$DIRECTORY_XDG/share" "$DIRECTORY_XDG/etc"

run_plan() { # <HOME> <XDG_DATA_HOME> <output-file> [extra args...]
    home_value=$1
    data_value=$2
    file_output=$3
    shift 3
    env -u DESKTOPINTEGRATION HOME="$home_value" \
        XDG_DATA_HOME="$data_value" XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
        "$DIRECTORY_BUILD/appimage-integrate" plan "$@" \
        "$DIRECTORY_TEMP/Probe.AppImage" > "$file_output" 2>&1
}

run_plan "$DIRECTORY_HOME" "relative/data" "$DIRECTORY_TEMP/plan.txt" \
    || fail_test "plan with a relative XDG_DATA_HOME failed: $(cat "$DIRECTORY_TEMP/plan.txt")"
grep -q "^desktop-entry: $DIRECTORY_HOME/.local/share/applications/" "$DIRECTORY_TEMP/plan.txt" \
    || fail_test "a relative XDG_DATA_HOME did not fall back to HOME: $(cat "$DIRECTORY_TEMP/plan.txt")"
if grep -q 'desktop-entry: relative/' "$DIRECTORY_TEMP/plan.txt"; then
    fail_test "plan used a relative XDG_DATA_HOME"
fi

if run_plan "$DIRECTORY_HOME" "$DIRECTORY_HOME/.local/share" "$DIRECTORY_TEMP/relative-install.txt" \
        --install-dir relative/place; then
    fail_test "plan accepted a relative install directory"
fi
grep -q 'install directory must be an absolute path' "$DIRECTORY_TEMP/relative-install.txt" \
    || fail_test "the refusal does not name the absolute path rule: $(cat "$DIRECTORY_TEMP/relative-install.txt")"

if run_plan "relative/home" "$DIRECTORY_HOME/.local/share" "$DIRECTORY_TEMP/relative-home.txt"; then
    fail_test "plan accepted a relative HOME without an install directory"
fi
grep -q 'HOME must name an absolute directory' "$DIRECTORY_TEMP/relative-home.txt" \
    || fail_test "the refusal does not name the HOME rule: $(cat "$DIRECTORY_TEMP/relative-home.txt")"

pass_test "relative XDG paths"
exit 0
