#!/bin/sh
#
# Tool-gated test: `update` downloads the offered AppImage under its own name, points the
# launcher and the record at it, and keeps the file it replaced.
#
# Prerequisites: mksquashfs, objcopy and od for the synthetic AppImages, and python3 for
# a local HTTP server on 127.0.0.1.  No outside network is used.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1 \
    || ! command -v objcopy >/dev/null 2>&1; then
    echo "SKIP: mksquashfs, od or objcopy is not available (tool-gated)"
    pass_test "update apply (no mksquashfs or objcopy)"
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
    pass_test "update apply (no host ELF)"
    exit 0
fi

if ! command -v python3 >/dev/null 2>&1; then
    echo "SKIP: python3 is not available, so no local HTTP server"
    pass_test "update apply (no python3)"
    exit 0
fi

build_program

DIRECTORY_TEMP=$(test_output_directory)
PID_SERVER=
cleanup() {
    code_scratch=$?
    if [ -n "$PID_SERVER" ]; then
        kill "$PID_SERVER" 2>/dev/null || true
    fi
    [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"
}
trap cleanup EXIT

PORT=8081
BASE_URL="http://127.0.0.1:$PORT"

# One payload builder: the application, its version and a marker are what differ.
make_payload() { # <directory> <version> <stem> <name> <marker>
    mkdir -p "$1/usr/share/icons/hicolor/48x48/apps"
    printf 'png-%s' "$5" > "$1/usr/share/icons/hicolor/48x48/apps/$3.png"
    printf 'diricon-%s' "$5" > "$1/.DirIcon"
    cat > "$1/org.example.$3.desktop" <<ENTRY
[Desktop Entry]
Type=Application
Name=$4
Exec=$3 %U
Icon=$3
Categories=Utility;
X-AppImage-Version=$2
ENTRY
}

make_payload "$DIRECTORY_TEMP/old" 1.0.0 Probe "Probe App" old
make_payload "$DIRECTORY_TEMP/new" 2.0.0 Probe "Probe App" new-and-longer
# The other applications are different ones, so their launchers cannot be mistaken for
# competitors of the first.
make_payload "$DIRECTORY_TEMP/second" 1.0.0 Second "Second App" second
make_payload "$DIRECTORY_TEMP/second-new" 2.0.0 Second "Second App" second-new-and-longer
make_payload "$DIRECTORY_TEMP/local" 1.0.0 Local "Local App" local
make_payload "$DIRECTORY_TEMP/local-new" 2.0.0 Local "Local App" local-new-and-longer
make_payload "$DIRECTORY_TEMP/local-broken" 1.0.0 LocalBroken "Local Broken App" local-broken
make_payload "$DIRECTORY_TEMP/delta" 1.0.0 Delta "Delta App" delta-old
make_payload "$DIRECTORY_TEMP/delta-new" 2.0.0 Delta "Delta App" delta-new-and-longer
make_payload "$DIRECTORY_TEMP/fallback" 1.0.0 Fallback "Fallback App" fallback-old
make_payload "$DIRECTORY_TEMP/fallback-new" 2.0.0 Fallback "Fallback App" fallback-new-and-longer
make_payload "$DIRECTORY_TEMP/alias" 1.0.0 Alias "Alias App" alias-old
make_payload "$DIRECTORY_TEMP/alias-new" 2.0.0 Alias "Alias App" alias-new-and-longer
make_payload "$DIRECTORY_TEMP/digest" 1.0.0 Digest "Digest App" digest-old
make_payload "$DIRECTORY_TEMP/digest-new" 2.0.0 Digest "Digest App" digest-new-and-longer
make_payload "$DIRECTORY_TEMP/baddigest" 1.0.0 BadDigest "Bad Digest App" baddigest-old
make_payload "$DIRECTORY_TEMP/baddigest-new" 2.0.0 BadDigest "Bad Digest App" baddigest-new-and-longer

DIRECTORY_WWW="$DIRECTORY_TEMP/www"
mkdir -p "$DIRECTORY_WWW"

# The .upd_info section goes into the ELF before the payload is appended; objcopy
# rewriting a file that already carries the payload would move it.
write_upd_value() { # <url>
    printf '%s' "zsync|$1" > "$DIRECTORY_TEMP/upd_value"
}
build_appimage_with_upd() { # <payload-dir> <output> <upd-url>
    write_upd_value "$3"
    objcopy --add-section ".upd_info=$DIRECTORY_TEMP/upd_value" "$FILE_ELF" \
        "$DIRECTORY_TEMP/elf-upd"
    build_synthetic_appimage "$DIRECTORY_TEMP/elf-upd" "$1" "$2" gzip
}

# The installed file, and the file the transport offers for it.
build_appimage_with_upd "$DIRECTORY_TEMP/old" "$DIRECTORY_TEMP/Probe.AppImage" \
    "$BASE_URL/Probe-latest-x86_64.AppImage.zsync"
build_appimage_with_upd "$DIRECTORY_TEMP/new" "$DIRECTORY_WWW/Probe-latest-x86_64.AppImage" \
    "$BASE_URL/Probe-latest-x86_64.AppImage.zsync"
cat > "$DIRECTORY_WWW/Probe-latest-x86_64.AppImage.zsync" <<'ZSYNC'
zsync: 0.6.2
Filename: Probe-latest-x86_64.AppImage
Length: 4096
ZSYNC

# A second installed file, updated with --no-backup.
build_appimage_with_upd "$DIRECTORY_TEMP/second" "$DIRECTORY_TEMP/Second.AppImage" \
    "$BASE_URL/Second-latest-x86_64.AppImage.zsync"
build_appimage_with_upd "$DIRECTORY_TEMP/second-new" \
    "$DIRECTORY_WWW/Second-latest-x86_64.AppImage" \
    "$BASE_URL/Second-latest-x86_64.AppImage.zsync"
cat > "$DIRECTORY_WWW/Second-latest-x86_64.AppImage.zsync" <<'ZSYNC'
zsync: 0.6.2
Filename: Second-2.0.0-x86_64.AppImage
ZSYNC

# A transport whose offered file is not an AppImage at all.
printf 'this is not an AppImage' > "$DIRECTORY_WWW/Broken-latest-x86_64.AppImage"
cat > "$DIRECTORY_WWW/Broken-latest-x86_64.AppImage.zsync" <<'ZSYNC'
zsync: 0.6.2
Filename: Broken-2.0.0-x86_64.AppImage
ZSYNC
build_appimage_with_upd "$DIRECTORY_TEMP/old" "$DIRECTORY_TEMP/Broken.AppImage" \
    "$BASE_URL/Broken-latest-x86_64.AppImage.zsync"

# A valid AppImage whose own .sha256_sig does not match it, which is what a corrupted or
# substituted download looks like.
printf 'ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff' \
    > "$DIRECTORY_TEMP/upd_sig"
write_upd_value "$BASE_URL/Sig-latest-x86_64.AppImage.zsync"
objcopy --add-section ".upd_info=$DIRECTORY_TEMP/upd_value" \
    --add-section ".sha256_sig=$DIRECTORY_TEMP/upd_sig" "$FILE_ELF" \
    "$DIRECTORY_TEMP/elf-badsig"
build_synthetic_appimage "$DIRECTORY_TEMP/elf-badsig" "$DIRECTORY_TEMP/new" \
    "$DIRECTORY_WWW/Sig-latest-x86_64.AppImage" gzip
cat > "$DIRECTORY_WWW/Sig-latest-x86_64.AppImage.zsync" <<'ZSYNC'
zsync: 0.6.2
Filename: Sig-2.0.0-x86_64.AppImage
ZSYNC
build_appimage_with_upd "$DIRECTORY_TEMP/old" "$DIRECTORY_TEMP/Sig.AppImage" \
    "$BASE_URL/Sig-latest-x86_64.AppImage.zsync"

# Transports whose offered file is already beside the installed one.  The .zsync file is
# served, the AppImage at the URL is not: if the tool downloaded, it would fail.
build_appimage_with_upd "$DIRECTORY_TEMP/local" "$DIRECTORY_TEMP/Local.AppImage" \
    "$BASE_URL/Local-latest-x86_64.AppImage.zsync"
build_appimage_with_upd "$DIRECTORY_TEMP/local-new" "$DIRECTORY_TEMP/Local-2.0.0-x86_64.AppImage" \
    "$BASE_URL/Local-latest-x86_64.AppImage.zsync"
cat > "$DIRECTORY_WWW/Local-latest-x86_64.AppImage.zsync" <<'ZSYNC'
zsync: 0.6.2
Filename: Local-2.0.0-x86_64.AppImage
ZSYNC

build_appimage_with_upd "$DIRECTORY_TEMP/local-broken" "$DIRECTORY_TEMP/LocalBroken.AppImage" \
    "$BASE_URL/LocalBroken-latest-x86_64.AppImage.zsync"
cat > "$DIRECTORY_WWW/LocalBroken-latest-x86_64.AppImage.zsync" <<'ZSYNC'
zsync: 0.6.2
Filename: LocalBroken-2.0.0-x86_64.AppImage
ZSYNC
printf 'this is not an AppImage either' > "$DIRECTORY_TEMP/LocalBroken-2.0.0-x86_64.AppImage"

# A delta-capable transport: only the .zsync file is served, so the AppImage can
# arrive only through the zsync client.
build_appimage_with_upd "$DIRECTORY_TEMP/delta" "$DIRECTORY_TEMP/Delta.AppImage" \
    "$BASE_URL/Delta-latest-x86_64.AppImage.zsync"
build_appimage_with_upd "$DIRECTORY_TEMP/delta-new" "$DIRECTORY_TEMP/Delta-offered.AppImage" \
    "$BASE_URL/Delta-latest-x86_64.AppImage.zsync"
cat > "$DIRECTORY_WWW/Delta-latest-x86_64.AppImage.zsync" <<'ZSYNC'
zsync: 0.6.2
Filename: Delta-2.0.0-x86_64.AppImage
ZSYNC

# A transport whose zsync client fails must still update from the served AppImage.
build_appimage_with_upd "$DIRECTORY_TEMP/fallback" "$DIRECTORY_TEMP/Fallback.AppImage" \
    "$BASE_URL/Fallback-latest-x86_64.AppImage.zsync"
build_appimage_with_upd "$DIRECTORY_TEMP/fallback-new" \
    "$DIRECTORY_WWW/Fallback-latest-x86_64.AppImage" \
    "$BASE_URL/Fallback-latest-x86_64.AppImage.zsync"
cat > "$DIRECTORY_WWW/Fallback-latest-x86_64.AppImage.zsync" <<'ZSYNC'
zsync: 0.6.2
Filename: Fallback-2.0.0-x86_64.AppImage
ZSYNC

# An alias .zsync: the URL header names the versioned file, and the .zsync URL's
# own name is not served at all.
build_appimage_with_upd "$DIRECTORY_TEMP/alias" "$DIRECTORY_TEMP/Alias.AppImage" \
    "$BASE_URL/Alias-latest-x86_64.AppImage.zsync"
build_appimage_with_upd "$DIRECTORY_TEMP/alias-new" \
    "$DIRECTORY_WWW/Alias-2.0.0-x86_64.AppImage" \
    "$BASE_URL/Alias-latest-x86_64.AppImage.zsync"
cat > "$DIRECTORY_WWW/Alias-latest-x86_64.AppImage.zsync" <<'ZSYNC'
zsync: 0.6.2
Filename: Alias-2.0.0-x86_64.AppImage
URL: Alias-2.0.0-x86_64.AppImage
ZSYNC

# GitHub-release updates whose asset metadata carries a published sha256 digest.
write_github_upd() { # <owner-repo> <zsync-pattern> <output>
    printf 'gh-releases-zsync|FakeOwner|%s|latest|%s' "$1" "$2" > "$DIRECTORY_TEMP/upd_value"
    objcopy --add-section ".upd_info=$DIRECTORY_TEMP/upd_value" "$FILE_ELF" \
        "$DIRECTORY_TEMP/elf-github"
    build_synthetic_appimage "$DIRECTORY_TEMP/elf-github" "$3" "$4" gzip
}
write_github_upd FakeRepo 'Digest*x86_64*.AppImage.zsync' \
    "$DIRECTORY_TEMP/digest" "$DIRECTORY_TEMP/Digest.AppImage"
build_appimage_with_upd "$DIRECTORY_TEMP/digest-new" \
    "$DIRECTORY_TEMP/Digest-offered.AppImage" \
    "https://example.invalid/other.zsync"
write_github_upd FakeRepo2 'BadDigest*x86_64*.AppImage.zsync' \
    "$DIRECTORY_TEMP/baddigest" "$DIRECTORY_TEMP/BadDigest.AppImage"
build_appimage_with_upd "$DIRECTORY_TEMP/baddigest-new" \
    "$DIRECTORY_TEMP/BadDigest-offered.AppImage" \
    "https://example.invalid/other.zsync"

DIRECTORY_HOME="$DIRECTORY_TEMP/home"
DIRECTORY_APPLICATIONS="$DIRECTORY_HOME/.local/share/applications"
mkdir -p "$DIRECTORY_APPLICATIONS" "$DIRECTORY_TEMP/share" "$DIRECTORY_TEMP/etc" \
    "$DIRECTORY_HOME/Applications"

run_in_sandbox() {
    env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_TEMP/etc" \
        "$@"
}

version_of() { # <AppImage> -> the version the tool reads out of it
    run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" explain --json "$1" 2>/dev/null \
        | python3 -c 'import json,sys; print(json.load(sys.stdin)["version"])'
}
hash_of() { # <file> -> sha256
    sha256sum < "$1" | cut -d' ' -f1
}

python3 -m http.server "$PORT" --bind 127.0.0.1 --directory "$DIRECTORY_WWW" \
    > "$DIRECTORY_TEMP/server.log" 2>&1 &
PID_SERVER=$!
sleep 1

FILE_MANAGED="$DIRECTORY_HOME/Applications/Probe.AppImage"
FILE_NEW="$DIRECTORY_HOME/Applications/Probe-latest-x86_64.AppImage"

echo "=== two launchers for one file, and the transport's Update action ==="
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    "$DIRECTORY_TEMP/Probe.AppImage" > "$DIRECTORY_TEMP/install.txt" 2>&1
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes --add \
    "$DIRECTORY_TEMP/Probe.AppImage" > "$DIRECTORY_TEMP/add.txt" 2>&1
if [ "$(version_of "$FILE_MANAGED")" != "1.0.0" ]; then
    fail_test "the installed file does not report version 1.0.0"
fi
for FILE_LAUNCHER in "$DIRECTORY_APPLICATIONS/org.example.Probe.desktop" \
    "$DIRECTORY_APPLICATIONS/org.example.Probe-2.desktop"; do
    grep -q '^Actions=AppImage-Activator;Update-AppImage;Remove-AppImage;$' "$FILE_LAUNCHER" \
        || fail_test "$FILE_LAUNCHER does not offer Update although the file carries update information"
    grep -q '^Name=Update$' "$FILE_LAUNCHER" || fail_test "$FILE_LAUNCHER has no Update item"
    grep -q ' handle --update ' "$FILE_LAUNCHER" \
        || fail_test "$FILE_LAUNCHER's Update item does not open the activator"
done

HASH_BEFORE=$(hash_of "$FILE_MANAGED")

echo "=== without --force the transport is not enough to act on ==="
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" update "$FILE_MANAGED" \
    > "$DIRECTORY_TEMP/noforce.txt" 2>&1
grep -q 'pass --force' "$DIRECTORY_TEMP/noforce.txt" \
    || fail_test "the update did not ask for --force when the transport names no version"
grep -q 'nothing to update without --force' "$DIRECTORY_TEMP/noforce.txt" \
    || fail_test "the update said nothing was offered although it asked for --force: $(cat "$DIRECTORY_TEMP/noforce.txt")"
if [ "$(hash_of "$FILE_MANAGED")" != "$HASH_BEFORE" ]; then
    fail_test "the update replaced the file although it was not asked to"
fi

echo "=== a dry run downloads nothing and names the new file ==="
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" update --force --dry-run "$FILE_MANAGED" \
    > "$DIRECTORY_TEMP/dry.txt" 2>&1
grep -q 'dry run: nothing was written' "$DIRECTORY_TEMP/dry.txt" \
    || fail_test "the dry run did not say it wrote nothing"
grep -q 'will be placed beside it as: Probe-latest-x86_64.AppImage' "$DIRECTORY_TEMP/dry.txt" \
    || fail_test "the dry run did not name the file it would download"
if [ -f "$FILE_NEW" ]; then
    fail_test "the dry run downloaded the file"
fi

echo "=== update downloads the offered file, retargets, and keeps the old one ==="
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" update --force --yes "$FILE_MANAGED" \
    > "$DIRECTORY_TEMP/update.txt" 2>&1
if [ ! -f "$FILE_NEW" ]; then
    fail_test "the offered file was not installed as its own name: $(cat "$DIRECTORY_TEMP/update.txt")"
fi
if [ -f "$FILE_MANAGED" ]; then
    fail_test "the file that was replaced is still there"
fi
grep -q '^updated: ' "$DIRECTORY_TEMP/update.txt" || fail_test "the update was not reported"
if [ "$(version_of "$FILE_NEW")" != "2.0.0" ]; then
    fail_test "the installed file is not the offered build"
fi
if [ ! -x "$FILE_NEW" ]; then
    fail_test "the downloaded file is not executable"
fi
if [ ! -f "$FILE_MANAGED.previous" ] || [ "$(hash_of "$FILE_MANAGED.previous")" != "$HASH_BEFORE" ]; then
    fail_test "the previous file was not kept as <name>.previous"
fi
# Both launchers, and both records, now run the new file.
for FILE_LAUNCHER in "$DIRECTORY_APPLICATIONS/org.example.Probe.desktop" \
    "$DIRECTORY_APPLICATIONS/org.example.Probe-2.desktop"; do
    grep -q "^Exec=$FILE_NEW %U$" "$FILE_LAUNCHER" \
        || fail_test "$FILE_LAUNCHER was not retargeted: $(grep '^Exec=' "$FILE_LAUNCHER")"
    grep -q "^TryExec=$FILE_NEW$" "$FILE_LAUNCHER" \
        || fail_test "$FILE_LAUNCHER's TryExec was not retargeted"
done
if [ "$(run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" list | grep -c "$FILE_NEW")" != "2" ]; then
    fail_test "the records were not retargeted"
fi

echo "=== an offered file that is already here is used, not downloaded ==="
FILE_LOCAL="$DIRECTORY_HOME/Applications/Local.AppImage"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    "$DIRECTORY_TEMP/Local.AppImage" > /dev/null 2>&1
# The offered file is already sitting beside it; the URL serves no AppImage at all.
cp "$DIRECTORY_TEMP/Local-2.0.0-x86_64.AppImage" \
    "$DIRECTORY_HOME/Applications/Local-2.0.0-x86_64.AppImage"
HASH_LOCAL=$(hash_of "$FILE_LOCAL")
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" update --force --yes "$FILE_LOCAL" \
    > "$DIRECTORY_TEMP/local.txt" 2>&1
grep -q 'used the copy already at' "$DIRECTORY_TEMP/local.txt" \
    || fail_test "the local copy was not used: $(cat "$DIRECTORY_TEMP/local.txt")"
if [ -f "$FILE_LOCAL" ]; then
    fail_test "the file that was replaced is still there"
fi
if [ "$(version_of "$DIRECTORY_HOME/Applications/Local-2.0.0-x86_64.AppImage")" != "2.0.0" ]; then
    fail_test "the local copy is not the file that is now in use"
fi
if [ "$(hash_of "$FILE_LOCAL.previous")" != "$HASH_LOCAL" ]; then
    fail_test "the replaced file was not kept as <name>.previous"
fi
grep -q "^Exec=$DIRECTORY_HOME/Applications/Local-2.0.0-x86_64.AppImage %U$" \
    "$DIRECTORY_APPLICATIONS/org.example.Local.desktop" \
    || fail_test "the launcher of the local copy's application was not retargeted"

echo "=== a local copy that is not usable is refused, not replaced ==="
FILE_LOCAL_BROKEN="$DIRECTORY_HOME/Applications/LocalBroken.AppImage"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    "$DIRECTORY_TEMP/LocalBroken.AppImage" > /dev/null 2>&1
cp "$DIRECTORY_TEMP/LocalBroken-2.0.0-x86_64.AppImage" \
    "$DIRECTORY_HOME/Applications/LocalBroken-2.0.0-x86_64.AppImage"
HASH_LOCAL_BROKEN=$(hash_of "$FILE_LOCAL_BROKEN")
if run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" update --force --yes \
        "$FILE_LOCAL_BROKEN" > "$DIRECTORY_TEMP/local-broken.txt" 2>&1; then
    fail_test "a local copy that is not an AppImage was used"
fi
grep -q 'the file already here is not usable' "$DIRECTORY_TEMP/local-broken.txt" \
    || fail_test "the refusal does not say the local file is unusable: $(cat "$DIRECTORY_TEMP/local-broken.txt")"
grep -q 'remove ' "$DIRECTORY_TEMP/local-broken.txt" \
    || fail_test "the refusal does not say how to download instead"
if [ "$(hash_of "$FILE_LOCAL_BROKEN")" != "$HASH_LOCAL_BROKEN" ]; then
    fail_test "the refused update replaced the working file"
fi

echo "=== --no-backup removes the file instead of keeping it ==="
FILE_SECOND="$DIRECTORY_HOME/Applications/Second.AppImage"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    "$DIRECTORY_TEMP/Second.AppImage" > /dev/null 2>&1
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" update --force --yes --no-backup \
    "$FILE_SECOND" > "$DIRECTORY_TEMP/nobackup.txt" 2>&1
if [ -f "$FILE_SECOND" ]; then
    fail_test "--no-backup left the replaced file behind"
fi
if [ -f "$FILE_SECOND.previous" ]; then
    fail_test "--no-backup kept a previous file anyway"
fi
if [ ! -f "$DIRECTORY_HOME/Applications/Second-2.0.0-x86_64.AppImage" ]; then
    fail_test "--no-backup did not install the offered file"
fi

echo "=== a download that is not an AppImage is refused ==="
FILE_BROKEN="$DIRECTORY_HOME/Applications/Broken.AppImage"
cp "$DIRECTORY_TEMP/Broken.AppImage" "$FILE_BROKEN"
if run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" update --force --yes \
        "$FILE_BROKEN" > "$DIRECTORY_TEMP/broken.txt" 2>&1; then
    fail_test "a download that is not an AppImage was accepted"
fi
grep -q 'cannot be read as an AppImage' "$DIRECTORY_TEMP/broken.txt" \
    || fail_test "the refusal does not say the download is not an AppImage"
grep -q 'attempted:' "$DIRECTORY_TEMP/broken.txt" \
    || fail_test "the refusal does not say what was attempted: $(cat "$DIRECTORY_TEMP/broken.txt")"
grep -q 'verification failed: the downloaded file cannot be read as an AppImage' \
    "$DIRECTORY_TEMP/broken.txt" \
    || fail_test "the refusal does not record the failed verification step: $(cat "$DIRECTORY_TEMP/broken.txt")"
if [ ! -f "$FILE_BROKEN" ]; then
    fail_test "the refused download removed the working file"
fi
if [ -f "$FILE_BROKEN.part" ] || [ -f "$DIRECTORY_HOME/Applications/Broken-2.0.0-x86_64.AppImage" ]; then
    fail_test "the refused download was left behind"
fi

echo "=== a mismatch in the file's own signature is refused ==="
FILE_SIG="$DIRECTORY_HOME/Applications/Sig.AppImage"
cp "$DIRECTORY_TEMP/Sig.AppImage" "$FILE_SIG"
HASH_SIG=$(hash_of "$FILE_SIG")
if run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" update --force --yes \
        "$FILE_SIG" > "$DIRECTORY_TEMP/badsig.txt" 2>&1; then
    fail_test "a file whose signature does not match it was accepted"
fi
grep -q 'does not match' "$DIRECTORY_TEMP/badsig.txt" \
    || fail_test "the refusal does not say the signature does not match: $(cat "$DIRECTORY_TEMP/badsig.txt")"
if [ "$(hash_of "$FILE_SIG")" != "$HASH_SIG" ] \
    || [ -f "$DIRECTORY_HOME/Applications/Sig-2.0.0-x86_64.AppImage" ]; then
    fail_test "the refused download replaced the working file"
fi

echo "=== an installed zsync client fetches a delta ==="
# The AppImage URL is not served: only the delta path can supply the file.
DIRECTORY_STUB="$DIRECTORY_TEMP/stub"
mkdir -p "$DIRECTORY_STUB"
cat > "$DIRECTORY_STUB/zsync" <<'STUB'
#!/bin/sh
printf '%s\n' "$*" >> "${ZSYNC_STUB_LOG:?}"
if [ -n "${ZSYNC_STUB_FAIL:-}" ]; then
    exit 1
fi
output=
while [ $# -gt 0 ]; do
    case "$1" in
        -o) output=$2; shift ;;
    esac
    shift
done
[ -n "$output" ] || exit 2
cp "${ZSYNC_STUB_SOURCE:?}" "$output"
STUB
chmod 755 "$DIRECTORY_STUB/zsync"

run_with_zsync_stub() {
    env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        PATH="$DIRECTORY_STUB:$PATH" \
        ZSYNC_STUB_LOG="$DIRECTORY_TEMP/zsync-args.txt" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_TEMP/etc" \
        "$@"
}

FILE_DELTA="$DIRECTORY_HOME/Applications/Delta.AppImage"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    "$DIRECTORY_TEMP/Delta.AppImage" > /dev/null 2>&1
run_with_zsync_stub env ZSYNC_STUB_SOURCE="$DIRECTORY_TEMP/Delta-offered.AppImage" \
    "$DIRECTORY_BUILD/appimage-integrate" update --force --yes "$FILE_DELTA" \
    > "$DIRECTORY_TEMP/delta.txt" 2>&1
FILE_DELTA_NEW="$DIRECTORY_HOME/Applications/Delta-2.0.0-x86_64.AppImage"
if [ ! -f "$FILE_DELTA_NEW" ]; then
    fail_test "the delta update did not install the offered file: $(cat "$DIRECTORY_TEMP/delta.txt")"
fi
if [ "$(version_of "$FILE_DELTA_NEW")" != "2.0.0" ]; then
    fail_test "the delta-installed file is not the offered build"
fi
grep -q 'fetched a delta with zsync from' "$DIRECTORY_TEMP/delta.txt" \
    || fail_test "the update did not report the delta fetch: $(cat "$DIRECTORY_TEMP/delta.txt")"
EXPECTED_ARGS="-i $FILE_DELTA -o $FILE_DELTA_NEW.part $BASE_URL/Delta-latest-x86_64.AppImage.zsync"
grep -qF -- "$EXPECTED_ARGS" "$DIRECTORY_TEMP/zsync-args.txt" \
    || fail_test "the zsync client was not called as expected: $(cat "$DIRECTORY_TEMP/zsync-args.txt")"
if [ ! -f "$FILE_DELTA.previous" ]; then
    fail_test "the delta update did not keep the previous file"
fi

echo "=== a failing zsync client falls back to the full download ==="
FILE_FALLBACK="$DIRECTORY_HOME/Applications/Fallback.AppImage"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    "$DIRECTORY_TEMP/Fallback.AppImage" > /dev/null 2>&1
rm -f "$DIRECTORY_TEMP/zsync-args.txt"
run_with_zsync_stub env ZSYNC_STUB_FAIL=1 \
    "$DIRECTORY_BUILD/appimage-integrate" update --force --yes "$FILE_FALLBACK" \
    > "$DIRECTORY_TEMP/fallback.txt" 2>&1
FILE_FALLBACK_NEW="$DIRECTORY_HOME/Applications/Fallback-2.0.0-x86_64.AppImage"
if [ ! -f "$FILE_FALLBACK_NEW" ]; then
    fail_test "the fallback download did not install the offered file: $(cat "$DIRECTORY_TEMP/fallback.txt")"
fi
if [ "$(version_of "$FILE_FALLBACK_NEW")" != "2.0.0" ]; then
    fail_test "the fallback-installed file is not the offered build"
fi
grep -q 'the zsync client (zsync) could not fetch a delta (exit status 1); downloaded from' \
    "$DIRECTORY_TEMP/fallback.txt" \
    || fail_test "the update did not say it fell back to the full download: $(cat "$DIRECTORY_TEMP/fallback.txt")"
grep -q -- '-i ' "$DIRECTORY_TEMP/zsync-args.txt" \
    || fail_test "the fallback case did not try the zsync client first"

echo "=== the .zsync URL header names the file to download ==="
FILE_ALIAS="$DIRECTORY_HOME/Applications/Alias.AppImage"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    "$DIRECTORY_TEMP/Alias.AppImage" > /dev/null 2>&1
run_with_zsync_stub env ZSYNC_STUB_FAIL=1 \
    "$DIRECTORY_BUILD/appimage-integrate" update --force --yes "$FILE_ALIAS" \
    > "$DIRECTORY_TEMP/alias.txt" 2>&1
FILE_ALIAS_NEW="$DIRECTORY_HOME/Applications/Alias-2.0.0-x86_64.AppImage"
if [ ! -f "$FILE_ALIAS_NEW" ]; then
    fail_test "the update did not fetch the file named by the .zsync URL header: $(cat "$DIRECTORY_TEMP/alias.txt")"
fi
if [ "$(version_of "$FILE_ALIAS_NEW")" != "2.0.0" ]; then
    fail_test "the file named by the .zsync URL header is not the offered build"
fi
grep -q "downloaded from $BASE_URL/Alias-2.0.0-x86_64.AppImage" "$DIRECTORY_TEMP/alias.txt" \
    || fail_test "the update did not resolve the URL header against the .zsync URL: $(cat "$DIRECTORY_TEMP/alias.txt")"

echo "=== a GitHub release asset digest verifies the download ==="
DIRECTORY_FAKE_CURL="$DIRECTORY_TEMP/fakecurl"
mkdir -p "$DIRECTORY_FAKE_CURL"
HASH_DIGEST_OFFERED=$(hash_of "$DIRECTORY_TEMP/Digest-offered.AppImage")
SIZE_DIGEST=$(wc -c < "$DIRECTORY_TEMP/Digest-offered.AppImage" | tr -d ' ')
SIZE_BAD=$(wc -c < "$DIRECTORY_TEMP/BadDigest-offered.AppImage" | tr -d ' ')
cat > "$DIRECTORY_FAKE_CURL/release.json" <<JSON
{"tag_name":"v2.0.0","prerelease":false,"assets":[
 {"name":"Digest-2.0.0-x86_64.AppImage","size":$SIZE_DIGEST,"browser_download_url":"https://example.invalid/Digest-2.0.0-x86_64.AppImage","digest":"sha256:$HASH_DIGEST_OFFERED"},
 {"name":"Digest-2.0.0-x86_64.AppImage.zsync","size":100,"browser_download_url":"https://example.invalid/Digest-2.0.0-x86_64.AppImage.zsync"}
]}
JSON
cat > "$DIRECTORY_FAKE_CURL/release-bad.json" <<JSON
{"tag_name":"v2.0.0","prerelease":false,"assets":[
 {"name":"BadDigest-2.0.0-x86_64.AppImage","size":$SIZE_BAD,"browser_download_url":"https://example.invalid/BadDigest-2.0.0-x86_64.AppImage","digest":"sha256:0000000000000000000000000000000000000000000000000000000000000000"},
 {"name":"BadDigest-2.0.0-x86_64.AppImage.zsync","size":100,"browser_download_url":"https://example.invalid/BadDigest-2.0.0-x86_64.AppImage.zsync"}
]}
JSON
cat > "$DIRECTORY_FAKE_CURL/curl" <<'FAKECURL'
#!/bin/sh
url=
output=
while [ $# -gt 0 ]; do
    case "$1" in
        -o) output=$2; shift ;;
        http://*|https://*) url=$1 ;;
    esac
    shift
done
case "$url" in
    */repos/FakeOwner/FakeRepo/releases/latest) cat "$FAKE_CURL_DATA/release.json" ;;
    */repos/FakeOwner/FakeRepo2/releases/latest) cat "$FAKE_CURL_DATA/release-bad.json" ;;
    https://example.invalid/Digest-2.0.0-x86_64.AppImage) cp "$FAKE_CURL_DATA/Digest-offered.AppImage" "$output" ;;
    https://example.invalid/BadDigest-2.0.0-x86_64.AppImage) cp "$FAKE_CURL_DATA/BadDigest-offered.AppImage" "$output" ;;
    *) echo "fake curl: unexpected URL $url" >&2; exit 22 ;;
esac
FAKECURL
chmod 755 "$DIRECTORY_FAKE_CURL/curl"
cp "$DIRECTORY_TEMP/Digest-offered.AppImage" "$DIRECTORY_FAKE_CURL/Digest-offered.AppImage"
cp "$DIRECTORY_TEMP/BadDigest-offered.AppImage" "$DIRECTORY_FAKE_CURL/BadDigest-offered.AppImage"

run_with_fake_curl() {
    env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        PATH="$DIRECTORY_STUB:$DIRECTORY_FAKE_CURL:$PATH" \
        ZSYNC_STUB_LOG="$DIRECTORY_TEMP/zsync-args.txt" \
        FAKE_CURL_DATA="$DIRECTORY_FAKE_CURL" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_CONFIG_DIRS="$DIRECTORY_TEMP/etc" \
        "$@"
}

FILE_DIGEST="$DIRECTORY_HOME/Applications/Digest.AppImage"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    "$DIRECTORY_TEMP/Digest.AppImage" > /dev/null 2>&1
run_with_fake_curl env ZSYNC_STUB_FAIL=1 \
    "$DIRECTORY_BUILD/appimage-integrate" update --force --yes "$FILE_DIGEST" \
    > "$DIRECTORY_TEMP/digest.txt" 2>&1
FILE_DIGEST_NEW="$DIRECTORY_HOME/Applications/Digest-2.0.0-x86_64.AppImage"
if [ ! -f "$FILE_DIGEST_NEW" ]; then
    fail_test "the GitHub digest update was not installed: $(cat "$DIRECTORY_TEMP/digest.txt")"
fi
grep -qF "digest matches the published $HASH_DIGEST_OFFERED" "$DIRECTORY_TEMP/digest.txt" \
    || fail_test "the GitHub asset digest was not verified: $(cat "$DIRECTORY_TEMP/digest.txt")"
if grep -q 'no published digest' "$DIRECTORY_TEMP/digest.txt"; then
    fail_test "the update claimed nothing was published to verify against"
fi
grep -q 'what was done:' "$DIRECTORY_TEMP/digest.txt" \
    || fail_test "the update does not explain what was done: $(cat "$DIRECTORY_TEMP/digest.txt")"
grep -q 'verified: the digest matches the published' "$DIRECTORY_TEMP/digest.txt" \
    || fail_test "the update does not record the verification step: $(cat "$DIRECTORY_TEMP/digest.txt")"

echo "=== a GitHub release asset whose digest does not match is refused ==="
FILE_BAD_DIGEST="$DIRECTORY_HOME/Applications/BadDigest.AppImage"
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    "$DIRECTORY_TEMP/BadDigest.AppImage" > /dev/null 2>&1
HASH_BAD_BEFORE=$(hash_of "$FILE_BAD_DIGEST")
if run_with_fake_curl env ZSYNC_STUB_FAIL=1 \
        "$DIRECTORY_BUILD/appimage-integrate" update --force --yes "$FILE_BAD_DIGEST" \
        > "$DIRECTORY_TEMP/baddigest.txt" 2>&1; then
    fail_test "a download that does not match the release digest was accepted"
fi
grep -q 'not the published one' "$DIRECTORY_TEMP/baddigest.txt" \
    || fail_test "the mismatch does not say the file is not the published one: $(cat "$DIRECTORY_TEMP/baddigest.txt")"
if [ "$(hash_of "$FILE_BAD_DIGEST")" != "$HASH_BAD_BEFORE" ]; then
    fail_test "the refused digest update replaced the working file"
fi

echo "=== update --json reports the installed path ==="
run_in_sandbox "$DIRECTORY_BUILD/appimage-integrate" update --json "$FILE_NEW" \
    > "$DIRECTORY_TEMP/update.json" 2>&1 || true
python3 - "$DIRECTORY_TEMP/update.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
assert "updates" in data and "written" in data, data
assert data["written"] == 0, data
print("update json ok")
PYTHON

pass_test "update apply"
