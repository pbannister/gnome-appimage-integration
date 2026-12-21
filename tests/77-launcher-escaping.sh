#!/bin/sh
#
# Tool-gated test: launcher values are escaped as desktop entry values, so an
# embedded newline or backslash cannot inject keys into the written launcher.
# Prerequisites: mksquashfs, od, and a 64-bit little-endian host ELF.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1; then
    echo "SKIP: mksquashfs or od is not available (tool-gated)"
    pass_test "launcher escaping (no mksquashfs)"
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
    pass_test "launcher escaping (no host ELF)"
    exit 0
fi

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

DIRECTORY_PAYLOAD="$DIRECTORY_TEMP/payload"
mkdir -p "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/48x48/apps"
printf 'png' > "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/48x48/apps/escape.png"
printf 'diricon' > "$DIRECTORY_PAYLOAD/.DirIcon"
cat > "$DIRECTORY_PAYLOAD/org.example.Escape.desktop" <<'ENTRY'
[Desktop Entry]
Type=Application
Name=Escape App
Comment=Line one\nNoDisplay=true\nLine two \\ backslash
Name[fr]=Nom\nHidden=true
Exec=escape %U
Icon=escape
StartupWMClass=EscapeApp
ENTRY
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_PAYLOAD" "$DIRECTORY_TEMP/Escape.AppImage" gzip

DIRECTORY_XDG="$DIRECTORY_TEMP/xdg"
DIRECTORY_DATA="$DIRECTORY_XDG/home/.local/share"
mkdir -p "$DIRECTORY_DATA" "$DIRECTORY_XDG/home/.config" "$DIRECTORY_XDG/share" \
    "$DIRECTORY_XDG/etc"
run_in_sandbox() {
    env -u DESKTOPINTEGRATION HOME="$DIRECTORY_XDG/home" \
        XDG_DATA_HOME="$DIRECTORY_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
        XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
        "$@"
}

wm_class=$(printf 'Class\nHidden=true')
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --yes --no-move \
    --wm-class "$wm_class" "$DIRECTORY_TEMP/Escape.AppImage" \
    > "$DIRECTORY_TEMP/install.txt" 2>&1 \
    || fail_test "install with escaped values failed: $(cat "$DIRECTORY_TEMP/install.txt")"

FILE_LAUNCHER="$DIRECTORY_DATA/applications/org.example.Escape.desktop"
[ -f "$FILE_LAUNCHER" ] || fail_test "install did not write the launcher"
grep -qFx 'Comment=Line one\nNoDisplay=true\nLine two \\ backslash' "$FILE_LAUNCHER" \
    || fail_test "the comment was not escaped: $(cat "$FILE_LAUNCHER")"
if grep -q '^NoDisplay=true$' "$FILE_LAUNCHER"; then
    fail_test "an embedded newline injected a key into the launcher"
fi
grep -qFx 'Name[fr]=Nom\nHidden=true' "$FILE_LAUNCHER" \
    || fail_test "the localized name was not escaped: $(cat "$FILE_LAUNCHER")"
if grep -q '^Hidden=true$' "$FILE_LAUNCHER"; then
    fail_test "a localized value injected a key into the launcher"
fi
grep -qFx 'StartupWMClass=Class\nHidden=true' "$FILE_LAUNCHER" \
    || fail_test "the window class was not escaped: $(cat "$FILE_LAUNCHER")"
if [ "$(grep -c '^Hidden=true$' "$FILE_LAUNCHER" || true)" -ne 0 ]; then
    fail_test "the window class injected a key into the launcher"
fi

echo "=== rewriting keeps the file mode and leaves no temporary file ==="
chmod 640 "$FILE_LAUNCHER"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --yes --no-move \
    --wm-class EscapeClass "$DIRECTORY_TEMP/Escape.AppImage" \
    > "$DIRECTORY_TEMP/reinstall.txt" 2>&1 \
    || fail_test "re-install after chmod failed: $(cat "$DIRECTORY_TEMP/reinstall.txt")"
if [ "$(stat -c %a "$FILE_LAUNCHER" 2>/dev/null)" != "640" ]; then
    fail_test "the rewritten launcher did not keep its mode: $(stat -c %a "$FILE_LAUNCHER" 2>/dev/null)"
fi
if find "$DIRECTORY_DATA" -name '*.tmp.*' | grep -q .; then
    fail_test "an atomic write left a temporary file behind"
fi

pass_test "launcher escaping"
exit 0
