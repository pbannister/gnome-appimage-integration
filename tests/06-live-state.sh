#!/bin/sh
#
# Tool-gated test: the live-state scripts.
#
# scripts/live-state-snapshot.sh writes a restore point, scripts/live-state-reset.sh
# returns the desktop to a clean start, and scripts/live-state-restore.sh puts the
# integrations back.  The real desktop is never touched: every path, including the
# restore point, is under a temporary directory.
#
# Prerequisites: mksquashfs, od, and a 64-bit little-endian host ELF.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1; then
    echo "SKIP: mksquashfs or od is not available (tool-gated)"
    pass_test "live state (no mksquashfs)"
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
    pass_test "live state (no host ELF)"
    exit 0
fi

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

# ---------------------------------------------------------------------------
# Two AppImages to integrate.

build_probe() { # <stem> <name> <extra-desktop-line>
    directory_payload="$DIRECTORY_TEMP/payload-$1"
    mkdir -p "$directory_payload/usr/share/icons/hicolor/48x48/apps"
    printf 'png-bytes' > "$directory_payload/usr/share/icons/hicolor/48x48/apps/$1.png"
    printf 'diricon' > "$directory_payload/.DirIcon"
    {
        printf '[Desktop Entry]\n'
        printf 'Type=Application\n'
        printf 'Name=%s\n' "$2"
        printf 'Exec=%s %%F\n' "$1"
        printf 'Icon=%s\n' "$1"
        printf 'MimeType=application/x-%s;\n' "$1"
        [ -z "$3" ] || printf '%s\n' "$3"
    } > "$directory_payload/$1.desktop"
    build_synthetic_appimage "$FILE_ELF" "$directory_payload" \
        "$DIRECTORY_TEMP/$1.AppImage" gzip
}

build_probe probe-one "Probe One" "StartupWMClass=ProbeOne"
build_probe probe-two "Probe Two" ""
# No window class at all: the record then has two empty columns in a row, which is the
# shape that made a tab-separated restore point mis-parse.
build_probe probe-three "Probe Three" ""

# ---------------------------------------------------------------------------
# A sandbox desktop, with one file from another tool and one orphan from an earlier run
# of this one, to prove the reset is narrow.

DIRECTORY_XDG="$DIRECTORY_TEMP/xdg"
DIRECTORY_CORPUS="$DIRECTORY_TEMP/work"
DIRECTORY_DATA="$DIRECTORY_XDG/home/.local/share"
mkdir -p "$DIRECTORY_DATA/applications" "$DIRECTORY_DATA/mime/packages" \
    "$DIRECTORY_DATA/icons/hicolor/48x48/apps" "$DIRECTORY_XDG/home/.config" \
    "$DIRECTORY_XDG/share" "$DIRECTORY_XDG/etc"

printf '[Desktop Entry]\nType=Application\nName=Other Tool App\nExec=/bin/true\n' \
    > "$DIRECTORY_DATA/applications/other-tool.desktop"
printf '<mime-info/>' > "$DIRECTORY_DATA/mime/packages/appimage.xml"
printf '<mime-info/>' > "$DIRECTORY_DATA/mime/packages/appimagekit_deadbeef_other.xml"
printf 'png' > "$DIRECTORY_DATA/icons/hicolor/48x48/apps/appimage_other-tool.png"
printf '[Desktop Entry]\nType=Application\nName=Orphan\nExec=/bin/true\nX-Integrated-By=gnome-appimage-integration\n' \
    > "$DIRECTORY_DATA/applications/orphan.desktop"
# The handler's own entry carries the same marker but is not an integration: it is a
# desktop registration the owner chose, and the reset must leave it registered.
printf '[Desktop Entry]\nType=Application\nName=AppImage Activator\nExec=/bin/true handle %%f\nX-Integrated-By=gnome-appimage-integration\n' \
    > "$DIRECTORY_DATA/applications/appimage-activator.desktop"
printf '<mime-info/>' > "$DIRECTORY_DATA/mime/packages/0123456789abcdef_orphan.xml"
printf 'png' > "$DIRECTORY_DATA/icons/hicolor/48x48/apps/appimage_01234567_orphan.png"
ln -s /nonexistent-target "$DIRECTORY_DATA/mime/packages/0123456789abcdef_brokenlink.xml"
ln -s /nonexistent-target "$DIRECTORY_DATA/icons/hicolor/48x48/apps/appimage_01234567_brokenlink.png"

# The handler's record and the MIME definition it backed up.  Both belong to the handler,
# which stays registered, so both must survive a reset -- removing the record while
# leaving the registration is what makes `handler uninstall` fail.
mkdir -p "$DIRECTORY_DATA/gnome-appimage-integration/backup"
printf 'handler_desktop=%s\n' "$DIRECTORY_DATA/applications/appimage-activator.desktop" \
    > "$DIRECTORY_DATA/gnome-appimage-integration/appimage-activator.manifest"
printf '<mime-info/>' > "$DIRECTORY_DATA/gnome-appimage-integration/backup/appimage.xml"
printf '[Desktop Entry]\nType=Application\nName=My App\nExec=/bin/true\n' \
    > "$DIRECTORY_DATA/gnome-appimage-integration/backup/My App.desktop"
ln -s /nonexistent-target "$DIRECTORY_DATA/gnome-appimage-integration/0123456789abcdef_orphan.manifest"
ln -s /nonexistent-target "$DIRECTORY_DATA/gnome-appimage-integration/backup/orphan-link.desktop"

run_sandboxed() {
    env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_XDG/home" \
        XDG_DATA_HOME="$DIRECTORY_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
        XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
        APPIMAGE_CORPUS_DIR="$DIRECTORY_CORPUS" \
        APPIMAGE_INTEGRATE="$DIRECTORY_BUILD/appimage-integrate" \
        "$@"
}

echo "=== three integrations, one with a chosen class and name, one with no class ==="
run_sandboxed "$DIRECTORY_BUILD/appimage-integrate" install --yes --no-move \
    "$DIRECTORY_TEMP/probe-one.AppImage" > /dev/null
run_sandboxed "$DIRECTORY_BUILD/appimage-integrate" install --yes --no-move \
    --wm-class Chosen --name "Renamed App" "$DIRECTORY_TEMP/probe-two.AppImage" > /dev/null
run_sandboxed "$DIRECTORY_BUILD/appimage-integrate" install --yes --no-move \
    "$DIRECTORY_TEMP/probe-three.AppImage" > /dev/null
if [ "$(run_sandboxed "$DIRECTORY_BUILD/appimage-integrate" list | wc -l)" != "3" ]; then
    fail_test "the three AppImages were not integrated"
fi

echo "=== the snapshot records what a restore needs ==="
run_sandboxed sh "$REPOSITORY_ROOT/scripts/live-state-snapshot.sh" > "$DIRECTORY_TEMP/snapshot.txt" 2>&1
FILE_RESTORE=$(ls -1t "$DIRECTORY_CORPUS"/live-state/restore-point-*.tsv | head -1)
if [ -z "$FILE_RESTORE" ] || [ ! -f "$FILE_RESTORE" ]; then
    fail_test "no restore point was written: $(cat "$DIRECTORY_TEMP/snapshot.txt")"
fi
ROWS=$(grep -vc '^#' "$FILE_RESTORE" || true)
if [ "$ROWS" != "3" ]; then
    fail_test "the restore point has $ROWS rows, not 3: $(cat "$FILE_RESTORE")"
fi
grep -q 'Renamed App' "$FILE_RESTORE" || fail_test "the restore point lost the chosen Name"
grep -q 'Chosen' "$FILE_RESTORE" || fail_test "the restore point lost the chosen class"

echo "=== two snapshots in the same second get separate files ==="
REAL_DATE=$(command -v date)
DIRECTORY_FAKE_DATE="$DIRECTORY_TEMP/fake-clock"
mkdir -p "$DIRECTORY_FAKE_DATE"
cat > "$DIRECTORY_FAKE_DATE/date" <<EOF
#!/bin/sh
if [ "\${1:-}" = "+%Y%m%d-%H%M%S" ]; then
    printf '%s\n' '19991231-235959'
    exit 0
fi
exec "$REAL_DATE" "\$@"
EOF
chmod 755 "$DIRECTORY_FAKE_DATE/date"
COUNT_BEFORE=$(ls -1 "$DIRECTORY_CORPUS"/live-state/restore-point-*.tsv | wc -l)
for snapshot_number in 1 2; do
    run_sandboxed env PATH="$DIRECTORY_FAKE_DATE:$PATH" \
        sh "$REPOSITORY_ROOT/scripts/live-state-snapshot.sh" \
        > "$DIRECTORY_TEMP/same-second-$snapshot_number.txt" 2>&1 \
        || fail_test "a fixed-clock snapshot failed: $(cat "$DIRECTORY_TEMP/same-second-$snapshot_number.txt")"
done
COUNT_AFTER=$(ls -1 "$DIRECTORY_CORPUS"/live-state/restore-point-*.tsv | wc -l)
if [ "$COUNT_AFTER" -ne "$((COUNT_BEFORE + 2))" ]; then
    fail_test "two snapshots in one second produced $((COUNT_AFTER - COUNT_BEFORE)) file(s)"
fi
for file_same_second in \
    "$DIRECTORY_CORPUS/live-state/restore-point-19991231-235959.tsv" \
    "$DIRECTORY_CORPUS/live-state/restore-point-19991231-235959-2.tsv"; do
    if [ ! -f "$file_same_second" ]; then
        fail_test "the same-second snapshot file is missing: $file_same_second"
    fi
done

# The launchers as they stand, for comparison after the restore.
for file_entry in "$DIRECTORY_DATA"/applications/probe-*.desktop; do
    cp "$file_entry" "$DIRECTORY_TEMP/before-$(basename "$file_entry")"
done

echo "=== the reset removes this tool's state and nothing else ==="
run_sandboxed sh "$REPOSITORY_ROOT/scripts/live-state-reset.sh" > "$DIRECTORY_TEMP/reset.txt" 2>&1
if [ -n "$(run_sandboxed "$DIRECTORY_BUILD/appimage-integrate" list)" ]; then
    fail_test "the reset left an integration recorded: $(cat "$DIRECTORY_TEMP/reset.txt")"
fi
if [ -e "$DIRECTORY_DATA/applications/probe-one.desktop" ] \
    || [ -e "$DIRECTORY_DATA/applications/probe-two.desktop" ] \
    || [ -e "$DIRECTORY_DATA/applications/probe-three.desktop" ]; then
    fail_test "the reset left an integration launcher behind"
fi
if [ -e "$DIRECTORY_DATA/applications/orphan.desktop" ]; then
    fail_test "the reset left an orphaned launcher behind"
fi
if [ -e "$DIRECTORY_DATA/mime/packages/0123456789abcdef_orphan.xml" ]; then
    fail_test "the reset left an orphaned MIME definition behind"
fi
if [ -e "$DIRECTORY_DATA/icons/hicolor/48x48/apps/appimage_01234567_orphan.png" ]; then
    fail_test "the reset left an orphaned icon behind"
fi
for file_broken_link in \
    "$DIRECTORY_DATA/mime/packages/0123456789abcdef_brokenlink.xml" \
    "$DIRECTORY_DATA/icons/hicolor/48x48/apps/appimage_01234567_brokenlink.png" \
    "$DIRECTORY_DATA/gnome-appimage-integration/0123456789abcdef_orphan.manifest" \
    "$DIRECTORY_DATA/gnome-appimage-integration/backup/orphan-link.desktop"; do
    if [ -e "$file_broken_link" ] || [ -L "$file_broken_link" ]; then
        fail_test "the reset left a dangling integration symlink behind: $file_broken_link"
    fi
done
# Another tool's files, and the shared definition, are not this tool's to remove.
for file_kept in "$DIRECTORY_DATA/applications/other-tool.desktop" \
    "$DIRECTORY_DATA/applications/appimage-activator.desktop" \
    "$DIRECTORY_DATA/mime/packages/appimage.xml" \
    "$DIRECTORY_DATA/mime/packages/appimagekit_deadbeef_other.xml" \
    "$DIRECTORY_DATA/icons/hicolor/48x48/apps/appimage_other-tool.png" \
    "$DIRECTORY_DATA/gnome-appimage-integration/appimage-activator.manifest" \
    "$DIRECTORY_DATA/gnome-appimage-integration/backup/appimage.xml"; do
    if [ ! -e "$file_kept" ]; then
        fail_test "the reset removed a file that is not this tool's: $file_kept"
    fi
done
if ls "$DIRECTORY_DATA"/mime/packages/*_probe-*.xml > /dev/null 2>&1; then
    fail_test "the reset left an integration MIME definition behind"
fi
if [ -e "$DIRECTORY_DATA/gnome-appimage-integration/backup/My App.desktop" ]; then
    fail_test "the reset left a displaced-launcher backup whose name has a space behind"
fi

echo "=== the restore puts the integrations back as they were ==="
run_sandboxed sh "$REPOSITORY_ROOT/scripts/live-state-restore.sh" "$FILE_RESTORE" \
    > "$DIRECTORY_TEMP/restore.txt" 2>&1 \
    || fail_test "the restore failed: $(cat "$DIRECTORY_TEMP/restore.txt")"
if [ "$(run_sandboxed "$DIRECTORY_BUILD/appimage-integrate" list | wc -l)" != "3" ]; then
    fail_test "the restore did not put all three integrations back"
fi
for file_before in "$DIRECTORY_TEMP"/before-*.desktop; do
    file_entry="$DIRECTORY_DATA/applications/$(basename "$file_before" | sed 's/^before-//')"
    if [ ! -f "$file_entry" ]; then
        fail_test "the restore did not write $file_entry"
    fi
    for key in Name Icon StartupWMClass; do
        expected=$(grep "^$key=" "$file_before" || true)
        actual=$(grep "^$key=" "$file_entry" || true)
        if [ "$expected" != "$actual" ]; then
            fail_test "$(basename "$file_entry"): $key is '$actual', was '$expected'"
        fi
    done
done
if [ -e "$DIRECTORY_DATA/applications/orphan.desktop" ]; then
    fail_test "the restore resurrected an orphaned launcher"
fi

echo "=== restore checks only the launcher Exec line ==="
DIRECTORY_FAKE_TOOL="$DIRECTORY_TEMP/fake-integrate"
cat > "$DIRECTORY_FAKE_TOOL" <<'FAKE_EOF'
#!/bin/sh
desktop_id=
last=
while [ $# -gt 0 ]; do
    case "$1" in
        --desktop-file-name) desktop_id=$2; shift ;;
        --icon-name) shift ;;
    esac
    last=$1
    shift
done
mkdir -p "$XDG_DATA_HOME/applications"
cat > "$XDG_DATA_HOME/applications/$desktop_id" <<ENTRY
[Desktop Entry]
Type=Application
Name=Fake
Exec=/bin/false
Comment=$last
ENTRY
FAKE_EOF
chmod 755 "$DIRECTORY_FAKE_TOOL"
FILE_FAKE_RESTORE="$DIRECTORY_TEMP/fake-restore.tsv"
printf 'fake\t%s\t%s\tfake.desktop\t%s\t\t\t\tFake\t%s\n' \
    "$DIRECTORY_TEMP/probe-one.AppImage" "$DIRECTORY_TEMP/probe-one.AppImage" \
    "$DIRECTORY_DATA/applications/fake.desktop" "$DIRECTORY_XDG/home/Applications" \
    > "$FILE_FAKE_RESTORE"
if env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_XDG/home" XDG_DATA_HOME="$DIRECTORY_DATA" \
        APPIMAGE_CORPUS_DIR="$DIRECTORY_CORPUS" APPIMAGE_INTEGRATE="$DIRECTORY_FAKE_TOOL" \
        sh "$REPOSITORY_ROOT/scripts/live-state-restore.sh" "$FILE_FAKE_RESTORE" \
        > "$DIRECTORY_TEMP/fake-restore.txt" 2>&1; then
    fail_test "restore accepted a launcher whose Exec does not run the AppImage"
fi
grep -q 'Exec= does not name' "$DIRECTORY_TEMP/fake-restore.txt" \
    || fail_test "the restore failure does not name Exec: $(cat "$DIRECTORY_TEMP/fake-restore.txt")"

echo "=== restore checks launcher fields only in Desktop Entry ==="
DIRECTORY_FAKE_GROUPS="$DIRECTORY_TEMP/fake-integrate-groups"
cat > "$DIRECTORY_FAKE_GROUPS" <<'FAKE_GROUPS_EOF'
#!/bin/sh
desktop_id=
last=
while [ $# -gt 0 ]; do
    case "$1" in
        --desktop-file-name) desktop_id=$2; shift ;;
        --icon-name|--wm-class) shift ;;
    esac
    last=$1
    shift
done
mkdir -p "$XDG_DATA_HOME/applications"
cat > "$XDG_DATA_HOME/applications/$desktop_id" <<ENTRY
[Desktop Entry]
Type=Application
Name=WrongName
Exec=$last
Comment=generated

[Desktop Action Probe]
Name=ExpectedName
Icon=expected-icon
StartupWMClass=ExpectedClass
ENTRY
FAKE_GROUPS_EOF
chmod 755 "$DIRECTORY_FAKE_GROUPS"
FILE_GROUPS_RESTORE="$DIRECTORY_TEMP/groups-restore.tsv"
printf 'groups\t%s\t%s\tgroups.desktop\t%s\texpected-icon\tExpectedClass\toverride\tExpectedName\t%s\n' \
    "$DIRECTORY_TEMP/probe-one.AppImage" "$DIRECTORY_TEMP/probe-one.AppImage" \
    "$DIRECTORY_DATA/applications/groups.desktop" "$DIRECTORY_XDG/home/Applications" \
    > "$FILE_GROUPS_RESTORE"
if env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_XDG/home" XDG_DATA_HOME="$DIRECTORY_DATA" \
        APPIMAGE_CORPUS_DIR="$DIRECTORY_CORPUS" APPIMAGE_INTEGRATE="$DIRECTORY_FAKE_GROUPS" \
        sh "$REPOSITORY_ROOT/scripts/live-state-restore.sh" "$FILE_GROUPS_RESTORE" \
        > "$DIRECTORY_TEMP/groups-restore.txt" 2>&1; then
    fail_test "restore accepted launcher fields that were only in an action group"
fi
for field_message in 'Name= is not ExpectedName' 'Icon= is not expected-icon' \
    'StartupWMClass= is not ExpectedClass'; do
    grep -qF "$field_message" "$DIRECTORY_TEMP/groups-restore.txt" \
        || fail_test "the restore failure did not name $field_message: $(cat "$DIRECTORY_TEMP/groups-restore.txt")"
done

echo "=== the snapshot reads the name from Desktop Entry ==="
DIRECTORY_SNAPSHOT_ORDER="$DIRECTORY_TEMP/snapshot-order"
DIRECTORY_SNAPSHOT_ORDER_DATA="$DIRECTORY_SNAPSHOT_ORDER/home/.local/share"
mkdir -p "$DIRECTORY_SNAPSHOT_ORDER_DATA/applications" \
    "$DIRECTORY_SNAPSHOT_ORDER_DATA/gnome-appimage-integration" \
    "$DIRECTORY_SNAPSHOT_ORDER/work" "$DIRECTORY_SNAPSHOT_ORDER/home/.config"
cat > "$DIRECTORY_SNAPSHOT_ORDER_DATA/applications/order.desktop" <<'ENTRY'
[Desktop Action Dummy]
Name=Wrong Action Name
Exec=/bin/true

[Desktop Entry]
Type=Application
Name=Right Main Name
Exec=/bin/true
ENTRY
printf 'identifier=order\nappimage_path=%s\nsource_path=%s\ndesktop_id=order.desktop\ndesktop_entry=%s\nicon_name=order\n' \
    "$DIRECTORY_TEMP/probe-one.AppImage" "$DIRECTORY_TEMP/probe-one.AppImage" \
    "$DIRECTORY_SNAPSHOT_ORDER_DATA/applications/order.desktop" \
    > "$DIRECTORY_SNAPSHOT_ORDER_DATA/gnome-appimage-integration/order.manifest"
env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
    HOME="$DIRECTORY_SNAPSHOT_ORDER/home" \
    XDG_DATA_HOME="$DIRECTORY_SNAPSHOT_ORDER_DATA" \
    APPIMAGE_CORPUS_DIR="$DIRECTORY_SNAPSHOT_ORDER/work" \
    sh "$REPOSITORY_ROOT/scripts/live-state-snapshot.sh" \
    > "$DIRECTORY_SNAPSHOT_ORDER/snapshot.txt" 2>&1 \
    || fail_test "the ordered-group snapshot failed: $(cat "$DIRECTORY_SNAPSHOT_ORDER/snapshot.txt")"
FILE_ORDER_RESTORE=$(ls -1 "$DIRECTORY_SNAPSHOT_ORDER/work/live-state"/restore-point-*.tsv | head -1)
if [ "$(awk -F"$(printf '\t')" '!/^#/ {print $9}' "$FILE_ORDER_RESTORE")" != "Right Main Name" ]; then
    fail_test "the snapshot took Name from the wrong group: $(cat "$FILE_ORDER_RESTORE")"
fi

echo "=== a dry-run reset creates nothing in the corpus ==="
DIRECTORY_DRY_CORPUS="$DIRECTORY_TEMP/dry-corpus"
DIRECTORY_DRY_TMP="$DIRECTORY_TEMP/dry-tmp"
mkdir -p "$DIRECTORY_DRY_TMP"
run_sandboxed env APPIMAGE_CORPUS_DIR="$DIRECTORY_DRY_CORPUS" \
    TMPDIR="$DIRECTORY_DRY_TMP" NO_SNAPSHOT=1 \
    sh "$REPOSITORY_ROOT/scripts/live-state-reset.sh" --dry-run \
    > "$DIRECTORY_TEMP/dry-reset.txt" 2>&1 \
    || fail_test "the dry-run reset failed: $(cat "$DIRECTORY_TEMP/dry-reset.txt")"
if [ -e "$DIRECTORY_DRY_CORPUS" ]; then
    fail_test "a dry-run reset created the corpus directory"
fi
if find "$DIRECTORY_DRY_TMP" -mindepth 1 -print -quit | grep -q .; then
    fail_test "a dry-run reset left a sweep temporary file behind"
fi

pass_test "live state snapshot, reset, and restore"
