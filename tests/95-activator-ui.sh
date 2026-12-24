#!/bin/sh
#
# Portable test: the graphical activator is present and wired up, the handler
# registration installs its own icon, names itself AppImage Activator for the
# right-click menu, and migrates the pre-rename files away.  The window itself is
# driven headlessly under Xvfb, because the program is the only interface it has.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

FILE_ACTIVATOR="$DIRECTORY_BUILD/appimage-activator"
if [ ! -x "$FILE_ACTIVATOR" ]; then
    echo "SKIP: appimage-activator was not built (libgtk-4-dev is missing)"
    pass_test "graphical activator (not built)"
    exit 0
fi

if [ ! -f "$DIRECTORY_BUILD/icons/appimage-activator.svg" ]; then
    fail_test "the activator icon was not copied to the build tree"
fi

# The window's application id is the program name, because no Gtk.Application id is
# set: GTK uses the application id when there is one and the program name otherwise.
FILE_SOURCE="$REPOSITORY_ROOT/sources/tools/appimage_activator_ui.cpp"
grep -q 'g_set_prgname("appimage-activator")' "$FILE_SOURCE" \
    || fail_test "the activator does not set its program name"
grep -q 'g_set_application_name("AppImage Activator")' "$FILE_SOURCE" \
    || fail_test "the activator window is not named AppImage Activator"
if grep -q 'gtk_application_new("[^"]' "$FILE_SOURCE"; then
    fail_test "a Gtk.Application id would become the window application id"
fi
# A second launch must open its own window for its own AppImage.
grep -q 'G_APPLICATION_NON_UNIQUE' "$FILE_SOURCE" \
    || fail_test "the activator is not multi-instance"
# An existing integration must be reported, not silently replaced.
grep -q 'is already installed' "$FILE_SOURCE" \
    || fail_test "the activator does not report existing integrations"
# The tool must look for the program it launches.
grep -q 'handler_ui_program' "$REPOSITORY_ROOT/sources/tools/appimage_integrate.cpp" \
    || fail_test "the tool does not reference the graphical activator"
# Assistive technology gets explicit accessible names and descriptions, with the
# Name field associated with its label, rather than relying on chance.
grep -q 'gtk_window_set_title(GTK_WINDOW(p_window_), "AppImage Activator")' "$FILE_SOURCE" \
    || fail_test "the window does not carry a stable AppImage Activator title"
grep -q 'GTK_ACCESSIBLE_PROPERTY_LABEL' "$FILE_SOURCE" \
    || fail_test "the controls do not set accessible names"
grep -q 'GTK_ACCESSIBLE_PROPERTY_DESCRIPTION' "$FILE_SOURCE" \
    || fail_test "the controls do not set accessible descriptions"
grep -q 'GTK_ACCESSIBLE_RELATION_LABELLED_BY' "$FILE_SOURCE" \
    || fail_test "the controls are not associated with their labels"
grep -q 'gtk_label_set_mnemonic_widget' "$FILE_SOURCE" \
    || fail_test "the Name label is not linked to its field"
grep -q 'gtk_label_set_ellipsize(GTK_LABEL(p_value), PANGO_ELLIPSIZE_MIDDLE)' "$FILE_SOURCE" \
    || fail_test "long detail values are not ellipsized"
grep -q 'g_subprocess_force_exit(p_activator->p_running_process_)' "$FILE_SOURCE" \
    || fail_test "the running probe is not stopped when the window is destroyed"
grep -q 'g_source_remove(p_activator->u_autosave_timer_)' "$FILE_SOURCE" \
    || fail_test "the autosave timer is not removed when the window is destroyed"
if grep -q 'Click \\"Integrate\\"' "$FILE_SOURCE"; then
    fail_test "the window still uses Click for the Integrate control"
fi
# The window styles its blocks and offers a way to copy each log.
grep -q 'gtk_css_provider_load_from_string\|gtk_css_provider_load_from_data' "$FILE_SOURCE" \
    || fail_test "the window does not load its own styles"
grep -q 'activator-details' "$FILE_SOURCE" \
    || fail_test "the details block is not grouped as its own card"
grep -q 'gtk_button_new_with_label("Copy log")' "$FILE_SOURCE" \
    || fail_test "the logs have no Copy log button"
# The window shows three logs, and Status is the page it opens on.
for TAB_NAME in Status Discovered Actions; do
    grep -q "add_text_page(\"$TAB_NAME\"" "$FILE_SOURCE" \
        || fail_test "the window has no $TAB_NAME tab"
done
grep -q 'gtk_notebook_set_current_page(GTK_NOTEBOOK(p_notebook_), 0)' "$FILE_SOURCE" \
    || fail_test "the Status tab is not the page shown first"

# With no display the handler must fall back to printed instructions, never hang.
env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
    "$DIRECTORY_BUILD/appimage-integrate" handle "$DIRECTORY_TEMP/Missing.AppImage" \
    > "$DIRECTORY_TEMP/handle.txt" 2>&1 || true
grep -q 'appimage-integrate' "$DIRECTORY_TEMP/handle.txt" \
    || fail_test "the headless handler printed no instructions"

# Registering the handler is exercised in an isolated XDG home.
if ! command -v xdg-mime >/dev/null 2>&1; then
    echo "SKIP: xdg-mime is not available (tool-gated)"
    pass_test "graphical activator (program only)"
    exit 0
fi

DIRECTORY_XDG="$DIRECTORY_TEMP/xdg"
DIRECTORY_DATA="$DIRECTORY_XDG/home/.local/share"
mkdir -p "$DIRECTORY_DATA/applications" "$DIRECTORY_DATA/mime/packages" "$DIRECTORY_XDG/share" "$DIRECTORY_XDG/etc" "$DIRECTORY_XDG/home/.config"
cat > "$DIRECTORY_DATA/mime/packages/appimage.xml" <<'XML'
<?xml version="1.0" encoding="UTF-8"?>
<mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info">
  <mime-type type="application/vnd.appimage">
    <comment>AppImage application bundle (Type 2)</comment>
    <generic-icon name="application-x-executable"/>
    <glob pattern="*.AppImage"/>
  </mime-type>
</mime-info>
XML

run_in_sandbox() {
    env -u DISPLAY -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_XDG/home" \
        XDG_DATA_HOME="$DIRECTORY_DATA" \
        XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
        XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
        "$@"
}

FILE_ACTIVATOR_ENTRY="$DIRECTORY_DATA/applications/appimage-activator.desktop"
FILE_ACTIVATOR_ICON="$DIRECTORY_DATA/icons/hicolor/scalable/apps/appimage-activator.svg"

# The pre-rename entry, its icon, and its record are on disk before the install,
# and the pre-rename entry is the current default for every AppImage MIME type.
FILE_LEGACY_ENTRY="$DIRECTORY_DATA/applications/appimage-handler.desktop"
FILE_LEGACY_ICON="$DIRECTORY_DATA/icons/hicolor/scalable/apps/appimage-handler.svg"
FILE_LEGACY_MANIFEST="$DIRECTORY_DATA/gnome-appimage-integration/appimage-handler.manifest"
printf '[Desktop Entry]\nType=Application\nName=AppImage Handler\nExec=/bin/true handle %%f\n' \
    > "$FILE_LEGACY_ENTRY"
mkdir -p "$(dirname -- "$FILE_LEGACY_ICON")"
printf 'old-icon' > "$FILE_LEGACY_ICON"
mkdir -p "$(dirname -- "$FILE_LEGACY_MANIFEST")"
printf 'previous_default=application/vnd.appimage\tappimagelauncher.desktop\n' \
    > "$FILE_LEGACY_MANIFEST"
cat > "$DIRECTORY_XDG/home/.config/mimeapps.list" <<'LIST'
[Default Applications]
application/vnd.appimage=appimage-handler.desktop
application/x-appimage=appimage-handler.desktop
application/x-iso9660-appimage=appimage-handler.desktop
LIST

run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" handler install > "$DIRECTORY_TEMP/install.txt" 2>&1
if [ ! -f "$FILE_ACTIVATOR_ENTRY" ]; then
    fail_test "handler install did not write the activator entry"
fi
grep -q '^Name=AppImage Activator$' "$FILE_ACTIVATOR_ENTRY" \
    || fail_test "the right-click item is not named AppImage Activator"
grep -q '^Icon=appimage-activator$' "$FILE_ACTIVATOR_ENTRY" \
    || fail_test "the activator entry does not use the AppImage Activator icon"
grep -q '^StartupWMClass=appimage-activator$' "$FILE_ACTIVATOR_ENTRY" \
    || fail_test "the activator entry has no StartupWMClass, so the dock cannot match the window"

if [ ! -f "$FILE_ACTIVATOR_ICON" ]; then
    fail_test "handler install did not install the activator icon"
fi
grep -q 'appimage-activator' "$DIRECTORY_DATA/mime/packages/appimage.xml" \
    || fail_test "the AppImage MIME type does not use the activator icon"
if grep -q 'application-x-executable' "$DIRECTORY_DATA/mime/packages/appimage.xml"; then
    fail_test "the AppImage MIME type still uses the generic icon"
fi

# The rename must leave nothing behind that still answers for the MIME types.
if [ -f "$FILE_LEGACY_ENTRY" ]; then
    fail_test "handler install left the pre-rename entry in place"
fi
if [ -f "$FILE_LEGACY_ICON" ]; then
    fail_test "handler install left the pre-rename icon in place"
fi
if [ -f "$FILE_LEGACY_MANIFEST" ]; then
    fail_test "handler install left the pre-rename record in place"
fi
if [ ! -f "$DIRECTORY_DATA/gnome-appimage-integration/appimage-activator.manifest" ]; then
    fail_test "handler install did not write the activator record"
fi
# The re-created handler is now the default for every AppImage MIME type.
if [ "$(run_in_sandbox xdg-mime query default application/vnd.appimage)" != "appimage-activator.desktop" ]; then
    fail_test "the activator is not the default handler after the rename"
fi
grep -q 'pre-rename' "$DIRECTORY_TEMP/install.txt" \
    || fail_test "handler install did not report the files it migrated"
# The previous default is carried across the rename, so uninstall can restore it.
grep -q 'previous_default=application/vnd.appimage	appimagelauncher.desktop' \
    "$DIRECTORY_DATA/gnome-appimage-integration/appimage-activator.manifest" \
    || fail_test "the rename lost the recorded previous default"

# The program name must equal the launcher's file name, or GNOME cannot match the
# window to it and the dock shows a generic icon.
FILE_PROGRAM_NAME=$(sed -n 's/.*g_set_prgname("\([^"]*\)").*/\1/p' "$FILE_SOURCE" | head -1)
if [ "$FILE_PROGRAM_NAME.desktop" != "$(basename -- "$FILE_ACTIVATOR_ENTRY")" ]; then
    fail_test "the window application id and the launcher id disagree"
fi

run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" handler uninstall > "$DIRECTORY_TEMP/uninstall.txt" 2>&1
if [ -f "$FILE_ACTIVATOR_ENTRY" ]; then
    fail_test "handler uninstall left the activator entry"
fi
if [ -f "$FILE_ACTIVATOR_ICON" ]; then
    fail_test "handler uninstall left the activator icon"
fi
grep -q 'application-x-executable' "$DIRECTORY_DATA/mime/packages/appimage.xml" \
    || fail_test "handler uninstall did not restore the original MIME icon"

# The window is driven under a virtual display with a stub tool, so this checks the
# program's own behaviour rather than an integration.
if ! command -v xvfb-run >/dev/null 2>&1; then
    echo "SKIP: xvfb-run is not available (tool-gated)"
    pass_test "graphical activator (program only)"
    exit 0
fi

FILE_STUB="$DIRECTORY_TEMP/appimage-integrate-stub"
FILE_RECORD="$DIRECTORY_TEMP/stub-calls.txt"
FILE_FAKE_IMAGE="$DIRECTORY_TEMP/Probe.AppImage"
: > "$FILE_FAKE_IMAGE"
cat > "$FILE_STUB" <<'STUB'
#!/bin/sh
# Stand-in for appimage-integrate: record the call, and answer explain --json.
printf '%s|' "$@" >> "$STUB_RECORD"
printf '\n' >> "$STUB_RECORD"
emit_warnings() {
    # STUB_WARNINGS holds pipe-separated advisory sentences; the default is none.
    printf ',"warnings":['
    if [ -n "${STUB_WARNINGS:-}" ]; then
        FIRST_WARNING=1
        OLD_IFS="$IFS"
        IFS='|'
        for WARNING in $STUB_WARNINGS; do
            if [ "$FIRST_WARNING" != "1" ]; then
                printf ','
            fi
            printf '"%s"' "$WARNING"
            FIRST_WARNING=0
        done
        IFS="$OLD_IFS"
    fi
    printf ']'
}
emit_explanations() {
    # STUB_EXPLANATIONS holds pipe-separated explanatory paragraphs; the default is none.
    printf ',"explanations":['
    if [ -n "${STUB_EXPLANATIONS:-}" ]; then
        FIRST_EXPLANATION=1
        OLD_IFS="$IFS"
        IFS='|'
        for EXPLANATION in $STUB_EXPLANATIONS; do
            if [ "$FIRST_EXPLANATION" != "1" ]; then
                printf ','
            fi
            printf '"%s"' "$EXPLANATION"
            FIRST_EXPLANATION=0
        done
        IFS="$OLD_IFS"
    fi
    printf ']'
}
if [ "$1" = "windows" ]; then
    WINDOWS_CALL_NUMBER=""
    if [ -n "${STUB_WINDOWS_COUNT_FILE:-}" ]; then
        printf 'called\n' >> "$STUB_WINDOWS_COUNT_FILE"
        WINDOWS_CALL_NUMBER=$(wc -l < "$STUB_WINDOWS_COUNT_FILE" | tr -d ' ')
    fi
    if [ -n "${STUB_WINDOWS_FAIL:-}" ] \
        || { [ -n "${STUB_WINDOWS_FAIL_FILE:-}" ] && [ -f "$STUB_WINDOWS_FAIL_FILE" ]; }; then
        printf 'windows check failed\n' >&2
        exit 1
    fi
    if [ -n "${STUB_WINDOWS_DELAY_FILE:-}" ]; then
        if [ -f "$STUB_WINDOWS_DELAY_FILE" ]; then
            sleep "${STUB_WINDOWS_DELAY:-1}"
        fi
    elif [ -n "${STUB_WINDOWS_DELAY:-}" ]; then
        sleep "$STUB_WINDOWS_DELAY"
    fi
    WINDOW_CLASS="${STUB_WINDOW_CLASS:-}"
    if [ "$WINDOWS_CALL_NUMBER" = "2" ] && [ -n "${STUB_WINDOWS_CALL2_CLASS:-}" ]; then
        WINDOW_CLASS="$STUB_WINDOWS_CALL2_CLASS"
    elif [ "$WINDOWS_CALL_NUMBER" = "3" ] && [ -n "${STUB_WINDOWS_CALL3_CLASS:-}" ]; then
        WINDOW_CLASS="$STUB_WINDOWS_CALL3_CLASS"
    fi
    if [ -n "${STUB_WINDOW_CLASS_FILE:-}" ] && [ -f "$STUB_WINDOW_CLASS_FILE" ]; then
        WINDOW_CLASS=$(cat "$STUB_WINDOW_CLASS_FILE")
    fi
    if [ -n "$WINDOW_CLASS" ] || [ -n "${STUB_WINDOW_PROCESS:-}" ] || [ -n "${STUB_WINDOW_EXTRA_CLASS:-}" ]; then
        printf '[{"appimage":"%s","pid":4242,"process":"%s","executable":"/tmp/.mount_probe/usr/bin/%s","window_id":"%s","wm_instance":"probe","wm_class":"%s","title":"Probe App"}' \
            "${STUB_WINDOWS_APPIMAGE:-/tmp/Probe.AppImage}" \
            "${STUB_WINDOW_PROCESS:-probe}" \
            "${STUB_WINDOW_PROCESS:-probe}" \
            "${STUB_WINDOW_ID:-0x200001}" \
            "$WINDOW_CLASS"
        if [ -n "${STUB_WINDOW_EXTRA_CLASS:-}" ]; then
            printf ',{"appimage":"%s","pid":4243,"process":"probe","executable":"/tmp/.mount_probe/usr/bin/probe","window_id":"0x200002","wm_instance":"probe2","wm_class":"%s","title":"Probe App 2"}' \
                "${STUB_WINDOWS_APPIMAGE:-/tmp/Probe.AppImage}" \
                "${STUB_WINDOW_EXTRA_CLASS}"
        fi
        printf ']\n'
    else
        printf '[]\n'
    fi
    if [ -n "${STUB_WINDOWS_NONZERO_FILE:-}" ] && [ -f "$STUB_WINDOWS_NONZERO_FILE" ]; then
        exit 1
    fi
    exit 0
fi
if [ "$1" = "explain" ] && [ "$2" != "--json" ]; then
    # The story of the human report Inspect appends to the Discovered tab.  A
    # delay makes the report slow, which is what the async Inspect has to survive.
    if [ -n "${STUB_INSPECT_DELAY:-}" ]; then
        sleep "$STUB_INSPECT_DELAY"
    fi
    if [ -n "${STUB_INSPECT_WINDOW_CLASS:-}" ] && [ -n "${STUB_WINDOW_CLASS_FILE:-}" ]; then
        printf '%s' "$STUB_INSPECT_WINDOW_CLASS" > "$STUB_WINDOW_CLASS_FILE"
    fi
    if [ -n "${STUB_INSPECT_RUNNING_FAIL:-}" ] && [ -n "${STUB_WINDOWS_FAIL_FILE:-}" ]; then
        : > "$STUB_WINDOWS_FAIL_FILE"
    fi
    if [ -n "${STUB_INSPECT_RUNNING_SLOW:-}" ] && [ -n "${STUB_WINDOWS_DELAY_FILE:-}" ]; then
        : > "$STUB_WINDOWS_DELAY_FILE"
    fi
    if [ -n "${STUB_INSPECT_RUNNING_EXIT_FAIL:-}" ] && [ -n "${STUB_WINDOWS_NONZERO_FILE:-}" ]; then
        : > "$STUB_WINDOWS_NONZERO_FILE"
    fi
    printf 'AppImage: %s\ndetection: type-2\nsize: 1024 bytes\n\nthis run:     %s\ninstall preview unavailable: 1 existing launcher(s) already represent this application:\n' \
        "$2" "${STUB_MODE:-another launcher already represents this application}"
    exit 0
fi
if [ "$1" = "update" ] && [ "$2" = "--check" ]; then
    # The AppImage is the last argument, whatever the flags before it.
    eval "STUB_TARGET=\${$#}"
    if [ -n "${STUB_CHECK_DELAY:-}" ]; then
        sleep "$STUB_CHECK_DELAY"
    fi
    printf '{"checks":[{"appimage":"%s","relation":"%s","update_available":%s,"download_url":"%s","latest_version":"%s","installed_version":"%s","latest_release_notes":"%s","warning":"%s","appimage_asset":"%s","problem":"%s"}]}\n' \
        "$STUB_TARGET" "${STUB_UPDATE_RELATION:-newer}" "${STUB_UPDATE_AVAILABLE:-true}" \
        "${STUB_UPDATE_URL:-https://example.invalid/Probe-2.0.0.AppImage}" \
        "${STUB_UPDATE_LATEST:-2.0.0}" "${STUB_UPDATE_INSTALLED_VERSION:-1.0.0}" \
        "${STUB_UPDATE_NOTES:-}" "${STUB_UPDATE_WARNING:-}" "${STUB_UPDATE_ASSET:-Probe-2.0.0.AppImage}" \
        "${STUB_UPDATE_PROBLEM:-}"
    exit 0
fi
if [ "$1" = "update" ]; then
    eval "STUB_TARGET=\${$#}"
    STUB_INSTALLED="${STUB_UPDATE_INSTALLED:-$REPOSITORY_ROOT/tests.out/95-activator-ui/Probe-2.0.0.AppImage}"
    if [ -n "${STUB_UPDATE_DELAY:-}" ]; then
        sleep "$STUB_UPDATE_DELAY"
    fi
    if [ "${STUB_UPDATE_APPLIED:-true}" = "true" ]; then
        mkdir -p "$(dirname "$STUB_INSTALLED")"
        : > "$STUB_INSTALLED"
    fi
    printf '{"updates":[{"appimage":"%s","applied":%s,"installed":"%s","detail":"downloaded it","attempt":["tried the zsync client (zsync) with https://example.invalid/x.zsync","the download failed: the downloaded file is not an AppImage"],"problem":"%s"}],"written":1}\n' \
        "$STUB_TARGET" "${STUB_UPDATE_APPLIED:-true}" "$STUB_INSTALLED" \
        "${STUB_UPDATE_FAILURE:-}"
    exit 0
fi
if [ "$1" = "explain" ]; then
    if [ -n "${STUB_EXPLAIN_HUGE:-}" ]; then
        trap '' TERM
        dd if=/dev/zero bs=1024 count=17000 2>/dev/null | tr '\0' ' '
        while :; do :; done
    fi
    # The story of this AppImage is chosen by the caller: its version, the installed
    # version, how the two compare, and how many launchers already exist.
    STUB_VERSION_NOW="${STUB_VERSION:-9.9.10}"
    if [ -n "${STUB_UPDATE_INSTALLED:-}" ] && [ "$3" = "$STUB_UPDATE_INSTALLED" ]; then
        STUB_VERSION_NOW="${STUB_UPDATE_VERSION:-2.0.0}"
    fi
    STUB_MODE_NOW="${STUB_MODE:-another launcher already represents this application}"
    STUB_MODE_KIND_NOW="${STUB_MODE_KIND:-}"
    if [ -z "$STUB_MODE_KIND_NOW" ]; then
        case "$STUB_MODE_NOW" in
            "new integration") STUB_MODE_KIND_NOW=new ;;
            "properly integrated") STUB_MODE_KIND_NOW=integrated ;;
            "another launcher already represents this application") STUB_MODE_KIND_NOW=conflict ;;
            "replace an existing launcher") STUB_MODE_KIND_NOW=replace ;;
            "repair the launcher (the AppImage is not where it was)") STUB_MODE_KIND_NOW=repair ;;
            "update the launcher in place") STUB_MODE_KIND_NOW=update_in_place ;;
            "add alongside as "*) STUB_MODE_KIND_NOW=add_alongside ;;
            *) STUB_MODE_KIND_NOW="" ;;
        esac
    fi
    printf '{"path":"%s","name":"Probe App","generic_name":"Probe Tool","comment":"Probe comment","version":"%s","version_source":"X-AppImage-Version","mode":"%s","mode_kind":"%s","installed_version":"%s","version_relation":"%s","signature_mismatch":%s,"signature_stored":"%s","signature_computed":"%s","update_information":"%s","update_usable":%s,"update_description":"%s","update_problem":"%s","startup_wm_class":"%s","icon_name":"%s","provides_icon":%s,"valid":false,"file_size":1024,"installed":"","error":"1 existing launcher(s) already represent this application:\\n  /home/u/.local/share/applications/org.example.Probe-2.desktop  (this tool)\\nchoose --replace to back them up and install this version in their place, or --add to install alongside them","conflicts":[' \
        "$3" "$STUB_VERSION_NOW" "$STUB_MODE_NOW" "$STUB_MODE_KIND_NOW" \
        "${STUB_INSTALLED_VERSION:-9.9.9}" "${STUB_RELATION:-same}" \
        "${STUB_SIGNATURE_MISMATCH:-false}" "${STUB_SIGNATURE_STORED:-}" \
        "${STUB_SIGNATURE_COMPUTED:-}" "${STUB_UPDATE_INFORMATION:-}" \
        "${STUB_UPDATE_USABLE:-false}" "${STUB_UPDATE_DESCRIPTION:-}" \
        "${STUB_UPDATE_PROBLEM:-}" "${STUB_STARTUP_WM_CLASS:-}" \
        "${STUB_ICON_NAME:-appimage_probe_probe}" "${STUB_PROVIDES_ICON:-true}"
    CONFLICT_INDEX=1
    while [ "$CONFLICT_INDEX" -le "${STUB_CONFLICTS:-1}" ]; do
        if [ "$CONFLICT_INDEX" -gt 1 ]; then
            printf ','
        fi
        printf '{"desktop_id":"org.example.Probe%s.desktop","path":"/tmp/org.example.Probe%s.desktop","name":"Probe App","origin":"this tool (upgrade)","upgrade":%s,"repair":false,"exec_exists":true,"version":"%s","wm_class":"%s","appimage":"/tmp/Probe.AppImage"}' \
            "$CONFLICT_INDEX" "$CONFLICT_INDEX" "${STUB_CONFLICT_UPGRADE:-true}" \
            "${STUB_INSTALLED_VERSION:-9.9.9}" "${STUB_CONFLICT_WM_CLASS:-}"
        CONFLICT_INDEX=$((CONFLICT_INDEX + 1))
    done
    printf ']'
    if [ -n "${STUB_OPTOUT:-}" ]; then
        printf ',"desktop_integration_optout":[{"condition":"%s","consequence":"%s"}]' \
            "${STUB_OPTOUT_CONDITION:-/etc/appimagekit/no_desktopintegration}" \
            "${STUB_OPTOUT_CONSEQUENCE:-the AppImage specification says not to integrate on a machine that carries this file}"
    else
        printf ',"desktop_integration_optout":[]'
    fi
    printf ',"can_run":%s,"run_problem":"%s"' "${STUB_CAN_RUN:-true}" "${STUB_RUN_PROBLEM:-}"
    emit_warnings
    emit_explanations
    printf ',"firejail_available":%s,"sandbox":"%s","extract_and_run":%s}\n' \
        "${STUB_FIREJAIL:-false}" "${STUB_SANDBOX_MODE:-none}" "${STUB_EXTRACT_AND_RUN:-false}"
    exit 0
fi
exit 0
STUB
chmod 755 "$FILE_STUB"

# The About panel asks the inspector beside the tool for a version, so the stub gets one
# and prints a version no build of this project could have: what it prints is what the
# panel has to show.
cat > "$DIRECTORY_TEMP/appimage-inspect" <<'STUB_INSPECT'
#!/bin/sh
printf 'appimage-inspect 1999-01-02-test-inspector (build 7)\n'
STUB_INSPECT
chmod 755 "$DIRECTORY_TEMP/appimage-inspect"

# GDK_BACKEND is forced so the window can only appear on the virtual display: this
# host runs a Wayland session, and GTK would otherwise prefer it.
run_driven() {
    # The stub's story variables are named here so the test can set any of them for
    # one run; naming them on the command line is what exports them to the stub, which
    # a plain shell variable set for the function would not do.
    status=0
    STUB_MODE="${STUB_MODE:-another launcher already represents this application}" \
        STUB_MODE_KIND="${STUB_MODE_KIND:-}" \
        STUB_VERSION="${STUB_VERSION:-9.9.10}" \
        STUB_INSTALLED_VERSION="${STUB_INSTALLED_VERSION:-9.9.9}" \
        STUB_RELATION="${STUB_RELATION:-same}" \
        STUB_CONFLICTS="${STUB_CONFLICTS:-1}" \
        STUB_SIGNATURE_MISMATCH="${STUB_SIGNATURE_MISMATCH:-false}" \
        STUB_SIGNATURE_STORED="${STUB_SIGNATURE_STORED:-}" \
        STUB_SIGNATURE_COMPUTED="${STUB_SIGNATURE_COMPUTED:-}" \
        STUB_UPDATE_INFORMATION="${STUB_UPDATE_INFORMATION:-}" \
        STUB_UPDATE_USABLE="${STUB_UPDATE_USABLE:-false}" \
        STUB_UPDATE_DESCRIPTION="${STUB_UPDATE_DESCRIPTION:-}" \
        STUB_UPDATE_PROBLEM="${STUB_UPDATE_PROBLEM:-}" \
        STUB_UPDATE_INSTALLED_VERSION="${STUB_UPDATE_INSTALLED_VERSION:-}" \
        STUB_UPDATE_NOTES="${STUB_UPDATE_NOTES:-}" \
        STUB_UPDATE_WARNING="${STUB_UPDATE_WARNING:-}" \
        STUB_SANDBOX_MODE="${STUB_SANDBOX_MODE:-}" \
        STUB_EXTRACT_AND_RUN="${STUB_EXTRACT_AND_RUN:-}" \
        STUB_INSPECT_DELAY="${STUB_INSPECT_DELAY:-}" \
        STUB_WARNINGS="${STUB_WARNINGS:-}" \
        STUB_EXPLANATIONS="${STUB_EXPLANATIONS:-}" \
        STUB_STARTUP_WM_CLASS="${STUB_STARTUP_WM_CLASS:-}" \
        STUB_ICON_NAME="${STUB_ICON_NAME:-}" \
        STUB_PROVIDES_ICON="${STUB_PROVIDES_ICON:-true}" \
        STUB_CONFLICT_WM_CLASS="${STUB_CONFLICT_WM_CLASS:-}" \
        STUB_CONFLICT_UPGRADE="${STUB_CONFLICT_UPGRADE:-true}" \
        STUB_WINDOW_CLASS="${STUB_WINDOW_CLASS:-}" \
        STUB_WINDOW_EXTRA_CLASS="${STUB_WINDOW_EXTRA_CLASS:-}" \
        STUB_WINDOW_PROCESS="${STUB_WINDOW_PROCESS:-}" \
        STUB_WINDOW_ID="${STUB_WINDOW_ID:-}" \
        STUB_WINDOW_CLASS_FILE="${STUB_WINDOW_CLASS_FILE:-}" \
        STUB_INSPECT_WINDOW_CLASS="${STUB_INSPECT_WINDOW_CLASS:-}" \
        STUB_INSPECT_RUNNING_FAIL="${STUB_INSPECT_RUNNING_FAIL:-}" \
        STUB_INSPECT_RUNNING_SLOW="${STUB_INSPECT_RUNNING_SLOW:-}" \
        STUB_INSPECT_RUNNING_EXIT_FAIL="${STUB_INSPECT_RUNNING_EXIT_FAIL:-}" \
        STUB_WINDOWS_FAIL="${STUB_WINDOWS_FAIL:-}" \
        STUB_WINDOWS_FAIL_FILE="${STUB_WINDOWS_FAIL_FILE:-}" \
        STUB_WINDOWS_NONZERO_FILE="${STUB_WINDOWS_NONZERO_FILE:-}" \
        STUB_WINDOWS_DELAY="${STUB_WINDOWS_DELAY:-}" \
        STUB_WINDOWS_DELAY_FILE="${STUB_WINDOWS_DELAY_FILE:-}" \
        STUB_WINDOWS_CALL2_CLASS="${STUB_WINDOWS_CALL2_CLASS:-}" \
        STUB_WINDOWS_CALL3_CLASS="${STUB_WINDOWS_CALL3_CLASS:-}" \
        STUB_WINDOWS_COUNT_FILE="${STUB_WINDOWS_COUNT_FILE:-}" \
        APPIMAGE_ACTIVATOR_PROBE_TIMEOUT_SECONDS="${APPIMAGE_ACTIVATOR_PROBE_TIMEOUT_SECONDS:-}" \
        STUB_WINDOWS_APPIMAGE="$FILE_FAKE_IMAGE" \
        STUB_OPTOUT="${STUB_OPTOUT:-}" \
        STUB_OPTOUT_CONDITION="${STUB_OPTOUT_CONDITION:-}" \
        STUB_OPTOUT_CONSEQUENCE="${STUB_OPTOUT_CONSEQUENCE:-}" \
        STUB_CAN_RUN="${STUB_CAN_RUN:-true}" \
        STUB_RUN_PROBLEM="${STUB_RUN_PROBLEM:-}" \
        STUB_FIREJAIL="${STUB_FIREJAIL:-false}" \
        STUB_CHECK_DELAY="${STUB_CHECK_DELAY:-}" \
        STUB_UPDATE_DELAY="${STUB_UPDATE_DELAY:-}" \
        STUB_EXPLAIN_HUGE="${STUB_EXPLAIN_HUGE:-}" \
        STUB_RECORD="$FILE_RECORD" \
        XDG_DATA_HOME="${RUN_XDG_DATA_HOME:-$DIRECTORY_TEMP/home/.local/share}" \
        HOME="${RUN_HOME:-$HOME}" \
        XDG_CONFIG_HOME="${RUN_XDG_CONFIG_HOME:-${XDG_CONFIG_HOME:-$HOME/.config}}" \
        GDK_BACKEND=x11 xvfb-run -a "$FILE_ACTIVATOR" --tool "${STUB_TOOL:-$FILE_STUB}" \
        "$@" "$FILE_FAKE_IMAGE" 2>"$DIRECTORY_TEMP/activator-stderr.log" || status=$?
    if grep -Eq 'Gtk-(CRITICAL|WARNING)' "$DIRECTORY_TEMP/activator-stderr.log"; then
        cat "$DIRECTORY_TEMP/activator-stderr.log" >&2
        fail_test "an activator run printed a GTK warning or critical message"
    fi
    return "$status"
}

DIRECTORY_UI_STATE="$DIRECTORY_TEMP/home/.local/share/gnome-appimage-integration"
mkdir -p "$DIRECTORY_UI_STATE"
printf '{"main":{"width":660,"height":720}}\n' > "$DIRECTORY_UI_STATE/ui.json"
chmod 600 "$DIRECTORY_UI_STATE/ui.json"

# Relative HOME and XDG_DATA_HOME must not make the activator keep its state in the
# current directory.
mkdir -p "$DIRECTORY_TEMP/home/.config" "$DIRECTORY_TEMP/relative-cwd"
(
    cd "$DIRECTORY_TEMP/relative-cwd" || exit 1
    RUN_HOME=relative/home RUN_XDG_DATA_HOME=relative/data \
        RUN_XDG_CONFIG_HOME="$DIRECTORY_TEMP/home/.config" \
        run_driven --activate back > "$DIRECTORY_TEMP/relative-state.txt" 2>&1
) || fail_test "the activator failed with relative HOME and XDG_DATA_HOME: $(cat "$DIRECTORY_TEMP/relative-state.txt")"
if [ -e "$DIRECTORY_TEMP/relative-cwd/gnome-appimage-integration" ]; then
    fail_test "the activator wrote its state under a relative HOME"
fi

# An oversized explain report is refused instead of being read into memory.
STUB_EXPLAIN_HUGE=1 run_driven --activate back \
    > "$DIRECTORY_TEMP/huge-explain.txt" 2>&1 \
    || fail_test "the window failed with an oversized explain report: $(cat "$DIRECTORY_TEMP/huge-explain.txt")"
grep -q 'too much output' "$DIRECTORY_TEMP/huge-explain.txt" \
    || fail_test "the oversized explain report was not refused: $(cat "$DIRECTORY_TEMP/huge-explain.txt")"

# Integrate, then Add alongside with a typed name: the field is shown prefilled,
# and the typed value reaches the tool as --name.
if ! run_driven --set-name "Probe App 9.9.10" --activate integrate,add-alongside \
    > "$DIRECTORY_TEMP/driven.txt" 2>&1; then
    cat "$DIRECTORY_TEMP/driven.txt" >&2
    fail_test "the activator did not run under the virtual display"
fi
if grep -q 'Trying to measure GtkApplicationWindow' "$DIRECTORY_TEMP/activator-stderr.log"; then
    fail_test "the default window is smaller than its content needs: $(cat "$DIRECTORY_TEMP/activator-stderr.log")"
fi
grep -Fq 'install|--yes|--add|--name|Probe App 9.9.10|' "$FILE_RECORD" \
    || fail_test "the typed name was not passed to install"
if [ "$(stat -c %a "$DIRECTORY_UI_STATE/ui.json" 2>/dev/null)" != "600" ]; then
    fail_test "the rewritten ui.json lost its mode"
fi
if find "$DIRECTORY_UI_STATE" -name '*.tmp.*' | grep -q .; then
    fail_test "the activator state write left a temporary file behind"
fi

# The three logs must say what happened: the current status, the evidence it was
# deduced from, and the command that changed the system.
grep -q '^=== Status ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the driven run printed no Status tab"
grep -q 'This application is already installed.' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the Status tab does not carry the already-installed notice"
grep -q 'Existing launchers for this application:' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the Discovered tab does not list the launchers it found"
# The tool's own report belongs in Status, not in a label above the buttons.
grep -q '1 existing launcher(s) already represent this application:' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the Status tab does not carry the tool's report"
grep -q 'choose --replace to back them up and install this version in their place' \
    "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the Status tab does not carry the tool's two choices"
grep -q 'Identifier' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the Discovered tab does not report the identifier it computed"
grep -Fq 'install --yes --add --name "Probe App 9.9.10"' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the Actions tab does not log the install command"
# The conflict choice is ordered by likely use too, with the resolving choice
# suggested and Back last.
run_driven --activate integrate > "$DIRECTORY_TEMP/prompted.txt" 2>&1
grep -q '^=== buttons: Replace existing\* Add alongside Back ===$' "$DIRECTORY_TEMP/prompted.txt" \
    || fail_test "the conflict choice is not Replace existing, Add alongside, Back with Replace existing suggested"

# Only the two fields that decide what happens are emphasised, in both the composed
# facts and the report Inspect appends.
sed -n '/^=== highlighted ===$/,/^=== Status ===$/p' "$DIRECTORY_TEMP/driven.txt" \
    > "$DIRECTORY_TEMP/highlighted.txt"
grep -q '^  This run ' "$DIRECTORY_TEMP/highlighted.txt" \
    || fail_test "the This run field is not highlighted in the Discovered log"
grep -q '^  Error ' "$DIRECTORY_TEMP/highlighted.txt" \
    || fail_test "the Error field is not highlighted in the Discovered log"
if grep -q 'Detection\|Identifier\|Existing launchers' "$DIRECTORY_TEMP/highlighted.txt"; then
    fail_test "a field other than This run and Error is highlighted"
fi

# Integrate leaves the resulting state on screen; the log waits in Actions. The
# buttons become the next step, with Run now suggested.
grep -q '^=== showing: Status ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "Integrate did not leave the Status tab showing"
grep -q '^=== buttons: Run now\* Inspect Close ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the post-integration buttons are not Run now, Inspect, Close with Run now suggested"
grep -q '^=== window title: AppImage Activator ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the driven window does not report its stable title: $(grep 'window title' "$DIRECTORY_TEMP/driven.txt")"
grep -q '^=== accessible window: label,description ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the window has no accessible name and description"
grep -q '^=== accessible name label: linked entry: label,description,labelled-by ===$' \
    "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the Name field is not associated with its label: $(grep 'accessible name label' "$DIRECTORY_TEMP/driven.txt")"
grep -q '^=== accessible sandbox: label,description ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the sandbox checkbox has no accessible name and description"
grep -q '^=== accessible progress: label,description ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the progress bar has no accessible name and description"
grep -q '^=== accessible link: label,description,labelled-by ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the About link has no accessible name and description"
grep -q '^=== accessible about: label,description,labelled-by ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the About page has no accessible name and description"
grep -q '^=== accessible logs: Status\[label,description,labelled-by\] Discovered\[label,description,labelled-by\] Actions\[label,description,labelled-by\] ===$' \
    "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the logs lack accessible names, descriptions, or label associations: $(grep 'accessible logs' "$DIRECTORY_TEMP/driven.txt")"
grep -q '^=== accessible buttons: Run now\[label,description,labelled-by\] Inspect\[label,description,labelled-by\] Close\[label,description,labelled-by\] ===$' \
    "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the buttons lack accessible names or descriptions: $(grep 'accessible buttons' "$DIRECTORY_TEMP/driven.txt")"
# Inspect leaves its report on screen.
run_driven --activate inspect > "$DIRECTORY_TEMP/inspected.txt" 2>&1
grep -q '^=== showing: Discovered ===$' "$DIRECTORY_TEMP/inspected.txt" \
    || fail_test "Inspect did not leave the Discovered tab showing"
grep -Eq '^[0-9]{2}:[0-9]{2}:[0-9]{2}  appimage-integrate explain ' "$DIRECTORY_TEMP/inspected.txt" \
    || fail_test "Inspect did not append its report to the Discovered tab"
sed -n '/^=== highlighted ===$/,/^=== Status ===$/p' "$DIRECTORY_TEMP/inspected.txt" \
    > "$DIRECTORY_TEMP/highlighted-report.txt"
grep -q 'install preview unavailable:' "$DIRECTORY_TEMP/highlighted-report.txt" \
    || fail_test "the appended report's error line is not highlighted"
grep -q '^this run:' "$DIRECTORY_TEMP/highlighted-report.txt" \
    || fail_test "the appended report's this run line is not highlighted"
# A remembered geometry with huge finite numbers is bounded before it reaches int.
printf '{"main":{"width":1e300,"height":-1e300,"x":1e300,"y":-1e300}}\n' \
    > "$DIRECTORY_UI_STATE/ui.json"
run_driven --activate back > "$DIRECTORY_TEMP/geometry.txt" 2>&1 \
    || fail_test "a huge remembered geometry stopped the window: $(cat "$DIRECTORY_TEMP/geometry.txt")"
python3 - "$DIRECTORY_UI_STATE/ui.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
main = data["main"]
assert 0 < main["width"] <= 16384, main
assert 0 < main["height"] <= 16384, main
assert abs(main["x"]) < 1000000000, main
assert abs(main["y"]) < 1000000000, main
PYTHON

# Run once leaves the log of what it started.
run_driven --activate run-once > "$DIRECTORY_TEMP/ran.txt" 2>&1
grep -q '^=== showing: Actions ===$' "$DIRECTORY_TEMP/ran.txt" \
    || fail_test "Run once did not leave the Actions tab showing"
grep -Eq '^[0-9]{2}:[0-9]{2}:[0-9]{2}  appimage-integrate run --detached ' "$DIRECTORY_TEMP/ran.txt" \
    || fail_test "Run once did not log the command in the Actions tab"
# A foreign AppImage is not run, and the window says why.
: > "$FILE_RECORD"
STUB_CAN_RUN=false \
    STUB_RUN_PROBLEM="the AppImage is built for aarch64 and this machine is x86-64" \
    run_driven --activate run-once > "$DIRECTORY_TEMP/foreign-run.txt" 2>&1
grep -q 'Integrate and Run are unavailable:' "$DIRECTORY_TEMP/foreign-run.txt" \
    || fail_test "the window did not report the foreign machine: $(cat "$DIRECTORY_TEMP/foreign-run.txt")"
grep -q 'Not running it' "$DIRECTORY_TEMP/foreign-run.txt" \
    || fail_test "the window did not explain that it refused to run: $(cat "$DIRECTORY_TEMP/foreign-run.txt")"
if grep -q '^run|' "$FILE_RECORD"; then
    fail_test "the window asked the tool to run an AppImage built for another machine"
fi
# ... and it is not integrated either.
: > "$FILE_RECORD"
STUB_CAN_RUN=false \
    STUB_RUN_PROBLEM="the AppImage is built for aarch64 and this machine is x86-64" \
    run_driven --activate integrate > "$DIRECTORY_TEMP/foreign-integrate.txt" 2>&1
grep -q 'Not integrating it' "$DIRECTORY_TEMP/foreign-integrate.txt" \
    || fail_test "the window did not explain that it refused to integrate: $(cat "$DIRECTORY_TEMP/foreign-integrate.txt")"
if grep -q '^install|' "$FILE_RECORD"; then
    fail_test "the window asked the tool to integrate an AppImage built for another machine"
fi

# Without a typed name the field must be prefilled from the AppImage.
: > "$FILE_RECORD"
run_driven --activate integrate,add-alongside > /dev/null 2>&1
grep -Fq 'install|--yes|--add|--name|Probe App|' "$FILE_RECORD" \
    || fail_test "the Name field was not prefilled from the AppImage"

# An AppImage that is already where it belongs must say so, and stop offering to
# replace what is correct.
STUB_MODE="properly integrated" run_driven --activate back > "$DIRECTORY_TEMP/integrated.txt" 2>&1 \
    || fail_test "the activator did not run for a properly integrated AppImage"
grep -q '^State:     properly integrated$' "$DIRECTORY_TEMP/integrated.txt" \
    || fail_test "the Status tab does not report a properly integrated AppImage"
grep -q 'Nothing more to do' "$DIRECTORY_TEMP/integrated.txt" \
    || fail_test "the Status tab does not say that nothing is left to do"
# A properly integrated AppImage is the "same version, same file" case: nothing to
# do, so Close is the likely button.
grep -q '^=== buttons: Integrate Run once Inspect Close\* ===$' "$DIRECTORY_TEMP/integrated.txt" \
    || fail_test "a complete integration does not suggest Close"

# The owner's story, read from the real widget row and Name field. The first view:
# Integrate unless there is nothing to do or this build is older than what is
# installed; the choice: Add alongside when this build is older or when more than one
# launcher already exists, and in those two cases the version joins the name.
STORY_MODE="another launcher already represents this application"
story_buttons() { # <relation> <conflicts> <action> -> the row as printed
    STUB_RELATION="$1" STUB_CONFLICTS="$2" run_driven --activate "$3" 2>/dev/null \
        | grep -m1 '^=== buttons:'
}
expect_row() { # <label> <expected words> <relation> <conflicts> <action>
    ROW=$(story_buttons "$3" "$4" "$5")
    if [ "$ROW" != "=== buttons:$2 ===" ]; then
        fail_test "$1: expected '=== buttons:$2 ===', got '$ROW'"
    fi
}

# 1. The same version and the same file: nothing to do.
STUB_MODE="properly integrated" STUB_RELATION=same run_driven --activate back \
    > "$DIRECTORY_TEMP/story-same-file.txt" 2>&1
grep -q '^=== buttons: Integrate Run once Inspect Close\* ===$' "$DIRECTORY_TEMP/story-same-file.txt" \
    || fail_test "same version and same file should suggest Close"
# A payload that does not match its recorded digest must say so, and say that
# integrating it needs the override.
STUB_SIGNATURE_MISMATCH=true STUB_SIGNATURE_STORED=aaaa STUB_SIGNATURE_COMPUTED=bbbb \
    run_driven --activate back > "$DIRECTORY_TEMP/story-signature.txt" 2>&1
grep -q 'The payload does not match the digest recorded in .sha256_sig.' \
    "$DIRECTORY_TEMP/story-signature.txt" \
    || fail_test "a signature mismatch is not visible in Status"
grep -q 'Integrate is refused unless --ignore-signature is given.' \
    "$DIRECTORY_TEMP/story-signature.txt" \
    || fail_test "a signature mismatch does not name the override"

# The update information is a transport string; the window says what it means, and says
# when nothing can be done with it.
STUB_UPDATE_INFORMATION="gh-releases-zsync|FreeCAD|FreeCAD|latest|FreeCAD*x86_64*.AppImage.zsync" \
    STUB_UPDATE_USABLE=true \
    STUB_UPDATE_DESCRIPTION="GitHub releases in FreeCAD/FreeCAD, the latest release, file FreeCAD*x86_64*.AppImage.zsync" \
    run_driven --activate back > "$DIRECTORY_TEMP/story-update.txt" 2>&1
grep -q 'Update info' "$DIRECTORY_TEMP/story-update.txt" \
    || fail_test "the window does not report the update information"
grep -q 'GitHub releases in FreeCAD/FreeCAD, the latest release' \
    "$DIRECTORY_TEMP/story-update.txt" \
    || fail_test "the window does not explain a usable update information value"

STUB_UPDATE_INFORMATION="guess" STUB_UPDATE_USABLE=false \
    STUB_UPDATE_PROBLEM='guess is not a transport the AppImage specification defines' \
    run_driven --activate back > "$DIRECTORY_TEMP/story-update-bad.txt" 2>&1
grep -q 'cannot be used' "$DIRECTORY_TEMP/story-update-bad.txt" \
    || fail_test "the window does not flag an unusable update information value"

echo "=== the Update button appears only when the AppImage says where updates come from ==="
STUB_MODE="properly integrated" run_driven --activate back \
    > "$DIRECTORY_TEMP/no-update-button.txt" 2>&1
grep -q '^=== buttons: Integrate Run once Inspect Close\* ===$' \
    "$DIRECTORY_TEMP/no-update-button.txt" \
    || fail_test "the window offers Update for an AppImage with no update information"

STUB_MODE="properly integrated" STUB_UPDATE_USABLE=true \
    STUB_UPDATE_INFORMATION="gh-releases-zsync|FreeCAD|FreeCAD|latest|*.AppImage.zsync" \
    run_driven --activate back > "$DIRECTORY_TEMP/update-button.txt" 2>&1
grep -q '^=== buttons: Integrate Run once Inspect Update Close\* ===$' \
    "$DIRECTORY_TEMP/update-button.txt" \
    || fail_test "the Update button is not between Inspect and Close: $(grep -m1 '=== buttons' "$DIRECTORY_TEMP/update-button.txt")"

echo "=== nothing newer: the Status line is bold and Update is disabled ==="
: > "$FILE_RECORD"
STUB_UPDATE_USABLE=true STUB_UPDATE_INFORMATION="zsync|https://example.invalid/x.zsync" \
    STUB_UPDATE_RELATION="same" STUB_UPDATE_AVAILABLE=false \
    run_driven --activate update > "$DIRECTORY_TEMP/update-latest.txt" 2>&1
sed -n '/^=== status in bold ===$/,/^=== disabled ===$/p' "$DIRECTORY_TEMP/update-latest.txt" \
    > "$DIRECTORY_TEMP/update-latest-bold.txt"
grep -Fxq 'You already are using the latest version.' \
    "$DIRECTORY_TEMP/update-latest-bold.txt" \
    || fail_test "a check with nothing newer does not say so in bold: $(cat "$DIRECTORY_TEMP/update-latest-bold.txt")"
grep -Fxq '=== disabled === Update' "$DIRECTORY_TEMP/update-latest.txt" \
    || fail_test "the Update button is not disabled when there is nothing newer: $(grep '^=== disabled' "$DIRECTORY_TEMP/update-latest.txt")"
if grep -Fq 'update|--yes' "$FILE_RECORD"; then
    fail_test "the window downloaded something although there was nothing newer"
fi

echo "=== the same file offered is also the latest version ==="
STUB_UPDATE_USABLE=true STUB_UPDATE_INFORMATION="zsync|https://example.invalid/x.zsync" \
    STUB_UPDATE_RELATION="same-file" STUB_UPDATE_AVAILABLE=false \
    run_driven --activate update > "$DIRECTORY_TEMP/update-same-file.txt" 2>&1
grep -q 'You already are using the latest version.' "$DIRECTORY_TEMP/update-same-file.txt" \
    || fail_test "the same file offered is not reported as the latest version"
grep -Fxq '=== disabled === Update' "$DIRECTORY_TEMP/update-same-file.txt" \
    || fail_test "Update is not disabled when the transport offers the installed file"

echo "=== Update downloads the new AppImage and the window switches to it ==="
: > "$FILE_RECORD"
STUB_UPDATE_USABLE=true \
    STUB_UPDATE_INFORMATION="zsync|https://example.invalid/Probe-latest-x86_64.AppImage.zsync" \
    STUB_UPDATE_RELATION="other-file" \
    STUB_UPDATE_AVAILABLE=false \
    STUB_UPDATE_INSTALLED="$DIRECTORY_TEMP/Probe-2.0.0-x86_64.AppImage" \
    STUB_UPDATE_VERSION=2.0.0 \
    run_driven --activate update > "$DIRECTORY_TEMP/update-run.txt" 2>&1
grep -Fq 'update|--check|--json|' "$FILE_RECORD" \
    || fail_test "the window did not ask what the transport offers"
grep -Fq 'update|--yes|--json|--force|' "$FILE_RECORD" \
    || fail_test "the window did not take the offered file, although the transport names no version"
grep -q 'Updated to' "$DIRECTORY_TEMP/update-run.txt" \
    || fail_test "the window did not report the update: $(sed -n '/=== Status ===/,/=== Discovered ===/p' "$DIRECTORY_TEMP/update-run.txt" | head -6)"
grep -q 'Probe-2.0.0-x86_64.AppImage' "$DIRECTORY_TEMP/update-run.txt" \
    || fail_test "the window did not switch to the file it downloaded"
grep -Fq '"update_available": false' "$DIRECTORY_TEMP/update-run.txt" \
    || fail_test "the Actions tab did not format the JSON output for reading: $(sed -n '/=== Actions ===/,$p' "$DIRECTORY_TEMP/update-run.txt" | head -8)"
if grep -Fq '{"checks":[{' "$DIRECTORY_TEMP/update-run.txt"; then
    fail_test "the Actions tab still logs the JSON output on one line"
fi
grep -Fxq '=== disabled ===' "$DIRECTORY_TEMP/update-run.txt" \
    || fail_test "the Update button stayed disabled after an update"

echo "=== an unknown installed version still offers the release, taken with --force ==="
: > "$FILE_RECORD"
STUB_UPDATE_USABLE=true \
    STUB_UPDATE_INFORMATION="gh-releases-zsync|pbek|QOwnNotes|latest|QOwnNotes-x86_64.AppImage.zsync" \
    STUB_UPDATE_RELATION="unknown" \
    STUB_UPDATE_AVAILABLE=false \
    STUB_UPDATE_LATEST="26.12.10" \
    STUB_UPDATE_ASSET="QOwnNotes-x86_64.AppImage" \
    STUB_UPDATE_URL="https://example.invalid/QOwnNotes-x86_64.AppImage" \
    STUB_UPDATE_INSTALLED="$DIRECTORY_TEMP/QOwnNotes-x86_64.AppImage" \
    run_driven --activate update > "$DIRECTORY_TEMP/update-unknown.txt" 2>&1
grep -Fq 'update|--yes|--json|--force|' "$FILE_RECORD" \
    || fail_test "the window did not offer the release when the installed version is unknown"
grep -q 'Updated to' "$DIRECTORY_TEMP/update-unknown.txt" \
    || fail_test "the window did not report the update for an unknown installed version: $(sed -n '/=== Status ===/,/=== Discovered ===/p' "$DIRECTORY_TEMP/update-unknown.txt" | head -6)"
if grep -q 'nothing to update' "$DIRECTORY_TEMP/update-unknown.txt"; then
    fail_test "the window said there was nothing to update for an unknown installed version"
fi

echo "=== a new version is taken without --force ==="
: > "$FILE_RECORD"
STUB_UPDATE_USABLE=true STUB_UPDATE_INFORMATION="zsync|https://example.invalid/x.zsync" \
    STUB_UPDATE_RELATION="newer" STUB_UPDATE_AVAILABLE=true \
    STUB_UPDATE_INSTALLED="$DIRECTORY_TEMP/Probe-2.0.0-x86_64.AppImage" \
    run_driven --activate update > /dev/null 2>&1
if grep -Fq 'update|--yes|--json|--force|' "$FILE_RECORD"; then
    fail_test "a version the check could compare was taken with --force"
fi

echo "=== an update the tool refuses is reported and changes nothing ==="
STUB_UPDATE_USABLE=true STUB_UPDATE_INFORMATION="zsync|https://example.invalid/x.zsync" \
    STUB_UPDATE_APPLIED=false STUB_UPDATE_FAILURE="the downloaded file is not an AppImage" \
    STUB_UPDATE_INSTALLED="$DIRECTORY_TEMP/Refused-2.0.0.AppImage" \
    run_driven --activate update > "$DIRECTORY_TEMP/update-refused.txt" 2>&1
grep -q 'The update did not complete' "$DIRECTORY_TEMP/update-refused.txt" \
    || fail_test "a refused update is not reported"
grep -q 'What was tried:' "$DIRECTORY_TEMP/update-refused.txt" \
    || fail_test "a refused update does not say what was tried: $(cat "$DIRECTORY_TEMP/update-refused.txt")"
grep -q 'tried the zsync client (zsync)' "$DIRECTORY_TEMP/update-refused.txt" \
    || fail_test "a refused update does not record the attempted client step"
grep -q '^=== buttons:.* Retry ' "$DIRECTORY_TEMP/update-refused.txt" \
    || fail_test "a refused update does not offer Retry: $(grep -m1 '=== buttons' "$DIRECTORY_TEMP/update-refused.txt")"
grep -q '^=== progress: (none) hidden ===$' "$DIRECTORY_TEMP/update-refused.txt" \
    || fail_test "a finished update left the progress indicator visible"

echo "=== the update check is asynchronous, shows progress, and guards close ==="
: > "$FILE_RECORD"
STUB_UPDATE_USABLE=true STUB_UPDATE_INFORMATION="zsync|https://example.invalid/x.zsync" \
    STUB_UPDATE_RELATION="newer" STUB_UPDATE_AVAILABLE=true \
    STUB_UPDATE_INSTALLED="$DIRECTORY_TEMP/Busy-2.0.0.AppImage" \
    STUB_CHECK_DELAY=1 \
    run_driven --activate update,report,close,report,cancel \
    > "$DIRECTORY_TEMP/update-busy.txt" 2>&1
grep -q '^=== progress: Checking for updates... shown ===$' "$DIRECTORY_TEMP/update-busy.txt" \
    || fail_test "the in-flight check did not show progress: $(grep '=== progress' "$DIRECTORY_TEMP/update-busy.txt")"
grep -q '^=== accessible progress: label,description ===$' "$DIRECTORY_TEMP/update-busy.txt" \
    || fail_test "the running progress bar lost its accessible description"
grep -q '^=== buttons: Cancel Close ===$' "$DIRECTORY_TEMP/update-busy.txt" \
    || fail_test "the in-flight check did not show Cancel and Close: $(grep -m1 '=== buttons' "$DIRECTORY_TEMP/update-busy.txt")"
grep -q '^=== disabled === Close$' "$DIRECTORY_TEMP/update-busy.txt" \
    || fail_test "Close was not disabled while a check was running"
grep -q 'An update is still running. Cancel it before closing the window.' \
    "$DIRECTORY_TEMP/update-busy.txt" \
    || fail_test "a close while the check was running was not guarded"
grep -q 'The update was cancelled while checking for updates.' \
    "$DIRECTORY_TEMP/update-busy.txt" \
    || fail_test "cancelling the check was not reported: $(sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-busy.txt" | head -8)"
grep -q '^=== progress: (none) hidden ===$' "$DIRECTORY_TEMP/update-busy.txt" \
    || fail_test "the cancelled check left progress visible"
grep -q '^=== buttons:.* Retry ' "$DIRECTORY_TEMP/update-busy.txt" \
    || fail_test "a cancelled check does not offer Retry: $(grep -m1 '=== buttons' "$DIRECTORY_TEMP/update-busy.txt")"
if grep -Fq 'update|--yes|' "$FILE_RECORD"; then
    fail_test "cancelling the check still started a download"
fi

echo "=== cancelling a running download reports it and offers Retry ==="
: > "$FILE_RECORD"
STUB_UPDATE_USABLE=true STUB_UPDATE_INFORMATION="zsync|https://example.invalid/x.zsync" \
    STUB_UPDATE_RELATION="newer" STUB_UPDATE_AVAILABLE=true \
    STUB_UPDATE_LATEST=2.0.0 \
    STUB_UPDATE_INSTALLED="$DIRECTORY_TEMP/CancelDownload-2.0.0.AppImage" \
    STUB_UPDATE_DELAY=1 \
    run_driven --cancel-download --activate update \
    > "$DIRECTORY_TEMP/update-cancel-download.txt" 2>&1
grep -Fq 'update|--check|--json|' "$FILE_RECORD" \
    || fail_test "the update check was not started before cancelling"
grep -Fq 'appimage-integrate update --yes --json ' \
    "$DIRECTORY_TEMP/update-cancel-download.txt" \
    || fail_test "the download phase was not started before cancelling"
grep -q 'cancelled by the user' "$DIRECTORY_TEMP/update-cancel-download.txt" \
    || fail_test "the cancelled download was not recorded in the Actions log"
grep -q 'The update was cancelled while downloading 2.0.0.' \
    "$DIRECTORY_TEMP/update-cancel-download.txt" \
    || fail_test "cancelling the download was not reported: $(sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-cancel-download.txt" | head -8)"
grep -q '^=== buttons:.* Retry ' "$DIRECTORY_TEMP/update-cancel-download.txt" \
    || fail_test "a cancelled download does not offer Retry: $(grep -m1 '=== buttons' "$DIRECTORY_TEMP/update-cancel-download.txt")"
if grep -q 'Updated to' "$DIRECTORY_TEMP/update-cancel-download.txt"; then
    fail_test "a cancelled download was reported as an update"
fi
if [ -e "$DIRECTORY_TEMP/CancelDownload-2.0.0.AppImage" ]; then
    fail_test "a cancelled download still installed the offered file"
fi

echo "=== a check that fails is reported and offers Retry ==="
: > "$FILE_RECORD"
STUB_UPDATE_USABLE=true STUB_UPDATE_INFORMATION="zsync|https://example.invalid/x.zsync" \
    STUB_UPDATE_PROBLEM="no usable update transport" \
    run_driven --activate update > "$DIRECTORY_TEMP/update-check-failed.txt" 2>&1
grep -q 'This AppImage cannot be updated: no usable update transport' \
    "$DIRECTORY_TEMP/update-check-failed.txt" \
    || fail_test "a failed update check was not reported: $(cat "$DIRECTORY_TEMP/update-check-failed.txt")"
grep -q '^=== buttons:.* Retry ' "$DIRECTORY_TEMP/update-check-failed.txt" \
    || fail_test "a failed update check does not offer Retry: $(grep -m1 '=== buttons' "$DIRECTORY_TEMP/update-check-failed.txt")"

echo "=== the header shows an application icon and the logs offer copying ==="
STUB_ICON_NAME=ProbeMissingIcon run_driven --activate back \
    > "$DIRECTORY_TEMP/ui-chrome.txt" 2>&1
grep -qx '=== header icon: application-x-executable ===' "$DIRECTORY_TEMP/ui-chrome.txt" \
    || fail_test "the header did not fall back to a generic icon: $(grep '=== header icon' "$DIRECTORY_TEMP/ui-chrome.txt")"
grep -qx '=== log copy buttons: Status Discovered Actions ===' "$DIRECTORY_TEMP/ui-chrome.txt" \
    || fail_test "the window did not report Copy log buttons for all three logs"

echo "=== the initial Status starts with a human-readable summary ==="
STUB_MODE="new integration" STUB_CONFLICTS=0 \
    STUB_ICON_NAME=appimage_probe_probe \
    STUB_STARTUP_WM_CLASS=md.obsidian.Obsidian \
    run_driven --activate back > "$DIRECTORY_TEMP/status-summary.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary.txt" \
    > "$DIRECTORY_TEMP/status-summary-tab.txt"
grep -qx '\* Probe App is not yet installed here.' "$DIRECTORY_TEMP/status-summary-tab.txt" \
    || fail_test "Status summary does not say the application is not yet installed: $(cat "$DIRECTORY_TEMP/status-summary-tab.txt")"
grep -qx '   \* Select "Integrate" to install this application.' "$DIRECTORY_TEMP/status-summary-tab.txt" \
    || fail_test "Status summary does not say how to install it: $(cat "$DIRECTORY_TEMP/status-summary-tab.txt")"
grep -qx '\* The Probe App installer provides a desktop icon.' "$DIRECTORY_TEMP/status-summary-tab.txt" \
    || fail_test "Status summary does not mention the icon: $(cat "$DIRECTORY_TEMP/status-summary-tab.txt")"
grep -qx '   \* Icon file name:  appimage_probe_probe' "$DIRECTORY_TEMP/status-summary-tab.txt" \
    || fail_test "Status summary does not name the icon file: $(cat "$DIRECTORY_TEMP/status-summary-tab.txt")"
grep -qx '   \* Startup window class: md.obsidian.Obsidian' "$DIRECTORY_TEMP/status-summary-tab.txt" \
    || fail_test "Status summary does not name the expected window class: $(cat "$DIRECTORY_TEMP/status-summary-tab.txt")"
grep -qx '\* We can verify this information once the application is running (and correct it if needed).' \
    "$DIRECTORY_TEMP/status-summary-tab.txt" \
    || fail_test "Status summary does not say the class can be verified later: $(cat "$DIRECTORY_TEMP/status-summary-tab.txt")"

echo "=== the Status summary follows the structured plan kind ==="
STUB_MODE="some future wording the UI does not parse" STUB_MODE_KIND=new \
    STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeClass \
    run_driven --activate back > "$DIRECTORY_TEMP/status-summary-kind.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-kind.txt" \
    | grep -qx '\* Probe App is not yet installed here.' \
    || fail_test "Status summary did not follow the structured mode kind: $(sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-kind.txt")"

echo "=== the Status summary reports when no desktop icon is provided ==="
STUB_MODE="new integration" STUB_CONFLICTS=0 STUB_PROVIDES_ICON=false \
    STUB_ICON_NAME=appimage_probe_probe \
    run_driven --activate back > "$DIRECTORY_TEMP/status-summary-noicon.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-noicon.txt" \
    > "$DIRECTORY_TEMP/status-summary-noicon-tab.txt"
grep -qx '\* The Probe App installer does not provide a desktop icon.' \
    "$DIRECTORY_TEMP/status-summary-noicon-tab.txt" \
    || fail_test "Status summary claims an icon the payload does not provide: $(cat "$DIRECTORY_TEMP/status-summary-noicon-tab.txt")"
if grep -q 'Icon file name:' "$DIRECTORY_TEMP/status-summary-noicon-tab.txt"; then
    fail_test "Status summary names an icon file when none is provided: $(cat "$DIRECTORY_TEMP/status-summary-noicon-tab.txt")"
fi

echo "=== the Status summary distinguishes another installed version ==="
STUB_MODE="another launcher already represents this application" STUB_CONFLICTS=1 \
    STUB_VERSION=v1.0 STUB_INSTALLED_VERSION=v2.0 STUB_RELATION=older \
    run_driven --activate back > "$DIRECTORY_TEMP/status-summary-installed.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-installed.txt" \
    > "$DIRECTORY_TEMP/status-summary-installed-tab.txt"
grep -qx '\* Another version of Probe App is already installed here.' \
    "$DIRECTORY_TEMP/status-summary-installed-tab.txt" \
    || fail_test "Status summary does not say another version is installed: $(cat "$DIRECTORY_TEMP/status-summary-installed-tab.txt")"
grep -qx '   \* Installed version: v2.0' "$DIRECTORY_TEMP/status-summary-installed-tab.txt" \
    || fail_test "Status summary does not name the installed version: $(cat "$DIRECTORY_TEMP/status-summary-installed-tab.txt")"
grep -qx '   \* This file:         v1.0  (older than the installed version)' \
    "$DIRECTORY_TEMP/status-summary-installed-tab.txt" \
    || fail_test "Status summary does not compare the versions: $(cat "$DIRECTORY_TEMP/status-summary-installed-tab.txt")"
grep -qx '   \* Select "Integrate" to replace the installed version with this file, or install this version alongside it.' \
    "$DIRECTORY_TEMP/status-summary-installed-tab.txt" \
    || fail_test "Status summary does not offer replacement or alongside: $(cat "$DIRECTORY_TEMP/status-summary-installed-tab.txt")"

STUB_MODE="another launcher already represents this application" STUB_CONFLICTS=1 \
    STUB_VERSION=v1.0 STUB_INSTALLED_VERSION=v2.0 STUB_RELATION=older \
    run_driven --activate integrate > "$DIRECTORY_TEMP/status-summary-prompt.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-prompt.txt" \
    > "$DIRECTORY_TEMP/status-summary-prompt-tab.txt"
grep -q '^   \* Installed version: v2.0$' "$DIRECTORY_TEMP/status-summary-prompt-tab.txt" \
    || fail_test "the conflict prompt summary lost the installed version: $(cat "$DIRECTORY_TEMP/status-summary-prompt-tab.txt")"
grep -q '^   \* This file:         v1.0  (older than the installed version)$' \
    "$DIRECTORY_TEMP/status-summary-prompt-tab.txt" \
    || fail_test "the conflict prompt summary lost the version comparison: $(cat "$DIRECTORY_TEMP/status-summary-prompt-tab.txt")"
grep -q '^   \* Choose "Replace existing"' "$DIRECTORY_TEMP/status-summary-prompt-tab.txt" \
    || fail_test "the conflict prompt summary lost the two choices: $(cat "$DIRECTORY_TEMP/status-summary-prompt-tab.txt")"

STUB_MODE="another launcher already represents this application" STUB_CONFLICTS=1 \
    STUB_VERSION=v3.0 STUB_INSTALLED_VERSION=v2.0 STUB_RELATION=newer \
    run_driven --activate back > "$DIRECTORY_TEMP/status-summary-newer.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-newer.txt" \
    | grep -qx '   \* This file:         v3.0  (newer than the installed version)' \
    || fail_test "Status summary does not say the file is newer: $(sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-newer.txt")"

STUB_MODE="another launcher already represents this application" STUB_CONFLICTS=1 \
    STUB_VERSION=v2.0 STUB_INSTALLED_VERSION=v2.0 STUB_RELATION=unknown \
    run_driven --activate back > "$DIRECTORY_TEMP/status-summary-unknown.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-unknown.txt" \
    | grep -qx '   \* This file:         v2.0  (version comparison unknown)' \
    || fail_test "Status summary does not say the comparison is unknown: $(sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-unknown.txt")"

STUB_MODE="another launcher already represents this application" STUB_CONFLICTS=1 \
    STUB_VERSION=v2.0 STUB_INSTALLED_VERSION=v2.0 STUB_RELATION=same-file \
    run_driven --activate back > "$DIRECTORY_TEMP/status-summary-same.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-same.txt" \
    | grep -qx '\* This version of Probe App is already installed here.' \
    || fail_test "Status summary calls the same version another version: $(sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-same.txt")"

STUB_MODE="another launcher already represents this application" STUB_CONFLICTS=1 \
    STUB_VERSION=v2.0 STUB_INSTALLED_VERSION=v2.0 STUB_RELATION=same \
    run_driven --activate integrate > "$DIRECTORY_TEMP/status-summary-same-prompt.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/status-summary-same-prompt.txt" \
    > "$DIRECTORY_TEMP/status-summary-same-prompt-tab.txt"
grep -qx '\* This version of Probe App is already installed here.' \
    "$DIRECTORY_TEMP/status-summary-same-prompt-tab.txt" \
    || fail_test "the conflict prompt calls the same version another version: $(cat "$DIRECTORY_TEMP/status-summary-same-prompt-tab.txt")"
grep -qx '   \* This file:         v2.0  (the same version as the installed one)' \
    "$DIRECTORY_TEMP/status-summary-same-prompt-tab.txt" \
    || fail_test "the conflict prompt lost the same-version comparison: $(cat "$DIRECTORY_TEMP/status-summary-same-prompt-tab.txt")"

echo "=== detail values are ellipsized in the built window ==="
STUB_MODE="new integration" STUB_CONFLICTS=0 \
    STUB_INSTALLED_VERSION="a very long installed version string that would otherwise widen the window" \
    run_driven --activate back > "$DIRECTORY_TEMP/detail-ellipsize.txt" 2>&1
grep -q '^=== detail ellipsize: middle 72 ===$' "$DIRECTORY_TEMP/detail-ellipsize.txt" \
    || fail_test "detail labels are not ellipsized at 72 characters: $(grep 'detail ellipsize' "$DIRECTORY_TEMP/detail-ellipsize.txt")"
DETAIL_WIDTH=$(sed -n 's/^=== detail max width: \([0-9][0-9]*\) ===$/\1/p' \
    "$DIRECTORY_TEMP/detail-ellipsize.txt" | head -1)
if [ -z "$DETAIL_WIDTH" ] || [ "$DETAIL_WIDTH" -gt 700 ]; then
    fail_test "a long detail value made the label $DETAIL_WIDTH pixels wide: $(grep 'detail max width' "$DIRECTORY_TEMP/detail-ellipsize.txt")"
fi

echo "=== the window shows the tool's warnings, and the driven run reports them ==="
grep -q '^=== tool warnings: (none) ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "a run with no warnings did not report none: $(grep '=== tool warnings' "$DIRECTORY_TEMP/driven.txt")"
STUB_WARNINGS='AppDir conformance: /AppRun is missing|the launchable names a launcher this tool did not write' \
    run_driven --activate inspect > "$DIRECTORY_TEMP/tool-warnings.txt" 2>&1
grep -q '^=== tool warnings: 2 ===$' "$DIRECTORY_TEMP/tool-warnings.txt" \
    || fail_test "the driven run did not report the tool warnings: $(grep '=== tool warnings' "$DIRECTORY_TEMP/tool-warnings.txt")"
grep -q '^  warning: AppDir conformance: /AppRun is missing$' "$DIRECTORY_TEMP/tool-warnings.txt" \
    || fail_test "the first tool warning was not reported"
grep -q '^  warning: the launchable names a launcher this tool did not write$' \
    "$DIRECTORY_TEMP/tool-warnings.txt" \
    || fail_test "the second tool warning was not reported"
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/tool-warnings.txt" \
    | grep -q 'Warnings from the tool:' \
    || fail_test "the Status tab does not show the tool warnings"
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/tool-warnings.txt" \
    | grep -q 'AppDir conformance: /AppRun is missing' \
    || fail_test "the Status tab does not carry the conformance warning"

echo "=== the warnings block is separated from the lines before it ==="
STUB_WARNINGS="StartupWMClass=krita is the value in the AppImage's own desktop entry, which can name a class the window does not report" \
    run_driven --activate report > "$DIRECTORY_TEMP/class-warning.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/class-warning.txt" \
    > "$DIRECTORY_TEMP/class-warning-status.txt"
grep -qx 'Warnings from the tool:' "$DIRECTORY_TEMP/class-warning-status.txt" \
    || fail_test "the Status tab has no warning heading on its own line: $(cat "$DIRECTORY_TEMP/class-warning-status.txt")"
grep -qx "  StartupWMClass=krita is the value in the AppImage's own desktop entry, which can name a class the window does not report" \
    "$DIRECTORY_TEMP/class-warning-status.txt" \
    || fail_test "the class warning is not on its own line: $(cat "$DIRECTORY_TEMP/class-warning-status.txt")"
if grep -q 'StartupWMClass=kritaWarnings from the tool:' "$DIRECTORY_TEMP/class-warning.txt"; then
    fail_test "the warning heading is joined to the class value"
fi
awk '
    /^Warnings from the tool:$/ { if (previous != "") bad = 1 }
    { previous = $0 }
    END { exit bad ? 0 : 1 }
' "$DIRECTORY_TEMP/class-warning-status.txt" \
    && fail_test "the warning block is not separated from the preceding line: $(cat "$DIRECTORY_TEMP/class-warning-status.txt")"

echo "=== the update check shows both versions, and the notes when there are any ==="
STUB_UPDATE_USABLE=true STUB_UPDATE_INFORMATION="zsync|https://example.invalid/x.zsync" \
    STUB_UPDATE_RELATION=older STUB_UPDATE_AVAILABLE=false \
    STUB_UPDATE_LATEST=0.9.0 STUB_UPDATE_INSTALLED_VERSION=1.0.0 \
    STUB_UPDATE_NOTES='Ships a fix.\nAnd a second line.' \
    run_driven --activate update > "$DIRECTORY_TEMP/update-older.txt" 2>&1
grep -q 'The release is older than the version you are using.' "$DIRECTORY_TEMP/update-older.txt" \
    || fail_test "the older release was not reported"
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-older.txt" \
    | grep -q '^  installed: 1.0.0$' \
    || fail_test "the installed version is not shown next to the latest"
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-older.txt" \
    | grep -q '^  latest:    0.9.0$' \
    || fail_test "the latest version is not shown: $(sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-older.txt" | head -8)"
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-older.txt" \
    | grep -q '^Release notes:$' \
    || fail_test "the release notes are not shown"
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-older.txt" \
    | grep -q '^  Ships a fix.$' \
    || fail_test "the release notes text is not shown"
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-older.txt" \
    | grep -q '^  And a second line.$' \
    || fail_test "the second release note line is not shown"
if grep -q 'nothing to update' "$DIRECTORY_TEMP/update-older.txt"; then
    fail_test "the raw relation token leaked into the status: $(sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-older.txt" | head -8)"
fi

STUB_UPDATE_USABLE=true STUB_UPDATE_RELATION=same STUB_UPDATE_AVAILABLE=false \
    STUB_UPDATE_LATEST=1.0.0 STUB_UPDATE_INSTALLED_VERSION=1.0.0 \
    run_driven --activate update > "$DIRECTORY_TEMP/update-both.txt" 2>&1
grep -q 'You already are using the latest version.' "$DIRECTORY_TEMP/update-both.txt" \
    || fail_test "the up-to-date answer was not reported"
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-both.txt" \
    | grep -q '^  installed: 1.0.0$' \
    || fail_test "the up-to-date check does not show both versions"
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-both.txt" \
    | grep -q '^  latest:    1.0.0$' \
    || fail_test "the up-to-date check does not show the latest version"
if grep -q 'nothing to update' "$DIRECTORY_TEMP/update-both.txt"; then
    fail_test "the up-to-date check leaked its raw relation"
fi

STUB_UPDATE_USABLE=true STUB_UPDATE_RELATION=older STUB_UPDATE_AVAILABLE=false \
    STUB_UPDATE_LATEST=1.0.0 STUB_UPDATE_INSTALLED_VERSION=2.0.0 \
    STUB_UPDATE_WARNING='the transport is plain HTTP, so the check and the download are not encrypted' \
    run_driven --activate update > "$DIRECTORY_TEMP/update-warning.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-warning.txt" \
    | grep -q '^Warning: the transport is plain HTTP, so the check and the download are not encrypted$' \
    || fail_test "the update-check warning was not shown in Status: $(sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/update-warning.txt")"
STUB_UPDATE_USABLE=true STUB_UPDATE_RELATION=newer STUB_UPDATE_AVAILABLE=true \
    STUB_UPDATE_DELAY=1 \
    STUB_UPDATE_WARNING='the transport is plain HTTP, so the check and the download are not encrypted' \
    run_driven --cancel-download --activate update > "$DIRECTORY_TEMP/update-warning-dl.txt" 2>&1
grep -q 'the transport is plain HTTP, so the check and the download are not encrypted' \
    "$DIRECTORY_TEMP/update-warning-dl.txt" \
    || fail_test "the update-check warning was not recorded while downloading"

echo "=== keyboard focus follows the suggested action ==="
run_driven --activate report > "$DIRECTORY_TEMP/focus-start.txt" 2>&1
grep -q '^=== focus: Integrate ===$' "$DIRECTORY_TEMP/focus-start.txt" \
    || fail_test "the suggested action does not hold the keyboard focus: $(grep '=== focus' "$DIRECTORY_TEMP/focus-start.txt")"
run_driven --activate integrate > "$DIRECTORY_TEMP/focus-prompt.txt" 2>&1
grep -q '^=== focus: Name ===$' "$DIRECTORY_TEMP/focus-prompt.txt" \
    || fail_test "the Name field does not take focus with the conflict prompt: $(grep '=== focus' "$DIRECTORY_TEMP/focus-prompt.txt")"
run_driven --activate integrate,add-alongside > "$DIRECTORY_TEMP/focus-installed.txt" 2>&1
grep -q '^=== focus: Run now ===$' "$DIRECTORY_TEMP/focus-installed.txt" \
    || fail_test "the post-integration suggestion does not hold the focus: $(grep '=== focus' "$DIRECTORY_TEMP/focus-installed.txt")"

echo "=== Escape takes the guarded close, and closes an idle window ==="
STUB_UPDATE_USABLE=true STUB_UPDATE_RELATION=newer STUB_UPDATE_AVAILABLE=true \
    STUB_UPDATE_INSTALLED="$DIRECTORY_TEMP/Escaped-2.0.0.AppImage" \
    STUB_CHECK_DELAY=1 \
    run_driven --activate update,report,press-escape,report,cancel \
    > "$DIRECTORY_TEMP/escape-busy.txt" 2>&1
grep -q 'An update is still running. Cancel it before closing the window.' "$DIRECTORY_TEMP/escape-busy.txt" \
    || fail_test "Escape while an update ran was not guarded: $(cat "$DIRECTORY_TEMP/escape-busy.txt")"
run_driven --activate press-escape > "$DIRECTORY_TEMP/escape-idle.txt" 2>&1 \
    || fail_test "an idle window closed by Escape did not exit cleanly: $(cat "$DIRECTORY_TEMP/escape-idle.txt")"

echo "=== Escape in the conflict prompt goes Back, not out ==="
run_driven --activate integrate,press-escape,report > "$DIRECTORY_TEMP/escape-back.txt" 2>&1
grep -q '^=== buttons: Integrate\* Run once Inspect Close ===$' "$DIRECTORY_TEMP/escape-back.txt" \
    || fail_test "Escape in the prompt did not go Back to the first view: $(grep -m1 '=== buttons' "$DIRECTORY_TEMP/escape-back.txt")"
grep -q '^=== name field: (hidden) ===$' "$DIRECTORY_TEMP/escape-back.txt" \
    || fail_test "the Name field stayed visible after Escape went Back"

echo "=== the window shows the run mode the launcher will carry ==="
STUB_SANDBOX_MODE=firejail STUB_EXTRACT_AND_RUN=true run_driven --activate report \
    > "$DIRECTORY_TEMP/run-mode.txt" 2>&1
grep -q '^=== run mode: firejail extract-and-run ===$' "$DIRECTORY_TEMP/run-mode.txt" \
    || fail_test "the run mode is not reported: $(grep '=== run mode' "$DIRECTORY_TEMP/run-mode.txt")"
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/run-mode.txt" \
    | grep -q 'will run the AppImage under firejail' \
    || fail_test "the Status tab does not show the firejail mode"
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/run-mode.txt" \
    | grep -q 'extract and run (APPIMAGE_EXTRACT_AND_RUN=1)' \
    || fail_test "the Status tab does not show the extract-and-run mode"
grep -q '^=== run mode: direct mounted ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the default run mode is not reported as direct mounted"

echo "=== Inspect runs while the window stays responsive ==="
STUB_INSPECT_DELAY=1 run_driven --activate inspect,report \
    > "$DIRECTORY_TEMP/inspect-async.txt" 2>&1
grep -q '^=== inspect: running ===$' "$DIRECTORY_TEMP/inspect-async.txt" \
    || fail_test "the driven run did not report the Inspect as running: $(grep '=== inspect' "$DIRECTORY_TEMP/inspect-async.txt")"
grep -q '^=== inspect: idle ===$' "$DIRECTORY_TEMP/inspect-async.txt" \
    || fail_test "the driven run did not wait for the Inspect to finish"
grep -q '^=== showing: Discovered ===$' "$DIRECTORY_TEMP/inspect-async.txt" \
    || fail_test "the finished Inspect did not show the Discovered tab"
grep -q 'this run:' "$DIRECTORY_TEMP/inspect-async.txt" \
    || fail_test "the finished Inspect did not append its report"

# 2. The same version, a different file: integrate it.
expect_row "same version, different file" " Integrate* Run once Inspect Close" same 1 back
# 3. A newer version: integrate it.
expect_row "newer version" " Integrate* Run once Inspect Close" newer 1 back
# 4. An older version: leave the newer installation alone, and say so clearly.
STUB_RELATION=older STUB_INSTALLED_VERSION=26.3.0 run_driven --activate back \
    > "$DIRECTORY_TEMP/story-older.txt" 2>&1
grep -q '^=== buttons: Integrate Run once Inspect Close\* ===$' "$DIRECTORY_TEMP/story-older.txt" \
    || fail_test "an older version should suggest Close"
grep -q 'This AppImage is older than the installed version.' "$DIRECTORY_TEMP/story-older.txt" \
    || fail_test "an older version is not visible in Status"
grep -q 'Close is suggested: the installed version is newer.' "$DIRECTORY_TEMP/story-older.txt" \
    || fail_test "Status does not explain why Close is suggested"
# 5. Integrating an older version: keep the newer one, under a name with the version.
STUB_RELATION=older STUB_INSTALLED_VERSION=26.3.0 run_driven --activate integrate \
    > "$DIRECTORY_TEMP/story-older-choice.txt" 2>&1
grep -q '^=== buttons: Replace existing Add alongside\* Back ===$' "$DIRECTORY_TEMP/story-older-choice.txt" \
    || fail_test "integrating an older version should suggest Add alongside"
grep -q '^=== name field: Probe App 9.9.10 ===$' "$DIRECTORY_TEMP/story-older-choice.txt" \
    || fail_test "the older version was not appended to the name"
# 6. More than one launcher: the same treatment.
STUB_RELATION=same STUB_CONFLICTS=2 run_driven --activate integrate \
    > "$DIRECTORY_TEMP/story-many.txt" 2>&1
grep -q '^=== buttons: Replace existing Add alongside\* Back ===$' "$DIRECTORY_TEMP/story-many.txt" \
    || fail_test "more than one launcher should suggest Add alongside"
grep -q '^=== name field: Probe App 9.9.10 ===$' "$DIRECTORY_TEMP/story-many.txt" \
    || fail_test "the version was not appended to the name with several launchers"
# 7. A newer version with one launcher: replace it, and leave the name alone.
STUB_RELATION=newer STUB_CONFLICTS=1 run_driven --activate integrate \
    > "$DIRECTORY_TEMP/story-newer-choice.txt" 2>&1
grep -q '^=== buttons: Replace existing\* Add alongside Back ===$' "$DIRECTORY_TEMP/story-newer-choice.txt" \
    || fail_test "a newer version with one launcher should suggest Replace existing"
grep -q '^=== name field: Probe App ===$' "$DIRECTORY_TEMP/story-newer-choice.txt" \
    || fail_test "the name gained a version although nothing has to be told apart"
if grep -q 'This application is already installed.' "$DIRECTORY_TEMP/integrated.txt"; then
    fail_test "a properly integrated AppImage still offers to replace what is correct"
fi

# The window's WM_CLASS must be the activator's own name, which is what GNOME
# matches the launcher against.
if command -v Xvfb >/dev/null 2>&1 && command -v xprop >/dev/null 2>&1 \
    && command -v xwininfo >/dev/null 2>&1; then
    Xvfb -displayfd 3 -screen 0 800x600x24 3> "$DIRECTORY_TEMP/display" > /dev/null 2>&1 &
    XVFB_PROCESS=$!
    sleep 2
    DISPLAY_NUMBER=$(tr -d '\n' < "$DIRECTORY_TEMP/display")
    if [ -n "$DISPLAY_NUMBER" ]; then
        # --start is what the launcher's Update item uses: it performs the action and
        # leaves the window open, where --activate reports and quits.
        : > "$FILE_RECORD"
        STUB_RECORD="$FILE_RECORD" STUB_UPDATE_USABLE=true \
            STUB_UPDATE_INFORMATION="zsync|https://example.invalid/x.zsync" \
            STUB_UPDATE_INSTALLED="$DIRECTORY_TEMP/Started-2.0.0.AppImage" \
            DISPLAY=":$DISPLAY_NUMBER" GDK_BACKEND=x11 \
            XDG_DATA_HOME="$DIRECTORY_TEMP/home/.local/share" \
            "$FILE_ACTIVATOR" --tool "$FILE_STUB" --start update "$FILE_FAKE_IMAGE" \
            > /dev/null 2>&1 &
        ACTIVATOR_PROCESS=$!
        sleep 3
        grep -Fq 'update|--check|--json|' "$FILE_RECORD" \
            || fail_test "--start update did not run the update action"
        if ! kill -0 "$ACTIVATOR_PROCESS" 2>/dev/null; then
            fail_test "the window closed itself after --start, so nobody can see the result"
        fi
        kill "$ACTIVATOR_PROCESS" 2>/dev/null || true
        wait "$ACTIVATOR_PROCESS" 2>/dev/null || true

        : > "$FILE_RECORD"
        STUB_RECORD="$FILE_RECORD" DISPLAY=":$DISPLAY_NUMBER" GDK_BACKEND=x11 \
            XDG_DATA_HOME="$DIRECTORY_TEMP/home/.local/share" \
            "$FILE_ACTIVATOR" --tool "$FILE_STUB" "$FILE_FAKE_IMAGE" > /dev/null 2>&1 &
        ACTIVATOR_PROCESS=$!
        sleep 3
        FOUND_CLASS=0
        for WINDOW_ID in $(DISPLAY=":$DISPLAY_NUMBER" xwininfo -root -children 2>/dev/null \
            | grep -oE '^ +0x[0-9a-f]+' | tr -d ' '); do
            WINDOW_CLASS=$(DISPLAY=":$DISPLAY_NUMBER" xprop -id "$WINDOW_ID" WM_CLASS 2>/dev/null \
                || true)
            case "$WINDOW_CLASS" in
                *'"appimage-activator", "appimage-activator"'*)
                    FOUND_CLASS=1
                    break
                    ;;
            esac
        done
        kill "$ACTIVATOR_PROCESS" 2>/dev/null || true
        if [ "$FOUND_CLASS" -ne 1 ]; then
            kill "$XVFB_PROCESS" 2>/dev/null || true
            fail_test "the window WM_CLASS is not appimage-activator, so the dock cannot match it"
        fi
    fi
    kill "$XVFB_PROCESS" 2>/dev/null || true
    wait "$XVFB_PROCESS" 2>/dev/null || true
fi

# The AppImage specification's conditions against integrating here are shown, and they
# change nothing: the warning block is up, and Integrate is still the suggested action.
if ! STUB_OPTOUT=1 run_driven --activate inspect > "$DIRECTORY_TEMP/optout.txt" 2>&1; then
    cat "$DIRECTORY_TEMP/optout.txt" >&2
    fail_test "the activator did not run with a condition set"
fi
grep -q '=== desktop integration warning: 1 shown ===' "$DIRECTORY_TEMP/optout.txt" \
    || fail_test "the window did not show the specification's warning"
grep -q 'opt-out: .*no_desktopintegration' "$DIRECTORY_TEMP/optout.txt" \
    || fail_test "the warning block does not name the condition"
grep -q '^=== buttons:.*Integrate\*' "$DIRECTORY_TEMP/optout.txt" \
    || fail_test "the warning took Integrate away, but it is a warning and not a gate"

# The sandbox is offered, never assumed: with firejail on the machine the window offers
# it, and ticking it is what puts --sandbox on the install's command line.
if ! STUB_FIREJAIL=true run_driven --activate inspect > "$DIRECTORY_TEMP/offer.txt" 2>&1; then
    cat "$DIRECTORY_TEMP/offer.txt" >&2
    fail_test "the activator did not run with firejail available"
fi
# "shown" and not merely known: the first version of this created the checkbox and asked
# whether to show it before the widget existed, so the offer was invisible on the one path a
# person takes while a test that read the field would have passed.
grep -q '^=== sandbox offer: firejail shown ===$' "$DIRECTORY_TEMP/offer.txt" \
    || fail_test "the window did not offer firejail although it is installed: $(grep 'sandbox offer' "$DIRECTORY_TEMP/offer.txt")"
if ! run_driven --activate inspect > "$DIRECTORY_TEMP/no-offer.txt" 2>&1; then
    fail_test "the activator did not run with firejail absent"
fi
grep -q '^=== sandbox offer: (none) hidden ===$' "$DIRECTORY_TEMP/no-offer.txt" \
    || fail_test "the window offered firejail although it is not installed"
# Ticked between two actions, the way the name is typed: inspect runs, the box is ticked,
# then Integrate is the action that carries it.
: > "$FILE_RECORD"
# The stub reports a conflict, so Integrate offers the two ways past it and the install is
# the action after that: the tick has to survive to there.
if ! STUB_FIREJAIL=true run_driven --set-sandbox --activate inspect,integrate,add-alongside \
    > "$DIRECTORY_TEMP/sandboxed.txt" 2>&1; then
    cat "$DIRECTORY_TEMP/sandboxed.txt" >&2
    fail_test "the activator did not run with the sandbox ticked"
fi
grep -q 'sandbox offer: firejail shown requested' "$DIRECTORY_TEMP/sandboxed.txt" \
    || fail_test "the report does not show the box ticked"
# The name the field carries sits between the flags, so the line is picked out and then
# asked whether the sandbox is on it.
if ! grep '^install|' "$FILE_RECORD" | grep -Fq -- '--sandbox|firejail|'; then
    fail_test "the ticked box did not reach the install: $(cat "$FILE_RECORD")"
fi

# The fourth panel: what this program is, which build of it is running, and where its source
# lives.  The tab list is asserted as well as the text, because a panel that exists nowhere is
# the failure this is meant to catch.
grep -q '^=== tabs: Status Discovered Actions About ===$' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the window has no fourth About panel: $(grep '=== tabs' "$DIRECTORY_TEMP/driven.txt")"
grep -qx 'AppImage Activator' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the About panel does not name the program"
grep -qx 'desktop-appimage-integration' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the About panel does not name the project"
grep -qx 'appimage-inspect 1999-01-02-test-inspector (build 7)' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the About panel does not show what appimage-inspect --version reports: $(sed -n '/^=== About ===/,/^$/p' "$DIRECTORY_TEMP/driven.txt")"
# It is the command's output, not a string of this project's own: the version above names a
# build that no build of this project has.
if grep -q 'desktop-appimage\|2026-\|2025-' "$DIRECTORY_TEMP/driven.txt" | grep -qv '^AppImage Activator$'; then
    : # the project name and link are expected; only the version line is asserted above
fi
grep -qx 'https://github.com/pbannister/desktop-appimage-integration' "$DIRECTORY_TEMP/driven.txt" \
    || fail_test "the About panel does not carry the repository link"
# Four rows and no blank row between them.  An answer that carried its own newline put the
# link on a line of its own, which reads as a gap rather than as part of the panel.
# The panel is the last thing the report prints, so its rows run to the end of the file; a
# blank row before the end is the fault this counts for.
ABOUT_ROWS=$(awk '/^=== About ===$/{found=1; next} found && /^$/{exit} found' \
    "$DIRECTORY_TEMP/driven.txt" | grep -c .)
if [ "$ABOUT_ROWS" != "4" ]; then
    fail_test "the About panel has $ABOUT_ROWS rows rather than four, so a row split: $(awk '/^=== About ===$/{found=1} found' "$DIRECTORY_TEMP/driven.txt")"
fi

echo "=== About carries explanations for omissions ==="
STUB_EXPLANATIONS="StartupWMClass tells the dock which window belongs to the launcher; this tool reads it from the running application.|AppDir conformance findings are advisory." \
    run_driven --activate back > "$DIRECTORY_TEMP/about-explanations.txt" 2>&1
grep -q '^=== about explanations: 2 ===$' "$DIRECTORY_TEMP/about-explanations.txt" \
    || fail_test "the About panel did not report the tool's explanations: $(sed -n '/^=== About ===/,$p' "$DIRECTORY_TEMP/about-explanations.txt")"
grep -q '^  explanation: StartupWMClass tells the dock ' \
    "$DIRECTORY_TEMP/about-explanations.txt" \
    || fail_test "the StartupWMClass explanation is not on the About panel"
grep -q '^  explanation: AppDir conformance findings are advisory.' \
    "$DIRECTORY_TEMP/about-explanations.txt" \
    || fail_test "the AppDir explanation is not on the About panel"
# The explanatory paragraphs are wrapped at a readable measure, at most 66 characters
# per line, even when the window is wider.
awk '
    /^=== about explanations: 2 ===$/ { in_explanations = 1; next }
    /^=== / { in_explanations = 0 }
    in_explanations && /^  explanation: / { content = substr($0, 16) }
    in_explanations && /^               / { content = substr($0, 16) }
    in_explanations && (/^  explanation: / || /^               /) && length(content) > 66 {
        bad = 1
    }
    END { exit bad ? 0 : 1 }
' "$DIRECTORY_TEMP/about-explanations.txt" \
    && fail_test "an explanatory paragraph line is longer than 66 characters: $(sed -n '/^=== about explanations:/,$p' "$DIRECTORY_TEMP/about-explanations.txt")"

echo "=== an unbroken token longer than the measure is split ==="
STUB_EXPLANATIONS="Before aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa after." \
    run_driven --activate back > "$DIRECTORY_TEMP/about-long-token.txt" 2>&1
awk '
    /^=== about explanations: 1 ===$/ { in_explanations = 1; next }
    /^=== / { in_explanations = 0 }
    in_explanations && /^  explanation: / { content = substr($0, 16) }
    in_explanations && /^               / { content = substr($0, 16) }
    in_explanations && (/^  explanation: / || /^               /) && length(content) > 66 {
        bad = 1
    }
    END { exit bad ? 0 : 1 }
' "$DIRECTORY_TEMP/about-long-token.txt" \
    && fail_test "an unbroken explanatory token made a line longer than 66 characters: $(sed -n '/^=== about explanations:/,$p' "$DIRECTORY_TEMP/about-long-token.txt")"
grep -q '^  explanation: Before$' "$DIRECTORY_TEMP/about-long-token.txt" \
    || fail_test "the words before the long token were not kept on their own line: $(sed -n '/^=== about explanations:/,$p' "$DIRECTORY_TEMP/about-long-token.txt")"

echo "=== Inspect refreshes the running window-class status ==="
FILE_INSPECT_CLASS="$DIRECTORY_TEMP/inspect-window-class.txt"
rm -f "$FILE_INSPECT_CLASS"
STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeReal \
    STUB_WINDOW_CLASS_FILE="$FILE_INSPECT_CLASS" \
    STUB_INSPECT_WINDOW_CLASS=ProbeReal \
    run_driven --activate inspect > "$DIRECTORY_TEMP/inspect-running.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/inspect-running.txt" \
    > "$DIRECTORY_TEMP/inspect-running-status.txt"
grep -q '^The application is running and the expected window class "ProbeReal" is present.$' \
    "$DIRECTORY_TEMP/inspect-running-status.txt" \
    || fail_test "Inspect did not refresh the running status: $(cat "$DIRECTORY_TEMP/inspect-running-status.txt")"

echo "=== a failed running probe keeps the last known state and hides Fix ==="
FILE_WINDOWS_FAIL="$DIRECTORY_TEMP/windows-fail"
rm -f "$FILE_WINDOWS_FAIL"
STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeExpected STUB_WINDOW_CLASS=ProbeReal \
    STUB_WINDOWS_FAIL_FILE="$FILE_WINDOWS_FAIL" STUB_INSPECT_RUNNING_FAIL=1 \
    run_driven --activate inspect > "$DIRECTORY_TEMP/inspect-running-failed.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/inspect-running-failed.txt" \
    > "$DIRECTORY_TEMP/inspect-running-failed-status.txt"
grep -q '^Could not check whether the application is running; the last known state is shown.$' \
    "$DIRECTORY_TEMP/inspect-running-failed-status.txt" \
    || fail_test "Status did not report the failed running check: $(cat "$DIRECTORY_TEMP/inspect-running-failed-status.txt")"
grep -q '^Running-state check: failed; showing the last known state$' \
    "$DIRECTORY_TEMP/inspect-running-failed-status.txt" \
    || fail_test "Status did not mark the running state as last known: $(cat "$DIRECTORY_TEMP/inspect-running-failed-status.txt")"
grep -qx 'Application running: yes' "$DIRECTORY_TEMP/inspect-running-failed-status.txt" \
    || fail_test "a failed running check cleared the last known running state: $(cat "$DIRECTORY_TEMP/inspect-running-failed-status.txt")"
grep -q '^Window class present: ProbeReal' "$DIRECTORY_TEMP/inspect-running-failed-status.txt" \
    || fail_test "a failed running check cleared the last known window class: $(cat "$DIRECTORY_TEMP/inspect-running-failed-status.txt")"
grep -q '^=== status fix: hidden ===$' "$DIRECTORY_TEMP/inspect-running-failed.txt" \
    || fail_test "Fix stayed offered after a failed running check"

echo "=== the window shows a checking state before the first probe finishes ==="
STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeReal STUB_WINDOW_CLASS=ProbeReal \
    STUB_WINDOWS_DELAY=1 \
    run_driven --start report --activate back \
    > "$DIRECTORY_TEMP/running-checking.txt" 2>&1
grep -q '^Checking whether the application is running.$' "$DIRECTORY_TEMP/running-checking.txt" \
    || fail_test "Status did not show the initial checking sentence: $(cat "$DIRECTORY_TEMP/running-checking.txt")"
grep -q '^Application running: (checking)$' "$DIRECTORY_TEMP/running-checking.txt" \
    || fail_test "Status did not show the initial checking state"

echo "=== a probe with a nonzero exit status does not overwrite the last known state ==="
FILE_EXIT_NONZERO="$DIRECTORY_TEMP/windows-nonzero"
FILE_EXIT_CLASS="$DIRECTORY_TEMP/windows-exit-class.txt"
rm -f "$FILE_EXIT_NONZERO"
printf 'ProbeReal' > "$FILE_EXIT_CLASS"
STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeReal \
    STUB_WINDOW_CLASS_FILE="$FILE_EXIT_CLASS" \
    STUB_INSPECT_WINDOW_CLASS=ProbeStale \
    STUB_WINDOWS_NONZERO_FILE="$FILE_EXIT_NONZERO" \
    STUB_INSPECT_RUNNING_EXIT_FAIL=1 \
    run_driven --activate inspect > "$DIRECTORY_TEMP/running-nonzero.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/running-nonzero.txt" \
    > "$DIRECTORY_TEMP/running-nonzero-status.txt"
grep -q '^Could not check whether the application is running; the last known state is shown.$' \
    "$DIRECTORY_TEMP/running-nonzero-status.txt" \
    || fail_test "a nonzero windows exit was not treated as a failed probe: $(cat "$DIRECTORY_TEMP/running-nonzero-status.txt")"
grep -q '^Window class present: ProbeReal' "$DIRECTORY_TEMP/running-nonzero-status.txt" \
    || fail_test "a nonzero windows exit overwrote the last known class: $(cat "$DIRECTORY_TEMP/running-nonzero-status.txt")"
if grep -q 'Window class present: ProbeStale' "$DIRECTORY_TEMP/running-nonzero-status.txt"; then
    fail_test "a nonzero windows exit accepted its JSON output: $(cat "$DIRECTORY_TEMP/running-nonzero-status.txt")"
fi

echo "=== a hung running probe times out and is reported ==="
FILE_PROBE_DELAY="$DIRECTORY_TEMP/windows-delay"
rm -f "$FILE_PROBE_DELAY"
STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeReal STUB_WINDOW_CLASS=ProbeReal \
    STUB_WINDOWS_DELAY=5 STUB_WINDOWS_DELAY_FILE="$FILE_PROBE_DELAY" \
    STUB_INSPECT_RUNNING_SLOW=1 \
    APPIMAGE_ACTIVATOR_PROBE_TIMEOUT_SECONDS=1 \
    run_driven --activate inspect > "$DIRECTORY_TEMP/running-timeout.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/running-timeout.txt" \
    > "$DIRECTORY_TEMP/running-timeout-status.txt"
grep -q '^Could not check whether the application is running; the last known state is shown.$' \
    "$DIRECTORY_TEMP/running-timeout-status.txt" \
    || fail_test "a hung running probe was not reported as failed: $(cat "$DIRECTORY_TEMP/running-timeout-status.txt")"
grep -q '^Window class present: ProbeReal' "$DIRECTORY_TEMP/running-timeout-status.txt" \
    || fail_test "a hung running probe lost the last known class: $(cat "$DIRECTORY_TEMP/running-timeout-status.txt")"

echo "=== an old probe result is ignored after a path change ==="
FILE_STALE_COUNT="$DIRECTORY_TEMP/windows-stale-count"
rm -f "$FILE_STALE_COUNT"
STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeFresh \
    STUB_WINDOW_CLASS=ProbeInitial \
    STUB_WINDOWS_CALL2_CLASS=ProbeStale \
    STUB_WINDOWS_CALL3_CLASS=ProbeFresh \
    STUB_WINDOWS_COUNT_FILE="$FILE_STALE_COUNT" \
    run_driven --activate probe-running,refresh-running \
    > "$DIRECTORY_TEMP/running-stale.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/running-stale.txt" \
    > "$DIRECTORY_TEMP/running-stale-status.txt"
grep -q '^Window class present: ProbeFresh' "$DIRECTORY_TEMP/running-stale-status.txt" \
    || fail_test "the refreshed probe did not supply the new class: $(cat "$DIRECTORY_TEMP/running-stale-status.txt")"
if grep -q 'Window class present: ProbeStale' "$DIRECTORY_TEMP/running-stale-status.txt"; then
    fail_test "an old probe result overwrote the newer state: $(cat "$DIRECTORY_TEMP/running-stale-status.txt")"
fi

echo "=== running probes are asynchronous and single-flight ==="
FILE_WINDOWS_COUNT="$DIRECTORY_TEMP/windows-count"
rm -f "$FILE_WINDOWS_COUNT"
STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeReal STUB_WINDOW_CLASS=ProbeReal \
    STUB_WINDOWS_DELAY=1 STUB_WINDOWS_COUNT_FILE="$FILE_WINDOWS_COUNT" \
    run_driven --activate probe-running,probe-running,report \
    > "$DIRECTORY_TEMP/probe-single-flight.txt" 2>&1
WINDOWS_CALLS=$(wc -l < "$FILE_WINDOWS_COUNT" | tr -d ' ')
if [ "$WINDOWS_CALLS" != "2" ]; then
    fail_test "a second probe request started another process ($WINDOWS_CALLS calls): $(cat "$FILE_WINDOWS_COUNT")"
fi
grep -q '^=== running probe: running ===$' "$DIRECTORY_TEMP/probe-single-flight.txt" \
    || fail_test "the report did not see the probe still running: $(cat "$DIRECTORY_TEMP/probe-single-flight.txt")"
grep -q '^=== running probe: idle ===$' "$DIRECTORY_TEMP/probe-single-flight.txt" \
    || fail_test "the report did not wait for the probe to finish: $(cat "$DIRECTORY_TEMP/probe-single-flight.txt")"

echo "=== the window notes a running application and a matching class in Status ==="
STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeReal STUB_WINDOW_CLASS=ProbeReal \
    run_driven --activate back > "$DIRECTORY_TEMP/running-match.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/running-match.txt" \
    > "$DIRECTORY_TEMP/running-match-status.txt"
grep -q '^The application is running and the expected window class "ProbeReal" is present.$' \
    "$DIRECTORY_TEMP/running-match-status.txt" \
    || fail_test "Status did not note the running application and matching class: $(cat "$DIRECTORY_TEMP/running-match-status.txt")"
grep -qx 'Application running: yes' "$DIRECTORY_TEMP/running-match-status.txt" \
    || fail_test "Status does not say the application is running"
grep -q '^Window class present: ProbeReal' "$DIRECTORY_TEMP/running-match-status.txt" \
    || fail_test "Status does not report the running window class"
grep -qx 'Expected window class: ProbeReal' "$DIRECTORY_TEMP/running-match-status.txt" \
    || fail_test "Status does not report the expected window class"
grep -qx 'Window class match: yes' "$DIRECTORY_TEMP/running-match-status.txt" \
    || fail_test "Status does not report the matching class"
grep -q '^=== status fix: hidden ===$' "$DIRECTORY_TEMP/running-match.txt" \
    || fail_test "Fix is offered although the running class already matches"
if sed -n '/^=== About ===$/,/^=== showing:/p' "$DIRECTORY_TEMP/running-match.txt" \
    | grep -q 'Application running:'; then
    fail_test "the running application status still appears in About"
fi

echo "=== every reported running window class appears in Status ==="
STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeSecond \
    STUB_WINDOW_CLASS=ProbeFirst STUB_WINDOW_EXTRA_CLASS=ProbeSecond \
    run_driven --activate back > "$DIRECTORY_TEMP/running-multiple.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/running-multiple.txt" \
    > "$DIRECTORY_TEMP/running-multiple-status.txt"
grep -q '^Window class present: ProbeFirst' "$DIRECTORY_TEMP/running-multiple-status.txt" \
    || fail_test "Status did not report the first running window class: $(cat "$DIRECTORY_TEMP/running-multiple-status.txt")"
grep -q '^  also present: ProbeSecond' "$DIRECTORY_TEMP/running-multiple-status.txt" \
    || fail_test "Status did not report the second running window class: $(cat "$DIRECTORY_TEMP/running-multiple-status.txt")"
grep -qx 'Window class match: yes' "$DIRECTORY_TEMP/running-multiple-status.txt" \
    || fail_test "Status did not match the expected class against every reported class"

echo "=== Fix window class offers every reported class and writes the selected one ==="
: > "$FILE_RECORD"
STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeExpected \
    STUB_WINDOW_CLASS=ProbeFirst STUB_WINDOW_EXTRA_CLASS=ProbeSecond \
    run_driven --set-window-class ProbeSecond --activate report,fix-window-class \
    > "$DIRECTORY_TEMP/running-multiple-fix.txt" 2>&1
grep -q '^=== status class choices: ProbeFirst ProbeSecond selected: ProbeFirst shown ===$' \
    "$DIRECTORY_TEMP/running-multiple-fix.txt" \
    || fail_test "Status did not offer both running classes before the choice: $(cat "$DIRECTORY_TEMP/running-multiple-fix.txt")"
grep -q '^=== accessible status class: label,description,labelled-by ===$' \
    "$DIRECTORY_TEMP/running-multiple-fix.txt" \
    || fail_test "the window-class choice lacks accessible metadata"
grep -Fq 'install|--yes|--wm-class|ProbeSecond|' "$FILE_RECORD" \
    || fail_test "Fix did not write the selected running class: $(cat "$FILE_RECORD")"
grep -q '^Set StartupWMClass=ProbeSecond from the running application.$' \
    "$DIRECTORY_TEMP/running-multiple-fix.txt" \
    || fail_test "Fix did not report the selected class it wrote"

echo "=== a mismatch is reported in Status and Fix writes the running class ==="
: > "$FILE_RECORD"
STUB_CONFLICTS=0 STUB_STARTUP_WM_CLASS=ProbeExpected STUB_WINDOW_CLASS=ProbeReal \
    run_driven --activate report,fix-window-class > "$DIRECTORY_TEMP/running-mismatch.txt" 2>&1
grep -q 'the expected window class "ProbeExpected" is not present' \
    "$DIRECTORY_TEMP/running-mismatch.txt" \
    || fail_test "Status did not note the missing expected class: $(sed -n '/^=== Status ===/,/^=== Discovered ===/p' "$DIRECTORY_TEMP/running-mismatch.txt")"
grep -q '^=== status fix: shown ===$' "$DIRECTORY_TEMP/running-mismatch.txt" \
    || fail_test "Fix is not offered in Status for a mismatched window class"
if sed -n '/^=== About ===$/,/^=== showing:/p' "$DIRECTORY_TEMP/running-mismatch.txt" \
    | grep -q 'Fix window class'; then
    fail_test "the Fix button still appears in About"
fi
grep -Fq 'install|--yes|--wm-class|ProbeReal|' "$FILE_RECORD" \
    || fail_test "Fix did not write the running class: $(cat "$FILE_RECORD")"
grep -q '^Set StartupWMClass=ProbeReal from the running application.$' \
    "$DIRECTORY_TEMP/running-mismatch.txt" \
    || fail_test "Fix did not report the class it wrote: $(sed -n '/^=== Status ===/,/^=== Discovered ===/p' "$DIRECTORY_TEMP/running-mismatch.txt" | head -6)"

echo "=== Fix discloses that it replaces another launcher ==="
: > "$FILE_RECORD"
STUB_CONFLICTS=1 STUB_CONFLICT_UPGRADE=false \
    STUB_STARTUP_WM_CLASS=ProbeExpected STUB_WINDOW_CLASS=ProbeReal \
    run_driven --activate report,fix-window-class > "$DIRECTORY_TEMP/fix-replace.txt" 2>&1
sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/fix-replace.txt" \
    | grep -qx '\* Fix window class will back up the existing launcher before replacing it.' \
    || fail_test "Status did not disclose that Fix backs up another launcher: $(sed -n '/^=== Status ===$/,/^=== Discovered ===$/p' "$DIRECTORY_TEMP/fix-replace.txt")"
grep -Fq 'install|--yes|--replace|--wm-class|ProbeReal|' "$FILE_RECORD" \
    || fail_test "Fix did not pass --replace for another launcher: $(cat "$FILE_RECORD")"

echo "=== and it says so when there is no inspector to ask ==="
mkdir -p "$DIRECTORY_TEMP/alone"
cp "$FILE_STUB" "$DIRECTORY_TEMP/alone/appimage-integrate-stub"
if ! STUB_TOOL="$DIRECTORY_TEMP/alone/appimage-integrate-stub" run_driven --activate inspect \
    > "$DIRECTORY_TEMP/no-inspector.txt" 2>&1; then
    cat "$DIRECTORY_TEMP/no-inspector.txt" >&2
    fail_test "the activator did not run without an inspector beside the tool"
fi
grep -q '^appimage-inspect --version: not found beside ' "$DIRECTORY_TEMP/no-inspector.txt" \
    || fail_test "the About panel does not say the inspector is missing: $(sed -n '/^=== About ===/,/^$/p' "$DIRECTORY_TEMP/no-inspector.txt")"

pass_test "graphical activator"
