#!/bin/sh
#
# Tool-gated test: reading StartupWMClass from the running application.
#
# GNOME does not let another program list windows, so the tool reads what it can:
# the processes under a mounted AppImage (their program name is the id GTK reports
# for a window when the application sets no GtkApplication id), and X11 or XWayland
# clients, whose WM_CLASS is exactly what the dock matches on.
# On Hyprland (OMarchy) it reads `hyprctl -j clients`, which lists native Wayland
# windows too; a fake hyprctl exercises that path without a compositor.
#
# Prerequisites: mksquashfs and a 64-bit host ELF for the synthetic AppImage;
# Xvfb, xlsclients and xprop for the X11 half of the test.  Everything runs
# against temporary files and a temporary HOME; the real desktop is untouched.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1; then
    echo "SKIP: mksquashfs or od is not available (tool-gated)"
    pass_test "window class discovery (no mksquashfs)"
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
    pass_test "window class discovery (no host ELF)"
    exit 0
fi

FILE_COMPILER=$(command -v cc || command -v gcc || command -v c++ || true)
FILE_BASH=$(command -v bash || true)
if [ -z "$FILE_COMPILER" ] || [ -z "$FILE_BASH" ]; then
    echo "SKIP: a C compiler or bash is not available"
    pass_test "window class discovery (no C compiler or bash)"
    exit 0
fi

build_program

DIRECTORY_TEMP=$(test_output_directory)
PID_PROBE=
PID_SECOND=
PID_HYPR=
cleanup() {
    code_scratch=$?
    if [ -n "$PID_PROBE" ]; then
        kill "$PID_PROBE" 2>/dev/null || true
    fi
    if [ -n "$PID_SECOND" ]; then
        kill "$PID_SECOND" 2>/dev/null || true
    fi
    if [ -n "$PID_HYPR" ]; then
        kill "$PID_HYPR" 2>/dev/null || true
    fi
    [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"
}
trap cleanup EXIT

# A temporary HOME, so a class that happens to match a launcher on the real desktop
# cannot change the answer.
DIRECTORY_HOME="$DIRECTORY_TEMP/home"
mkdir -p "$DIRECTORY_HOME/.local/share/applications" "$DIRECTORY_TEMP/share" \
    "$DIRECTORY_HOME/.config" "$DIRECTORY_TEMP/etc"
# An ambient DESKTOPINTEGRATION would add the specification's warning to
# every plan, so the sandbox decides it.
unset DESKTOPINTEGRATION
export HOME="$DIRECTORY_HOME"
export XDG_DATA_HOME="$DIRECTORY_HOME/.local/share"
export XDG_DATA_DIRS="$DIRECTORY_TEMP/share:/usr/share"
export XDG_CONFIG_HOME="$DIRECTORY_HOME/.config"
export XDG_CONFIG_DIRS="$DIRECTORY_TEMP/etc"

# A synthetic AppImage whose embedded entry names a class the dock would not match;
# the runtime class has to come from the running application instead.
DIRECTORY_PAYLOAD="$DIRECTORY_TEMP/payload"
mkdir -p "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/48x48/apps"
printf 'fake-png' > "$DIRECTORY_PAYLOAD/usr/share/icons/hicolor/48x48/apps/probe.png"
printf 'fake-diricon' > "$DIRECTORY_PAYLOAD/.DirIcon"
cat > "$DIRECTORY_PAYLOAD/org.example.Probe.desktop" <<'ENTRY'
[Desktop Entry]
Type=Application
Name=Probe App
Exec=probe %U
Icon=probe
Categories=Utility;
StartupWMClass=ProbeEmbedded
ENTRY

FILE_APPIMAGE="$DIRECTORY_TEMP/Probe.AppImage"
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_PAYLOAD" "$FILE_APPIMAGE" gzip

# The same fixture without a StartupWMClass: the missing value must be reported
# with guidance a user can act on, not guessed from the name or icon.
DIRECTORY_NOCLASS="$DIRECTORY_TEMP/noclass"
mkdir -p "$DIRECTORY_NOCLASS/usr/share/icons/hicolor/48x48/apps"
printf 'fake-png' > "$DIRECTORY_NOCLASS/usr/share/icons/hicolor/48x48/apps/noclass.png"
printf 'fake-diricon' > "$DIRECTORY_NOCLASS/.DirIcon"
cat > "$DIRECTORY_NOCLASS/org.example.NoClass.desktop" <<'ENTRY'
[Desktop Entry]
Type=Application
Name=No Class App
Exec=noclass %U
Icon=noclass
Categories=Utility;
ENTRY
FILE_NOCLASS_APPIMAGE="$DIRECTORY_TEMP/NoClass.AppImage"
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_NOCLASS" "$FILE_NOCLASS_APPIMAGE" gzip

# A program inside a mounted AppImage: this is the layout a real AppImage has, and
# the program name is what GTK falls back to as the window's application id.
#
# The program is compiled rather than copied from the host.  coreutils on a modern system
# is one binary that decides what to do from the name it was invoked as, so a copied
# `sleep` renamed to orca-slicer refuses to run at all; the tool reads the running
# process's executable, so the fixture has to be a real program with that name.
DIRECTORY_MOUNT="$DIRECTORY_TEMP/.mount_probeABC12/usr/bin"
mkdir -p "$DIRECTORY_MOUNT"
cat > "$DIRECTORY_TEMP/probe.c" <<'PROGRAM'
#include <unistd.h>
int main(void) {
    sleep(600);
    return 0;
}
PROGRAM
"$FILE_COMPILER" -o "$DIRECTORY_MOUNT/orca-slicer" "$DIRECTORY_TEMP/probe.c" \
    || fail_test "the probe program could not be compiled"
FILE_IN_MOUNT="$DIRECTORY_MOUNT/orca-slicer"

echo "=== a missing class is reported with actionable guidance ==="
"$DIRECTORY_BUILD/appimage-integrate" plan "$FILE_NOCLASS_APPIMAGE" \
    > "$DIRECTORY_TEMP/plan-noclass.txt" 2>&1
grep -q '^startup-wm-class: (none)$' "$DIRECTORY_TEMP/plan-noclass.txt" \
    || fail_test "plan guessed a class for an entry that has none: $(cat "$DIRECTORY_TEMP/plan-noclass.txt")"
grep -q '^warning: the embedded entry has no StartupWMClass' "$DIRECTORY_TEMP/plan-noclass.txt" \
    || fail_test "plan did not warn about the missing class: $(cat "$DIRECTORY_TEMP/plan-noclass.txt")"
grep -q 'integrate again' "$DIRECTORY_TEMP/plan-noclass.txt" \
    || fail_test "the missing-class warning does not say to integrate again with the application running"
grep -q 'read automatically' "$DIRECTORY_TEMP/plan-noclass.txt" \
    || fail_test "the missing-class warning does not say the running class is read automatically"
grep -q -- '--wm-class CLASS' "$DIRECTORY_TEMP/plan-noclass.txt" \
    || fail_test "the missing-class warning does not name the explicit option"
"$DIRECTORY_BUILD/appimage-integrate" explain --json "$FILE_NOCLASS_APPIMAGE" \
    > "$DIRECTORY_TEMP/explain-noclass.json" 2>&1
python3 - "$DIRECTORY_TEMP/explain-noclass.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
explanations = data.get("explanations", [])
assert any("StartupWMClass" in text and "WM_CLASS" in text for text in explanations), explanations
print("missing-class explanation ok")
PYTHON

echo "=== a class only the embedded entry names is warned about ==="
# The embedded value is the AppImage author's guess and nothing can check it until the
# window exists, so plan says so -- and names the way to read the real one.  This is
# the OrcaSlicer case: the entry says OrcaSlicer, the window reports orca-slicer.
"$DIRECTORY_BUILD/appimage-integrate" plan "$FILE_APPIMAGE" \
    > "$DIRECTORY_TEMP/plan-embedded.txt" 2>&1
grep -q 'warning: StartupWMClass=ProbeEmbedded is the value in the AppImage' \
    "$DIRECTORY_TEMP/plan-embedded.txt" \
    || fail_test "plan did not warn that the class came only from the embedded entry: $(cat "$DIRECTORY_TEMP/plan-embedded.txt")"
grep -q 'integrate again' "$DIRECTORY_TEMP/plan-embedded.txt" \
    || fail_test "the embedded-class warning does not say to integrate again with the application running"
grep -q 'read automatically' "$DIRECTORY_TEMP/plan-embedded.txt" \
    || fail_test "the embedded-class warning does not say the running class is read automatically"
grep -q -- '--wm-class-from-window' "$DIRECTORY_TEMP/plan-embedded.txt" \
    || fail_test "the warning does not name the way to read the class the window reports"
"$DIRECTORY_BUILD/appimage-integrate" explain --json "$FILE_APPIMAGE" \
    > "$DIRECTORY_TEMP/explain-embedded.json" 2>&1
python3 - "$DIRECTORY_TEMP/explain-embedded.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
explanations = data.get("explanations", [])
assert any("StartupWMClass" in text and "WM_CLASS" in text for text in explanations), explanations
print("embedded-class explanation ok")
PYTHON

echo "=== a class chosen explicitly is not warned about ==="
"$DIRECTORY_BUILD/appimage-integrate" plan --wm-class ProbeEmbedded "$FILE_APPIMAGE" \
    > "$DIRECTORY_TEMP/plan-explicit.txt" 2>&1
if grep -q 'warning: StartupWMClass=' "$DIRECTORY_TEMP/plan-explicit.txt"; then
    fail_test "plan warned about a class that was chosen: $(cat "$DIRECTORY_TEMP/plan-explicit.txt")"
fi

echo "=== windows must always answer ==="
"$DIRECTORY_BUILD/appimage-integrate" windows --json > "$DIRECTORY_TEMP/empty.json" 2>&1
FIRST_CHARACTER=$(cut -c 1 "$DIRECTORY_TEMP/empty.json")
if [ "$FIRST_CHARACTER" != "[" ]; then
    fail_test "windows --json did not print a JSON array"
fi
"$DIRECTORY_BUILD/appimage-integrate" windows > "$DIRECTORY_TEMP/empty.txt" 2>&1 \
    || fail_test "windows failed when nothing was running"

echo "=== a process inside a mounted AppImage is found ==="
# argv[0] is the AppImage path, the way the AppImage runtime starts its payload.
"$FILE_BASH" -c 'exec -a "$1" "$2" 60' probe "$FILE_APPIMAGE" "$FILE_IN_MOUNT" &
PID_PROBE=$!
sleep 1

"$DIRECTORY_BUILD/appimage-integrate" windows > "$DIRECTORY_TEMP/windows.txt" 2>&1
grep -q -- '--wm-class orca-slicer' "$DIRECTORY_TEMP/windows.txt" \
    || fail_test "windows did not offer the program name as the window class"
grep -q "$FILE_IN_MOUNT" "$DIRECTORY_TEMP/windows.txt" \
    || fail_test "windows did not report the program inside the mount"
grep -q "the program name, which GTK reports as the window app id" "$DIRECTORY_TEMP/windows.txt" \
    || fail_test "windows did not explain where the class came from"

"$DIRECTORY_BUILD/appimage-integrate" windows --json > "$DIRECTORY_TEMP/windows.json" 2>&1
grep -q "\"appimage\":\"$FILE_APPIMAGE\"" "$DIRECTORY_TEMP/windows.json" \
    || fail_test "windows --json did not report the AppImage"
grep -q '"process":"orca-slicer"' "$DIRECTORY_TEMP/windows.json" \
    || fail_test "windows --json did not report the process name"
grep -q '"executable":"'"$FILE_IN_MOUNT"'"' "$DIRECTORY_TEMP/windows.json" \
    || fail_test "windows --json did not report the executable"

echo "=== a running application supplies the class automatically ==="
"$DIRECTORY_BUILD/appimage-integrate" plan "$FILE_APPIMAGE" \
    > "$DIRECTORY_TEMP/plan-auto.txt" 2>&1
grep -q '^startup-wm-class: orca-slicer' "$DIRECTORY_TEMP/plan-auto.txt" \
    || fail_test "plan did not read the running class automatically: $(cat "$DIRECTORY_TEMP/plan-auto.txt")"
grep -q 'kept over the embedded entry' "$DIRECTORY_TEMP/plan-auto.txt" \
    || fail_test "plan did not mark the running class as explicit: $(cat "$DIRECTORY_TEMP/plan-auto.txt")"
grep -q '^note: read StartupWMClass=orca-slicer from process ' "$DIRECTORY_TEMP/plan-auto.txt" \
    || fail_test "plan did not say where the running class came from: $(cat "$DIRECTORY_TEMP/plan-auto.txt")"
if grep -q '^warning: StartupWMClass=' "$DIRECTORY_TEMP/plan-auto.txt"; then
    fail_test "plan warned about the embedded class although the running window supplied one"
fi

echo "=== the class is applied with --wm-class-from-window ==="
"$DIRECTORY_BUILD/appimage-integrate" plan --wm-class-from-window "$FILE_APPIMAGE" \
    > "$DIRECTORY_TEMP/plan.txt" 2> "$DIRECTORY_TEMP/plan.err"
grep -q 'StartupWMClass orca-slicer read from process' "$DIRECTORY_TEMP/plan.err" \
    || fail_test "the read class was not reported"
grep -q 'startup-wm-class: orca-slicer' "$DIRECTORY_TEMP/plan.txt" \
    || fail_test "the read class did not reach the plan"
grep -q 'kept over the embedded entry' "$DIRECTORY_TEMP/plan.txt" \
    || fail_test "the plan does not say the read class outranks the embedded one"

echo "=== an unknown AppImage fails with the candidates ==="
if "$DIRECTORY_BUILD/appimage-integrate" plan --wm-class-from-window \
        "$DIRECTORY_TEMP/Other.AppImage" > "$DIRECTORY_TEMP/missing.txt" 2>&1; then
    fail_test "--wm-class-from-window succeeded for an AppImage that is not running"
fi
grep -q 'no running process belongs to' "$DIRECTORY_TEMP/missing.txt" \
    || fail_test "the failure does not say which AppImage was not found"
grep -q "$FILE_APPIMAGE" "$DIRECTORY_TEMP/missing.txt" \
    || fail_test "the failure does not list the running AppImages"

echo "=== a class chosen once outlives a re-integration ==="
# Install, choosing a class by hand, then install again: the embedded value must not
# take the class back, because the embedded value is the one that did not match.
"$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes --wm-class OrcaClass \
    "$FILE_APPIMAGE" > "$DIRECTORY_TEMP/install.txt" 2>&1
grep -q '^StartupWMClass=OrcaClass$' "$DIRECTORY_HOME/.local/share/applications/org.example.Probe.desktop" \
    || fail_test "the explicit class was not written"
grep -q '^startup_wm_class_source=override$' "$DIRECTORY_HOME/.local/share/gnome-appimage-integration/"*.manifest \
    || fail_test "the manifest does not record that the class was chosen"
"$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes "$FILE_APPIMAGE" \
    > "$DIRECTORY_TEMP/reinstall.txt" 2>&1
grep -q '^StartupWMClass=OrcaClass$' "$DIRECTORY_HOME/.local/share/applications/org.example.Probe.desktop" \
    || fail_test "re-integrating let the embedded class win back"
"$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes "$FILE_APPIMAGE" \
    > "$DIRECTORY_TEMP/reinstall2.txt" 2>&1
grep -q 'kept StartupWMClass=OrcaClass, which an earlier install set explicitly' \
    "$DIRECTORY_TEMP/reinstall2.txt" \
    || fail_test "the re-integration does not say it kept the earlier choice"
"$DIRECTORY_BUILD/appimage-integrate" uninstall --identifier \
    "$("$DIRECTORY_BUILD/appimage-integrate" list | awk '{print $1}')" > /dev/null 2>&1

echo "=== install uses the running class automatically ==="
"$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes "$FILE_APPIMAGE" \
    > "$DIRECTORY_TEMP/install-auto.txt" 2>&1
grep -q '^StartupWMClass=orca-slicer$' \
    "$DIRECTORY_HOME/.local/share/applications/org.example.Probe.desktop" \
    || fail_test "install did not use the running class automatically"
grep -q '^startup_wm_class_source=override$' \
    "$DIRECTORY_HOME/.local/share/gnome-appimage-integration/"*.manifest \
    || fail_test "the automatically read class was not recorded as an override"
grep -q '^note: read StartupWMClass=orca-slicer from process ' "$DIRECTORY_TEMP/install-auto.txt" \
    || fail_test "install did not report the running class it read"
if ! tail -n 1 "$DIRECTORY_TEMP/install-auto.txt" | grep -q '^note: read StartupWMClass=orca-slicer'; then
    fail_test "install did not end with its advisory note: $(cat "$DIRECTORY_TEMP/install-auto.txt")"
fi
"$DIRECTORY_BUILD/appimage-integrate" uninstall --identifier \
    "$("$DIRECTORY_BUILD/appimage-integrate" list | awk '{print $1}')" > /dev/null 2>&1

echo "=== more than one running class is refused with the candidates named ==="
"$FILE_COMPILER" -o "$DIRECTORY_MOUNT/second-window" "$DIRECTORY_TEMP/probe.c" \
    || fail_test "the second probe program could not be compiled"
"$FILE_BASH" -c 'exec -a "$1" "$2" 60' probe "$FILE_APPIMAGE" \
    "$DIRECTORY_MOUNT/second-window" &
PID_SECOND=$!
sleep 1
if "$DIRECTORY_BUILD/appimage-integrate" plan --wm-class-from-window "$FILE_APPIMAGE" \
        > "$DIRECTORY_TEMP/ambiguous.txt" 2>&1; then
    fail_test "an ambiguous running window class was accepted"
fi
grep -q '^error: more than one window class is reported for ' "$DIRECTORY_TEMP/ambiguous.txt" \
    || fail_test "the refusal does not name the ambiguity: $(cat "$DIRECTORY_TEMP/ambiguous.txt")"
grep -q '^  orca-slicer' "$DIRECTORY_TEMP/ambiguous.txt" \
    || fail_test "the refusal does not list the first class: $(cat "$DIRECTORY_TEMP/ambiguous.txt")"
grep -q '^  second-window' "$DIRECTORY_TEMP/ambiguous.txt" \
    || fail_test "the refusal does not list the second class: $(cat "$DIRECTORY_TEMP/ambiguous.txt")"
grep -q -- '--wm-class CLASS' "$DIRECTORY_TEMP/ambiguous.txt" \
    || fail_test "the refusal does not say how to choose a class"
"$DIRECTORY_BUILD/appimage-integrate" windows > "$DIRECTORY_TEMP/windows-ambiguous.txt" 2>&1
grep -q -- '--wm-class orca-slicer' "$DIRECTORY_TEMP/windows-ambiguous.txt" \
    || fail_test "windows did not list the first class"
grep -q -- '--wm-class second-window' "$DIRECTORY_TEMP/windows-ambiguous.txt" \
    || fail_test "windows did not list the second class"
"$DIRECTORY_BUILD/appimage-integrate" plan "$FILE_APPIMAGE" \
    > "$DIRECTORY_TEMP/plan-ambiguous.txt" 2>&1
grep -q '^startup-wm-class: ProbeEmbedded$' "$DIRECTORY_TEMP/plan-ambiguous.txt" \
    || fail_test "automatic class reading picked a class instead of keeping the embedded one: $(cat "$DIRECTORY_TEMP/plan-ambiguous.txt")"
if grep -q '^note: read StartupWMClass=' "$DIRECTORY_TEMP/plan-ambiguous.txt"; then
    fail_test "automatic class reading claimed to read one of several classes: $(cat "$DIRECTORY_TEMP/plan-ambiguous.txt")"
fi
grep -q 'more than one window class is running' "$DIRECTORY_TEMP/plan-ambiguous.txt" \
    || fail_test "the plan did not explain why the running class was not used: $(cat "$DIRECTORY_TEMP/plan-ambiguous.txt")"
kill "$PID_SECOND" 2>/dev/null || true
PID_SECOND=

echo "=== an X11 window's WM_CLASS is preferred ==="
if ! command -v xvfb-run >/dev/null 2>&1 || ! command -v xlsclients >/dev/null 2>&1 \
    || ! command -v xprop >/dev/null 2>&1 || ! command -v xwininfo >/dev/null 2>&1; then
    echo "SKIP: xvfb-run, xlsclients, xprop or xwininfo is not available"
elif [ ! -x "$DIRECTORY_BUILD/appimage-activator" ]; then
    echo "SKIP: appimage-activator was not built (libgtk-4-dev is missing)"
else
    # A PATH with xwininfo and xprop but no xlsclients: the window is still on the
    # display, but only the window tree can see it.
    DIRECTORY_TOOLS="$DIRECTORY_TEMP/tools"
    mkdir -p "$DIRECTORY_TOOLS"
    ln -sf "$(command -v xwininfo)" "$DIRECTORY_TOOLS/xwininfo"
    ln -sf "$(command -v xprop)" "$DIRECTORY_TOOLS/xprop"

    # The activator is started with the same AppImage path as argv[0] as the mount
    # probe above, so that AppImage has both a process and a window.  The window's
    # class is the one the dock matches on, so it must win over the program name.
    xvfb-run -a env \
        PROBE_APPIMAGE="$FILE_APPIMAGE" \
        PROBE_ACTIVATOR="$DIRECTORY_BUILD/appimage-activator" \
        PROBE_TOOL="$DIRECTORY_BUILD/appimage-integrate" \
        PROBE_TOOLS="$DIRECTORY_TOOLS" \
        PROBE_LOG="$DIRECTORY_TEMP/activator.log" \
        PROBE_WINDOWS="$DIRECTORY_TEMP/x11-windows.txt" \
        PROBE_TREE="$DIRECTORY_TEMP/x11-tree.txt" \
        PROBE_PLAN="$DIRECTORY_TEMP/x11-plan.txt" \
        "$FILE_BASH" -c '
            export GDK_BACKEND=x11
            exec -a "$PROBE_APPIMAGE" "$PROBE_ACTIVATOR" --tool "$PROBE_TOOL" \
                "$PROBE_APPIMAGE" > "$PROBE_LOG" 2>&1 &
            PID_ACTIVATOR=$!
            sleep 3
            "$PROBE_TOOL" windows > "$PROBE_WINDOWS" 2>&1 || true
            PATH="$PROBE_TOOLS" "$PROBE_TOOL" windows > "$PROBE_TREE" 2>&1 || true
            "$PROBE_TOOL" plan --wm-class-from-window "$PROBE_APPIMAGE" \
                > "$PROBE_PLAN" 2>&1 || true
            kill "$PID_ACTIVATOR" 2>/dev/null || true
        '

    grep -q 'appimage-activator' "$DIRECTORY_TEMP/x11-windows.txt" \
        || fail_test "windows did not report the X11 window's class"
    grep -q -- '--wm-class appimage-activator' "$DIRECTORY_TEMP/x11-windows.txt" \
        || fail_test "the X11 class was not offered as --wm-class"
    grep -q -- '--wm-class appimage-activator' "$DIRECTORY_TEMP/x11-tree.txt" \
        || fail_test "windows did not find the window without xlsclients"
    grep -q 'read from the window' "$DIRECTORY_TEMP/x11-plan.txt" \
        || fail_test "the X11 class was not read from the window"
    grep -q 'startup-wm-class: appimage-activator' "$DIRECTORY_TEMP/x11-plan.txt" \
        || fail_test "the X11 class did not reach the plan"

    echo "=== the activator's own window is not the AppImage's window ==="
    # Started normally, the activator has the AppImage path as an argument, not as
    # its program name.  Its own window must not be attributed to the AppImage and
    # become a StartupWMClass of appimage-activator.  The no-class fixture has no
    # other process running, so any class the plan reports came from this window.
    xvfb-run -a env \
        PROBE_APPIMAGE="$FILE_NOCLASS_APPIMAGE" \
        PROBE_ACTIVATOR="$DIRECTORY_BUILD/appimage-activator" \
        PROBE_TOOL="$DIRECTORY_BUILD/appimage-integrate" \
        PROBE_LOG="$DIRECTORY_TEMP/activator-normal.log" \
        PROBE_WINDOWS="$DIRECTORY_TEMP/activator-normal-windows.txt" \
        PROBE_PLAN="$DIRECTORY_TEMP/activator-normal-plan.txt" \
        "$FILE_BASH" -c '
            export GDK_BACKEND=x11
            "$PROBE_ACTIVATOR" --tool "$PROBE_TOOL" "$PROBE_APPIMAGE" \
                > "$PROBE_LOG" 2>&1 &
            PID_ACTIVATOR=$!
            sleep 3
            "$PROBE_TOOL" windows > "$PROBE_WINDOWS" 2>&1 || true
            "$PROBE_TOOL" plan "$PROBE_APPIMAGE" > "$PROBE_PLAN" 2>&1 || true
            kill "$PID_ACTIVATOR" 2>/dev/null || true
        '
    if grep -q 'appimage-activator' "$DIRECTORY_TEMP/activator-normal-windows.txt"; then
        fail_test "windows attributed the activator's own window to the AppImage: $(cat "$DIRECTORY_TEMP/activator-normal-windows.txt")"
    fi
    grep -q '^startup-wm-class: (none)$' "$DIRECTORY_TEMP/activator-normal-plan.txt" \
        || fail_test "plan took a class from the activator window: $(cat "$DIRECTORY_TEMP/activator-normal-plan.txt")"
    grep -q '^warning: the embedded entry has no StartupWMClass' "$DIRECTORY_TEMP/activator-normal-plan.txt" \
        || fail_test "plan did not keep warning about the missing class while the activator was open: $(cat "$DIRECTORY_TEMP/activator-normal-plan.txt")"
    if grep -q 'startup-wm-class: appimage-activator' "$DIRECTORY_TEMP/activator-normal-plan.txt"; then
        fail_test "plan took the activator window class as the AppImage's class: $(cat "$DIRECTORY_TEMP/activator-normal-plan.txt")"
    fi
fi

echo "=== Hyprland reports native Wayland windows through hyprctl ==="
kill "$PID_PROBE" 2>/dev/null || true
PID_PROBE=
DIRECTORY_HYPR_BIN="$DIRECTORY_TEMP/hypr-bin"
DIRECTORY_HYPR_EMPTY_BIN="$DIRECTORY_TEMP/hypr-empty-bin"
mkdir -p "$DIRECTORY_HYPR_BIN" "$DIRECTORY_HYPR_EMPTY_BIN"
cat > "$DIRECTORY_HYPR_BIN/hyprctl" <<'STUB'
#!/bin/sh
if [ "$1" != "-j" ] || [ "$2" != "clients" ]; then
    exit 1
fi
if [ "${PROBE_HYPR_EMPTY:-}" = "1" ]; then
    printf '[]\n'
    exit 0
fi
if [ "${PROBE_HYPR_TWO:-}" = "1" ]; then
    printf '[{"address":"0x0000000000000aaa","class":"HyprFirst","title":"First","pid":%s},{"address":"0x0000000000000bbb","class":"HyprSecond","title":"Second","pid":%s}]\n' "${PROBE_HYPR_PID:-0}" "${PROBE_HYPR_PID:-0}"
    exit 0
fi
printf '[{"address":"0x0000000000000abc","class":"%s","initialClass":"%s","title":"Hypr Probe","pid":%s,"xwayland":false}]\n' \
    "${PROBE_HYPR_CLASS-HyprProbe}" "${PROBE_HYPR_INITIAL-HyprInitial}" "${PROBE_HYPR_PID:-0}"
STUB
cat > "$DIRECTORY_HYPR_EMPTY_BIN/hyprctl" <<'STUB'
#!/bin/sh
printf '[]\n'
STUB
chmod 0755 "$DIRECTORY_HYPR_BIN/hyprctl" "$DIRECTORY_HYPR_EMPTY_BIN/hyprctl"

"$FILE_BASH" -c 'exec -a "$1" "$2" 60' probe "$FILE_APPIMAGE" "$FILE_IN_MOUNT" &
PID_HYPR=$!
sleep 1
run_with_hyprland() {
    env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        PATH="$DIRECTORY_HYPR_BIN:$PATH" \
        HYPRLAND_INSTANCE_SIGNATURE=test-hyprland \
        PROBE_HYPR_PID="$PID_HYPR" \
        "$@"
}

run_with_hyprland "$DIRECTORY_BUILD/appimage-integrate" windows \
    > "$DIRECTORY_TEMP/hypr-windows.txt" 2>&1
grep -q '^  window  0x0000000000000abc  HyprProbe  "Hypr Probe"$' "$DIRECTORY_TEMP/hypr-windows.txt" \
    || fail_test "windows did not report the Hyprland window: $(cat "$DIRECTORY_TEMP/hypr-windows.txt")"
grep -q -- '--wm-class HyprProbe' "$DIRECTORY_TEMP/hypr-windows.txt" \
    || fail_test "windows did not offer the Hyprland class as --wm-class"

run_with_hyprland "$DIRECTORY_BUILD/appimage-integrate" windows --json \
    > "$DIRECTORY_TEMP/hypr-windows.json" 2>&1
grep -q '"window_id":"0x0000000000000abc"' "$DIRECTORY_TEMP/hypr-windows.json" \
    || fail_test "windows --json did not report the Hyprland window address"
grep -q '"wm_class":"HyprProbe"' "$DIRECTORY_TEMP/hypr-windows.json" \
    || fail_test "windows --json did not report the Hyprland window class"
grep -q '"title":"Hypr Probe"' "$DIRECTORY_TEMP/hypr-windows.json" \
    || fail_test "windows --json did not report the Hyprland window title"

run_with_hyprland "$DIRECTORY_BUILD/appimage-integrate" plan "$FILE_APPIMAGE" \
    > "$DIRECTORY_TEMP/hypr-plan.txt" 2>&1
grep -q '^startup-wm-class: HyprProbe' "$DIRECTORY_TEMP/hypr-plan.txt" \
    || fail_test "plan did not read the Hyprland class automatically: $(cat "$DIRECTORY_TEMP/hypr-plan.txt")"
grep -q '^note: read StartupWMClass=HyprProbe from the window 0x0000000000000abc of process ' \
    "$DIRECTORY_TEMP/hypr-plan.txt" \
    || fail_test "plan did not say the class came from the Hyprland window: $(cat "$DIRECTORY_TEMP/hypr-plan.txt")"
if grep -q '^warning: StartupWMClass=' "$DIRECTORY_TEMP/hypr-plan.txt"; then
    fail_test "plan warned about the embedded class although Hyprland supplied the running one"
fi

run_with_hyprland "$DIRECTORY_BUILD/appimage-integrate" plan --wm-class-from-window \
    "$FILE_APPIMAGE" > "$DIRECTORY_TEMP/hypr-plan-explicit.txt" 2>&1
grep -q '^startup-wm-class: HyprProbe' "$DIRECTORY_TEMP/hypr-plan-explicit.txt" \
    || fail_test "--wm-class-from-window did not use the Hyprland class: $(cat "$DIRECTORY_TEMP/hypr-plan-explicit.txt")"

echo "=== a Hyprland window with an empty class falls back to initialClass ==="
run_with_hyprland env PROBE_HYPR_CLASS= "$DIRECTORY_BUILD/appimage-integrate" windows \
    > "$DIRECTORY_TEMP/hypr-initial.txt" 2>&1
grep -q '^  window  0x0000000000000abc  HyprInitial  "Hypr Probe"$' "$DIRECTORY_TEMP/hypr-initial.txt" \
    || fail_test "an empty Hyprland class did not fall back to initialClass: $(cat "$DIRECTORY_TEMP/hypr-initial.txt")"

echo "=== more than one class from Hyprland is refused with the candidates named ==="
if run_with_hyprland env PROBE_HYPR_TWO=1 "$DIRECTORY_BUILD/appimage-integrate" \
        plan --wm-class-from-window "$FILE_APPIMAGE" > "$DIRECTORY_TEMP/hypr-ambiguous.txt" 2>&1; then
    fail_test "an ambiguous Hyprland window class was accepted"
fi
grep -q '^error: more than one window class is reported for ' "$DIRECTORY_TEMP/hypr-ambiguous.txt" \
    || fail_test "the Hyprland ambiguity refusal does not name the ambiguity: $(cat "$DIRECTORY_TEMP/hypr-ambiguous.txt")"
grep -q '^  HyprFirst' "$DIRECTORY_TEMP/hypr-ambiguous.txt" \
    || fail_test "the Hyprland ambiguity refusal does not list the first class"
grep -q '^  HyprSecond' "$DIRECTORY_TEMP/hypr-ambiguous.txt" \
    || fail_test "the Hyprland ambiguity refusal does not list the second class"

kill "$PID_HYPR" 2>/dev/null || true
PID_HYPR=
sleep 1
echo "=== Hyprland guidance names hyprctl rather than Looking Glass ==="
env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
    PATH="$DIRECTORY_HYPR_EMPTY_BIN:$PATH" \
    HYPRLAND_INSTANCE_SIGNATURE=test-hyprland \
    "$DIRECTORY_BUILD/appimage-integrate" windows > "$DIRECTORY_TEMP/hypr-empty.txt" 2>&1
if grep -q '^no running AppImage was found$' "$DIRECTORY_TEMP/hypr-empty.txt"; then
    grep -q "run 'hyprctl clients'" "$DIRECTORY_TEMP/hypr-empty.txt" \
        || fail_test "the Hyprland guidance does not name hyprctl: $(cat "$DIRECTORY_TEMP/hypr-empty.txt")"
    if grep -q 'Looking Glass' "$DIRECTORY_TEMP/hypr-empty.txt"; then
        fail_test "the Hyprland guidance still gives GNOME Looking Glass instructions"
    fi
fi

pass_test "window class discovery"
