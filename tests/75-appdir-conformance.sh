#!/bin/sh
#
# Tool-gated test: AppDir conformance findings in inspect, plan, and audit.
# Missing or malformed top-level AppDir items are reported as warnings without
# refusing a readable AppImage.
# Prerequisites: mksquashfs, od, and a 64-bit little-endian host ELF.
# The type 1 case also needs genisoimage or mkisofs and is skipped without it.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1; then
    echo "SKIP: mksquashfs or od is not available (tool-gated)"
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

# A conforming payload: all required top-level items are present and usable.
DIRECTORY_CLEAN="$DIRECTORY_TEMP/clean"
mkdir -p "$DIRECTORY_CLEAN"
printf '#!/bin/sh\n' > "$DIRECTORY_CLEAN/AppRun"
chmod 0755 "$DIRECTORY_CLEAN/AppRun"
# A minimal 256x256 PNG header: the signature, an IHDR chunk of the size the
# AppDir specification suggests, and a CRC this reader does not check.
printf '\211PNG\015\012\032\012\000\000\000\023IHDR\000\000\001\000\000\000\001\000\010\002\000\000\000\000\000\000\000' \
    > "$DIRECTORY_CLEAN/.DirIcon"
printf '[Desktop Entry]\nType=Application\nName=Clean App\nExec=AppRun %%U\nIcon=clean\nStartupWMClass=Clean\n' \
    > "$DIRECTORY_CLEAN/clean.desktop"
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_CLEAN" "$DIRECTORY_TEMP/Clean.AppImage" gzip

echo "=== a conforming AppImage has no conformance findings ==="
INSPECT_CLEAN=$("$DIRECTORY_BUILD/appimage-inspect" "$DIRECTORY_TEMP/Clean.AppImage" 2>&1)
if printf '%s\n' "$INSPECT_CLEAN" | grep -q '^conformance:'; then
    fail_test "inspect reported conformance findings for a clean payload"
fi
"$DIRECTORY_BUILD/appimage-inspect" --json "$DIRECTORY_TEMP/Clean.AppImage" \
    | grep -q '"conformance":\[\]' \
    || fail_test "inspect --json did not emit an empty conformance list"
PLAN_CLEAN=$("$DIRECTORY_BUILD/appimage-integrate" plan "$DIRECTORY_TEMP/Clean.AppImage" 2>&1)
if printf '%s\n' "$PLAN_CLEAN" | grep -q 'AppDir conformance:'; then
    fail_test "plan warned about conformance for a clean payload"
fi

# Missing AppRun, a malformed .DirIcon, and a desktop entry missing Name.
DIRECTORY_BROKEN="$DIRECTORY_TEMP/broken"
mkdir -p "$DIRECTORY_BROKEN/.DirIcon"
printf '[Desktop Entry]\nType=Application\nExec=AppRun %%U\n' \
    > "$DIRECTORY_BROKEN/broken.desktop"
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_BROKEN" "$DIRECTORY_TEMP/Broken.AppImage" gzip

echo "=== inspect lists missing and malformed top-level items ==="
INSPECT_BROKEN=$("$DIRECTORY_BUILD/appimage-inspect" "$DIRECTORY_TEMP/Broken.AppImage" 2>&1) \
    || fail_test "inspect refused a readable AppImage with conformance findings"
printf '%s\n' "$INSPECT_BROKEN" | grep -q '^conformance: /AppRun is missing$' \
    || fail_test "inspect did not report the missing AppRun"
printf '%s\n' "$INSPECT_BROKEN" | grep -q '^conformance: /.DirIcon is not a regular file (found directory)$' \
    || fail_test "inspect did not report the malformed .DirIcon"
printf '%s\n' "$INSPECT_BROKEN" \
    | grep -q '^conformance: /broken.desktop has a malformed desktop entry at line 1: missing required key: Name$' \
    || fail_test "inspect did not report the malformed desktop entry"
INSPECT_BROKEN_JSON=$("$DIRECTORY_BUILD/appimage-inspect" --json \
    "$DIRECTORY_TEMP/Broken.AppImage" 2>&1)
printf '%s\n' "$INSPECT_BROKEN_JSON" | grep -q '"item":"/AppRun","problem":"is missing"' \
    || fail_test "inspect --json did not carry the conformance finding"

echo "=== plan warns about the findings and still succeeds ==="
PLAN_BROKEN=$("$DIRECTORY_BUILD/appimage-integrate" plan "$DIRECTORY_TEMP/Broken.AppImage" 2>&1) \
    || fail_test "plan refused a readable AppImage because of conformance findings"
printf '%s\n' "$PLAN_BROKEN" | grep -q '^warning: AppDir conformance: /AppRun is missing$' \
    || fail_test "plan did not warn about the missing AppRun"
printf '%s\n' "$PLAN_BROKEN" | grep -q '^warning: AppDir conformance: /.DirIcon is not a regular file' \
    || fail_test "plan did not warn about the malformed .DirIcon"
printf '%s\n' "$PLAN_BROKEN" | grep -q '^warning: AppDir conformance: /broken.desktop has a malformed desktop entry' \
    || fail_test "plan did not warn about the malformed desktop entry"
"$DIRECTORY_BUILD/appimage-integrate" explain --json "$DIRECTORY_TEMP/Broken.AppImage" \
    > "$DIRECTORY_TEMP/broken-explain.json" 2>&1
python3 - "$DIRECTORY_TEMP/broken-explain.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
assert data["provides_icon"] is False, data.get("provides_icon")
assert data["mode_kind"] == "new", data.get("mode_kind")
print("no-icon field ok")
PYTHON
if printf '%s\n' "$PLAN_BROKEN" | awk '
    /^warning: / || /^note: / { in_advisory = 1; next }
    in_advisory && NF > 0 { bad = 1 }
    END { exit bad ? 0 : 1 }
'; then
    fail_test "plan printed a non-advisory line after its advisories: $PLAN_BROKEN"
fi
PLAN_BROKEN_EMPHASIS=$(env -u NO_COLOR CLICOLOR_FORCE=1 \
    "$DIRECTORY_BUILD/appimage-integrate" plan "$DIRECTORY_TEMP/Broken.AppImage" 2>&1) \
    || fail_test "plan with emphasis failed"
printf '%s\n' "$PLAN_BROKEN_EMPHASIS" | grep -q "$(printf '\033\[1;33mwarning:\033\[0m ')" \
    || fail_test "plan did not emphasise its warnings when colour is forced"

echo "=== audit reports the findings for an installed AppImage ==="
DIRECTORY_XDG="$DIRECTORY_TEMP/xdg"
mkdir -p "$DIRECTORY_XDG/home" "$DIRECTORY_XDG/share" "$DIRECTORY_XDG/etc"
run_in_sandbox() {
    env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_XDG/home" \
        XDG_DATA_HOME="$DIRECTORY_XDG/home/.local/share" \
        XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
        XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
        "$@"
}
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --yes --no-move \
    "$DIRECTORY_TEMP/Broken.AppImage" > "$DIRECTORY_TEMP/install-broken.txt" 2>&1 \
    || fail_test "install refused a readable AppImage because of conformance findings"
if ! tail -n 1 "$DIRECTORY_TEMP/install-broken.txt" | grep -Eq '^(warning|note): '; then
    fail_test "install did not end with its advisories: $(cat "$DIRECTORY_TEMP/install-broken.txt")"
fi
AUDIT_BROKEN=$(run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" audit 2>&1 || true)
printf '%s\n' "$AUDIT_BROKEN" \
    | grep -q '^warning: Broken.AppImage: AppDir conformance: /AppRun is missing$' \
    || fail_test "audit did not report the missing AppRun"
printf '%s\n' "$AUDIT_BROKEN" \
    | grep -q '^warning: Broken.AppImage: AppDir conformance: /.DirIcon is not a regular file' \
    || fail_test "audit did not report the malformed .DirIcon"
printf '%s\n' "$AUDIT_BROKEN" \
    | grep -q '^warning: Broken.AppImage: AppDir conformance: /broken.desktop has a malformed desktop entry' \
    || fail_test "audit did not report the malformed desktop entry"

echo "=== a non-executable AppRun is reported ==="
DIRECTORY_NOEXEC="$DIRECTORY_TEMP/noexec"
mkdir -p "$DIRECTORY_NOEXEC"
printf '#!/bin/sh\n' > "$DIRECTORY_NOEXEC/AppRun"
chmod 0644 "$DIRECTORY_NOEXEC/AppRun"
printf 'diricon' > "$DIRECTORY_NOEXEC/.DirIcon"
printf '[Desktop Entry]\nType=Application\nName=NoExec App\nExec=AppRun %%U\nIcon=noexec\nStartupWMClass=NoExec\n' \
    > "$DIRECTORY_NOEXEC/noexec.desktop"
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_NOEXEC" "$DIRECTORY_TEMP/NoExec.AppImage" gzip
INSPECT_NOEXEC=$("$DIRECTORY_BUILD/appimage-inspect" "$DIRECTORY_TEMP/NoExec.AppImage" 2>&1)
printf '%s\n' "$INSPECT_NOEXEC" | grep -q '^conformance: /AppRun is not executable$' \
    || fail_test "inspect did not report the non-executable AppRun"
PLAN_NOEXEC=$("$DIRECTORY_BUILD/appimage-integrate" plan "$DIRECTORY_TEMP/NoExec.AppImage" 2>&1) \
    || fail_test "plan refused the AppImage with a non-executable AppRun"
printf '%s\n' "$PLAN_NOEXEC" | grep -q '^warning: AppDir conformance: /AppRun is not executable$' \
    || fail_test "plan did not warn about the non-executable AppRun"

echo "=== several root desktop entries are reported as ambiguous ==="
DIRECTORY_MULTI="$DIRECTORY_TEMP/multi"
mkdir -p "$DIRECTORY_MULTI"
printf '#!/bin/sh\n' > "$DIRECTORY_MULTI/AppRun"
chmod 0755 "$DIRECTORY_MULTI/AppRun"
printf 'diricon' > "$DIRECTORY_MULTI/.DirIcon"
printf '[Desktop Entry]\nType=Application\nName=One\nExec=AppRun %%U\nIcon=one\n' \
    > "$DIRECTORY_MULTI/one.desktop"
printf '[Desktop Entry]\nType=Application\nName=Two\nExec=AppRun %%U\nIcon=two\n' \
    > "$DIRECTORY_MULTI/two.desktop"
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_MULTI" "$DIRECTORY_TEMP/Multi.AppImage" gzip
INSPECT_MULTI=$("$DIRECTORY_BUILD/appimage-inspect" "$DIRECTORY_TEMP/Multi.AppImage" 2>&1)
printf '%s\n' "$INSPECT_MULTI" \
    | grep -q '^conformance: root desktop entry is ambiguous: several entries exist: one.desktop, two.desktop$' \
    || fail_test "inspect did not report the ambiguous root desktop entries"
PLAN_MULTI=$("$DIRECTORY_BUILD/appimage-integrate" plan "$DIRECTORY_TEMP/Multi.AppImage" 2>&1) \
    || fail_test "plan refused the AppImage with several root desktop entries"
printf '%s\n' "$PLAN_MULTI" | grep -q '^warning: AppDir conformance: root desktop entry is ambiguous' \
    || fail_test "plan did not warn about the ambiguous root desktop entries"
"$DIRECTORY_BUILD/appimage-integrate" explain --json "$DIRECTORY_TEMP/Multi.AppImage" \
    > "$DIRECTORY_TEMP/multi-explain.json" 2>&1
python3 - "$DIRECTORY_TEMP/multi-explain.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
explanations = data.get("explanations", [])
assert any("root desktop entries" in text for text in explanations), explanations
print("ambiguous root entry explanation ok")
PYTHON

if ! command -v genisoimage >/dev/null 2>&1 && ! command -v mkisofs >/dev/null 2>&1; then
    echo "SKIP: missing tool: genisoimage/mkisofs (type 1 conformance case)"
else
    echo "=== a type 1 payload reports its non-executable AppRun from Rock Ridge mode ==="
    DIRECTORY_TYPEONE="$DIRECTORY_TEMP/typeone"
    mkdir -p "$DIRECTORY_TYPEONE"
    printf '#!/bin/sh\n' > "$DIRECTORY_TYPEONE/AppRun"
    chmod 0644 "$DIRECTORY_TYPEONE/AppRun"
    printf 'diricon' > "$DIRECTORY_TYPEONE/.DirIcon"
    printf '[Desktop Entry]\nType=Application\nName=Type One\nExec=AppRun %%U\nIcon=typeone\nStartupWMClass=TypeOne\n' \
        > "$DIRECTORY_TYPEONE/typeone.desktop"
    build_type1_appimage "$FILE_ELF" "$DIRECTORY_TYPEONE" "$DIRECTORY_TEMP/TypeOne.AppImage"
    INSPECT_TYPEONE=$("$DIRECTORY_BUILD/appimage-inspect" "$DIRECTORY_TEMP/TypeOne.AppImage" 2>&1)
    printf '%s\n' "$INSPECT_TYPEONE" | grep -q '^conformance: /AppRun is not executable$' \
        || fail_test "inspect did not report the type 1 non-executable AppRun"
    PLAN_TYPEONE=$("$DIRECTORY_BUILD/appimage-integrate" plan "$DIRECTORY_TEMP/TypeOne.AppImage" 2>&1) \
        || fail_test "plan refused the type 1 AppImage with a non-executable AppRun"
    printf '%s\n' "$PLAN_TYPEONE" | grep -q '^warning: AppDir conformance: /AppRun is not executable$' \
        || fail_test "plan did not warn about the type 1 non-executable AppRun"
fi

echo "=== .DirIcon image findings are advisory ==="
DIRECTORY_IMAGE="$DIRECTORY_TEMP/dirimage"
mkdir -p "$DIRECTORY_IMAGE"
printf '#!/bin/sh\n' > "$DIRECTORY_IMAGE/AppRun"
chmod 0755 "$DIRECTORY_IMAGE/AppRun"
printf '[Desktop Entry]\nType=Application\nName=Image App\nExec=AppRun %%U\nIcon=image\nStartupWMClass=Image\n' \
    > "$DIRECTORY_IMAGE/image.desktop"
# A 64x64 PNG header: a real PNG, but not the size the AppDir specification suggests.
printf '\211PNG\015\012\032\012\000\000\000\023IHDR\000\000\000\100\000\000\000\100\010\002\000\000\000\000\000\000\000' \
    > "$DIRECTORY_IMAGE/.DirIcon"
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_IMAGE" "$DIRECTORY_TEMP/Image64.AppImage" gzip
INSPECT_IMAGE=$("$DIRECTORY_BUILD/appimage-inspect" "$DIRECTORY_TEMP/Image64.AppImage" 2>&1)
printf '%s\n' "$INSPECT_IMAGE" \
    | grep -q '^conformance: /.DirIcon is 64x64 (the AppDir specification suggests 256x256)$' \
    || fail_test "inspect did not report the .DirIcon size: $INSPECT_IMAGE"
PLAN_IMAGE=$("$DIRECTORY_BUILD/appimage-integrate" plan "$DIRECTORY_TEMP/Image64.AppImage" 2>&1) \
    || fail_test "plan refused the AppImage because of the .DirIcon size"
printf '%s\n' "$PLAN_IMAGE" | grep -q '^warning: AppDir conformance: /.DirIcon is 64x64' \
    || fail_test "plan did not warn about the .DirIcon size"
# Text where a PNG belongs: the finding says what the specification calls for.
printf 'not a png' > "$DIRECTORY_IMAGE/.DirIcon"
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_IMAGE" "$DIRECTORY_TEMP/ImageText.AppImage" gzip
INSPECT_IMAGE_TEXT=$("$DIRECTORY_BUILD/appimage-inspect" "$DIRECTORY_TEMP/ImageText.AppImage" 2>&1)
printf '%s\n' "$INSPECT_IMAGE_TEXT" \
    | grep -q '^conformance: /.DirIcon is not a PNG (the AppDir specification calls for a 256x256 PNG)$' \
    || fail_test "inspect did not report the non-PNG .DirIcon: $INSPECT_IMAGE_TEXT"

pass_test "appdir conformance findings"
