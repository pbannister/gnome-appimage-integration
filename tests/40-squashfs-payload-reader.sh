#!/bin/sh
#
# Tool-gated test: SquashFS payload reader unit tests.
# Prerequisite: mksquashfs (squashfs-tools). Skips cleanly when it is absent.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1; then
    echo "SKIP: mksquashfs is not available (tool-gated)"
    exit 0
fi

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

DIRECTORY_SOURCE="$DIRECTORY_TEMP/source"
mkdir -p "$DIRECTORY_SOURCE/usr/share/icons/hicolor/256x256/apps"
printf '[Desktop Entry]\nType=Application\nName=Test\nExec=test %%F\n' > "$DIRECTORY_SOURCE/test.desktop"
printf 'icon-bytes-0123456789' > "$DIRECTORY_SOURCE/.DirIcon"
printf 'png-bytes-0123456789' > "$DIRECTORY_SOURCE/usr/share/icons/hicolor/256x256/apps/fooview.png"
yes 'pattern-0123456789' 2>/dev/null | head -c 192000 > "$DIRECTORY_SOURCE/large.bin"
ln -s test.desktop "$DIRECTORY_SOURCE/link.desktop"
# The Audacity 4.0.0 shape: the root desktop entry is only a link into the payload's
# own share/applications, so a reader that ignores links sees no root entry at all.
mkdir -p "$DIRECTORY_SOURCE/share/applications"
printf '[Desktop Entry]\nType=Application\nName=Symlinked\nExec=linked %%F\nStartupWMClass=Symlinked\n' \
    > "$DIRECTORY_SOURCE/share/applications/org.example.Symlinked.desktop"
ln -s share/applications/org.example.Symlinked.desktop \
    "$DIRECTORY_SOURCE/org.example.Symlinked.desktop"
ln -s unique-symlink-target-marker "$DIRECTORY_SOURCE/badlink"
# And a directory link, the `usr -> .` shape, so a path through a link must resolve.
ln -s usr/share "$DIRECTORY_SOURCE/sharealias"

for compression_image in gzip xz zstd lz4 lzma; do
    FILE_IMAGE="$DIRECTORY_TEMP/payload-$compression_image.squashfs"
    mksquashfs "$DIRECTORY_SOURCE" "$FILE_IMAGE" -comp "$compression_image" -noappend -quiet >/dev/null
    if ! "$DIRECTORY_BUILD/squashfs-reader-test" "$FILE_IMAGE" "$DIRECTORY_SOURCE" "$compression_image"; then
        fail_test "squashfs payload reader ($compression_image)"
    fi
done

# lzo needs liblzo2, which the build links only when the headers and library are
# present; on a machine without them the reader reports lzo as unsupported.
have_lzo=0
for directory_include in /usr/include /usr/local/include; do
    if [ -f "$directory_include/lzo/lzo1x.h" ]; then
        have_lzo=1
        break
    fi
done
if [ "$have_lzo" -eq 1 ]; then
    FILE_IMAGE_LZO="$DIRECTORY_TEMP/payload-lzo.squashfs"
    mksquashfs "$DIRECTORY_SOURCE" "$FILE_IMAGE_LZO" -comp lzo -noappend -quiet >/dev/null
    if ! "$DIRECTORY_BUILD/squashfs-reader-test" "$FILE_IMAGE_LZO" "$DIRECTORY_SOURCE" "lzo"; then
        fail_test "squashfs payload reader (lzo)"
    fi
else
    echo "SKIP: lzo compression (liblzo2 headers not available)"
fi

FILE_IMAGE="$DIRECTORY_TEMP/payload-uncompressed.squashfs"
mksquashfs "$DIRECTORY_SOURCE" "$FILE_IMAGE" -noI -noD -noF -noX -noappend -quiet >/dev/null
if ! "$DIRECTORY_BUILD/squashfs-reader-test" "$FILE_IMAGE" "$DIRECTORY_SOURCE" "gzip"; then
    fail_test "squashfs payload reader (uncompressed blocks)"
fi

if command -v python3 >/dev/null 2>&1; then
    FILE_MALFORMED_TABLE="$DIRECTORY_TEMP/malformed-table.squashfs"
    cp "$FILE_IMAGE" "$FILE_MALFORMED_TABLE"
    python3 - "$FILE_MALFORMED_TABLE" <<'PYTHON'
from pathlib import Path
import struct
import sys

path = Path(sys.argv[1])
data = bytearray(path.read_bytes())
struct.pack_into("<I", data, 16, 0xffffffff)
struct.pack_into("<Q", data, 80, 96)
path.write_bytes(data)
PYTHON
    if ! "$DIRECTORY_BUILD/squashfs-reader-test" --malformed-fragments "$FILE_MALFORMED_TABLE"; then
        fail_test "oversized squashfs fragment table was not refused"
    fi

    FILE_MALFORMED="$DIRECTORY_TEMP/malformed-symlink.squashfs"
    mksquashfs "$DIRECTORY_SOURCE" "$FILE_MALFORMED" -noI -noD -noF -noX -noappend -quiet >/dev/null
    python3 - "$FILE_MALFORMED" <<'PYTHON'
from pathlib import Path
import sys

path = Path(sys.argv[1])
data = bytearray(path.read_bytes())
needle = b"unique-symlink-target-marker"
index = data.find(needle)
assert index >= 8, index
data[index - 4:index] = (0xffffffff).to_bytes(4, "little")
path.write_bytes(data)
PYTHON
    if ! "$DIRECTORY_BUILD/squashfs-reader-test" --malformed-symlink "$FILE_MALFORMED"; then
        fail_test "malformed squashfs symlink target was not refused"
    fi
else
    echo "SKIP: python3 is not available, so the malformed symlink test was skipped"
fi

pass_test "squashfs payload reader"
