#!/bin/sh
#
# Tool-gated test: type 1 (ISO 9660) AppImage payload reading.
# Prerequisites: genisoimage or mkisofs, and a 64-bit little-endian host ELF.
# The zisofs compression cases also need mkzftree and are skipped without it.
# Skips cleanly when the base tools are absent.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v genisoimage >/dev/null 2>&1 && ! command -v mkisofs >/dev/null 2>&1; then
    echo "SKIP: genisoimage/mkisofs is not available (tool-gated)"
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
    exit 0
fi

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

DIRECTORY_PAYLOAD="$DIRECTORY_TEMP/payload"
mkdir -p "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/256x256/apps" \
    "$DIRECTORY_PAYLOAD/share/applications"
printf '[Desktop Entry]\nType=Application\nName=TypeOne\nExec=AppRun %%U\nIcon=typeone\nStartupWMClass=TypeOne\n' \
    > "$DIRECTORY_PAYLOAD/share/applications/typeone.desktop"
# A symlink whose target uses ./ and .. components resolves like a filesystem path.
ln -s ./share/applications/../applications/typeone.desktop "$DIRECTORY_PAYLOAD/typeone.desktop"
printf 'diricon-bytes-0123456789' > "$DIRECTORY_PAYLOAD/.DirIcon"
printf 'png-bytes-0123456789' > "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/256x256/apps/typeone.png"
# A symlink in the payload: the AppDir shape the .DirIcon often takes.
ln -s share/applications "$DIRECTORY_PAYLOAD/sharealias"

build_type1_appimage "$FILE_ELF" "$DIRECTORY_PAYLOAD" "$DIRECTORY_TEMP/TypeOne.AppImage"

INSPECT_TEXT=$("$DIRECTORY_BUILD/appimage-inspect" "$DIRECTORY_TEMP/TypeOne.AppImage" 2>&1)
printf '%s\n' "$INSPECT_TEXT" | grep -q 'detection: type-1' \
    || fail_test "appimage-inspect did not detect the type 1 image"
printf '%s\n' "$INSPECT_TEXT" | grep -q 'typeone.desktop' \
    || fail_test "appimage-inspect did not list the root desktop entry"
printf '%s\n' "$INSPECT_TEXT" | grep -q 'embedded-desktop: /typeone.desktop' \
    || fail_test "appimage-inspect did not read the embedded desktop entry"

# plan reads the same payload through the ISO 9660 reader and finds the icon.
PLAN_TEXT=$("$DIRECTORY_BUILD/appimage-integrate" plan "$DIRECTORY_TEMP/TypeOne.AppImage" 2>&1)
printf '%s\n' "$PLAN_TEXT" | grep -q 'desktop-id: typeone.desktop' \
    || fail_test "plan did not read the embedded desktop entry"
printf '%s\n' "$PLAN_TEXT" | grep -q '256x256 .png' \
    || fail_test "plan did not find the themed icon"

if ! command -v mkzftree >/dev/null 2>&1; then
    echo "SKIP: missing tool: mkzftree (zisofs cases)"
    pass_test "iso9660 payload reader"
    exit 0
fi

# A zisofs-compressed payload: a multi-block desktop entry, an incompressible
# multi-block icon whose compressed blocks exceed the block size, and an empty file.
DIRECTORY_ZISO="$DIRECTORY_TEMP/zisofs"
DIRECTORY_ZISO_PAYLOAD="$DIRECTORY_ZISO/payload"
DIRECTORY_ZISO_ICON="$DIRECTORY_ZISO_PAYLOAD/usr/share/icons/hicolor/256x256/apps/zisotest.png"
mkdir -p "$DIRECTORY_ZISO_PAYLOAD/usr/share/icons/hicolor/256x256/apps"
{
    printf '[Desktop Entry]\nType=Application\nName=ZisoTest\nExec=AppRun %%U\nIcon=zisotest\nStartupWMClass=ZisoTest\n'
    index_line=0
    while [ "$index_line" -lt 700 ]; do
        printf 'X-Filler-%04d=abcdefghijabcdefghijabcdefghijabcdefghij\n' "$index_line"
        index_line=$((index_line + 1))
    done
    printf 'Comment=zisofs-tail-marker\n'
} > "$DIRECTORY_ZISO_PAYLOAD/zisotest.desktop"
dd if=/dev/urandom of="$DIRECTORY_ZISO_ICON" bs=1024 count=96 2>/dev/null
: > "$DIRECTORY_ZISO_PAYLOAD/empty.bin"
SIZE_ZISO_DESKTOP=$(wc -c < "$DIRECTORY_ZISO_PAYLOAD/zisotest.desktop" | tr -d ' ')
mkzftree -f -q "$DIRECTORY_ZISO_PAYLOAD" "$DIRECTORY_ZISO/compressed"
build_type1_appimage "$FILE_ELF" "$DIRECTORY_ZISO/compressed" \
    "$DIRECTORY_ZISO/ZisoTest.AppImage" zisofs

INSPECT_ZISO=$("$DIRECTORY_BUILD/appimage-inspect" "$DIRECTORY_ZISO/ZisoTest.AppImage" 2>&1)
printf '%s\n' "$INSPECT_ZISO" | grep -q 'detection: type-1' \
    || fail_test "appimage-inspect did not detect the zisofs type 1 image"
printf '%s\n' "$INSPECT_ZISO" | grep -q '^embedded-desktop: /zisotest.desktop$' \
    || fail_test "appimage-inspect did not read the zisofs desktop entry"
printf '%s\n' "$INSPECT_ZISO" | grep -q '^Comment=zisofs-tail-marker$' \
    || fail_test "appimage-inspect did not decompress the final zisofs desktop block"
"$DIRECTORY_BUILD/appimage-inspect" --list "$DIRECTORY_ZISO/ZisoTest.AppImage" \
    > "$DIRECTORY_ZISO/list.txt"
awk -F '\t' -v expected="$SIZE_ZISO_DESKTOP" '
    $1 == "file" && $2 == expected && $3 == "/zisotest.desktop" { found = 1 }
    END { exit found ? 0 : 1 }
' "$DIRECTORY_ZISO/list.txt" \
    || fail_test "inspect --list did not report the zisofs file's uncompressed size"

PLAN_ZISO=$("$DIRECTORY_BUILD/appimage-integrate" plan "$DIRECTORY_ZISO/ZisoTest.AppImage" 2>&1)
printf '%s\n' "$PLAN_ZISO" | grep -q '^desktop-id: zisotest.desktop$' \
    || fail_test "plan did not read the zisofs desktop entry"
printf '%s\n' "$PLAN_ZISO" | grep -q '256x256 .png' \
    || fail_test "plan did not find the zisofs themed icon"

# install copies the icon through the payload reader, so equal bytes prove the
# incompressible zisofs blocks decompressed exactly.
DIRECTORY_ZISO_XDG="$DIRECTORY_ZISO/xdg"
mkdir -p "$DIRECTORY_ZISO_XDG/home" "$DIRECTORY_ZISO_XDG/share" "$DIRECTORY_ZISO_XDG/etc"
run_ziso_in_sandbox() {
    env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_ZISO_XDG/home" \
        XDG_DATA_HOME="$DIRECTORY_ZISO_XDG/home/.local/share" \
        XDG_DATA_DIRS="$DIRECTORY_ZISO_XDG/share" \
        XDG_CONFIG_HOME="$DIRECTORY_ZISO_XDG/home/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_ZISO_XDG/etc" \
        "$@"
}
run_ziso_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --yes \
    "$DIRECTORY_ZISO/ZisoTest.AppImage" > "$DIRECTORY_ZISO/install.txt" 2>&1 \
    || fail_test "install failed for the zisofs AppImage: $(cat "$DIRECTORY_ZISO/install.txt")"
FILE_ZISO_ICON=$(find "$DIRECTORY_ZISO_XDG/home/.local/share/icons" -type f \
    -name '*zisotest*.png' | head -n 1)
if [ -z "$FILE_ZISO_ICON" ]; then
    fail_test "install did not write the zisofs icon"
fi
cmp -s "$DIRECTORY_ZISO_ICON" "$FILE_ZISO_ICON" \
    || fail_test "the installed icon does not match the zisofs icon bytes"

# A file with the zisofs magic but a truncated header is reported, not read as text.
DIRECTORY_BAD="$DIRECTORY_TEMP/malformed"
mkdir -p "$DIRECTORY_BAD/payload"
printf '\067\344\123\226\311\333\326\007' > "$DIRECTORY_BAD/payload/broken.desktop"
build_type1_appimage "$FILE_ELF" "$DIRECTORY_BAD/payload" "$DIRECTORY_BAD/Broken.AppImage"
INSPECT_BAD=$("$DIRECTORY_BUILD/appimage-inspect" "$DIRECTORY_BAD/Broken.AppImage" 2>&1 || true)
printf '%s\n' "$INSPECT_BAD" | grep -q 'truncated zisofs header' \
    || fail_test "malformed zisofs header was not reported"

# A declared expansion above MAX_FILE_SIZE is refused before allocation.
DIRECTORY_OVERSIZED="$DIRECTORY_TEMP/oversized"
mkdir -p "$DIRECTORY_OVERSIZED/payload"
printf '\067\344\123\226\311\333\326\007\001\000\000\004\004\017\000\000\024\000\000\000' \
    > "$DIRECTORY_OVERSIZED/payload/oversized.desktop"
build_type1_appimage "$FILE_ELF" "$DIRECTORY_OVERSIZED/payload" \
    "$DIRECTORY_OVERSIZED/Oversized.AppImage"
INSPECT_OVERSIZED=$("$DIRECTORY_BUILD/appimage-inspect" \
    "$DIRECTORY_OVERSIZED/Oversized.AppImage" 2>&1 || true)
printf '%s\n' "$INSPECT_OVERSIZED" | grep -q 'zisofs file too large' \
    || fail_test "oversized zisofs expansion was not refused"

pass_test "iso9660 payload reader"
