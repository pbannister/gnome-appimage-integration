#!/bin/sh
#
# Tool-gated test: the release package and the script a user fetches from GitHub.
#
# `scripts/release-package.sh` makes the release assets from a built tree, and
# `scripts/install.sh` is what a user pipes into a shell: it downloads the tarball,
# checks it against SHA256SUMS, and installs it.  Both are exercised here against a
# local HTTP server, so nothing outside this machine is used.
#
# Prerequisites: tar, gzip, sha256sum, python3, and a built tree.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

for tool_name in tar gzip sha256sum python3; do
    if ! command -v "$tool_name" >/dev/null 2>&1; then
        echo "SKIP: $tool_name is not available (tool-gated)"
        pass_test "release install (no $tool_name)"
        exit 0
    fi
done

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

PORT=8082
BASE_URL="http://127.0.0.1:$PORT"
DIRECTORY_RELEASE="$REPOSITORY_ROOT/dataflow.out/release"

echo "=== the release package is made from the build ==="
sh "$REPOSITORY_ROOT/scripts/release-package.sh" > "$DIRECTORY_TEMP/package.txt" 2>&1
FILE_TARBALL=$(ls "$DIRECTORY_RELEASE"/*.tar.gz)
FILE_ASSET=$(basename "$FILE_TARBALL")
if [ ! -f "$DIRECTORY_RELEASE/SHA256SUMS" ]; then
    fail_test "release-package.sh wrote no SHA256SUMS"
fi
if [ ! -f "$DIRECTORY_RELEASE/RELEASE-NOTES.md" ]; then
    fail_test "release-package.sh wrote no release notes"
fi
( cd "$DIRECTORY_RELEASE" && sha256sum -c SHA256SUMS > /dev/null ) \
    || fail_test "SHA256SUMS does not match the tarball it was made from"

echo "=== the tarball holds the products in the layout a prefix has ==="
tar -tzf "$FILE_TARBALL" > "$DIRECTORY_TEMP/listing.txt"
for file_expected in ./bin/appimage-inspect ./bin/desktop-inspect ./bin/appimage-integrate \
    ./share/icons/hicolor/scalable/apps/appimage-activator.svg ./VERSION ./README.md; do
    grep -qxF "$file_expected" "$DIRECTORY_TEMP/listing.txt" \
        || fail_test "the tarball has no $file_expected: $(cat "$DIRECTORY_TEMP/listing.txt")"
done
# The icon beside the tool as well as in the theme: beside the tool is where
# handler_icon_source looks first, and a tarball without it left `handler install`
# unable to install the handler's own icon at all.
grep -qxF './bin/icons/appimage-activator.svg' "$DIRECTORY_TEMP/listing.txt" \
    || fail_test "the tarball has no ./bin/icons/appimage-activator.svg: $(cat "$DIRECTORY_TEMP/listing.txt")"
for file_icon_expected in ./bin/icons/appimage-activator-48.png \
    ./share/icons/hicolor/48x48/apps/appimage-activator.png; do
    grep -qxF "$file_icon_expected" "$DIRECTORY_TEMP/listing.txt" \
        || fail_test "the tarball has no $file_icon_expected: $(cat "$DIRECTORY_TEMP/listing.txt")"
done
if [ -x "$DIRECTORY_BUILD/appimage-activator" ]; then
    grep -qxF './bin/appimage-activator' "$DIRECTORY_TEMP/listing.txt" \
        || fail_test "the tarball has no activator although one was built"
fi

echo "=== the script installs from the release into a prefix ==="
python3 -m http.server "$PORT" --bind 127.0.0.1 --directory "$DIRECTORY_RELEASE" \
    > "$DIRECTORY_TEMP/server.log" 2>&1 &
PID_SERVER=$!
sleep 1

# The installer registers the handler, so it must not touch the real desktop: every
# path it writes is under this sandbox.
DIRECTORY_HOME="$DIRECTORY_TEMP/home"
mkdir -p "$DIRECTORY_HOME/.config" "$DIRECTORY_TEMP/xdgshare"

run_installer() { # <log-file> [VAR=VALUE ...]
    file_log=$1
    shift
    env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/xdgshare" \
        "$@" sh "$REPOSITORY_ROOT/scripts/install.sh" > "$file_log" 2>&1
}

DIRECTORY_PREFIX="$DIRECTORY_TEMP/prefix"
run_installer "$DIRECTORY_TEMP/install.txt" \
    PREFIX="$DIRECTORY_PREFIX" APPIMAGE_INTEGRATION_RELEASE_URL="$BASE_URL"
grep -q 'the download matches its published digest' "$DIRECTORY_TEMP/install.txt" \
    || fail_test "the installer did not verify the download: $(cat "$DIRECTORY_TEMP/install.txt")"
for program_name in appimage-inspect desktop-inspect appimage-integrate; do
    if [ ! -x "$DIRECTORY_PREFIX/bin/$program_name" ]; then
        fail_test "the installer did not install $program_name"
    fi
done
if [ ! -f "$DIRECTORY_PREFIX/share/icons/hicolor/scalable/apps/appimage-activator.svg" ]; then
    fail_test "the installer did not install the activator icon"
fi
for file_icon_installed in "$DIRECTORY_PREFIX/bin/icons/appimage-activator-48.png" \
    "$DIRECTORY_PREFIX/share/icons/hicolor/48x48/apps/appimage-activator.png"; do
    if [ ! -f "$file_icon_installed" ]; then
        fail_test "the installer did not install the raster icon $file_icon_installed"
    fi
done
if [ ! -f "$DIRECTORY_PREFIX/VERSION" ]; then
    fail_test "the installer did not install the version file"
fi
"$DIRECTORY_PREFIX/bin/appimage-integrate" --version > "$DIRECTORY_TEMP/version.txt" 2>&1 \
    || fail_test "the installed tool does not run"
grep -q 'appimage-integrate' "$DIRECTORY_TEMP/version.txt" \
    || fail_test "the installed tool reports no version: $(cat "$DIRECTORY_TEMP/version.txt")"

# The installer registers the handler rather than only saying how to.
if command -v xdg-mime >/dev/null 2>&1; then
    grep -qF 'the AppImage Activator is now the *.AppImage handler' "$DIRECTORY_TEMP/install.txt" \
        || fail_test "the installer did not report registering the handler: $(cat "$DIRECTORY_TEMP/install.txt")"
    FILE_HANDLER_ENTRY="$DIRECTORY_HOME/.local/share/applications/appimage-activator.desktop"
    if [ ! -f "$FILE_HANDLER_ENTRY" ]; then
        fail_test "the installer did not write the handler entry"
    fi
    # The handler's own icon, which needs the icon source the tarball must carry.
    if [ ! -f "$DIRECTORY_HOME/.local/share/icons/hicolor/scalable/apps/appimage-activator.svg" ]; then
        fail_test "the installer did not install the handler icon from the release layout"
    fi
    if [ ! -f "$DIRECTORY_HOME/.local/share/icons/hicolor/48x48/apps/appimage-activator.png" ]; then
        fail_test "the installer did not install a raster handler icon from the release layout"
    fi
    # A machine that never had an AppImage MIME definition gets one.
    FILE_MIME_DEFINITION="$DIRECTORY_HOME/.local/share/mime/packages/appimage.xml"
    if [ ! -f "$FILE_MIME_DEFINITION" ]; then
        fail_test "the installer wrote no AppImage MIME definition on a machine with none"
    fi
    grep -q 'type="application/vnd.appimage"' "$FILE_MIME_DEFINITION" \
        || fail_test "the MIME definition does not define the AppImage type"
    grep -q 'generic-icon name="appimage-activator"' "$FILE_MIME_DEFINITION" \
        || fail_test "the MIME definition does not point the file icon at the activator"
else
    echo "SKIP: xdg-mime is not available, so the handler step was not checked"
fi

echo "=== the installer refuses when no digest tool is installed ==="
DIRECTORY_TOOLS="$DIRECTORY_TEMP/tools"
mkdir -p "$DIRECTORY_TOOLS" "$DIRECTORY_TEMP/tmp"
for tool_name in sh uname mktemp rm tar chmod mkdir cat gzip curl awk basename head; do
    tool_path=$(command -v "$tool_name" 2>/dev/null || true)
    if [ -n "$tool_path" ]; then
        ln -sf "$tool_path" "$DIRECTORY_TOOLS/$tool_name"
    fi
done
rm -f "$DIRECTORY_TOOLS/sha256sum" "$DIRECTORY_TOOLS/shasum"
DIRECTORY_PREFIX_FIVE="$DIRECTORY_TEMP/prefix-five"
if env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/xdgshare" \
        TMPDIR="$DIRECTORY_TEMP/tmp" PATH="$DIRECTORY_TOOLS" \
        PREFIX="$DIRECTORY_PREFIX_FIVE" APPIMAGE_INTEGRATION_RELEASE_URL="$BASE_URL" \
        APPIMAGE_INTEGRATION_NO_HANDLER=1 \
        /bin/sh "$REPOSITORY_ROOT/scripts/install.sh" > "$DIRECTORY_TEMP/nohash.txt" 2>&1; then
    fail_test "the installer accepted a download it could not verify"
fi
grep -q 'no sha256sum or shasum' "$DIRECTORY_TEMP/nohash.txt" \
    || fail_test "the refusal does not say the digest tool is missing: $(cat "$DIRECTORY_TEMP/nohash.txt")"
if [ -e "$DIRECTORY_PREFIX_FIVE/bin/appimage-integrate" ]; then
    fail_test "the unverifiable download was installed anyway"
fi
DIRECTORY_PREFIX_SIX="$DIRECTORY_TEMP/prefix-six"
env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
    XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
    XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
    XDG_DATA_DIRS="$DIRECTORY_TEMP/xdgshare" \
    TMPDIR="$DIRECTORY_TEMP/tmp" PATH="$DIRECTORY_TOOLS" \
    PREFIX="$DIRECTORY_PREFIX_SIX" APPIMAGE_INTEGRATION_RELEASE_URL="$BASE_URL" \
    APPIMAGE_INTEGRATION_NO_HANDLER=1 APPIMAGE_INTEGRATION_SKIP_VERIFY=1 \
    /bin/sh "$REPOSITORY_ROOT/scripts/install.sh" > "$DIRECTORY_TEMP/nohash-skip.txt" 2>&1 \
    || fail_test "APPIMAGE_INTEGRATION_SKIP_VERIFY did not allow the install: $(cat "$DIRECTORY_TEMP/nohash-skip.txt")"
grep -q 'verification was skipped on request' "$DIRECTORY_TEMP/nohash-skip.txt" \
    || fail_test "the requested skip was not reported: $(cat "$DIRECTORY_TEMP/nohash-skip.txt")"
if [ ! -x "$DIRECTORY_PREFIX_SIX/bin/appimage-integrate" ]; then
    fail_test "the requested skip did not install the tools"
fi

REAL_CURL=$(command -v curl 2>/dev/null || true)
if [ -n "$REAL_CURL" ]; then
    echo "=== the installer restricts curl protocols ==="
    DIRECTORY_CURL_BIN="$DIRECTORY_TEMP/curl-bin"
    mkdir -p "$DIRECTORY_CURL_BIN"
    cat > "$DIRECTORY_CURL_BIN/curl" <<CURL_EOF
#!/bin/sh
printf '%s\n' "\$@" >> "\${FAKE_CURL_LOG:?}"
exec "$REAL_CURL" "\$@"
CURL_EOF
    chmod 755 "$DIRECTORY_CURL_BIN/curl"
    FILE_CURL_LOG="$DIRECTORY_TEMP/curl-args.log"
    : > "$FILE_CURL_LOG"
    run_installer "$DIRECTORY_TEMP/protocol.txt" \
        PREFIX="$DIRECTORY_TEMP/prefix-protocol" \
        PATH="$DIRECTORY_CURL_BIN:$PATH" FAKE_CURL_LOG="$FILE_CURL_LOG" \
        APPIMAGE_INTEGRATION_RELEASE_URL="$BASE_URL" \
        APPIMAGE_INTEGRATION_NO_HANDLER=1 \
        || fail_test "the installer failed through the logging curl: $(cat "$DIRECTORY_TEMP/protocol.txt")"
    grep -q -- '^--proto$' "$FILE_CURL_LOG" \
        || fail_test "the installer did not pass a protocol allowlist: $(cat "$FILE_CURL_LOG")"
    grep -q -- '^=http,https$' "$FILE_CURL_LOG" \
        || fail_test "the installer did not allow HTTP and HTTPS: $(cat "$FILE_CURL_LOG")"
    grep -q -- '^--proto-redir$' "$FILE_CURL_LOG" \
        || fail_test "the installer did not restrict redirect protocols: $(cat "$FILE_CURL_LOG")"
else
    echo "SKIP: curl is not available, so the installer protocol flags were not checked"
fi

echo "=== a download that does not match its digest is refused ==="
DIRECTORY_TAMPERED="$DIRECTORY_TEMP/tampered"
mkdir -p "$DIRECTORY_TAMPERED"
cp "$DIRECTORY_RELEASE/SHA256SUMS" "$DIRECTORY_TAMPERED/SHA256SUMS"
cp "$FILE_TARBALL" "$DIRECTORY_TAMPERED/$FILE_ASSET"
printf 'junk' >> "$DIRECTORY_TAMPERED/$FILE_ASSET"
kill "$PID_SERVER" 2>/dev/null || true
wait "$PID_SERVER" 2>/dev/null || true
python3 -m http.server "$PORT" --bind 127.0.0.1 --directory "$DIRECTORY_TAMPERED" \
    > "$DIRECTORY_TEMP/server-tampered.log" 2>&1 &
PID_SERVER=$!
sleep 1
DIRECTORY_PREFIX_TWO="$DIRECTORY_TEMP/prefix-two"
if run_installer "$DIRECTORY_TEMP/tampered.txt" \
        PREFIX="$DIRECTORY_PREFIX_TWO" APPIMAGE_INTEGRATION_RELEASE_URL="$BASE_URL"; then
    fail_test "a download that does not match its digest was installed"
fi
grep -q 'does not match SHA256SUMS' "$DIRECTORY_TEMP/tampered.txt" \
    || fail_test "the refusal does not name the digest: $(cat "$DIRECTORY_TEMP/tampered.txt")"
if [ -e "$DIRECTORY_PREFIX_TWO/bin/appimage-integrate" ]; then
    fail_test "the tampered download was installed anyway"
fi

echo "=== SHA256SUMS is matched by basename, not by substring ==="
DIRECTORY_PATH_SUMS="$DIRECTORY_TEMP/sums-with-path"
mkdir -p "$DIRECTORY_PATH_SUMS"
cp "$FILE_TARBALL" "$DIRECTORY_PATH_SUMS/$FILE_ASSET"
EXPECTED_DIGEST=$(sha256sum "$FILE_TARBALL" | awk '{print $1}')
{
    printf '0000000000000000000000000000000000000000000000000000000000000000  other-%s\n' \
        "$FILE_ASSET"
    printf '%s  ./%s\n' "$EXPECTED_DIGEST" "$FILE_ASSET"
} > "$DIRECTORY_PATH_SUMS/SHA256SUMS"
kill "$PID_SERVER" 2>/dev/null || true
wait "$PID_SERVER" 2>/dev/null || true
python3 -m http.server "$PORT" --bind 127.0.0.1 --directory "$DIRECTORY_PATH_SUMS" \
    > "$DIRECTORY_TEMP/server-path-sums.log" 2>&1 &
PID_SERVER=$!
sleep 1
DIRECTORY_PREFIX_PATH_SUMS="$DIRECTORY_TEMP/prefix-path-sums"
run_installer "$DIRECTORY_TEMP/path-sums.txt" \
    PREFIX="$DIRECTORY_PREFIX_PATH_SUMS" APPIMAGE_INTEGRATION_RELEASE_URL="$BASE_URL" \
    APPIMAGE_INTEGRATION_NO_HANDLER=1 \
    || fail_test "the installer did not match the path-qualified digest: $(cat "$DIRECTORY_TEMP/path-sums.txt")"
if [ ! -x "$DIRECTORY_PREFIX_PATH_SUMS/bin/appimage-integrate" ]; then
    fail_test "the path-qualified digest did not install the tarball"
fi

echo "=== no prebuilt build for this platform is said plainly ==="
# A release directory with no asset at all: without the build fallback, the installer
# has to say what is missing rather than fail obscurely or fetch something else.
DIRECTORY_EMPTY="$DIRECTORY_TEMP/empty"
mkdir -p "$DIRECTORY_EMPTY"
kill "$PID_SERVER" 2>/dev/null || true
wait "$PID_SERVER" 2>/dev/null || true
python3 -m http.server "$PORT" --bind 127.0.0.1 --directory "$DIRECTORY_EMPTY" \
    > "$DIRECTORY_TEMP/server-empty.log" 2>&1 &
PID_SERVER=$!
sleep 1
if run_installer "$DIRECTORY_TEMP/empty.txt" \
        PREFIX="$DIRECTORY_TEMP/prefix-three" APPIMAGE_INTEGRATION_RELEASE_URL="$BASE_URL" \
        APPIMAGE_INTEGRATION_NO_BUILD=1; then
    fail_test "the installer succeeded although there was nothing to install"
fi
grep -q "there is no $FILE_ASSET in latest" "$DIRECTORY_TEMP/empty.txt" \
    || fail_test "the installer does not name the asset it looked for: $(cat "$DIRECTORY_TEMP/empty.txt")"

echo "=== a tarball naming a path outside the prefix is refused ==="
python3 - "$DIRECTORY_TEMP/evil.tar.gz" <<'PYTHON'
import io
import sys
import tarfile

with tarfile.open(sys.argv[1], "w:gz") as archive:
    for name in ("bin/appimage-inspect", "bin/desktop-inspect", "bin/appimage-integrate"):
        data = b"#!/bin/sh\n"
        info = tarfile.TarInfo(name)
        info.size = len(data)
        info.mode = 0o755
        archive.addfile(info, io.BytesIO(data))
    data = b"escaped\n"
    info = tarfile.TarInfo("../escaped.txt")
    info.size = len(data)
    archive.addfile(info, io.BytesIO(data))
PYTHON
DIRECTORY_PREFIX_EVIL="$DIRECTORY_TEMP/prefix-evil"
if env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/xdgshare" \
        TMPDIR="$DIRECTORY_TEMP/tmp" PREFIX="$DIRECTORY_PREFIX_EVIL" \
        APPIMAGE_INTEGRATION_TARBALL="$DIRECTORY_TEMP/evil.tar.gz" \
        APPIMAGE_INTEGRATION_NO_HANDLER=1 \
        /bin/sh "$REPOSITORY_ROOT/scripts/install.sh" > "$DIRECTORY_TEMP/evil.txt" 2>&1; then
    fail_test "the installer extracted a tarball with an unsafe path"
fi
grep -q 'unsafe path' "$DIRECTORY_TEMP/evil.txt" \
    || fail_test "the refusal does not say the tarball path is unsafe: $(cat "$DIRECTORY_TEMP/evil.txt")"
if [ -e "$DIRECTORY_TEMP/escaped.txt" ]; then
    fail_test "the unsafe tarball wrote outside the prefix"
fi

echo "=== a tarball missing a required program is refused ==="
python3 - "$DIRECTORY_TEMP/incomplete.tar.gz" <<'PYTHON'
import io
import sys
import tarfile

with tarfile.open(sys.argv[1], "w:gz") as archive:
    data = b"#!/bin/sh\n"
    for name in ("bin/appimage-inspect", "bin/desktop-inspect"):
        info = tarfile.TarInfo(name)
        info.size = len(data)
        info.mode = 0o755
        archive.addfile(info, io.BytesIO(data))
PYTHON
if env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/xdgshare" \
        TMPDIR="$DIRECTORY_TEMP/tmp" PREFIX="$DIRECTORY_TEMP/prefix-incomplete" \
        APPIMAGE_INTEGRATION_TARBALL="$DIRECTORY_TEMP/incomplete.tar.gz" \
        APPIMAGE_INTEGRATION_NO_HANDLER=1 \
        /bin/sh "$REPOSITORY_ROOT/scripts/install.sh" > "$DIRECTORY_TEMP/incomplete.txt" 2>&1; then
    fail_test "the installer accepted a tarball missing required programs"
fi
grep -q 'does not contain bin/appimage-integrate' "$DIRECTORY_TEMP/incomplete.txt" \
    || fail_test "the refusal does not name the missing program: $(cat "$DIRECTORY_TEMP/incomplete.txt")"
if [ -e "$DIRECTORY_TEMP/prefix-incomplete" ]; then
    fail_test "the incomplete tarball wrote into the prefix before being refused"
fi

echo "=== the unsafe-path check works in a restricted PATH without grep ==="
if env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/xdgshare" \
        TMPDIR="$DIRECTORY_TEMP/tmp" PATH="$DIRECTORY_TOOLS" \
        PREFIX="$DIRECTORY_TEMP/prefix-evil-restricted" \
        APPIMAGE_INTEGRATION_TARBALL="$DIRECTORY_TEMP/evil.tar.gz" \
        APPIMAGE_INTEGRATION_NO_HANDLER=1 \
        /bin/sh "$REPOSITORY_ROOT/scripts/install.sh" > "$DIRECTORY_TEMP/evil-restricted.txt" 2>&1; then
    fail_test "the installer accepted an unsafe tarball when PATH had no grep"
fi
grep -q 'unsafe path' "$DIRECTORY_TEMP/evil-restricted.txt" \
    || fail_test "the restricted-PATH refusal does not name the unsafe path: $(cat "$DIRECTORY_TEMP/evil-restricted.txt")"
if [ -e "$DIRECTORY_TEMP/escaped.txt" ]; then
    fail_test "the unsafe tarball wrote outside the prefix in a restricted PATH"
fi

echo "=== a tarball containing a symlink is refused ==="
python3 - "$DIRECTORY_TEMP/link.tar.gz" <<'PYTHON'
import io
import sys
import tarfile

with tarfile.open(sys.argv[1], "w:gz") as archive:
    data = b"ok\n"
    info = tarfile.TarInfo("bin/appimage-inspect")
    info.size = len(data)
    archive.addfile(info, io.BytesIO(data))
    link = tarfile.TarInfo("bin/evil")
    link.type = tarfile.SYMTYPE
    link.linkname = "/etc/passwd"
    archive.addfile(link)
PYTHON
if env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/xdgshare" \
        TMPDIR="$DIRECTORY_TEMP/tmp" PREFIX="$DIRECTORY_TEMP/prefix-link" \
        APPIMAGE_INTEGRATION_TARBALL="$DIRECTORY_TEMP/link.tar.gz" \
        APPIMAGE_INTEGRATION_NO_HANDLER=1 \
        /bin/sh "$REPOSITORY_ROOT/scripts/install.sh" > "$DIRECTORY_TEMP/link.txt" 2>&1; then
    fail_test "the installer extracted a tarball containing a symlink"
fi
grep -q 'unsafe member type' "$DIRECTORY_TEMP/link.txt" \
    || fail_test "the refusal does not name the unsafe member type: $(cat "$DIRECTORY_TEMP/link.txt")"
if [ -e "$DIRECTORY_TEMP/prefix-link/bin/evil" ]; then
    fail_test "the symlink member was extracted"
fi

echo "=== a source archive naming a path outside the build tree is refused ==="
python3 - "$DIRECTORY_TEMP/source-evil.tar.gz" <<'PYTHON'
import io
import sys
import tarfile

with tarfile.open(sys.argv[1], "w:gz") as archive:
    for name, data in [("PACKAGE/VERSION", b"2026-12-21\n"),
                       ("PACKAGE/src.txt", b"ok\n")]:
        info = tarfile.TarInfo(name)
        info.size = len(data)
        archive.addfile(info, io.BytesIO(data))
    escaped = tarfile.TarInfo("../source-escaped.txt")
    escaped_data = b"escaped\n"
    escaped.size = len(escaped_data)
    archive.addfile(escaped, io.BytesIO(escaped_data))
PYTHON
DIRECTORY_FAKE_CURL="$DIRECTORY_TEMP/fake-curl-source"
mkdir -p "$DIRECTORY_FAKE_CURL" "$DIRECTORY_TEMP/tmp"
cat > "$DIRECTORY_FAKE_CURL/curl" <<'CURL_EOF'
#!/bin/sh
output=
url=
while [ $# -gt 0 ]; do
    case "$1" in
        -o) output=$2; shift ;;
        --proto|--proto-redir|--connect-timeout|--max-time) shift ;;
        -*) ;;
        *) url=$1 ;;
    esac
    shift
done
case "$url" in
    */archive/refs/heads/master.tar.gz)
        cp "$FAKE_SOURCE_ARCHIVE" "$output"
        ;;
    *)
        exit 22
        ;;
esac
CURL_EOF
chmod 755 "$DIRECTORY_FAKE_CURL/curl"
if env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/xdgshare" \
        TMPDIR="$DIRECTORY_TEMP/tmp" PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        FAKE_SOURCE_ARCHIVE="$DIRECTORY_TEMP/source-evil.tar.gz" \
        PREFIX="$DIRECTORY_TEMP/prefix-source-evil" \
        APPIMAGE_INTEGRATION_NO_HANDLER=1 \
        /bin/sh "$REPOSITORY_ROOT/scripts/install.sh" > "$DIRECTORY_TEMP/source-evil.txt" 2>&1; then
    fail_test "the installer extracted a source archive with an unsafe path"
fi
grep -q 'unsafe path' "$DIRECTORY_TEMP/source-evil.txt" \
    || fail_test "the refusal does not say the source archive path is unsafe: $(cat "$DIRECTORY_TEMP/source-evil.txt")"
if [ -e "$DIRECTORY_TEMP/tmp/source-escaped.txt" ]; then
    fail_test "the unsafe source archive wrote outside the build tree"
fi

echo "=== a source archive without the build scripts is refused ==="
python3 - "$DIRECTORY_TEMP/source-incomplete.tar.gz" <<'PYTHON'
import io
import sys
import tarfile

with tarfile.open(sys.argv[1], "w:gz") as archive:
    data = b"incomplete\n"
    info = tarfile.TarInfo("desktop-appimage-integration-incomplete/README.md")
    info.size = len(data)
    archive.addfile(info, io.BytesIO(data))
PYTHON
if env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/xdgshare" \
        TMPDIR="$DIRECTORY_TEMP/tmp" PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        FAKE_SOURCE_ARCHIVE="$DIRECTORY_TEMP/source-incomplete.tar.gz" \
        PREFIX="$DIRECTORY_TEMP/prefix-source-incomplete" \
        APPIMAGE_INTEGRATION_NO_HANDLER=1 \
        /bin/sh "$REPOSITORY_ROOT/scripts/install.sh" > "$DIRECTORY_TEMP/source-incomplete.txt" 2>&1; then
    fail_test "the installer built from a malformed source archive"
fi
grep -q 'source archive is not shaped as expected' "$DIRECTORY_TEMP/source-incomplete.txt" \
    || fail_test "the refusal does not name the source archive shape: $(cat "$DIRECTORY_TEMP/source-incomplete.txt")"

echo "=== a source build that installs no tools is refused ==="
python3 - "$DIRECTORY_TEMP/source-noop.tar.gz" <<'PYTHON'
import io
import sys
import tarfile

with tarfile.open(sys.argv[1], "w:gz") as archive:
    for name in ("desktop-appimage-integration-noop/scripts/program-build.sh",
                 "desktop-appimage-integration-noop/scripts/program-install.sh"):
        data = b"#!/bin/sh\nexit 0\n"
        info = tarfile.TarInfo(name)
        info.size = len(data)
        info.mode = 0o755
        archive.addfile(info, io.BytesIO(data))
PYTHON
if env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME" \
        XDG_DATA_HOME="$DIRECTORY_HOME/.local/share" \
        XDG_CONFIG_HOME="$DIRECTORY_HOME/.config" \
        XDG_DATA_DIRS="$DIRECTORY_TEMP/xdgshare" \
        TMPDIR="$DIRECTORY_TEMP/tmp" PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        FAKE_SOURCE_ARCHIVE="$DIRECTORY_TEMP/source-noop.tar.gz" \
        PREFIX="$DIRECTORY_TEMP/prefix-source-noop" \
        APPIMAGE_INTEGRATION_NO_HANDLER=1 \
        /bin/sh "$REPOSITORY_ROOT/scripts/install.sh" > "$DIRECTORY_TEMP/source-noop.txt" 2>&1; then
    fail_test "the installer accepted a source build that installed no tools"
fi
grep -q 'the build did not install appimage-inspect' "$DIRECTORY_TEMP/source-noop.txt" \
    || fail_test "the refusal does not name the missing built tool: $(cat "$DIRECTORY_TEMP/source-noop.txt")"

echo "=== a local tarball can be installed without a network ==="
DIRECTORY_PREFIX_FOUR="$DIRECTORY_TEMP/prefix-four"
DIRECTORY_HOME_FOUR="$DIRECTORY_TEMP/home-four"
mkdir -p "$DIRECTORY_HOME_FOUR/.config"
env -u DESKTOPINTEGRATION HOME="$DIRECTORY_HOME_FOUR" XDG_DATA_HOME="$DIRECTORY_HOME_FOUR/.local/share" \
    XDG_CONFIG_HOME="$DIRECTORY_HOME_FOUR/.config" XDG_DATA_DIRS="$DIRECTORY_TEMP/xdgshare" \
    PREFIX="$DIRECTORY_PREFIX_FOUR" APPIMAGE_INTEGRATION_TARBALL="$FILE_TARBALL" \
    APPIMAGE_INTEGRATION_NO_HANDLER=1 \
    sh "$REPOSITORY_ROOT/scripts/install.sh" > "$DIRECTORY_TEMP/local.txt" 2>&1
if [ ! -x "$DIRECTORY_PREFIX_FOUR/bin/appimage-inspect" ]; then
    fail_test "the local tarball was not installed: $(cat "$DIRECTORY_TEMP/local.txt")"
fi
# The tools are installed and nothing is registered when the handler is declined.
grep -qF 'the *.AppImage handler was not registered, on request' "$DIRECTORY_TEMP/local.txt" \
    || fail_test "the installer did not honour APPIMAGE_INTEGRATION_NO_HANDLER: $(cat "$DIRECTORY_TEMP/local.txt")"
if [ -f "$DIRECTORY_HOME_FOUR/.local/share/applications/appimage-activator.desktop" ]; then
    fail_test "the installer registered the handler although APPIMAGE_INTEGRATION_NO_HANDLER=1"
fi

pass_test "release package and installer"
