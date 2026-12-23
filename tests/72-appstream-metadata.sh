#!/bin/sh
#
# Tool-gated test: AppStream metadata from the payload, installed for the user.
#
# The AppImage specification ships AppStream metadata so an application is discoverable in
# application centres.  This project reads it for the version and now installs it, under
# $XDG_DATA_HOME/metainfo, named after the component id -- which is why two integrations
# of one application share a file, and why the first to be removed must not take it away.
#
# Prerequisites: mksquashfs, od, and a 64-bit little-endian host ELF.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1; then
    echo "SKIP: mksquashfs or od is not available (tool-gated)"
    pass_test "appstream metadata (no mksquashfs)"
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
    pass_test "appstream metadata (no host ELF)"
    exit 0
fi

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

# One AppImage: <name> <desktop-stem> <app-name> then the files to write under
# usr/share/metainfo, as "<file>:<component id>:<launchable>" lines on stdin.
build_with_metainfo() { # <name> <desktop-stem> <app-name> <metainfo spec...>
    name_image=$1
    stem_desktop=$2
    name_app=$3
    shift 3
    directory_payload="$DIRECTORY_TEMP/payload-$name_image"
    mkdir -p "$directory_payload/usr/share/metainfo" \
        "$directory_payload/usr/share/icons/hicolor/48x48/apps"
    printf 'png' > "$directory_payload/usr/share/icons/hicolor/48x48/apps/$stem_desktop.png"
    printf 'diricon' > "$directory_payload/.DirIcon"
    printf '[Desktop Entry]\nType=Application\nName=%s\nExec=%s %%F\nIcon=%s\n' \
        "$name_app" "$stem_desktop" "$stem_desktop" > "$directory_payload/$stem_desktop.desktop"
    for s_spec in "$@"; do
        s_file=${s_spec%%:*}
        s_rest=${s_spec#*:}
        s_id=${s_rest%%:*}
        s_launchable=${s_rest#*:}
        {
            printf '<?xml version="1.0" encoding="UTF-8"?>\n'
            printf '<component type="desktop-application">\n'
            printf '  <identity>noise</identity>\n'
            printf '  <id>%s</id>\n' "$s_id"
            printf '  <name>%s</name>\n' "$name_app"
            printf '  <summary>a probe</summary>\n'
            printf '  <launchable type="desktop-id">%s</launchable>\n' "$s_launchable"
            printf '  <releases><release version="1.0" date="2026-01-01"/></releases>\n'
            printf '</component>\n'
        } > "$directory_payload/usr/share/metainfo/$s_file"
    done
    build_synthetic_appimage "$FILE_ELF" "$directory_payload" \
        "$DIRECTORY_TEMP/$name_image.AppImage" gzip
}

# A well-formed one, a second component for the sharing case, and two malformed shapes.
build_with_metainfo plain probe "Probe App" \
    "org.example.Probe.metainfo.xml:org.example.Probe:probe.desktop"
build_with_metainfo shared-a shareda "Shared A" \
    "org.example.Shared.metainfo.xml:org.example.Shared:shareda.desktop"
build_with_metainfo shared-b sharedb "Shared B" \
    "org.example.Shared.metainfo.xml:org.example.Shared:sharedb.desktop"
# The same component twice, in both suffixes, with a .gitkeep beside them: the modern
# suffix wins, one file is installed, and the .gitkeep is left alone.
build_with_metainfo double double "Double App" \
    "org.example.Double.appdata.xml:org.example.Double:double.desktop" \
    "org.example.Double.metainfo.xml:org.example.Double:double.desktop"
printf '' > "$DIRECTORY_TEMP/payload-double/usr/share/metainfo/.gitkeep"
# The launchable names a launcher nobody writes.
build_with_metainfo mismatch mismatch "Mismatch App" \
    "org.example.Mismatch.metainfo.xml:org.example.Mismatch:somewhere-else.desktop"
# A metadata file with no component id: it cannot be installed under a name.
build_with_metainfo nocid nocid "No Component Id" \
    "broken.metainfo.xml::nocid.desktop"

DIRECTORY_XDG="$DIRECTORY_TEMP/xdg"
DIRECTORY_DATA="$DIRECTORY_XDG/home/.local/share"
DIRECTORY_METAINFO="$DIRECTORY_DATA/metainfo"
mkdir -p "$DIRECTORY_DATA" "$DIRECTORY_XDG/home/.config" "$DIRECTORY_XDG/share" \
    "$DIRECTORY_XDG/etc"

run_in_sandbox() {
    env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_XDG/home" \
        XDG_DATA_HOME="$DIRECTORY_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
        XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
        "$@"
}

run_tool() {
    run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" "$@"
}

echo "=== the plan says which component will be installed, and under what name ==="
run_tool plan "$DIRECTORY_TEMP/plain.AppImage" > "$DIRECTORY_TEMP/plan.txt" 2>&1
grep -q '^appstream:' "$DIRECTORY_TEMP/plan.txt" \
    || fail_test "plan does not report the AppStream metadata: $(cat "$DIRECTORY_TEMP/plan.txt")"
grep -q 'org.example.Probe.metainfo.xml -> org.example.Probe.xml' "$DIRECTORY_TEMP/plan.txt" \
    || fail_test "plan does not name the component file it would install"

echo "=== install puts it where a catalogue reads it ==="
run_tool install --yes --no-move "$DIRECTORY_TEMP/plain.AppImage" > /dev/null
if [ ! -f "$DIRECTORY_METAINFO/org.example.Probe.xml" ]; then
    fail_test "the AppStream metadata was not installed: $(ls "$DIRECTORY_METAINFO" 2>&1)"
fi
grep -q '<id>org.example.Probe</id>' "$DIRECTORY_METAINFO/org.example.Probe.xml" \
    || fail_test "the installed file is not the payload's metadata"
grep -q "appstream_package=$DIRECTORY_METAINFO/org.example.Probe.xml|" \
    "$DIRECTORY_DATA"/gnome-appimage-integration/*.manifest \
    || fail_test "the record does not name the AppStream file it wrote"
# The file name is the component id, not the payload's file name.
if [ -e "$DIRECTORY_METAINFO/org.example.Probe.metainfo.xml" ]; then
    fail_test "the metadata was installed under the payload's file name"
fi

echo "=== uninstall takes it away again ==="
identifier=$(run_tool list | awk '$3 ~ /probe.desktop$/ {print $1}' | head -1)
run_tool uninstall --identifier "$identifier" > /dev/null
if [ -e "$DIRECTORY_METAINFO/org.example.Probe.xml" ]; then
    fail_test "uninstall left the AppStream metadata behind"
fi

echo "=== one component named twice is installed once, and the .gitkeep is left alone ==="
run_tool install --yes --no-move "$DIRECTORY_TEMP/double.AppImage" > /dev/null
if [ ! -f "$DIRECTORY_METAINFO/org.example.Double.xml" ]; then
    fail_test "the doubled component was not installed"
fi
count_double=$(find "$DIRECTORY_METAINFO" -name 'org.example.Double*' | wc -l)
if [ "$count_double" != "1" ]; then
    fail_test "the component was installed $count_double times, not once"
fi
if [ -e "$DIRECTORY_METAINFO/.gitkeep" ]; then
    fail_test "a file that is not AppStream metadata was installed"
fi
identifier=$(run_tool list | awk '$3 ~ /double.desktop$/ {print $1}' | head -1)
run_tool uninstall --identifier "$identifier" > /dev/null

echo "=== a component two integrations share survives the first of them going ==="
run_tool install --yes --no-move "$DIRECTORY_TEMP/shared-a.AppImage" > /dev/null
run_tool install --yes --no-move "$DIRECTORY_TEMP/shared-b.AppImage" > /dev/null
if [ ! -f "$DIRECTORY_METAINFO/org.example.Shared.xml" ]; then
    fail_test "the shared component was not installed"
fi
identifier_a=$(run_tool list | awk '$3 ~ /shareda.desktop$/ {print $1}' | head -1)
identifier_b=$(run_tool list | awk '$3 ~ /sharedb.desktop$/ {print $1}' | head -1)
if [ -z "$identifier_a" ] || [ -z "$identifier_b" ]; then
    fail_test "the two integrations were not both recorded"
fi
run_tool uninstall --identifier "$identifier_a" > /dev/null
if [ ! -f "$DIRECTORY_METAINFO/org.example.Shared.xml" ]; then
    fail_test "the first uninstall removed a component the other integration still needs"
fi
run_tool uninstall --identifier "$identifier_b" > /dev/null
if [ -e "$DIRECTORY_METAINFO/org.example.Shared.xml" ]; then
    fail_test "the last uninstall left the component behind"
fi
if [ -e "$DIRECTORY_DATA/gnome-appimage-integration/backup/appstream-org.example.Shared.xml" ]; then
    fail_test "the shared component left a backup behind"
fi

echo "=== a file that was already there is put back, not deleted ==="
mkdir -p "$DIRECTORY_METAINFO"
printf '<component><id>org.example.Foreign</id><name>the distribution has this one</name></component>' \
    > "$DIRECTORY_METAINFO/org.example.Foreign.xml"
# A payload whose component id is the one already on disk.
build_with_metainfo foreign foreign "Foreign App" \
    "foreign.metainfo.xml:org.example.Foreign:foreign.desktop"
run_tool install --yes --no-move "$DIRECTORY_TEMP/foreign.AppImage" > /dev/null
if grep -q 'the distribution has this one' "$DIRECTORY_METAINFO/org.example.Foreign.xml"; then
    fail_test "the payload's metadata did not replace the file that was there"
fi
identifier=$(run_tool list | awk '$3 ~ /foreign.desktop$/ {print $1}' | head -1)
run_tool uninstall --identifier "$identifier" > /dev/null
if ! grep -q 'the distribution has this one' "$DIRECTORY_METAINFO/org.example.Foreign.xml" 2>/dev/null; then
    fail_test "uninstall did not put back the file that was there before"
fi

echo "=== an AppStream file that cannot be backed up is left unchanged ==="
rm -rf "$DIRECTORY_DATA/gnome-appimage-integration"
mkdir -p "$DIRECTORY_DATA/gnome-appimage-integration"
printf 'not a directory' > "$DIRECTORY_DATA/gnome-appimage-integration/backup"
if run_tool install --yes --no-move "$DIRECTORY_TEMP/foreign.AppImage" \
        > "$DIRECTORY_TEMP/backup-failure.txt" 2>&1; then
    fail_test "install succeeded although the AppStream backup could not be written"
fi
grep -q 'cannot back up the existing AppStream metadata' "$DIRECTORY_TEMP/backup-failure.txt" \
    || fail_test "the refusal does not name the AppStream backup failure: $(cat "$DIRECTORY_TEMP/backup-failure.txt")"
if ! grep -q 'the distribution has this one' "$DIRECTORY_METAINFO/org.example.Foreign.xml" 2>/dev/null; then
    fail_test "the existing AppStream file was overwritten although its backup failed"
fi

echo "=== a filename version is read whole and a leading v is not part of it ==="
PAYLOAD_FILENAME="$DIRECTORY_TEMP/payload-filename-version"
mkdir -p "$PAYLOAD_FILENAME/usr/share/icons/hicolor/48x48/apps"
printf 'png' > "$PAYLOAD_FILENAME/usr/share/icons/hicolor/48x48/apps/filenameversion.png"
printf 'diricon' > "$PAYLOAD_FILENAME/.DirIcon"
cat > "$PAYLOAD_FILENAME/org.example.FilenameVersion.desktop" <<'ENTRY'
[Desktop Entry]
Type=Application
Name=Filename Version
Exec=filenameversion %U
Icon=filenameversion
Categories=Utility;
ENTRY
build_synthetic_appimage "$FILE_ELF" "$PAYLOAD_FILENAME" \
    "$DIRECTORY_TEMP/OrcaSlicer_Linux_AppImage_Ubuntu2404_V2.4.2_62a8fff.AppImage" gzip
run_tool explain --json \
    "$DIRECTORY_TEMP/OrcaSlicer_Linux_AppImage_Ubuntu2404_V2.4.2_62a8fff.AppImage" \
    > "$DIRECTORY_TEMP/filename-version.json" 2>/dev/null || true
python3 - "$DIRECTORY_TEMP/filename-version.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
assert data["version"] == "2.4.2", data["version"]
assert data["version_source"] == "filename", data["version_source"]
print("filename version ok")
PYTHON

echo "=== AppStream chooses the highest release, not the first one listed ==="
PAYLOAD_HIGHEST="$DIRECTORY_TEMP/payload-highest-release"
mkdir -p "$PAYLOAD_HIGHEST/usr/share/metainfo" \
    "$PAYLOAD_HIGHEST/usr/share/icons/hicolor/48x48/apps"
printf 'png' > "$PAYLOAD_HIGHEST/usr/share/icons/hicolor/48x48/apps/highest.png"
printf 'diricon' > "$PAYLOAD_HIGHEST/.DirIcon"
cat > "$PAYLOAD_HIGHEST/org.example.Highest.desktop" <<'ENTRY'
[Desktop Entry]
Type=Application
Name=Highest Release
Exec=highest %U
Icon=highest
Categories=Utility;
ENTRY
cat > "$PAYLOAD_HIGHEST/usr/share/metainfo/org.example.Highest.metainfo.xml" <<'XML'
<?xml version="1.0" encoding="UTF-8"?>
<component type="desktop-application">
  <id>org.example.Highest</id>
  <name>Highest Release</name>
  <launchable type="desktop-id">org.example.Highest.desktop</launchable>
  <releases>
    <release version="1.2.3" date="2025-01-01"/>
    <release version="1.10.0" date="2026-01-01"/>
    <release version="1.9.0" date="2025-06-01"/>
  </releases>
</component>
XML
build_synthetic_appimage "$FILE_ELF" "$PAYLOAD_HIGHEST" "$DIRECTORY_TEMP/Highest.AppImage" gzip
run_tool explain --json "$DIRECTORY_TEMP/Highest.AppImage" \
    > "$DIRECTORY_TEMP/highest-release.json" 2>/dev/null || true
python3 - "$DIRECTORY_TEMP/highest-release.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
assert data["version"] == "1.10.0", data["version"]
assert data["version_source"] == "AppStream", data["version_source"]
print("highest AppStream release ok")
PYTHON

echo "=== a launchable nobody writes is reported ==="
run_tool plan "$DIRECTORY_TEMP/mismatch.AppImage" > "$DIRECTORY_TEMP/mismatch.txt" 2>&1
grep -q 'says it launches somewhere-else.desktop' "$DIRECTORY_TEMP/mismatch.txt" \
    || fail_test "a launchable that names no launcher was not reported: $(cat "$DIRECTORY_TEMP/mismatch.txt")"
run_tool explain --json "$DIRECTORY_TEMP/mismatch.AppImage" \
    > "$DIRECTORY_TEMP/mismatch.json" 2>/dev/null || true
python3 - "$DIRECTORY_TEMP/mismatch.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
explanations = data.get("explanations", [])
assert any("launchable" in text and "desktop" in text for text in explanations), explanations
print("launchable explanation ok")
PYTHON

echo "=== metadata with no component id is reported and explained ==="
run_tool plan "$DIRECTORY_TEMP/nocid.AppImage" > "$DIRECTORY_TEMP/nocid.txt" 2>&1
grep -q 'AppStream metadata names no component' "$DIRECTORY_TEMP/nocid.txt" \
    || fail_test "metadata with no component id was not reported: $(cat "$DIRECTORY_TEMP/nocid.txt")"
run_tool explain --json "$DIRECTORY_TEMP/nocid.AppImage" \
    > "$DIRECTORY_TEMP/nocid.json" 2>/dev/null || true
python3 - "$DIRECTORY_TEMP/nocid.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
explanations = data.get("explanations", [])
assert any("AppStream" in text and "component" in text for text in explanations), explanations
print("missing-component explanation ok")
PYTHON

pass_test "appstream metadata"
