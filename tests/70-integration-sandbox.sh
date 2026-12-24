#!/bin/sh
#
# Tool-gated test: plan, install, uninstall, and audit inside an isolated XDG sandbox.
# Prerequisites: mksquashfs, od, and a 64-bit little-endian host ELF.
# The real desktop is never touched; every path is under a temporary directory.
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
if [ -z "$FILE_ELF" ]; then
    echo "SKIP: no host ELF executable found"
    exit 0
fi
if [ "$(od -An -tu1 -j 4 -N 1 "$FILE_ELF" | tr -d ' \n')" != "2" ]; then
    echo "SKIP: host ELF is not 64-bit"
    exit 0
fi

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

DIRECTORY_PAYLOAD="$DIRECTORY_TEMP/payload"
mkdir -p "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/48x48/apps"
mkdir -p "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/1024x1024/apps"
mkdir -p "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/scalable/apps"
mkdir -p "$DIRECTORY_PAYLOAD/usr/share/mime/packages"
printf 'fake-png-bytes' > "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/48x48/apps/testapp.png"
printf 'fake-png-bytes' > "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/1024x1024/apps/testapp.png"
printf '<svg xmlns="http://www.w3.org/2000/svg"/>' > "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/scalable/apps/testapp.svg"
printf 'fake-diricon' > "$DIRECTORY_PAYLOAD/.DirIcon"
printf '<?xml version="1.0"?><mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info"><mime-type type="application/x-test"><comment>Test</comment></mime-type></mime-info>' > "$DIRECTORY_PAYLOAD/usr/share/mime/packages/org.example.Test.xml"
cat > "$DIRECTORY_PAYLOAD/org.example.Test.desktop" <<'ENTRY'
[Desktop Entry]
Type=Application
Name=Test Application
GenericName=Integration Probe
Comment=Probe entry
Exec=TestApp --no-sandbox %i %U
Icon=testapp
Categories=Utility;
MimeType=application/x-test;
StartupWMClass=TestApp
Terminal=true
DBusActivatable=true
NoDisplay=true
Hidden=true
OnlyShowIn=KDE;
NotShowIn=GNOME;
ENTRY

build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_PAYLOAD" "$DIRECTORY_TEMP/Test.AppImage" gzip
cp "$DIRECTORY_TEMP/Test.AppImage" "$DIRECTORY_TEMP/cli.AppImage"

if ! "$DIRECTORY_BUILD/integration-plan-test" "$DIRECTORY_TEMP/Test.AppImage" "$DIRECTORY_TEMP/plan-root"; then
    fail_test "integration plan, install, and uninstall"
fi

# The command-line tool in an isolated XDG home.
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

FILE_DESKTOP="$DIRECTORY_XDG/home/.local/share/applications/org.example.Test.desktop"

run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" plan "$DIRECTORY_TEMP/cli.AppImage" > "$DIRECTORY_TEMP/plan.txt"
grep -q 'desktop-id: org.example.Test.desktop' "$DIRECTORY_TEMP/plan.txt" || fail_test "plan did not report the desktop id"

# A report about an unreadable file is still printed, but scripts see a failure.
if run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" explain "$DIRECTORY_TEMP/Missing.AppImage" \
        > "$DIRECTORY_TEMP/explain-missing.txt" 2>&1; then
    fail_test "explain succeeded for a file it could not read"
fi
grep -q 'Cannot read ' "$DIRECTORY_TEMP/explain-missing.txt" \
    || fail_test "explain did not print its unreadable-file report"
if grep -q 'warning: the embedded entry has no StartupWMClass' "$DIRECTORY_TEMP/plan.txt"; then
    fail_test "plan warned about StartupWMClass although the entry sets it"
fi
grep -q 'StartupWMClass=TestApp' "$DIRECTORY_TEMP/plan.txt" || fail_test "plan lost StartupWMClass"

run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" run --detached "$DIRECTORY_TEMP/cli.AppImage" > "$DIRECTORY_TEMP/detached.txt" 2>&1
grep -q 'Starting ' "$DIRECTORY_TEMP/detached.txt" || fail_test "run --detached did not report the start"
grep -q 'process ' "$DIRECTORY_TEMP/detached.txt" || fail_test "run --detached did not report the process id"

# A detached run must carry its arguments and explicit extract-and-run choice to
# the AppImage it starts.  A tiny runtime records both where the test can read them.
FILE_COMPILER=$(command -v cc || command -v gcc || command -v c++ || true)
if [ -z "$FILE_COMPILER" ]; then
    echo "SKIP: a C compiler is not available, so detached arguments are not checked"
else
    DIRECTORY_RUN="$DIRECTORY_TEMP/detached-run"
    mkdir -p "$DIRECTORY_RUN"
    cat > "$DIRECTORY_RUN/probe.c" <<'PROGRAM'
#include <stdio.h>
#include <stdlib.h>

int main(int i_argument_count, char **p_arguments) {
    const char *s_output = getenv("APPIMAGE_RUN_ARGS_FILE");
    if (NULL == s_output) {
        return 1;
    }
    FILE *p_file = fopen(s_output, "w");
    if (NULL == p_file) {
        return 1;
    }
    for (int i_index = 1; i_index < i_argument_count; i_index++) {
        fprintf(p_file, "%s\n", p_arguments[i_index]);
    }
    const char *s_extract = getenv("APPIMAGE_EXTRACT_AND_RUN");
    fprintf(p_file, "extract=%s\n", NULL == s_extract ? "" : s_extract);
    fclose(p_file);
    return 0;
}
PROGRAM
    "$FILE_COMPILER" -o "$DIRECTORY_RUN/probe-runtime" "$DIRECTORY_RUN/probe.c" \
        || fail_test "the detached-run probe could not be compiled"
    build_synthetic_appimage "$DIRECTORY_RUN/probe-runtime" "$DIRECTORY_PAYLOAD" \
        "$DIRECTORY_RUN/Args.AppImage" gzip
    FILE_ARGS="$DIRECTORY_RUN/args.txt"
    rm -f "$FILE_ARGS"
    run_in_sandbox env APPIMAGE_RUN_ARGS_FILE="$FILE_ARGS" \
        "$DIRECTORY_BUILD/appimage-integrate" run --detached --extract-and-run \
        "$DIRECTORY_RUN/Args.AppImage" "first argument" --second \
        > "$DIRECTORY_TEMP/detached-args.txt" 2>&1
    ARGUMENT_INDEX=0
    while [ "$ARGUMENT_INDEX" -lt 50 ] && [ ! -s "$FILE_ARGS" ]; do
        sleep 0.1
        ARGUMENT_INDEX=$((ARGUMENT_INDEX + 1))
    done
    [ -s "$FILE_ARGS" ] || fail_test "run --detached did not start the AppImage"
    grep -qx 'first argument' "$FILE_ARGS" \
        || fail_test "run --detached dropped a positional argument: $(cat "$FILE_ARGS")"
    grep -qx -- '--second' "$FILE_ARGS" \
        || fail_test "run --detached dropped an option argument: $(cat "$FILE_ARGS")"
    grep -qx 'extract=1' "$FILE_ARGS" \
        || fail_test "run --detached ignored --extract-and-run: $(cat "$FILE_ARGS")"
fi

run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --yes "$DIRECTORY_TEMP/cli.AppImage" > /dev/null
if [ ! -f "$FILE_DESKTOP" ]; then
    fail_test "install did not write the desktop entry"
fi
grep -q -- '--no-sandbox' "$FILE_DESKTOP" \
    || fail_test "install dropped the embedded Exec's own arguments"
if [ ! -f "$DIRECTORY_XDG/home/Applications/cli.AppImage" ]; then
    fail_test "install did not move the AppImage to the managed directory"
fi
if [ ! -f "$DIRECTORY_XDG/home/.local/share/icons/hicolor/48x48/apps/appimage_testapp.png" ] \
    && ! ls "$DIRECTORY_XDG/home/.local/share/icons/hicolor/48x48/apps/" | grep -q '_testapp.png'; then
    fail_test "install did not write the 48x48 icon"
fi
# An oversized size directory is not one GTK searches, so it must be remapped.
if ! ls "$DIRECTORY_XDG/home/.local/share/icons/hicolor/512x512/apps/" | grep -q '_testapp.png'; then
    fail_test "install did not remap the oversized 1024x1024 icon to 512x512"
fi
if ls "$DIRECTORY_XDG/home/.local/share/icons/hicolor/1024x1024/apps/" 2>/dev/null | grep -q '_testapp.png'; then
    fail_test "install left the icon in the non-standard 1024x1024 directory"
fi

run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" list | grep -q 'org.example.Test.desktop' \
    || fail_test "list did not report the installed AppImage"

# A stale icon-theme cache hides new icons from GTK, so install must refresh it.
if command -v gtk4-update-icon-cache >/dev/null 2>&1 || command -v gtk-update-icon-cache >/dev/null 2>&1; then
    if [ ! -f "$DIRECTORY_XDG/home/.local/share/icons/hicolor/icon-theme.cache" ]; then
        fail_test "install did not refresh the icon theme cache"
    fi
fi

FILE_IDENTIFIER=$(run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" list | awk '{print $1}')

# A record that disagrees with the launcher it describes must be reported, because
# that is what a second AppImage taking over an identifier used to leave behind.
FILE_MANIFEST="$DIRECTORY_XDG/home/.local/share/gnome-appimage-integration/$FILE_IDENTIFIER.manifest"
sed 's|^appimage_path=.*|appimage_path=/nonexistent/Other.AppImage|' "$FILE_MANIFEST" > "$FILE_MANIFEST.edited"
mv "$FILE_MANIFEST.edited" "$FILE_MANIFEST"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" audit > "$DIRECTORY_TEMP/audit.txt" 2>&1 || true
grep -q 'but the launcher runs' "$DIRECTORY_TEMP/audit.txt" \
    || fail_test "audit did not report a record that disagrees with its launcher"

# Two records claiming one launcher must be reported as well.
FILE_MANIFEST_DUPLICATE="$(dirname -- "$FILE_MANIFEST")/duplicate.manifest"
cp "$FILE_MANIFEST" "$FILE_MANIFEST_DUPLICATE"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" audit > "$DIRECTORY_TEMP/audit-duplicate.txt" 2>&1 || true
grep -q 'records claim this launcher' "$DIRECTORY_TEMP/audit-duplicate.txt" \
    || fail_test "audit did not report two records claiming one launcher"
rm -f "$FILE_MANIFEST_DUPLICATE"

# A directory name with more digits than an int can hold must not abort the audit.
mkdir -p "$DIRECTORY_XDG/home/.local/share/icons/hicolor/99999999999999999999x48/apps"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" audit > "$DIRECTORY_TEMP/audit-size.txt" 2>&1 || true
grep -q 'icon size directory is not a valid theme size: 99999999999999999999x48' \
    "$DIRECTORY_TEMP/audit-size.txt" \
    || fail_test "audit did not report the oversized icon directory: $(cat "$DIRECTORY_TEMP/audit-size.txt")"

# The handler keeps its own record in the same directory, and it has no identifier:
# it must not be listed as an installed AppImage.
printf 'handler_desktop=/tmp/appimage-activator.desktop\nprevious_default=application/vnd.appimage\tappimagelauncher.desktop\n' \
    > "$DIRECTORY_XDG/home/.local/share/gnome-appimage-integration/appimage-activator.manifest"
COUNT_ROWS=$(run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" list | grep -c . || true)
if [ "$COUNT_ROWS" -ne 1 ]; then
    fail_test "list reported $COUNT_ROWS records; the handler record is not an AppImage"
fi
rm -f "$DIRECTORY_XDG/home/.local/share/gnome-appimage-integration/appimage-activator.manifest"

run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" uninstall --identifier "$FILE_IDENTIFIER" > /dev/null
if [ -f "$FILE_DESKTOP" ]; then
    fail_test "uninstall left the desktop entry behind"
fi

# Handler management is read-only in status mode and never touches the real home
# when the XDG variables are redirected.
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" handler status | grep -q 'application/vnd.appimage' \
    || fail_test "handler status printed nothing useful"

# An AppImage built for another machine integrates, because integration is only files, but
# it cannot run here and the plan has to say so.  The ELF machine field is patched rather
# than a foreign binary obtained, so the fixture stays hermetic.
case "$(uname -m)" in
    x86_64 | amd64)
        BYTES_FOREIGN_MACHINE='\267\000'
        NAME_FOREIGN_MACHINE=aarch64
        ;;
    aarch64 | arm64)
        BYTES_FOREIGN_MACHINE='\076\000'
        NAME_FOREIGN_MACHINE=x86-64
        ;;
    *)
        BYTES_FOREIGN_MACHINE=''
        ;;
esac
if [ -n "$BYTES_FOREIGN_MACHINE" ]; then
    # Built fresh: the earlier parts of this test consumed both images they made.
    build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_PAYLOAD" \
        "$DIRECTORY_TEMP/foreign.AppImage" gzip
    printf "$BYTES_FOREIGN_MACHINE" | dd of="$DIRECTORY_TEMP/foreign.AppImage" bs=1 seek=18 \
        conv=notrunc 2>/dev/null
    run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" plan "$DIRECTORY_TEMP/foreign.AppImage" \
        > "$DIRECTORY_TEMP/foreign.txt" 2>&1
    grep -q "built for $NAME_FOREIGN_MACHINE and this machine is" "$DIRECTORY_TEMP/foreign.txt" \
        || fail_test "plan did not warn that the AppImage is for another machine: $(cat "$DIRECTORY_TEMP/foreign.txt")"
    grep -q 'cannot run here' "$DIRECTORY_TEMP/foreign.txt" \
        || fail_test "the warning does not say the AppImage cannot run here"
    run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" explain --json \
        "$DIRECTORY_TEMP/foreign.AppImage" > "$DIRECTORY_TEMP/foreign.json" 2>&1
    grep -q '"can_run":false' "$DIRECTORY_TEMP/foreign.json" \
        || fail_test "explain did not mark the foreign AppImage as unrunnable: $(cat "$DIRECTORY_TEMP/foreign.json")"
    grep -q "the AppImage is built for $NAME_FOREIGN_MACHINE" "$DIRECTORY_TEMP/foreign.json" \
        || fail_test "explain did not name the foreign machine: $(cat "$DIRECTORY_TEMP/foreign.json")"
    if run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" run --detached \
        "$DIRECTORY_TEMP/foreign.AppImage" > "$DIRECTORY_TEMP/foreign-run.txt" 2>&1; then
        fail_test "run attempted an AppImage built for another machine: $(cat "$DIRECTORY_TEMP/foreign-run.txt")"
    fi
    grep -q 'not running it' "$DIRECTORY_TEMP/foreign-run.txt" \
        || fail_test "run did not explain why it refused: $(cat "$DIRECTORY_TEMP/foreign-run.txt")"
fi

pass_test "integration sandbox"
