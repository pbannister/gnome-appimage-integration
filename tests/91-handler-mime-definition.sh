#!/bin/sh
#
# Tool-gated test: the AppImage MIME definition `handler install` writes when the
# machine has none, and what `handler uninstall` does with it afterwards.
#
# A machine that never had an AppImage definition is what a fresh laptop is.  Most
# systems carry the two AppImage types in shared-mime-info, but nothing there points
# their generic icon at this tool, and a system whose shared-mime-info predates the
# types defines neither.  A definition under $XDG_DATA_HOME/mime outranks the system
# copy, so installing one is what makes the handler's icon and the file type right;
# nothing else in this project installs it.
#
# The real desktop is never touched: every path is under a temporary directory.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

skip_unless_tool xdg-mime

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

DIRECTORY_HOME="$DIRECTORY_TEMP/home"
DIRECTORY_DATA="$DIRECTORY_HOME/.local/share"
mkdir -p "$DIRECTORY_HOME/.config" "$DIRECTORY_TEMP/share"

run_in_sandbox() {
    env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_HOME" \
        XDG_DATA_HOME="$DIRECTORY_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        "$@"
}

FILE_DEFINITION="$DIRECTORY_DATA/mime/packages/appimage.xml"
FILE_ENTRY="$DIRECTORY_DATA/applications/appimage-activator.desktop"
FILE_ICON="$DIRECTORY_DATA/icons/hicolor/scalable/apps/appimage-activator.svg"
FILE_ICON_PNG="$DIRECTORY_DATA/icons/hicolor/48x48/apps/appimage-activator.png"
FILE_ICON_MIME_VND="$DIRECTORY_DATA/icons/hicolor/scalable/mimetypes/application-vnd.appimage.svg"
FILE_ICON_MIME_X="$DIRECTORY_DATA/icons/hicolor/scalable/mimetypes/application-x-appimage.svg"
FILE_ICON_MIME_ISO="$DIRECTORY_DATA/icons/hicolor/scalable/mimetypes/application-x-iso9660-appimage.svg"
FILE_MANIFEST="$DIRECTORY_DATA/gnome-appimage-integration/appimage-activator.manifest"

if [ -e "$FILE_DEFINITION" ]; then
    fail_test "the sandbox already had an AppImage MIME definition"
fi

echo "=== handler install defines the AppImage types when the machine has none ==="
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" handler install \
    > "$DIRECTORY_TEMP/install.txt" 2>&1
if [ ! -f "$FILE_DEFINITION" ]; then
    fail_test "handler install wrote no MIME definition: $(cat "$DIRECTORY_TEMP/install.txt")"
fi
grep -q 'type="application/vnd.appimage"' "$FILE_DEFINITION" \
    || fail_test "the definition does not define application/vnd.appimage"
grep -q 'type="application/x-iso9660-appimage"' "$FILE_DEFINITION" \
    || fail_test "the definition does not define application/x-iso9660-appimage"
grep -q 'generic-icon name="appimage-activator"' "$FILE_DEFINITION" \
    || fail_test "the definition does not point the file icon at the activator"
if [ ! -f "$FILE_ICON" ]; then
    fail_test "handler install did not install the handler icon"
fi
if [ ! -f "$FILE_ICON_PNG" ]; then
    fail_test "handler install did not install a raster copy of the handler icon"
fi
for file_mime_icon in "$FILE_ICON_MIME_VND" "$FILE_ICON_MIME_X" "$FILE_ICON_MIME_ISO"; do
    if [ ! -f "$file_mime_icon" ]; then
        fail_test "handler install did not install the MIME type icon $file_mime_icon"
    fi
done
if [ ! -f "$FILE_ENTRY" ]; then
    fail_test "handler install did not write the handler entry"
fi
grep -q '^mime_created=1$' "$FILE_MANIFEST" \
    || fail_test "the record does not say the definition was this tool's: $(cat "$FILE_MANIFEST")"

echo "=== a second install keeps the definition recorded as this tool's ==="
# Nothing needs rewriting the second time, so the fact has to be carried forward from
# the record; without that the next uninstall would leave the definition behind.
chmod 640 "$FILE_ENTRY"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" handler install \
    > "$DIRECTORY_TEMP/install-two.txt" 2>&1
if [ "$(stat -c %a "$FILE_ENTRY" 2>/dev/null)" != "640" ]; then
    fail_test "the rewritten handler entry lost its mode"
fi
if find "$DIRECTORY_DATA" -name '*.tmp.*' | grep -q .; then
    fail_test "the handler install left a temporary file behind"
fi
grep -q '^mime_package=' "$FILE_MANIFEST" \
    || fail_test "the second install stopped recording the definition"
grep -q '^mime_created=1$' "$FILE_MANIFEST" \
    || fail_test "the second install lost the fact that the definition is this tool's"

echo "=== handler uninstall removes the definition it created ==="
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" handler uninstall \
    > "$DIRECTORY_TEMP/uninstall.txt" 2>&1
if [ -e "$FILE_DEFINITION" ]; then
    fail_test "handler uninstall left the definition it created behind"
fi
if [ -e "$FILE_ENTRY" ]; then
    fail_test "handler uninstall left the handler entry behind"
fi
if [ -e "$FILE_ICON_PNG" ]; then
    fail_test "handler uninstall left a raster handler icon behind"
fi
for file_mime_icon in "$FILE_ICON_MIME_VND" "$FILE_ICON_MIME_X" "$FILE_ICON_MIME_ISO"; do
    if [ -e "$file_mime_icon" ]; then
        fail_test "handler uninstall left the MIME type icon behind: $file_mime_icon"
    fi
done

echo "=== a definition that was already there is restored, not removed ==="
# The other machine's case: another tool, or an earlier install, defined the types.
# That definition is not ours to delete, so install backs it up and uninstall puts it
# back as it was -- including its own generic icon.
mkdir -p "$(dirname -- "$FILE_DEFINITION")"
cat > "$FILE_DEFINITION" <<'XML'
<?xml version="1.0" encoding="UTF-8"?>
<mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info">
  <mime-type type="application/vnd.appimage">
    <comment>AppImage application bundle (Type 2)</comment>
    <generic-icon name="application-x-executable"/>
    <glob pattern="*.AppImage"/>
  </mime-type>
</mime-info>
XML
cp "$FILE_DEFINITION" "$DIRECTORY_TEMP/original.xml"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" handler install \
    > "$DIRECTORY_TEMP/install-three.txt" 2>&1
grep -q 'generic-icon name="appimage-activator"' "$FILE_DEFINITION" \
    || fail_test "handler install did not rewrite an existing definition's icon"
if grep -q '^mime_created=1$' "$FILE_MANIFEST"; then
    fail_test "the record claims a definition that was already there is this tool's"
fi
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" handler uninstall \
    > "$DIRECTORY_TEMP/uninstall-two.txt" 2>&1
if [ ! -f "$FILE_DEFINITION" ]; then
    fail_test "handler uninstall removed a definition that was not its own"
fi
if ! cmp -s "$DIRECTORY_TEMP/original.xml" "$FILE_DEFINITION"; then
    fail_test "handler uninstall did not restore the definition that was there before"
fi

echo "=== paths containing apostrophes reach external helpers intact ==="
DIRECTORY_QUOTE="$DIRECTORY_TEMP/O'Brien data"
DIRECTORY_FAKE_MIME="$DIRECTORY_TEMP/fake-mime-bin"
mkdir -p "$DIRECTORY_QUOTE" "$DIRECTORY_FAKE_MIME"
cat > "$DIRECTORY_FAKE_MIME/update-mime-database" <<'SH'
#!/bin/sh
printf '%s\n' "$1" > "$FAKE_MIME_LOG"
SH
chmod +x "$DIRECTORY_FAKE_MIME/update-mime-database"
FAKE_MIME_LOG="$DIRECTORY_TEMP/fake-mime.log"
env XDG_DATA_HOME="$DIRECTORY_QUOTE" XDG_CONFIG_HOME="$DIRECTORY_QUOTE/config" \
    PATH="$DIRECTORY_FAKE_MIME:$PATH" FAKE_MIME_LOG="$FAKE_MIME_LOG" \
    "$DIRECTORY_BUILD/appimage-integrate" handler install \
    > "$DIRECTORY_TEMP/install-quote.txt" 2>&1
if [ ! -f "$FAKE_MIME_LOG" ]; then
    fail_test "handler install did not invoke update-mime-database for a quoted path"
fi
GOT_MIME_DIR=$(cat "$FAKE_MIME_LOG")
if [ "$GOT_MIME_DIR" != "$DIRECTORY_QUOTE/mime" ]; then
    fail_test "update-mime-database received mangled path: $GOT_MIME_DIR"
fi

echo "=== a state directory that cannot be created is reported ==="
DIRECTORY_BROKEN="$DIRECTORY_TEMP/broken"
DIRECTORY_BROKEN_DATA="$DIRECTORY_BROKEN/home/.local/share"
mkdir -p "$DIRECTORY_BROKEN_DATA" "$DIRECTORY_BROKEN/home/.config"
printf 'not a directory' > "$DIRECTORY_BROKEN_DATA/gnome-appimage-integration"
if env -u DESKTOPINTEGRATION HOME="$DIRECTORY_BROKEN/home" \
        XDG_DATA_HOME="$DIRECTORY_BROKEN_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_BROKEN/home/.config" \
        "$DIRECTORY_BUILD/appimage-integrate" handler install \
        > "$DIRECTORY_TEMP/broken.txt" 2>&1; then
    fail_test "handler install succeeded with an unusable state directory"
fi
grep -q 'cannot create the handler state directory' "$DIRECTORY_TEMP/broken.txt" \
    || fail_test "the refusal does not name the state directory failure: $(cat "$DIRECTORY_TEMP/broken.txt")"
if [ -e "$DIRECTORY_BROKEN_DATA/applications/appimage-activator.desktop" ]; then
    fail_test "handler install wrote its entry before the state directory check"
fi

echo "=== a MIME backup directory that cannot be created is reported ==="
DIRECTORY_NOBACKUP="$DIRECTORY_TEMP/nobackup"
DIRECTORY_NOBACKUP_DATA="$DIRECTORY_NOBACKUP/home/.local/share"
mkdir -p "$DIRECTORY_NOBACKUP_DATA/mime/packages" \
    "$DIRECTORY_NOBACKUP_DATA/gnome-appimage-integration" "$DIRECTORY_NOBACKUP/home/.config"
cat > "$DIRECTORY_NOBACKUP_DATA/mime/packages/appimage.xml" <<'XML'
<?xml version="1.0" encoding="UTF-8"?>
<mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info">
  <mime-type type="application/vnd.appimage">
    <comment>AppImage application bundle (Type 2)</comment>
    <generic-icon name="application-x-executable"/>
    <glob pattern="*.AppImage"/>
  </mime-type>
</mime-info>
XML
printf 'not a directory' > "$DIRECTORY_NOBACKUP_DATA/gnome-appimage-integration/backup"
if env -u DESKTOPINTEGRATION HOME="$DIRECTORY_NOBACKUP/home" \
        XDG_DATA_HOME="$DIRECTORY_NOBACKUP_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_NOBACKUP/home/.config" \
        "$DIRECTORY_BUILD/appimage-integrate" handler install \
        > "$DIRECTORY_TEMP/nobackup.txt" 2>&1; then
    fail_test "handler install succeeded although the MIME backup directory was unusable"
fi
grep -q 'cannot create the MIME backup directory' "$DIRECTORY_TEMP/nobackup.txt" \
    || fail_test "the refusal does not name the backup directory failure: $(cat "$DIRECTORY_TEMP/nobackup.txt")"
grep -q 'application-x-executable' \
    "$DIRECTORY_NOBACKUP_DATA/mime/packages/appimage.xml" \
    || fail_test "the MIME definition was rewritten although its backup failed"

echo "=== a MIME definition that cannot be written is reported ==="
DIRECTORY_NOMIME="$DIRECTORY_TEMP/nomime"
DIRECTORY_NOMIME_DATA="$DIRECTORY_NOMIME/home/.local/share"
mkdir -p "$DIRECTORY_NOMIME_DATA" "$DIRECTORY_NOMIME/home/.config"
printf 'not a directory' > "$DIRECTORY_NOMIME_DATA/mime"
if env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_NOMIME/home" \
        XDG_DATA_HOME="$DIRECTORY_NOMIME_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_NOMIME/home/.config" \
        "$DIRECTORY_BUILD/appimage-integrate" handler install \
        > "$DIRECTORY_TEMP/nomime.txt" 2>&1; then
    fail_test "handler install succeeded although the MIME definition could not be written"
fi
grep -q 'MIME definition' "$DIRECTORY_TEMP/nomime.txt" \
    || fail_test "the refusal does not name the MIME definition failure: $(cat "$DIRECTORY_TEMP/nomime.txt")"
if [ ! -f "$DIRECTORY_NOMIME_DATA/mime" ]; then
    fail_test "handler install replaced the blocking MIME path"
fi

echo "=== a handler icon that cannot be installed is reported ==="
DIRECTORY_NOICON="$DIRECTORY_TEMP/noicon"
DIRECTORY_NOICON_DATA="$DIRECTORY_NOICON/home/.local/share"
mkdir -p "$DIRECTORY_NOICON_DATA" "$DIRECTORY_NOICON/home/.config"
printf 'not a directory' > "$DIRECTORY_NOICON_DATA/icons"
if env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_NOICON/home" \
        XDG_DATA_HOME="$DIRECTORY_NOICON_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_NOICON/home/.config" \
        "$DIRECTORY_BUILD/appimage-integrate" handler install \
        > "$DIRECTORY_TEMP/noicon.txt" 2>&1; then
    fail_test "handler install succeeded although the handler icon could not be installed"
fi
grep -q 'cannot install the handler icon' "$DIRECTORY_TEMP/noicon.txt" \
    || fail_test "the refusal does not name the handler icon failure: $(cat "$DIRECTORY_TEMP/noicon.txt")"
if [ ! -f "$DIRECTORY_NOICON_DATA/icons" ]; then
    fail_test "handler install replaced the blocking icon path"
fi

echo "=== a handler file that cannot be removed is reported ==="
DIRECTORY_UNLINK="$DIRECTORY_TEMP/unlink"
DIRECTORY_UNLINK_DATA="$DIRECTORY_UNLINK/home/.local/share"
mkdir -p "$DIRECTORY_UNLINK/home/.config"
env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
    HOME="$DIRECTORY_UNLINK/home" \
    XDG_DATA_HOME="$DIRECTORY_UNLINK_DATA" \
    XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
    XDG_CONFIG_HOME="$DIRECTORY_UNLINK/home/.config" \
    "$DIRECTORY_BUILD/appimage-integrate" handler install \
    > "$DIRECTORY_TEMP/unlink-install.txt" 2>&1 \
    || fail_test "handler install failed in the unlink sandbox: $(cat "$DIRECTORY_TEMP/unlink-install.txt")"
FILE_UNLINK_ICON="$DIRECTORY_UNLINK_DATA/icons/hicolor/scalable/apps/appimage-activator.svg"
FILE_UNLINK_ENTRY="$DIRECTORY_UNLINK_DATA/applications/appimage-activator.desktop"
FILE_UNLINK_MANIFEST="$DIRECTORY_UNLINK_DATA/gnome-appimage-integration/appimage-activator.manifest"
if [ ! -f "$FILE_UNLINK_ICON" ]; then
    fail_test "handler install did not write the icon in the unlink sandbox"
fi
rm -f "$FILE_UNLINK_ICON"
mkdir "$FILE_UNLINK_ICON"
printf 'keep' > "$FILE_UNLINK_ICON/keep"
if env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_UNLINK/home" \
        XDG_DATA_HOME="$DIRECTORY_UNLINK_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_UNLINK/home/.config" \
        "$DIRECTORY_BUILD/appimage-integrate" handler uninstall \
        > "$DIRECTORY_TEMP/unlink-icon.txt" 2>&1; then
    fail_test "handler uninstall reported success although an icon could not be removed"
fi
grep -q 'cannot remove icon' "$DIRECTORY_TEMP/unlink-icon.txt" \
    || fail_test "the refusal does not name the icon failure: $(cat "$DIRECTORY_TEMP/unlink-icon.txt")"
if [ ! -f "$FILE_UNLINK_MANIFEST" ]; then
    fail_test "handler uninstall removed its record although an icon could not be removed"
fi
if [ ! -f "$FILE_UNLINK_ENTRY" ]; then
    fail_test "handler uninstall removed its entry although an icon could not be removed"
fi
rm -rf "$FILE_UNLINK_ICON"
rm -f "$FILE_UNLINK_ENTRY"
mkdir "$FILE_UNLINK_ENTRY"
printf 'keep' > "$FILE_UNLINK_ENTRY/keep"
if env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_UNLINK/home" \
        XDG_DATA_HOME="$DIRECTORY_UNLINK_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_UNLINK/home/.config" \
        "$DIRECTORY_BUILD/appimage-integrate" handler uninstall \
        > "$DIRECTORY_TEMP/unlink-entry.txt" 2>&1; then
    fail_test "handler uninstall reported success although its entry could not be removed"
fi
grep -q 'cannot remove handler entry' "$DIRECTORY_TEMP/unlink-entry.txt" \
    || fail_test "the refusal does not name the handler entry failure: $(cat "$DIRECTORY_TEMP/unlink-entry.txt")"
if [ ! -f "$FILE_UNLINK_MANIFEST" ]; then
    fail_test "handler uninstall removed its record although its entry could not be removed"
fi

echo "=== a missing MIME backup is reported on uninstall ==="
DIRECTORY_NOBACKUPFILE="$DIRECTORY_TEMP/nobackupfile"
DIRECTORY_NOBACKUPFILE_DATA="$DIRECTORY_NOBACKUPFILE/home/.local/share"
mkdir -p "$DIRECTORY_NOBACKUPFILE_DATA/mime/packages" \
    "$DIRECTORY_NOBACKUPFILE/home/.config"
cat > "$DIRECTORY_NOBACKUPFILE_DATA/mime/packages/appimage.xml" <<'XML'
<?xml version="1.0" encoding="UTF-8"?>
<mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info">
  <mime-type type="application/vnd.appimage">
    <comment>AppImage application bundle (Type 2)</comment>
    <generic-icon name="application-x-executable"/>
    <glob pattern="*.AppImage"/>
  </mime-type>
</mime-info>
XML
env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
    HOME="$DIRECTORY_NOBACKUPFILE/home" \
    XDG_DATA_HOME="$DIRECTORY_NOBACKUPFILE_DATA" \
    XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
    XDG_CONFIG_HOME="$DIRECTORY_NOBACKUPFILE/home/.config" \
    "$DIRECTORY_BUILD/appimage-integrate" handler install \
    > "$DIRECTORY_TEMP/nobackupfile-install.txt" 2>&1 \
    || fail_test "handler install failed before the missing-backup check: $(cat "$DIRECTORY_TEMP/nobackupfile-install.txt")"
FILE_NOBACKUPFILE_BACKUP="$DIRECTORY_NOBACKUPFILE_DATA/gnome-appimage-integration/backup/appimage.xml"
if [ ! -f "$FILE_NOBACKUPFILE_BACKUP" ]; then
    fail_test "handler install did not back up the existing MIME definition"
fi
rm -f "$FILE_NOBACKUPFILE_BACKUP"
if env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_NOBACKUPFILE/home" \
        XDG_DATA_HOME="$DIRECTORY_NOBACKUPFILE_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_NOBACKUPFILE/home/.config" \
        "$DIRECTORY_BUILD/appimage-integrate" handler uninstall \
        > "$DIRECTORY_TEMP/nobackupfile-uninstall.txt" 2>&1; then
    fail_test "handler uninstall succeeded although its MIME backup was missing"
fi
grep -q 'cannot restore the MIME definition: backup .*appimage.xml is missing' \
    "$DIRECTORY_TEMP/nobackupfile-uninstall.txt" \
    || fail_test "the refusal does not name the missing MIME backup: $(cat "$DIRECTORY_TEMP/nobackupfile-uninstall.txt")"
if [ ! -f "$DIRECTORY_NOBACKUPFILE_DATA/gnome-appimage-integration/appimage-activator.manifest" ]; then
    fail_test "handler uninstall removed its record although the MIME backup was missing"
fi
if [ ! -f "$DIRECTORY_NOBACKUPFILE_DATA/applications/appimage-activator.desktop" ]; then
    fail_test "handler uninstall removed its entry although the MIME backup was missing"
fi
grep -q 'appimage-activator' "$DIRECTORY_NOBACKUPFILE_DATA/mime/packages/appimage.xml" \
    || fail_test "handler uninstall rewrote the MIME definition although its backup was missing"

echo "=== a pre-rename file that cannot be removed is reported ==="
DIRECTORY_LEGACY_FAIL="$DIRECTORY_TEMP/legacy-fail"
DIRECTORY_LEGACY_FAIL_DATA="$DIRECTORY_LEGACY_FAIL/home/.local/share"
FILE_LEGACY_BLOCKER="$DIRECTORY_LEGACY_FAIL_DATA/applications/appimage-handler.desktop"
mkdir -p "$FILE_LEGACY_BLOCKER/blocker" "$DIRECTORY_LEGACY_FAIL/home/.config"
if env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_LEGACY_FAIL/home" \
        XDG_DATA_HOME="$DIRECTORY_LEGACY_FAIL_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_LEGACY_FAIL/home/.config" \
        "$DIRECTORY_BUILD/appimage-integrate" handler install \
        > "$DIRECTORY_TEMP/legacy-fail.txt" 2>&1; then
    fail_test "handler install succeeded although a pre-rename file could not be removed"
fi
grep -q 'cannot remove pre-rename file .*appimage-handler.desktop' \
    "$DIRECTORY_TEMP/legacy-fail.txt" \
    || fail_test "the failure does not name the pre-rename file: $(cat "$DIRECTORY_TEMP/legacy-fail.txt")"

REAL_XDG_MIME=$(command -v xdg-mime)
DIRECTORY_FAKE_XDG_MIME="$DIRECTORY_TEMP/fake-xdg-mime"
mkdir -p "$DIRECTORY_FAKE_XDG_MIME"
cat > "$DIRECTORY_FAKE_XDG_MIME/xdg-mime" <<EOF
#!/bin/sh
if [ "\$1" = "query" ] && [ "\${FAKE_XDG_MIME_FAIL_QUERY:-0}" = "1" ]; then
    exit 2
fi
if [ "\$1" = "default" ] && [ "\${FAKE_XDG_MIME_FAIL:-0}" = "1" ]; then
    exit 2
fi
exec "$REAL_XDG_MIME" "\$@"
EOF
chmod 755 "$DIRECTORY_FAKE_XDG_MIME/xdg-mime"

echo "=== xdg-mime query failures are reported ==="
DIRECTORY_MIME_QUERY_FAIL="$DIRECTORY_TEMP/xdg-mime-query-fail"
DIRECTORY_MIME_QUERY_FAIL_DATA="$DIRECTORY_MIME_QUERY_FAIL/home/.local/share"
mkdir -p "$DIRECTORY_MIME_QUERY_FAIL_DATA" "$DIRECTORY_MIME_QUERY_FAIL/home/.config"
if env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_MIME_QUERY_FAIL/home" \
        XDG_DATA_HOME="$DIRECTORY_MIME_QUERY_FAIL_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_MIME_QUERY_FAIL/home/.config" \
        PATH="$DIRECTORY_FAKE_XDG_MIME:$PATH" FAKE_XDG_MIME_FAIL_QUERY=1 \
        "$DIRECTORY_BUILD/appimage-integrate" handler install \
        > "$DIRECTORY_TEMP/xdg-query-fail.txt" 2>&1; then
    fail_test "handler install succeeded although xdg-mime could not query the current default"
fi
grep -q 'xdg-mime could not query the current default for application/vnd.appimage' \
    "$DIRECTORY_TEMP/xdg-query-fail.txt" \
    || fail_test "the refusal does not name the xdg-mime query failure: $(cat "$DIRECTORY_TEMP/xdg-query-fail.txt")"
if [ -e "$DIRECTORY_MIME_QUERY_FAIL_DATA/gnome-appimage-integration/appimage-activator.manifest" ]; then
    fail_test "handler install recorded a manifest although xdg-mime query failed"
fi

echo "=== xdg-mime default failures are reported ==="
DIRECTORY_MIME_FAIL="$DIRECTORY_TEMP/xdg-mime-fail"
DIRECTORY_MIME_FAIL_DATA="$DIRECTORY_MIME_FAIL/home/.local/share"
mkdir -p "$DIRECTORY_MIME_FAIL_DATA" "$DIRECTORY_MIME_FAIL/home/.config"
if env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_MIME_FAIL/home" \
        XDG_DATA_HOME="$DIRECTORY_MIME_FAIL_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_MIME_FAIL/home/.config" \
        PATH="$DIRECTORY_FAKE_XDG_MIME:$PATH" FAKE_XDG_MIME_FAIL=1 \
        "$DIRECTORY_BUILD/appimage-integrate" handler install \
        > "$DIRECTORY_TEMP/xdg-install-fail.txt" 2>&1; then
    fail_test "handler install succeeded although xdg-mime could not set the default"
fi
grep -q 'xdg-mime could not register the handler' "$DIRECTORY_TEMP/xdg-install-fail.txt" \
    || fail_test "the refusal does not name the xdg-mime registration failure: $(cat "$DIRECTORY_TEMP/xdg-install-fail.txt")"

DIRECTORY_MIME_RESTORE="$DIRECTORY_TEMP/xdg-mime-restore"
DIRECTORY_MIME_RESTORE_DATA="$DIRECTORY_MIME_RESTORE/home/.local/share"
mkdir -p "$DIRECTORY_MIME_RESTORE_DATA" "$DIRECTORY_MIME_RESTORE/home/.config"
if ! env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_MIME_RESTORE/home" \
        XDG_DATA_HOME="$DIRECTORY_MIME_RESTORE_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_MIME_RESTORE/home/.config" \
        "$DIRECTORY_BUILD/appimage-integrate" handler install \
        > "$DIRECTORY_TEMP/xdg-install-ok.txt" 2>&1; then
    fail_test "handler install failed before the restore-failure check: $(cat "$DIRECTORY_TEMP/xdg-install-ok.txt")"
fi
FILE_MIME_RESTORE_MANIFEST="$DIRECTORY_MIME_RESTORE_DATA/gnome-appimage-integration/appimage-activator.manifest"
sed "s|^previous_default=application/vnd.appimage.*|previous_default=application/vnd.appimage$(printf '\t')legacy.desktop|" \
    "$FILE_MIME_RESTORE_MANIFEST" > "$FILE_MIME_RESTORE_MANIFEST.tmp"
mv "$FILE_MIME_RESTORE_MANIFEST.tmp" "$FILE_MIME_RESTORE_MANIFEST"
if env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_MIME_RESTORE/home" \
        XDG_DATA_HOME="$DIRECTORY_MIME_RESTORE_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_MIME_RESTORE/home/.config" \
        PATH="$DIRECTORY_FAKE_XDG_MIME:$PATH" FAKE_XDG_MIME_FAIL=1 \
        "$DIRECTORY_BUILD/appimage-integrate" handler uninstall \
        > "$DIRECTORY_TEMP/xdg-uninstall-fail.txt" 2>&1; then
    fail_test "handler uninstall succeeded although xdg-mime could not restore the default"
fi
grep -q 'xdg-mime could not restore the default for application/vnd.appimage' \
    "$DIRECTORY_TEMP/xdg-uninstall-fail.txt" \
    || fail_test "the refusal does not name the xdg-mime restore failure: $(cat "$DIRECTORY_TEMP/xdg-uninstall-fail.txt")"
if [ ! -f "$FILE_MIME_RESTORE_MANIFEST" ]; then
    fail_test "handler uninstall removed its record although xdg-mime could not restore a default"
fi
if [ ! -f "$DIRECTORY_MIME_RESTORE_DATA/applications/appimage-activator.desktop" ]; then
    fail_test "handler uninstall removed its entry although xdg-mime could not restore a default"
fi

pass_test "handler MIME definition"
