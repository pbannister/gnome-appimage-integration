#!/bin/sh
#
# Tool-gated test: overrides and identifiers cannot escape the directories the tool
# writes under.  Prerequisites: mksquashfs, od, and a 64-bit little-endian host ELF.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1; then
    echo "SKIP: mksquashfs or od is not available (tool-gated)"
    pass_test "override path validation (no mksquashfs)"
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
    pass_test "override path validation (no host ELF)"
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
mkdir -p "$DIRECTORY_XDG/home" "$DIRECTORY_XDG/share" "$DIRECTORY_XDG/etc"
run_in_sandbox() {
    env -u DESKTOPINTEGRATION HOME="$DIRECTORY_XDG/home" \
        XDG_DATA_HOME="$DIRECTORY_XDG/home/.local/share" \
        XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
        XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
        "$@"
}
FILE_TOOL="$DIRECTORY_BUILD/appimage-integrate"

for option_name in --desktop-file-name --icon-name; do
    if run_in_sandbox "$FILE_TOOL" plan "$option_name" '../escape' \
        "$DIRECTORY_TEMP/Probe.AppImage" > "$DIRECTORY_TEMP/plan.txt" 2>&1; then
        fail_test "plan accepted an escaping $option_name"
    fi
    grep -q 'single path component' "$DIRECTORY_TEMP/plan.txt" \
        || fail_test "the refusal of $option_name does not name the path rule: $(cat "$DIRECTORY_TEMP/plan.txt")"
done

if run_in_sandbox "$FILE_TOOL" install --yes --desktop-file-name '../../escape.desktop' \
        "$DIRECTORY_TEMP/Probe.AppImage" > "$DIRECTORY_TEMP/install.txt" 2>&1; then
    fail_test "install accepted an escaping desktop file name"
fi
grep -q 'single path component' "$DIRECTORY_TEMP/install.txt" \
    || fail_test "the install refusal does not name the path rule: $(cat "$DIRECTORY_TEMP/install.txt")"
if [ -e "$DIRECTORY_XDG/home/.local/escape.desktop" ] \
        || [ -e "$DIRECTORY_XDG/home/.local/share/escape.desktop" ]; then
    fail_test "the escaping desktop file was written outside the applications directory"
fi

if run_in_sandbox "$FILE_TOOL" uninstall --identifier '../escape' \
        > "$DIRECTORY_TEMP/uninstall.txt" 2>&1; then
    fail_test "uninstall accepted an escaping identifier"
fi
grep -q 'single path component' "$DIRECTORY_TEMP/uninstall.txt" \
    || fail_test "the uninstall refusal does not name the path rule: $(cat "$DIRECTORY_TEMP/uninstall.txt")"

pass_test "override path validation"
exit 0
