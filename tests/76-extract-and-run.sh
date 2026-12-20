#!/bin/sh
#
# Tool-gated test: persist the --extract-and-run launcher mode for install and
# re-render it from the manifest in refresh, including alongside firejail.
# Prerequisites: mksquashfs, od, and a 64-bit little-endian host ELF.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1; then
    echo "SKIP: mksquashfs or od is not available (tool-gated)"
    pass_test "extract-and-run launcher mode (no mksquashfs)"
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
    pass_test "extract-and-run launcher mode (no host ELF)"
    exit 0
fi

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

DIRECTORY_PAYLOAD="$DIRECTORY_TEMP/payload"
mkdir -p "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/48x48/apps"
printf '#!/bin/sh\n' > "$DIRECTORY_PAYLOAD/AppRun"
chmod 0755 "$DIRECTORY_PAYLOAD/AppRun"
printf 'png' > "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/48x48/apps/probe.png"
printf 'diricon' > "$DIRECTORY_PAYLOAD/.DirIcon"
printf '[Desktop Entry]\nType=Application\nName=Extract Probe\nExec=probe %%F\nIcon=probe\nStartupWMClass=ExtractProbe\n' \
    > "$DIRECTORY_PAYLOAD/extractprobe.desktop"
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_PAYLOAD" "$DIRECTORY_TEMP/ExtractProbe.AppImage" gzip

DIRECTORY_XDG="$DIRECTORY_TEMP/xdg"
DIRECTORY_DATA="$DIRECTORY_XDG/home/.local/share"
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

FILE_TOOL="$DIRECTORY_BUILD/appimage-integrate"
FILE_LAUNCHER="$DIRECTORY_DATA/applications/extractprobe.desktop"
FILE_INSTALLED="$DIRECTORY_XDG/home/Applications/ExtractProbe.AppImage"

echo "=== plan and explain report the launcher mode ==="
run_in_sandbox "$FILE_TOOL" plan --extract-and-run "$DIRECTORY_TEMP/ExtractProbe.AppImage" \
    > "$DIRECTORY_TEMP/plan.txt" 2>&1
grep -q '^extract-and-run: yes$' "$DIRECTORY_TEMP/plan.txt" \
    || fail_test "plan did not report extract-and-run"
grep -q '^exec: env APPIMAGE_EXTRACT_AND_RUN=1 .*Applications/ExtractProbe.AppImage %F$' \
    "$DIRECTORY_TEMP/plan.txt" \
    || fail_test "plan's Exec does not use env APPIMAGE_EXTRACT_AND_RUN=1: $(grep '^exec:' "$DIRECTORY_TEMP/plan.txt")"
run_in_sandbox "$FILE_TOOL" plan --json --extract-and-run \
    "$DIRECTORY_TEMP/ExtractProbe.AppImage" > "$DIRECTORY_TEMP/plan.json" 2>&1
grep -q '"extract_and_run":true' "$DIRECTORY_TEMP/plan.json" \
    || fail_test "plan --json did not report extract_and_run"
run_in_sandbox "$FILE_TOOL" explain --json --extract-and-run \
    "$DIRECTORY_TEMP/ExtractProbe.AppImage" > "$DIRECTORY_TEMP/explain.json" 2>&1
grep -q '"extract_and_run":true' "$DIRECTORY_TEMP/explain.json" \
    || fail_test "explain --json did not report extract_and_run"

echo "=== install renders the mode into Exec and the manifest ==="
run_in_sandbox "$FILE_TOOL" install --yes --no-move --extract-and-run \
    "$DIRECTORY_TEMP/ExtractProbe.AppImage" > "$DIRECTORY_TEMP/install.txt" 2>&1 \
    || fail_test "install with --extract-and-run failed: $(cat "$DIRECTORY_TEMP/install.txt")"
grep -q '^extract-and-run: yes$' "$DIRECTORY_TEMP/install.txt" \
    || fail_test "install did not report extract-and-run"
grep -q '^Exec=env APPIMAGE_EXTRACT_AND_RUN=1 .*ExtractProbe.AppImage %F$' "$FILE_LAUNCHER" \
    || fail_test "launcher Exec does not set APPIMAGE_EXTRACT_AND_RUN=1: $(grep '^Exec=' "$FILE_LAUNCHER")"
FILE_MANIFEST=$(find "$DIRECTORY_DATA/gnome-appimage-integration" -maxdepth 1 -name '*.manifest' | head -n 1)
if [ -z "$FILE_MANIFEST" ]; then
    fail_test "install did not write a manifest"
fi
grep -q '^extract_and_run=true$' "$FILE_MANIFEST" \
    || fail_test "the manifest does not record extract-and-run"

echo "=== audit still resolves the wrapped AppImage path ==="
run_in_sandbox "$FILE_TOOL" audit > "$DIRECTORY_TEMP/audit.txt" 2>&1 || true
if grep -q 'Exec target is missing: .*ExtractProbe.AppImage' "$DIRECTORY_TEMP/audit.txt"; then
    fail_test "audit did not resolve the env-wrapped Exec target"
fi
mv "$FILE_INSTALLED" "$FILE_INSTALLED.gone"
run_in_sandbox "$FILE_TOOL" audit > "$DIRECTORY_TEMP/audit-missing.txt" 2>&1 || true
grep -q 'Exec target is missing: .*Applications/ExtractProbe.AppImage' "$DIRECTORY_TEMP/audit-missing.txt" \
    || fail_test "audit did not report the missing env-wrapped AppImage target"
mv "$FILE_INSTALLED.gone" "$FILE_INSTALLED"

echo "=== refresh keeps the mode from the manifest ==="
run_in_sandbox "$FILE_TOOL" refresh --yes > "$DIRECTORY_TEMP/refresh.txt" 2>&1 \
    || fail_test "refresh failed: $(cat "$DIRECTORY_TEMP/refresh.txt")"
grep -q '^Exec=env APPIMAGE_EXTRACT_AND_RUN=1 .*ExtractProbe.AppImage %F$' "$FILE_LAUNCHER" \
    || fail_test "refresh dropped the extract-and-run mode: $(grep '^Exec=' "$FILE_LAUNCHER")"
grep -q '^extract_and_run=true$' "$FILE_MANIFEST" \
    || fail_test "refresh dropped extract_and_run from the manifest"
run_in_sandbox "$FILE_TOOL" refresh --json --yes > "$DIRECTORY_TEMP/refresh.json" 2>&1 \
    || fail_test "refresh --json failed"
grep -q '"extract_and_run":true' "$DIRECTORY_TEMP/refresh.json" \
    || fail_test "refresh --json did not report extract_and_run"

echo "=== installing again without the flag turns the mode off ==="
run_in_sandbox "$FILE_TOOL" install --yes --no-move "$DIRECTORY_TEMP/ExtractProbe.AppImage" \
    > "$DIRECTORY_TEMP/install-off.txt" 2>&1 \
    || fail_test "re-installing without --extract-and-run failed"
grep -qx "Exec=$FILE_INSTALLED %F" "$FILE_LAUNCHER" \
    || fail_test "the launcher still uses env after the mode was turned off: $(grep '^Exec=' "$FILE_LAUNCHER")"
if grep -q 'APPIMAGE_EXTRACT_AND_RUN' "$FILE_LAUNCHER"; then
    fail_test "the launcher still carries APPIMAGE_EXTRACT_AND_RUN after the mode was turned off"
fi
if grep -q '^extract_and_run=' "$FILE_MANIFEST"; then
    fail_test "the manifest still records extract-and-run after the mode was turned off"
fi

echo "=== the mode composes with firejail and survives refresh ==="
mkdir -p "$DIRECTORY_TEMP/bin"
cat > "$DIRECTORY_TEMP/bin/firejail" <<'STUB'
#!/bin/sh
exit 0
STUB
chmod 0755 "$DIRECTORY_TEMP/bin/firejail"
run_with_firejail() {
    env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_XDG/home" \
        XDG_DATA_HOME="$DIRECTORY_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
        XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
        PATH="$DIRECTORY_TEMP/bin:$PATH" \
        "$@"
}
run_with_firejail "$FILE_TOOL" install --yes --no-move --sandbox firejail \
    --extract-and-run "$DIRECTORY_TEMP/ExtractProbe.AppImage" \
    > "$DIRECTORY_TEMP/install-combined.txt" 2>&1 \
    || fail_test "install with firejail and --extract-and-run failed"
grep -q '^Exec=env APPIMAGE_EXTRACT_AND_RUN=1 firejail --appimage .*ExtractProbe.AppImage %F$' \
    "$FILE_LAUNCHER" \
    || fail_test "combined launcher Exec is wrong: $(grep '^Exec=' "$FILE_LAUNCHER")"
grep -q '^sandbox=firejail$' "$FILE_MANIFEST" \
    || fail_test "the combined install lost the sandbox record"
grep -q '^extract_and_run=true$' "$FILE_MANIFEST" \
    || fail_test "the combined install lost the extract-and-run record"
run_with_firejail "$FILE_TOOL" refresh --yes > /dev/null 2>&1 \
    || fail_test "refresh failed for the combined launcher"
grep -q '^Exec=env APPIMAGE_EXTRACT_AND_RUN=1 firejail --appimage .*ExtractProbe.AppImage %F$' \
    "$FILE_LAUNCHER" \
    || fail_test "refresh dropped one of the combined launcher modes: $(grep '^Exec=' "$FILE_LAUNCHER")"

echo "=== migrate reads an env-wrapped launcher's AppImage path ==="
DIRECTORY_MIGRATE="$DIRECTORY_TEMP/migrate"
mkdir -p "$DIRECTORY_MIGRATE/applications"
cp "$DIRECTORY_TEMP/ExtractProbe.AppImage" "$DIRECTORY_TEMP/Migrate.AppImage"
cat > "$DIRECTORY_MIGRATE/applications/legacy.Migrate.desktop" <<ENTRY
[Desktop Entry]
Type=Application
Name=Legacy Migrate
Exec=env APPIMAGE_EXTRACT_AND_RUN=1 "$DIRECTORY_TEMP/Migrate.AppImage" %U
Icon=legacy
ENTRY
env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
    HOME="$DIRECTORY_XDG/home" \
    XDG_DATA_HOME="$DIRECTORY_DATA" \
    XDG_DATA_DIRS="$DIRECTORY_MIGRATE" \
    XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
    XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
    "$FILE_TOOL" migrate --dry-run --yes "$DIRECTORY_MIGRATE/applications/legacy.Migrate.desktop" \
    > "$DIRECTORY_TEMP/migrate.txt" 2>&1 \
    || fail_test "migrate did not unwrap the env launcher: $(cat "$DIRECTORY_TEMP/migrate.txt")"
grep -q "appimage: .*Migrate.AppImage" "$DIRECTORY_TEMP/migrate.txt" \
    || fail_test "migrate did not find the AppImage behind env"

pass_test "extract-and-run launcher mode"
