#!/bin/sh
#
# Tool-gated test: the tool path embedded in launchers trusts only an absolute HOME
# and falls back to its own executable otherwise.
# Prerequisites: mksquashfs, od, and a 64-bit little-endian host ELF.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1; then
    echo "SKIP: mksquashfs or od is not available (tool-gated)"
    pass_test "tool path lookup (no mksquashfs)"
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
    pass_test "tool path lookup (no host ELF)"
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
mkdir -p "$DIRECTORY_XDG/home" "$DIRECTORY_XDG/share" "$DIRECTORY_XDG/etc" \
    "$DIRECTORY_TEMP/cwd/.local/bin"
printf '#!/bin/sh\nexit 1\n' > "$DIRECTORY_TEMP/cwd/.local/bin/appimage-integrate"
chmod 755 "$DIRECTORY_TEMP/cwd/.local/bin/appimage-integrate"

run_explain() { # <home> <output>
    directory_run=$1
    file_output=$2
    if [ "$directory_run" = "cwd" ]; then
        (
            cd "$DIRECTORY_TEMP/cwd"
            env -u DESKTOPINTEGRATION HOME=. \
                XDG_DATA_HOME="$DIRECTORY_XDG/home/.local/share" \
                XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
                XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
                XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
                "$DIRECTORY_BUILD/appimage-integrate" explain --json \
                --install-dir "$DIRECTORY_TEMP/Applications" \
                "$DIRECTORY_TEMP/Probe.AppImage"
        ) > "$file_output" 2>&1
    else
        env -u DESKTOPINTEGRATION HOME="$directory_run" \
            XDG_DATA_HOME="$DIRECTORY_XDG/home/.local/share" \
            XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
            XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
            XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
            "$DIRECTORY_BUILD/appimage-integrate" explain --json \
            "$DIRECTORY_TEMP/Probe.AppImage" > "$file_output" 2>&1
    fi
}

run_explain cwd "$DIRECTORY_TEMP/relative.json" \
    || fail_test "explain failed with a relative HOME: $(cat "$DIRECTORY_TEMP/relative.json")"
if grep -q '\.local/bin/appimage-integrate' "$DIRECTORY_TEMP/relative.json"; then
    fail_test "the launcher trusted a relative HOME path: $(cat "$DIRECTORY_TEMP/relative.json")"
fi
python3 - "$DIRECTORY_TEMP/relative.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
for line in data["desktop_entry"].splitlines():
    if line.startswith("Exec=") and " handle " in line:
        program = line.split("=", 1)[1].split(" handle ", 1)[0]
        assert program.startswith("/"), program
        break
else:
    raise AssertionError("no handle action in the launcher")
PYTHON

DIRECTORY_HOME_ABS="$DIRECTORY_TEMP/absolute-home"
mkdir -p "$DIRECTORY_HOME_ABS/.local/bin"
printf '#!/bin/sh\nexit 0\n' > "$DIRECTORY_HOME_ABS/.local/bin/appimage-integrate"
chmod 755 "$DIRECTORY_HOME_ABS/.local/bin/appimage-integrate"
run_explain "$DIRECTORY_HOME_ABS" "$DIRECTORY_TEMP/absolute.json" \
    || fail_test "explain failed with an absolute HOME: $(cat "$DIRECTORY_TEMP/absolute.json")"
grep -qF "$DIRECTORY_HOME_ABS/.local/bin/appimage-integrate" "$DIRECTORY_TEMP/absolute.json" \
    || fail_test "an absolute HOME's installed tool was not used: $(cat "$DIRECTORY_TEMP/absolute.json")"

pass_test "tool path lookup"
exit 0
