#!/bin/sh
#
# Tool-gated test: uninstall reports a file it cannot remove instead of claiming success.
# Prerequisites: mksquashfs, od, and a 64-bit little-endian host ELF.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1; then
    echo "SKIP: mksquashfs or od is not available (tool-gated)"
    pass_test "uninstall failure (no mksquashfs)"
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
    pass_test "uninstall failure (no host ELF)"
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

run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    "$DIRECTORY_TEMP/Probe.AppImage" > /dev/null 2>&1
IDENTIFIER=$(run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" list | awk '{print $1}')
FILE_LAUNCHER="$DIRECTORY_DATA/applications/org.example.Probe.desktop"
FILE_MANIFEST="$DIRECTORY_DATA/gnome-appimage-integration/$IDENTIFIER.manifest"
rm -f "$FILE_LAUNCHER"
mkdir "$FILE_LAUNCHER"
printf 'keep' > "$FILE_LAUNCHER/keep"

if run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" uninstall --identifier "$IDENTIFIER" \
        > "$DIRECTORY_TEMP/uninstall.txt" 2>&1; then
    fail_test "uninstall reported success although the launcher could not be removed"
fi
grep -q 'cannot remove launcher' "$DIRECTORY_TEMP/uninstall.txt" \
    || fail_test "the refusal does not name the launcher: $(cat "$DIRECTORY_TEMP/uninstall.txt")"
if [ ! -f "$FILE_MANIFEST" ]; then
    fail_test "uninstall removed its record although the launcher could not be removed"
fi

echo "=== uninstall reports a displaced launcher it cannot restore ==="
rm -rf "$FILE_LAUNCHER"
printf 'not a directory' > "$DIRECTORY_DATA/applications/blocked"
FILE_RESTORE_BACKUP="$DIRECTORY_TEMP/legacy.Probe.desktop"
printf '[Desktop Entry]\nType=Application\nName=Legacy Probe\nExec=/bin/true\n' \
    > "$FILE_RESTORE_BACKUP"
printf 'removed_conflict=%s|%s\n' \
    "$DIRECTORY_DATA/applications/blocked/legacy.Probe.desktop" "$FILE_RESTORE_BACKUP" \
    >> "$FILE_MANIFEST"
if run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" uninstall --identifier "$IDENTIFIER" \
        > "$DIRECTORY_TEMP/uninstall-restore.txt" 2>&1; then
    fail_test "uninstall reported success although a displaced launcher could not be restored"
fi
grep -q 'cannot restore a displaced launcher' "$DIRECTORY_TEMP/uninstall-restore.txt" \
    || fail_test "the refusal does not name the restore failure: $(cat "$DIRECTORY_TEMP/uninstall-restore.txt")"
if [ ! -f "$FILE_MANIFEST" ]; then
    fail_test "uninstall removed its record although a displaced launcher could not be restored"
fi
if [ ! -f "$FILE_RESTORE_BACKUP" ]; then
    fail_test "uninstall removed the backup although it could not be restored"
fi

echo "=== install refuses when the backup directory cannot be created ==="
DIRECTORY_BACKUP="$DIRECTORY_TEMP/backup-block"
DIRECTORY_BACKUP_DATA="$DIRECTORY_BACKUP/home/.local/share"
mkdir -p "$DIRECTORY_BACKUP_DATA" "$DIRECTORY_BACKUP/home/.config" \
    "$DIRECTORY_BACKUP/share" "$DIRECTORY_BACKUP/etc"
run_backup_sandbox() {
    env -u DESKTOPINTEGRATION HOME="$DIRECTORY_BACKUP/home" \
        XDG_DATA_HOME="$DIRECTORY_BACKUP_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_BACKUP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_BACKUP/home/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_BACKUP/etc" \
        "$@"
}
run_backup_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    --wm-class FirstClass "$DIRECTORY_TEMP/Probe.AppImage" > /dev/null 2>&1 \
    || fail_test "the first install in the backup sandbox failed"
IDENTIFIER_BACKUP=$(run_backup_sandbox "$DIRECTORY_BUILD/appimage-integrate" list | awk '{print $1}')
FILE_BACKUP_LAUNCHER="$DIRECTORY_BACKUP_DATA/applications/org.example.Probe.desktop"
FILE_BACKUP_MANIFEST="$DIRECTORY_BACKUP_DATA/gnome-appimage-integration/$IDENTIFIER_BACKUP.manifest"
printf 'not a directory' > "$DIRECTORY_BACKUP_DATA/gnome-appimage-integration/backup"
if run_backup_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
        --wm-class SecondClass "$DIRECTORY_TEMP/Probe.AppImage" \
        > "$DIRECTORY_TEMP/backup-failure.txt" 2>&1; then
    fail_test "install succeeded although the backup directory could not be created"
fi
grep -q 'cannot create the backup directory' "$DIRECTORY_TEMP/backup-failure.txt" \
    || fail_test "the refusal does not name the backup directory failure: $(cat "$DIRECTORY_TEMP/backup-failure.txt")"
grep -q '^StartupWMClass=FirstClass$' "$FILE_BACKUP_LAUNCHER" \
    || fail_test "install changed the launcher although the backup directory failed"
grep -q '^startup_wm_class=FirstClass$' "$FILE_BACKUP_MANIFEST" \
    || fail_test "install replaced the record although the backup directory failed"

pass_test "uninstall failure"
exit 0
