#!/bin/sh
#
# Tool-gated test: the update-information value, what it resolves to, and `update --check`.
#
# Prerequisites: mksquashfs, objcopy and od for the synthetic AppImage, and python3 for
# a local HTTP server.  The server is on 127.0.0.1, so no outside network is used; the
# GitHub transport is exercised offline, through the same code path that reads it.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

if ! command -v mksquashfs >/dev/null 2>&1 || ! command -v od >/dev/null 2>&1 \
    || ! command -v objcopy >/dev/null 2>&1; then
    echo "SKIP: mksquashfs, od or objcopy is not available (tool-gated)"
    pass_test "update check (no mksquashfs or objcopy)"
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
    pass_test "update check (no host ELF)"
    exit 0
fi

if ! command -v python3 >/dev/null 2>&1; then
    echo "SKIP: python3 is not available, so no local HTTP server"
    pass_test "update check (no python3)"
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
X-AppImage-Version=1.0.0
ENTRY

build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_PAYLOAD" "$DIRECTORY_TEMP/Probe.AppImage" gzip

# The section goes into the ELF before the payload is appended, the way tests/92 does
# it: objcopy rewriting a file that already carries the payload would move it.
build_with_upd_info() { # <value-file> <output>
    objcopy --add-section ".upd_info=$1" "$FILE_ELF" "$DIRECTORY_TEMP/elf-upd"
    build_synthetic_appimage "$DIRECTORY_TEMP/elf-upd" "$DIRECTORY_PAYLOAD" "$2" gzip
}

printf 'zsync|http://127.0.0.1:8080/Probe-latest-x86_64.AppImage.zsync' \
    > "$DIRECTORY_TEMP/upd_info"
build_with_upd_info "$DIRECTORY_TEMP/upd_info" "$DIRECTORY_TEMP/ProbeUpdate.AppImage"

echo "=== the value is resolved without asking anyone ==="
"$DIRECTORY_BUILD/appimage-inspect" --update-url "$DIRECTORY_TEMP/ProbeUpdate.AppImage" \
    > "$DIRECTORY_TEMP/resolved.txt" 2>&1
grep -q '^update-transport: zsync$' "$DIRECTORY_TEMP/resolved.txt" \
    || fail_test "the zsync transport was not named"
grep -q '^update-request-url: http://127.0.0.1:8080/Probe-latest-x86_64.AppImage.zsync$' \
    "$DIRECTORY_TEMP/resolved.txt" || fail_test "the request URL was not resolved"
grep -q '^update-image-pattern: http://127.0.0.1:8080/Probe-latest-x86_64.AppImage' \
    "$DIRECTORY_TEMP/resolved.txt" || fail_test "the image pattern was not derived"
grep -q '^update-warning: the transport is plain HTTP' "$DIRECTORY_TEMP/resolved.txt" \
    || fail_test "inspect did not warn about the plain HTTP transport: $(cat "$DIRECTORY_TEMP/resolved.txt")"
grep -q '^update-usable: yes$' "$DIRECTORY_TEMP/resolved.txt" \
    || fail_test "a complete value was not called usable"

echo "=== the GitHub transport resolves to its API URL ==="
cat > "$DIRECTORY_PAYLOAD/org.example.Gh.desktop" <<'ENTRY'
[Desktop Entry]
Type=Application
Name=Probe GitHub
Exec=probe %U
Icon=probe
Categories=Utility;
X-AppImage-Version=1.1.1
ENTRY
build_synthetic_appimage "$FILE_ELF" "$DIRECTORY_PAYLOAD" "$DIRECTORY_TEMP/Gh.AppImage" gzip
printf 'gh-releases-zsync|FreeCAD|FreeCAD|latest|FreeCAD*x86_64*.AppImage.zsync' \
    > "$DIRECTORY_TEMP/upd_info_gh"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_gh" "$DIRECTORY_TEMP/GhUpdate.AppImage"
"$DIRECTORY_BUILD/appimage-inspect" --update-url "$DIRECTORY_TEMP/GhUpdate.AppImage" \
    > "$DIRECTORY_TEMP/resolved-gh.txt" 2>&1
grep -q '^update-request-url: https://api.github.com/repos/FreeCAD/FreeCAD/releases/latest$' \
    "$DIRECTORY_TEMP/resolved-gh.txt" || fail_test "latest did not resolve to the API URL"
grep -q '^update-image-pattern: FreeCAD\*x86_64\*.AppImage' "$DIRECTORY_TEMP/resolved-gh.txt" \
    || fail_test "the GitHub image pattern was not derived"

echo "=== explain carries it for the graphical activator ==="
"$DIRECTORY_BUILD/appimage-integrate" explain --json "$DIRECTORY_TEMP/GhUpdate.AppImage" \
    > "$DIRECTORY_TEMP/explain.json" 2>/dev/null || true
python3 - "$DIRECTORY_TEMP/explain.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
assert data["update_usable"] is True, data
assert "FreeCAD/FreeCAD" in data["update_description"], data
assert data["update_problem"] == "", data
print("explain json update fields ok")
PYTHON

echo "=== a value that is not a transport is reported as unusable ==="
printf 'guess' > "$DIRECTORY_TEMP/upd_info_guess"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_guess" "$DIRECTORY_TEMP/Guess.AppImage"
"$DIRECTORY_BUILD/appimage-inspect" --update-url "$DIRECTORY_TEMP/Guess.AppImage" \
    > "$DIRECTORY_TEMP/guess.txt" 2>&1
grep -q '^update-usable: no$' "$DIRECTORY_TEMP/guess.txt" \
    || fail_test "an unknown transport was called usable"
grep -q 'not a transport the AppImage specification defines' "$DIRECTORY_TEMP/guess.txt" \
    || fail_test "the unknown transport was not explained"
if "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Guess.AppImage" \
        > "$DIRECTORY_TEMP/guess-check.txt" 2>&1; then
    fail_test "checking an unusable value succeeded"
fi
grep -q 'not a transport the AppImage specification defines' "$DIRECTORY_TEMP/guess-check.txt" \
    || fail_test "the check did not report the unusable value"

echo "=== the write path refuses a value it cannot check ==="
# Without --check, update is the command that replaces the file; it must still ask the
# transport first, and refuse when the value is not one it can follow.
if "$DIRECTORY_BUILD/appimage-integrate" update --yes "$DIRECTORY_TEMP/Guess.AppImage" \
        > "$DIRECTORY_TEMP/bare.txt" 2>&1; then
    fail_test "update acted on an update information value it cannot check"
fi
grep -q 'cannot check' "$DIRECTORY_TEMP/bare.txt" \
    || fail_test "the refusal does not say why nothing was downloaded"

echo "=== a local zsync server answers the check ==="
DIRECTORY_WWW="$DIRECTORY_TEMP/www"
mkdir -p "$DIRECTORY_WWW"
cat > "$DIRECTORY_WWW/Probe-latest-x86_64.AppImage.zsync" <<'ZSYNC'
zsync: 0.6.2
Filename: Probe-2.0.0-x86_64.AppImage
MTime: Fri, 01 Jan 2027 00:00:00 +0000
Blocksize: 2048
Length: 123456
SHA-1: 0000000000000000000000000000000000000000
ZSYNC
cat > "$DIRECTORY_WWW/Other-latest-x86_64.AppImage.zsync" <<'ZSYNC'
zsync: 0.6.2
Filename: Probe.AppImage
ZSYNC
# The AppImage's own name is ProbeUpdate.AppImage, so the first server names a different
# file and the second names the file that is installed.  The second file's identity
# fields are rewritten below once the installed copy exists.
python3 -m http.server 8080 --bind 127.0.0.1 --directory "$DIRECTORY_WWW" \
    > "$DIRECTORY_TEMP/server.log" 2>&1 &
PID_SERVER=$!
sleep 1

"$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/ProbeUpdate.AppImage" \
    > "$DIRECTORY_TEMP/check.txt" 2>&1 || true
grep -q 'an update is available: 2.0.0' "$DIRECTORY_TEMP/check.txt" \
    || fail_test "the check did not read the version out of the offered name: $(cat "$DIRECTORY_TEMP/check.txt")"
grep -q 'Filename differs: offered Probe-2.0.0-x86_64.AppImage' "$DIRECTORY_TEMP/check.txt" \
    || fail_test "the check did not compare the offered file name: $(cat "$DIRECTORY_TEMP/check.txt")"
grep -q 'Length differs: offered 123456' "$DIRECTORY_TEMP/check.txt" \
    || fail_test "the check did not compare Length: $(cat "$DIRECTORY_TEMP/check.txt")"
grep -q 'SHA-1 differs: offered 0000000000000000000000000000000000000000' \
    "$DIRECTORY_TEMP/check.txt" \
    || fail_test "the check did not compare SHA-1: $(cat "$DIRECTORY_TEMP/check.txt")"
grep -q 'MTime differs: offered Fri, 01 Jan 2027 00:00:00 +0000' \
    "$DIRECTORY_TEMP/check.txt" \
    || fail_test "the check did not compare MTime: $(cat "$DIRECTORY_TEMP/check.txt")"
grep -q '^  warning: the transport is plain HTTP' "$DIRECTORY_TEMP/check.txt" \
    || fail_test "the plain HTTP transport was not reported: $(cat "$DIRECTORY_TEMP/check.txt")"

# The zsync file names Probe.AppImage and gives the installed copy's own identity, so
# the check must say the transport offers the file that is installed.
mkdir -p "$DIRECTORY_TEMP/same"
touch -d '2026-01-02 03:04:05 UTC' "$DIRECTORY_TEMP/same/Probe.AppImage" 2>/dev/null || true
printf 'zsync|http://127.0.0.1:8080/Other-latest-x86_64.AppImage.zsync' \
    > "$DIRECTORY_TEMP/upd_info_same"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_same" "$DIRECTORY_TEMP/same/Probe.AppImage"
touch -d '2026-01-02 03:04:05 UTC' "$DIRECTORY_TEMP/same/Probe.AppImage"
cat > "$DIRECTORY_WWW/Other-latest-x86_64.AppImage.zsync" <<ZSYNC
zsync: 0.6.2
Filename: Probe.AppImage
Length: $(stat -c %s "$DIRECTORY_TEMP/same/Probe.AppImage")
SHA-1: $(sha1sum "$DIRECTORY_TEMP/same/Probe.AppImage" | cut -d' ' -f1)
MTime: Fri, 02 Jan 2026 03:04:05 +0000
ZSYNC
"$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/same/Probe.AppImage" \
    > "$DIRECTORY_TEMP/same.txt" 2>&1
grep -q 'up to date: the transport offers the file that is installed' "$DIRECTORY_TEMP/same.txt" \
    || fail_test "the check did not recognise the installed file identity: $(cat "$DIRECTORY_TEMP/same.txt")"

# Each identity field on its own is enough to tell the offered file apart when the name
# carries no version.
check_identity_mismatch() { # <short name> <offered name> <expected detail> <header lines>
    directory="$DIRECTORY_TEMP/$1"
    mkdir -p "$directory"
    printf 'zsync|http://127.0.0.1:8080/%s-latest-x86_64.AppImage.zsync' "$1" \
        > "$DIRECTORY_TEMP/upd_info_$1"
    build_with_upd_info "$DIRECTORY_TEMP/upd_info_$1" "$directory/Probe.AppImage"
    touch -d '2026-01-02 03:04:05 UTC' "$directory/Probe.AppImage"
    cat > "$DIRECTORY_WWW/$1-latest-x86_64.AppImage.zsync" <<ZSYNC
zsync: 0.6.2
Filename: $2
$4
ZSYNC
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$directory/Probe.AppImage" \
        > "$DIRECTORY_TEMP/$1.txt" 2>&1 || true
    grep -qF -- "a different file is offered: $2" "$DIRECTORY_TEMP/$1.txt" \
        || fail_test "$1 did not report an offered different file: $(cat "$DIRECTORY_TEMP/$1.txt")"
    grep -qF -- "$3" "$DIRECTORY_TEMP/$1.txt" \
        || fail_test "$1 did not report $3: $(cat "$DIRECTORY_TEMP/$1.txt")"
    grep -q 'the transport names no version' "$DIRECTORY_TEMP/$1.txt" \
        || fail_test "$1 claimed a version the transport does not name"
}
check_identity_mismatch Length Probe.AppImage 'Length differs: offered 111' 'Length: 111'
check_identity_mismatch Sha1 Probe.AppImage \
    'SHA-1 differs: offered 0000000000000000000000000000000000000000' \
    'SHA-1: 0000000000000000000000000000000000000000'
check_identity_mismatch Mtime Probe.AppImage \
    'MTime differs: offered Fri, 01 Jan 2027 00:00:00 +0000' \
    'MTime: Fri, 01 Jan 2027 00:00:00 +0000'
check_identity_mismatch BadMtime Probe.AppImage \
    'MTime is not a date this tool can parse: Fri, 32 Jan 2027 00:00:00 +0000' \
    'MTime: Fri, 32 Jan 2027 00:00:00 +0000'
check_identity_mismatch WrongDay Probe.AppImage \
    'MTime is not a date this tool can parse: Mon, 01 Jan 2027 00:00:00 +0000' \
    'MTime: Mon, 01 Jan 2027 00:00:00 +0000'
check_identity_mismatch Filename ProbeCopy.AppImage \
    'Filename differs: offered ProbeCopy.AppImage' ''

echo "=== update --check --json reports the fields ==="
"$DIRECTORY_BUILD/appimage-integrate" update --check --json \
    "$DIRECTORY_TEMP/ProbeUpdate.AppImage" > "$DIRECTORY_TEMP/check.json" 2>&1
python3 - "$DIRECTORY_TEMP/check.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
assert len(data["checks"]) == 1, data
check = data["checks"][0]
assert check["appimage_asset"] == "Probe-2.0.0-x86_64.AppImage", check
assert check["appimage_asset_size"] == 123456, check
assert check["installed_version"] == "1.0.0", check
assert check["latest_version"] == "2.0.0", check
assert check["update_available"] is True, check
assert check["zsync_sha1"] == "0000000000000000000000000000000000000000", check
assert check["zsync_mtime"] == "Fri, 01 Jan 2027 00:00:00 +0000", check
assert check["warning"].startswith("the transport is plain HTTP"), check
assert check["problem"] == "", check
print("update check json ok")
PYTHON

echo "=== GitHub API encoding, pagination, drafts, tokens, and errors ==="
cat > "$DIRECTORY_TEMP/upd_info_encoded" <<'VALUE'
gh-releases-zsync|Some Owner|Some Repo|v1.0+tag|Probe*x86_64*.AppImage.zsync
VALUE
build_with_upd_info "$DIRECTORY_TEMP/upd_info_encoded" "$DIRECTORY_TEMP/Encoded.AppImage"
"$DIRECTORY_BUILD/appimage-inspect" --update-url "$DIRECTORY_TEMP/Encoded.AppImage" \
    > "$DIRECTORY_TEMP/encoded.txt" 2>&1
grep -q '^update-request-url: https://api.github.com/repos/Some%20Owner/Some%20Repo/releases/tags/v1.0%2Btag$' \
    "$DIRECTORY_TEMP/encoded.txt" \
    || fail_test "GitHub owner, repository or tag was not URL-encoded: $(cat "$DIRECTORY_TEMP/encoded.txt")"

DIRECTORY_FAKE_CURL="$DIRECTORY_TEMP/fakecurl"
mkdir -p "$DIRECTORY_FAKE_CURL"
cat > "$DIRECTORY_FAKE_CURL/curl" <<'FAKECURL'
#!/bin/sh
if [ -n "${FAKE_CURL_LOG:-}" ]; then
    for arg_log in "$@"; do
        case "$arg_log" in
            --proto|--proto-redir|'=http,https')
                printf 'arg=%s\n' "$arg_log" >> "$FAKE_CURL_LOG" ;;
        esac
    done
fi
url=
header=
ALL_HEADERS=
for arg in "$@"; do
    case "$arg" in
        *Authorization*) [ -n "${FAKE_CURL_LOG:-}" ] && printf 'argv-leak=%s\n' "$arg" >> "$FAKE_CURL_LOG" ;;
    esac
done
while [ $# -gt 0 ]; do
    case "$1" in
        -H) header=$2; ALL_HEADERS="$ALL_HEADERS $header"; [ -n "${FAKE_CURL_LOG:-}" ] && printf '%s\n' "$header" >> "$FAKE_CURL_LOG"; shift ;;
        -K)
            config_file=$2
            if [ -f "$config_file" ]; then
                config_mode=$(stat -c '%a' "$config_file" 2>/dev/null || echo unknown)
                [ -n "${FAKE_CURL_LOG:-}" ] && printf 'config-mode=%s\n' "$config_mode" >> "$FAKE_CURL_LOG"
                while IFS= read -r config_line; do
                    case "$config_line" in
                        'header = "'*'"')
                            header=${config_line#'header = "'}
                            header=${header%'"'}
                            ALL_HEADERS="$ALL_HEADERS $header"
                            [ -n "${FAKE_CURL_LOG:-}" ] && printf '%s\n' "$header" >> "$FAKE_CURL_LOG"
                            ;;
                    esac
                done < "$config_file"
            fi
            shift ;;
        -D|-r|-o|--max-time) shift ;;
        http://*|https://*) url=$1 ;;
    esac
    shift
done
[ -n "${FAKE_CURL_LOG:-}" ] && printf 'url=%s\n' "$url" >> "$FAKE_CURL_LOG"
emit_json() { # <status line> <extra headers> <body>
    printf '%b\r\n%b\r\n\r\n%s' "$1" "$2" "$3"
}
case "$url" in
    "https://api.github.com/repos/Owner/Repo/releases?per_page=20")
        emit_json "HTTP/1.1 200 OK" \
            'Link: <https://api.github.com/repos/Owner/Repo/releases?per_page=20&page=2>; rel="next"' \
            '[{"tag_name":"v9.9.9","prerelease":true,"draft":true,"assets":[{"name":"Probe-9.9.9-x86_64.AppImage.zsync","size":100,"browser_download_url":"https://example.invalid/9.zsync"},{"name":"Probe-9.9.9-x86_64.AppImage","size":100,"browser_download_url":"https://example.invalid/9.AppImage"}]},{"tag_name":"v1.0.0","prerelease":false,"draft":false,"assets":[]}]' ;;
    "https://api.github.com/repos/Owner/Repo/releases?per_page=20&page=2")
        emit_json "HTTP/1.1 200 OK" '' \
            '[{"tag_name":"v2.0.0","prerelease":true,"draft":false,"assets":[{"name":"Probe-2.0.0-x86_64.AppImage.zsync","size":100,"browser_download_url":"https://example.invalid/Probe-2.0.0-x86_64.AppImage.zsync"},{"name":"Probe-2.0.0-x86_64.AppImage","size":123456,"browser_download_url":"https://example.invalid/Probe-2.0.0-x86_64.AppImage"}]}]' ;;
    "https://api.github.com/repos/RateOwner/RateRepo/releases/latest")
        emit_json "HTTP/1.1 403 Forbidden" \
            'X-RateLimit-Remaining: 0\r\nX-RateLimit-Reset: 1800000000' \
            '{"message":"API rate limit exceeded for 127.0.0.1."}' ;;
    "https://api.github.com/repos/NotFoundOwner/NotFoundRepo/releases/latest")
        emit_json "HTTP/1.1 404 Not Found" '' '{"message":"Not Found"}' ;;
    "https://api.github.com/repos/SkipOwner/SkipRepo/releases?per_page=20")
        emit_json "HTTP/1.1 200 OK" '' \
            '[{"tag_name":"v3.0.0-beta","prerelease":true,"draft":false,"assets":[{"name":"Other-3.0.0-x86_64.AppImage.zsync","size":100,"browser_download_url":"https://example.invalid/Other-3.0.0-x86_64.AppImage.zsync"},{"name":"Other-3.0.0-x86_64.AppImage","size":100,"browser_download_url":"https://example.invalid/Other-3.0.0-x86_64.AppImage"}]},{"tag_name":"v2.0.0","prerelease":false,"draft":false,"assets":[{"name":"Probe-2.0.0-x86_64.AppImage.zsync","size":100,"browser_download_url":"https://example.invalid/Probe-2.0.0-x86_64.AppImage.zsync"},{"name":"Probe-2.0.0-x86_64.AppImage","size":123456,"browser_download_url":"https://example.invalid/Probe-2.0.0-x86_64.AppImage"}]}]' ;;
    "https://api.github.com/repos/PreOwner/PreRepo/releases?per_page=20")
        emit_json "HTTP/1.1 200 OK" '' \
            '[{"tag_name":"v3.0.0-beta1","prerelease":true,"draft":false,"assets":[{"name":"Other-3.0.0-beta1-x86_64.AppImage.zsync","size":100,"browser_download_url":"https://example.invalid/Other.zsync"},{"name":"Other-3.0.0-beta1-x86_64.AppImage","size":100,"browser_download_url":"https://example.invalid/Other.AppImage"}]},{"tag_name":"v3.0.0-beta2","prerelease":true,"draft":false,"assets":[{"name":"Probe-3.0.0-beta2-x86_64.AppImage.zsync","size":100,"browser_download_url":"https://example.invalid/Probe-3.0.0-beta2-x86_64.AppImage.zsync"},{"name":"Probe-3.0.0-beta2-x86_64.AppImage","size":123456,"browser_download_url":"https://example.invalid/Probe-3.0.0-beta2-x86_64.AppImage"}]}]' ;;
    "https://api.github.com/repos/NotesOwner/NotesRepo/releases/latest")
        emit_json "HTTP/1.1 200 OK" '' \
            '{"tag_name":"v5.0.0","prerelease":false,"draft":false,"body":"Note line 1\nNote line 2\nNote line 3\nNote line 4\nNote line 5\nNote line 6\nNote line 7\nNote line 8\nNote line 9\nNote line 10\nNote line 11\nNote line 12\nNote line 13\nNote line 14\nNote line 15\nNote line 16\nNote line 17\nNote line 18\nNote line 19\nNote line 20\nNote line 21\nNote line 22\nNote line 23\nNote line 24\nNote line 25","assets":[{"name":"Probe-5.0.0-x86_64.AppImage.zsync","size":100,"browser_download_url":"https://example.invalid/Probe-5.0.0-x86_64.AppImage.zsync"},{"name":"Probe-5.0.0-x86_64.AppImage","size":123456,"browser_download_url":"https://example.invalid/Probe-5.0.0-x86_64.AppImage"}]}' ;;
    "https://api.github.com/repos/SizeOwner/SizeRepo/releases/latest")
        emit_json "HTTP/1.1 200 OK" '' \
            '{"tag_name":"v2.0.0","prerelease":false,"draft":false,"assets":[{"name":"Probe-2.0.0-x86_64.AppImage.zsync","size":18446744073709551616,"browser_download_url":"https://example.invalid/Probe-2.0.0-x86_64.AppImage.zsync"},{"name":"Probe-2.0.0-x86_64.AppImage","size":-5,"browser_download_url":"https://example.invalid/Probe-2.0.0-x86_64.AppImage"}]}' ;;
    "https://example.invalid/badlength.AppImage.zsync")
        emit_json "HTTP/1.1 200 OK" '' \
            'zsync: 0.6.2
Filename: Probe-2.0.0-x86_64.AppImage
Length: 12x' ;;
    "https://example.invalid/dotdot.AppImage.zsync")
        emit_json "HTTP/1.1 200 OK" '' \
            'zsync: 0.6.2
Filename: ../Probe-2.0.0-x86_64.AppImage' ;;
    "https://example.invalid/huge.AppImage.zsync")
        trap '' TERM
        printf 'HTTP/1.1 200 OK\r\n\r\n'
        printf 'zsync: 0.6.2\nFilename: Probe-2.0.0-x86_64.AppImage\n'
        python3 -c 'import sys; sys.stdout.buffer.write(b"x" * (17 * 1024 * 1024))'
        while :; do :; done ;;
    "https://api.github.com/repos/CacheOwner/CacheRepo/releases/latest")
        case "$ALL_HEADERS" in
            *"If-None-Match:"*)
                emit_json "HTTP/1.1 304 Not Modified" 'ETag: W/"cache-1"' '' ;;
            *)
                emit_json "HTTP/1.1 200 OK" 'ETag: W/"cache-1"' \
                    '{"tag_name":"v7.0.0","prerelease":false,"draft":false,"assets":[{"name":"Probe-7.0.0-x86_64.AppImage.zsync","size":100,"browser_download_url":"https://example.invalid/Probe-7.0.0-x86_64.AppImage.zsync"},{"name":"Probe-7.0.0-x86_64.AppImage","size":123456,"browser_download_url":"https://example.invalid/Probe-7.0.0-x86_64.AppImage"}]}' ;;
        esac ;;
    "https://example.invalid/downgrade.AppImage.zsync")
        emit_json "HTTP/1.1 200 OK" '' \
            'zsync: 0.6.2
Filename: Probe-2.0.0-x86_64.AppImage
URL: http://example.invalid/Probe-2.0.0-x86_64.AppImage' ;;
    "https://example.invalid/lie.AppImage.zsync")
        emit_json "HTTP/1.1 200 OK" '' \
            'zsync: 0.6.2
Filename: Lie-2.0.0-x86_64.AppImage
URL: file:///etc/passwd' ;;
    "https://example.invalid/relative.AppImage.zsync")
        emit_json "HTTP/1.1 200 OK" '' \
            'zsync: 0.6.2
Filename: Probe-2.0.0-x86_64.AppImage
URL: //example.invalid/Probe-2.0.0-x86_64.AppImage' ;;
    "https://api.github.com/repos/InsecureOwner/InsecureRepo/releases?per_page=20")
        emit_json "HTTP/1.1 200 OK" \
            'Link: <http://api.github.com/repos/InsecureOwner/InsecureRepo/releases?per_page=20&page=2>; rel="next"' \
            '[{"tag_name":"v1.0.0","prerelease":false,"draft":false,"assets":[]}]' ;;
    "https://api.github.com/repos/EvilOwner/EvilRepo/releases?per_page=20")
        emit_json "HTTP/1.1 200 OK" \
            'Link: <https://api.evil.example/next>; rel="next"' \
            '[{"tag_name":"v1.0.0","prerelease":false,"draft":false,"assets":[]}]' ;;
    *) printf 'fake curl: unexpected URL %s\n' "$url" >&2; exit 22 ;;
esac
FAKECURL
chmod 755 "$DIRECTORY_FAKE_CURL/curl"

echo "=== pling-v1-zsync is refused with its stable reason, without a request ==="
PLING_REASON='pling-v1-zsync has no documented stable unauthenticated product lookup API'
printf 'pling-v1-zsync|1623134|Probe-*-x86_64.AppImage' > "$DIRECTORY_TEMP/upd_info_pling"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_pling" "$DIRECTORY_TEMP/Pling.AppImage"
"$DIRECTORY_BUILD/appimage-inspect" --update-url "$DIRECTORY_TEMP/Pling.AppImage" \
    > "$DIRECTORY_TEMP/pling-inspect.txt" 2>&1
grep -q '^update-transport: pling-v1-zsync$' "$DIRECTORY_TEMP/pling-inspect.txt" \
    || fail_test "inspect did not name the pling transport"
grep -qF 'update-description: Pling product 1623134, file Probe-*-x86_64.AppImage' \
    "$DIRECTORY_TEMP/pling-inspect.txt" \
    || fail_test "inspect did not describe the pling fields"
grep -qF 'update-image-pattern: Probe-*-x86_64.AppImage' "$DIRECTORY_TEMP/pling-inspect.txt" \
    || fail_test "inspect did not keep the pling file pattern"
grep -q '^update-usable: no$' "$DIRECTORY_TEMP/pling-inspect.txt" \
    || fail_test "pling was called usable"
grep -qF "update-problem: $PLING_REASON" "$DIRECTORY_TEMP/pling-inspect.txt" \
    || fail_test "inspect did not report the stable pling refusal reason: $(cat "$DIRECTORY_TEMP/pling-inspect.txt")"

PLING_LOG="$DIRECTORY_TEMP/pling-curl.log"
rm -f "$PLING_LOG"
if env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        FAKE_CURL_LOG="$PLING_LOG" \
        "$DIRECTORY_BUILD/appimage-integrate" update --check \
        "$DIRECTORY_TEMP/Pling.AppImage" > "$DIRECTORY_TEMP/pling-check.txt" 2>&1; then
    fail_test "checking a pling-v1-zsync value succeeded"
fi
grep -qF "$PLING_REASON" "$DIRECTORY_TEMP/pling-check.txt" \
    || fail_test "update --check did not report the stable pling refusal reason: $(cat "$DIRECTORY_TEMP/pling-check.txt")"
if [ -e "$PLING_LOG" ]; then
    fail_test "pling-v1-zsync invoked the HTTP client: $(cat "$PLING_LOG")"
fi
env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
    FAKE_CURL_LOG="$PLING_LOG" \
    "$DIRECTORY_BUILD/appimage-integrate" update --check --json \
    "$DIRECTORY_TEMP/Pling.AppImage" > "$DIRECTORY_TEMP/pling-check.json" 2>&1 || true
grep -qF "$PLING_REASON" "$DIRECTORY_TEMP/pling-check.json" \
    || fail_test "update --check --json dropped the stable pling refusal reason"
if [ -e "$PLING_LOG" ]; then
    fail_test "pling-v1-zsync --json invoked the HTTP client"
fi
PLING_SUM_BEFORE=$(sha256sum "$DIRECTORY_TEMP/Pling.AppImage" | cut -d' ' -f1)
if env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        FAKE_CURL_LOG="$PLING_LOG" \
        "$DIRECTORY_BUILD/appimage-integrate" update --yes \
        "$DIRECTORY_TEMP/Pling.AppImage" > "$DIRECTORY_TEMP/pling-update.txt" 2>&1; then
    fail_test "updating from a pling-v1-zsync value succeeded"
fi
grep -qF "$PLING_REASON" "$DIRECTORY_TEMP/pling-update.txt" \
    || fail_test "update did not report the stable pling refusal reason"
if [ -e "$PLING_LOG" ]; then
    fail_test "pling-v1-zsync update invoked the HTTP client"
fi
PLING_SUM_AFTER=$(sha256sum "$DIRECTORY_TEMP/Pling.AppImage" | cut -d' ' -f1)
if [ "$PLING_SUM_BEFORE" != "$PLING_SUM_AFTER" ]; then
    fail_test "a refused pling update changed the AppImage"
fi

FAKE_LOG="$DIRECTORY_TEMP/fake-curl.log"
: > "$FAKE_LOG"
cat > "$DIRECTORY_TEMP/upd_info_pages" <<'VALUE'
gh-releases-zsync|Owner|Repo|latest-pre|Probe*x86_64*.AppImage.zsync
VALUE
build_with_upd_info "$DIRECTORY_TEMP/upd_info_pages" "$DIRECTORY_TEMP/Pages.AppImage"
env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
    FAKE_CURL_LOG="$FAKE_LOG" GITHUB_TOKEN=secret-token \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Pages.AppImage" \
    > "$DIRECTORY_TEMP/pages.txt" 2>&1
grep -q 'an update is available: 2.0.0' "$DIRECTORY_TEMP/pages.txt" \
    || fail_test "a later release-list page was not read: $(cat "$DIRECTORY_TEMP/pages.txt")"
if grep -q '9.9.9' "$DIRECTORY_TEMP/pages.txt"; then
    fail_test "a draft release was offered: $(cat "$DIRECTORY_TEMP/pages.txt")"
fi
grep -q 'page=2' "$FAKE_LOG" \
    || fail_test "the next release-list page was not requested: $(cat "$FAKE_LOG")"
grep -q 'Authorization: Bearer secret-token' "$FAKE_LOG" \
    || fail_test "the GitHub token from the environment was not sent: $(cat "$FAKE_LOG")"
grep -q '^config-mode=600$' "$FAKE_LOG" \
    || fail_test "the curl config file was not mode 0600: $(cat "$FAKE_LOG")"
if grep -q '^argv-leak=' "$FAKE_LOG"; then
    fail_test "the GitHub token appeared in curl process arguments: $(cat "$FAKE_LOG")"
fi
grep -q '^arg=--proto$' "$FAKE_LOG" \
    || fail_test "curl was not restricted to a protocol allowlist: $(cat "$FAKE_LOG")"
grep -q '^arg=--proto-redir$' "$FAKE_LOG" \
    || fail_test "curl redirects were not restricted to a protocol allowlist: $(cat "$FAKE_LOG")"
if [ "$(grep -c '^arg==http,https$' "$FAKE_LOG")" -lt 2 ]; then
    fail_test "curl was not restricted to http and https: $(cat "$FAKE_LOG")"
fi
if grep -q 'secret-token' "$DIRECTORY_TEMP/pages.txt"; then
    fail_test "the GitHub token was leaked in the report"
fi
if grep -q 'plain HTTP' "$DIRECTORY_TEMP/pages.txt"; then
    fail_test "the GitHub check warned about plain HTTP for an https transport"
fi

echo "=== an HTTPS zsync redirecting its URL to plain HTTP warns ==="
printf 'zsync|https://example.invalid/downgrade.AppImage.zsync' > "$DIRECTORY_TEMP/upd_info_downgrade"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_downgrade" "$DIRECTORY_TEMP/Downgrade.AppImage"
env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Downgrade.AppImage" \
    > "$DIRECTORY_TEMP/downgrade.txt" 2>&1
grep -q '^  warning: the transport is plain HTTP' "$DIRECTORY_TEMP/downgrade.txt" \
    || fail_test "an HTTPS zsync with an http:// URL target did not warn: $(cat "$DIRECTORY_TEMP/downgrade.txt")"

echo "=== a transport that names a non-HTTP URL is refused ==="
printf 'zsync|https://example.invalid/lie.AppImage.zsync' > "$DIRECTORY_TEMP/upd_info_lie"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_lie" "$DIRECTORY_TEMP/Lie.AppImage"
LIE_SUM_BEFORE=$(sha256sum "$DIRECTORY_TEMP/Lie.AppImage" | cut -d' ' -f1)
if env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Lie.AppImage" \
        > "$DIRECTORY_TEMP/lie.txt" 2>&1; then
    fail_test "a zsync file naming a file:// URL passed the check"
fi
grep -q 'non-HTTP URL' "$DIRECTORY_TEMP/lie.txt" \
    || fail_test "the refusal does not name the non-HTTP URL: $(cat "$DIRECTORY_TEMP/lie.txt")"
if env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        "$DIRECTORY_BUILD/appimage-integrate" update --yes "$DIRECTORY_TEMP/Lie.AppImage" \
        > "$DIRECTORY_TEMP/lie-update.txt" 2>&1; then
    fail_test "update acted on a transport naming a file:// URL"
fi
LIE_SUM_AFTER=$(sha256sum "$DIRECTORY_TEMP/Lie.AppImage" | cut -d' ' -f1)
if [ "$LIE_SUM_BEFORE" != "$LIE_SUM_AFTER" ]; then
    fail_test "the refused update changed the AppImage"
fi

echo "=== a GitHub next page outside GitHub is not followed ==="
printf 'gh-releases-zsync|EvilOwner|EvilRepo|latest-all|Probe*x86_64*.AppImage.zsync' \
    > "$DIRECTORY_TEMP/upd_info_evil"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_evil" "$DIRECTORY_TEMP/Evil.AppImage"
EVIL_LOG="$DIRECTORY_TEMP/evil-curl.log"
: > "$EVIL_LOG"
if env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        FAKE_CURL_LOG="$EVIL_LOG" \
        "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Evil.AppImage" \
        > "$DIRECTORY_TEMP/evil.txt" 2>&1; then
    fail_test "a next page outside GitHub was followed"
fi
grep -q 'outside GitHub' "$DIRECTORY_TEMP/evil.txt" \
    || fail_test "the refusal does not say the next page was outside GitHub: $(cat "$DIRECTORY_TEMP/evil.txt")"
if grep -q 'evil.example' "$EVIL_LOG"; then
    fail_test "the check requested the next page outside GitHub: $(cat "$EVIL_LOG")"
fi

echo "=== a malformed zsync Length and an invalid asset size are not trusted ==="
printf 'zsync|https://example.invalid/badlength.AppImage.zsync' > "$DIRECTORY_TEMP/upd_info_badlength"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_badlength" "$DIRECTORY_TEMP/BadLength.AppImage"
if env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/BadLength.AppImage" \
        > "$DIRECTORY_TEMP/badlength.txt" 2>&1; then
    fail_test "a malformed zsync Length was accepted"
fi
grep -q "Length is not a decimal number" "$DIRECTORY_TEMP/badlength.txt" \
    || fail_test "the malformed Length was not reported: $(cat "$DIRECTORY_TEMP/badlength.txt")"
printf 'gh-releases-zsync|SizeOwner|SizeRepo|latest|Probe*x86_64*.AppImage.zsync' \
    > "$DIRECTORY_TEMP/upd_info_size"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_size" "$DIRECTORY_TEMP/Size.AppImage"
env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
    "$DIRECTORY_BUILD/appimage-integrate" update --check --json "$DIRECTORY_TEMP/Size.AppImage" \
    > "$DIRECTORY_TEMP/size.json" 2>&1
python3 - "$DIRECTORY_TEMP/size.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
check = data["checks"][0]
assert check["latest_version"] == "2.0.0", check
assert check["appimage_asset_size"] == 0, check
assert check["zsync_asset_size"] == 0, check
assert check["problem"] == "", check
print("invalid asset size ignored ok")
PYTHON

echo "=== a zsync Filename that is a parent directory is refused ==="
printf 'zsync|https://example.invalid/dotdot.AppImage.zsync' > "$DIRECTORY_TEMP/upd_info_dotdot"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_dotdot" "$DIRECTORY_TEMP/DotDot.AppImage"
if env -u DESKTOPINTEGRATION -u GITHUB_TOKEN -u GH_TOKEN \
        PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/DotDot.AppImage" \
        > "$DIRECTORY_TEMP/dotdot.txt" 2>&1; then
    fail_test "a zsync Filename of .. was accepted"
fi
grep -q 'unusable Filename' "$DIRECTORY_TEMP/dotdot.txt" \
    || fail_test "the unusable Filename was not reported: $(cat "$DIRECTORY_TEMP/dotdot.txt")"

echo "=== an oversized HTTP response is refused ==="
printf 'zsync|https://example.invalid/huge.AppImage.zsync' > "$DIRECTORY_TEMP/upd_info_huge"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_huge" "$DIRECTORY_TEMP/Huge.AppImage"
if env -u DESKTOPINTEGRATION -u GITHUB_TOKEN -u GH_TOKEN \
        PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Huge.AppImage" \
        > "$DIRECTORY_TEMP/huge.txt" 2>&1; then
    fail_test "an oversized HTTP response was accepted"
fi
grep -q 'the response is larger than 16777216 bytes' "$DIRECTORY_TEMP/huge.txt" \
    || fail_test "the oversized response was not named: $(cat "$DIRECTORY_TEMP/huge.txt")"

echo "=== a GitHub next page over plain HTTP is not followed ==="
printf 'gh-releases-zsync|InsecureOwner|InsecureRepo|latest-all|Probe*x86_64*.AppImage.zsync' \
    > "$DIRECTORY_TEMP/upd_info_insecure"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_insecure" "$DIRECTORY_TEMP/Insecure.AppImage"
INSECURE_LOG="$DIRECTORY_TEMP/insecure-curl.log"
: > "$INSECURE_LOG"
if env -u DESKTOPINTEGRATION -u GITHUB_TOKEN -u GH_TOKEN \
        PATH="$DIRECTORY_FAKE_CURL:$PATH" FAKE_CURL_LOG="$INSECURE_LOG" \
        "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Insecure.AppImage" \
        > "$DIRECTORY_TEMP/insecure.txt" 2>&1; then
    fail_test "a next page over plain HTTP was followed"
fi
grep -q 'not HTTPS' "$DIRECTORY_TEMP/insecure.txt" \
    || fail_test "the refusal does not say the next page was not HTTPS: $(cat "$DIRECTORY_TEMP/insecure.txt")"
if grep -q '&page=2' "$INSECURE_LOG"; then
    fail_test "the check requested the next page over plain HTTP: $(cat "$INSECURE_LOG")"
fi

echo "=== a protocol-relative URL reference takes the base scheme ==="
printf 'zsync|https://example.invalid/relative.AppImage.zsync' > "$DIRECTORY_TEMP/upd_info_relative"
build_with_upd_info "$DIRECTORY_TEMP/upd_info_relative" "$DIRECTORY_TEMP/Relative.AppImage"
env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
    "$DIRECTORY_BUILD/appimage-integrate" update --dry-run \
    "$DIRECTORY_TEMP/Relative.AppImage" > "$DIRECTORY_TEMP/relative.txt" 2>&1
grep -q 'download: https://example.invalid/Probe-2.0.0-x86_64.AppImage' \
    "$DIRECTORY_TEMP/relative.txt" \
    || fail_test "the protocol-relative URL was not resolved against the base scheme: $(cat "$DIRECTORY_TEMP/relative.txt")"

cat > "$DIRECTORY_TEMP/upd_info_rate" <<'VALUE'
gh-releases-zsync|RateOwner|RateRepo|latest|Probe*x86_64*.AppImage.zsync
VALUE
build_with_upd_info "$DIRECTORY_TEMP/upd_info_rate" "$DIRECTORY_TEMP/Rate.AppImage"
if env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        FAKE_CURL_LOG="$FAKE_LOG" GITHUB_TOKEN=secret-token \
        "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Rate.AppImage" \
        > "$DIRECTORY_TEMP/rate.txt" 2>&1; then
    fail_test "a rate-limited GitHub API check succeeded"
fi
grep -q 'GitHub API rate limit exceeded' "$DIRECTORY_TEMP/rate.txt" \
    || fail_test "the rate limit was not named: $(cat "$DIRECTORY_TEMP/rate.txt")"
grep -q 'resetting at ' "$DIRECTORY_TEMP/rate.txt" \
    || fail_test "the rate-limit reset time was not reported: $(cat "$DIRECTORY_TEMP/rate.txt")"
grep -q 'GITHUB_TOKEN' "$DIRECTORY_TEMP/rate.txt" \
    || fail_test "the rate-limit message did not suggest a token: $(cat "$DIRECTORY_TEMP/rate.txt")"
grep -q 'also rate-limited' "$DIRECTORY_TEMP/rate.txt" \
    || fail_test "the rate-limit message did not note the supplied token: $(cat "$DIRECTORY_TEMP/rate.txt")"
if grep -q 'secret-token' "$DIRECTORY_TEMP/rate.txt"; then
    fail_test "the GitHub token was leaked in a rate-limit report"
fi

echo "=== gh auth token fallback validates exit status and characters ==="
DIRECTORY_FAKE_GH="$DIRECTORY_TEMP/fakegh"
mkdir -p "$DIRECTORY_FAKE_GH"
cat > "$DIRECTORY_FAKE_GH/gh" <<'FAKEGH'
#!/bin/sh
if [ "$1" = "auth" ] && [ "$2" = "token" ]; then
    if [ -n "${FAKE_GH_HUGE:-}" ]; then
        trap '' TERM
        dd if=/dev/zero bs=1024 count=2048 2>/dev/null | tr '\0' 'x'
        while :; do :; done
    fi
    if [ -n "${FAKE_GH_OUTPUT:-}" ]; then
        printf '%b' "$FAKE_GH_OUTPUT"
    fi
    exit "${FAKE_GH_EXIT:-0}"
fi
exit 1
FAKEGH
chmod 755 "$DIRECTORY_FAKE_GH/gh"
GH_LOG="$DIRECTORY_TEMP/fake-gh-curl.log"
: > "$GH_LOG"
env -u DESKTOPINTEGRATION -u GITHUB_TOKEN -u GH_TOKEN \
    PATH="$DIRECTORY_FAKE_CURL:$DIRECTORY_FAKE_GH:$PATH" \
    FAKE_CURL_LOG="$GH_LOG" FAKE_GH_OUTPUT='gh-cli-token\n' FAKE_GH_EXIT=0 \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Pages.AppImage" \
    > "$DIRECTORY_TEMP/gh-ok.txt" 2>&1
grep -q 'Authorization: Bearer gh-cli-token' "$GH_LOG" \
    || fail_test "gh auth token fallback did not authenticate: $(cat "$GH_LOG")"
if grep -q 'gh-cli-token' "$DIRECTORY_TEMP/gh-ok.txt"; then
    fail_test "gh auth token leaked into the report"
fi
: > "$GH_LOG"
env -u DESKTOPINTEGRATION -u GITHUB_TOKEN -u GH_TOKEN \
    PATH="$DIRECTORY_FAKE_CURL:$DIRECTORY_FAKE_GH:$PATH" \
    FAKE_CURL_LOG="$GH_LOG" FAKE_GH_HUGE=1 \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Pages.AppImage" \
    > "$DIRECTORY_TEMP/gh-huge.txt" 2>&1 \
    || fail_test "a check with huge gh auth token output failed: $(cat "$DIRECTORY_TEMP/gh-huge.txt")"
grep -q 'an update is available: 2.0.0' "$DIRECTORY_TEMP/gh-huge.txt" \
    || fail_test "the check did not continue after huge gh output: $(cat "$DIRECTORY_TEMP/gh-huge.txt")"
if grep -q 'Authorization:' "$GH_LOG"; then
    fail_test "huge gh auth token output was sent as a token: $(cat "$GH_LOG")"
fi
: > "$GH_LOG"
env -u DESKTOPINTEGRATION -u GH_TOKEN GITHUB_TOKEN=env-wins \
    PATH="$DIRECTORY_FAKE_CURL:$DIRECTORY_FAKE_GH:$PATH" \
    FAKE_CURL_LOG="$GH_LOG" FAKE_GH_OUTPUT='gh-cli-token\n' FAKE_GH_EXIT=0 \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Pages.AppImage" \
    > "$DIRECTORY_TEMP/gh-env.txt" 2>&1
grep -q 'Authorization: Bearer env-wins' "$GH_LOG" \
    || fail_test "GITHUB_TOKEN did not take precedence over gh auth token: $(cat "$GH_LOG")"
if grep -q 'gh-cli-token' "$GH_LOG"; then
    fail_test "gh auth token was sent instead of GITHUB_TOKEN"
fi
: > "$GH_LOG"
env -u DESKTOPINTEGRATION GITHUB_TOKEN='bad token' GH_TOKEN=second-wins \
    PATH="$DIRECTORY_FAKE_CURL:$DIRECTORY_FAKE_GH:$PATH" \
    FAKE_CURL_LOG="$GH_LOG" FAKE_GH_OUTPUT='gh-cli-token\n' FAKE_GH_EXIT=0 \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Pages.AppImage" \
    > "$DIRECTORY_TEMP/gh-second.txt" 2>&1
grep -q 'Authorization: Bearer second-wins' "$GH_LOG" \
    || fail_test "an invalid GITHUB_TOKEN blocked GH_TOKEN: $(cat "$GH_LOG")"
if grep -q 'bad token' "$GH_LOG" || grep -q 'bad token' "$DIRECTORY_TEMP/gh-second.txt"; then
    fail_test "an invalid GITHUB_TOKEN was sent or reported"
fi
: > "$GH_LOG"
env -u DESKTOPINTEGRATION GITHUB_TOKEN='bad token' GH_TOKEN='bad token' \
    PATH="$DIRECTORY_FAKE_CURL:$DIRECTORY_FAKE_GH:$PATH" \
    FAKE_CURL_LOG="$GH_LOG" FAKE_GH_OUTPUT='gh-cli-token\n' FAKE_GH_EXIT=0 \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Pages.AppImage" \
    > "$DIRECTORY_TEMP/gh-invalid-env.txt" 2>&1
grep -q 'Authorization: Bearer gh-cli-token' "$GH_LOG" \
    || fail_test "invalid environment tokens blocked the gh auth token fallback: $(cat "$GH_LOG")"
if grep -q 'bad token' "$GH_LOG" || grep -q 'bad token' "$GH_LOG"; then
    fail_test "an invalid environment token was sent as a header"
fi
: > "$GH_LOG"
env -u DESKTOPINTEGRATION -u GITHUB_TOKEN -u GH_TOKEN \
    PATH="$DIRECTORY_FAKE_CURL:$DIRECTORY_FAKE_GH:$PATH" \
    FAKE_CURL_LOG="$GH_LOG" FAKE_GH_OUTPUT='not-logged-in\n' FAKE_GH_EXIT=1 \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Pages.AppImage" \
    > "$DIRECTORY_TEMP/gh-fail.txt" 2>&1
if grep -q 'Authorization:' "$GH_LOG"; then
    fail_test "non-zero gh auth token output was sent as a token: $(cat "$GH_LOG")"
fi
: > "$GH_LOG"
env -u DESKTOPINTEGRATION -u GITHUB_TOKEN -u GH_TOKEN \
    PATH="$DIRECTORY_FAKE_CURL:$DIRECTORY_FAKE_GH:$PATH" \
    FAKE_CURL_LOG="$GH_LOG" FAKE_GH_OUTPUT='bad token with spaces\n' FAKE_GH_EXIT=0 \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Pages.AppImage" \
    > "$DIRECTORY_TEMP/gh-bad.txt" 2>&1
if grep -q 'Authorization:' "$GH_LOG"; then
    fail_test "malformed gh auth token output was sent as a header: $(cat "$GH_LOG")"
fi
if env -u DESKTOPINTEGRATION -u GITHUB_TOKEN -u GH_TOKEN \
        PATH="$DIRECTORY_FAKE_CURL:$DIRECTORY_FAKE_GH:$PATH" \
        FAKE_CURL_LOG="$GH_LOG" FAKE_GH_EXIT=1 \
        "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Rate.AppImage" \
        > "$DIRECTORY_TEMP/rate-no-token.txt" 2>&1; then
    fail_test "an unauthenticated rate-limited check succeeded"
fi
grep -q 'gh auth login' "$DIRECTORY_TEMP/rate-no-token.txt" \
    || fail_test "unauthenticated rate-limit message did not mention gh auth login: $(cat "$DIRECTORY_TEMP/rate-no-token.txt")"

cat > "$DIRECTORY_TEMP/upd_info_404" <<'VALUE'
gh-releases-zsync|NotFoundOwner|NotFoundRepo|latest|Probe*x86_64*.AppImage.zsync
VALUE
build_with_upd_info "$DIRECTORY_TEMP/upd_info_404" "$DIRECTORY_TEMP/NotFound.AppImage"
if env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        FAKE_CURL_LOG="$FAKE_LOG" \
        "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/NotFound.AppImage" \
        > "$DIRECTORY_TEMP/notfound.txt" 2>&1; then
    fail_test "a GitHub API 404 succeeded"
fi
grep -q 'GitHub API answered HTTP 404: Not Found' "$DIRECTORY_TEMP/notfound.txt" \
    || fail_test "the GitHub API error was not reported clearly: $(cat "$DIRECTORY_TEMP/notfound.txt")"

echo "=== latest-all falls past a release that lacks the named assets ==="
cat > "$DIRECTORY_TEMP/upd_info_skip" <<'VALUE'
gh-releases-zsync|SkipOwner|SkipRepo|latest-all|Probe*x86_64*.AppImage.zsync
VALUE
build_with_upd_info "$DIRECTORY_TEMP/upd_info_skip" "$DIRECTORY_TEMP/Skip.AppImage"
env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Skip.AppImage" \
    > "$DIRECTORY_TEMP/skip.txt" 2>&1
grep -q 'an update is available: 2.0.0' "$DIRECTORY_TEMP/skip.txt" \
    || fail_test "the newest release without the named assets was not skipped: $(cat "$DIRECTORY_TEMP/skip.txt")"
if grep -q 'has no asset matching' "$DIRECTORY_TEMP/skip.txt"; then
    fail_test "the check refused on the first release's missing assets: $(cat "$DIRECTORY_TEMP/skip.txt")"
fi

echo "=== latest-pre falls past a prerelease that lacks the named assets ==="
cat > "$DIRECTORY_TEMP/upd_info_pre" <<'VALUE'
gh-releases-zsync|PreOwner|PreRepo|latest-pre|Probe*x86_64*.AppImage.zsync
VALUE
build_with_upd_info "$DIRECTORY_TEMP/upd_info_pre" "$DIRECTORY_TEMP/Pre.AppImage"
env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Pre.AppImage" \
    > "$DIRECTORY_TEMP/pre.txt" 2>&1
grep -q 'an update is available: 3.0.0-beta2' "$DIRECTORY_TEMP/pre.txt" \
    || fail_test "the prerelease without the named assets was not skipped: $(cat "$DIRECTORY_TEMP/pre.txt")"

echo "=== the release notes ride along, truncated in text and whole in JSON ==="
cat > "$DIRECTORY_TEMP/upd_info_notes" <<'VALUE'
gh-releases-zsync|NotesOwner|NotesRepo|latest|Probe*x86_64*.AppImage.zsync
VALUE
build_with_upd_info "$DIRECTORY_TEMP/upd_info_notes" "$DIRECTORY_TEMP/Notes.AppImage"
env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
    "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Notes.AppImage" \
    > "$DIRECTORY_TEMP/notes.txt" 2>&1
grep -q 'an update is available: 5.0.0' "$DIRECTORY_TEMP/notes.txt" \
    || fail_test "the noted release was not offered: $(cat "$DIRECTORY_TEMP/notes.txt")"
grep -q '^  release-notes:$' "$DIRECTORY_TEMP/notes.txt" \
    || fail_test "the text report carried no release notes: $(cat "$DIRECTORY_TEMP/notes.txt")"
grep -q 'Note line 1$' "$DIRECTORY_TEMP/notes.txt" \
    || fail_test "the first note line was not printed"
grep -q 'Note line 20$' "$DIRECTORY_TEMP/notes.txt" \
    || fail_test "the last kept note line was not printed"
if grep -q 'Note line 21' "$DIRECTORY_TEMP/notes.txt"; then
    fail_test "the text report did not truncate the notes: $(cat "$DIRECTORY_TEMP/notes.txt")"
fi
grep -q 'truncated' "$DIRECTORY_TEMP/notes.txt" \
    || fail_test "the truncation was not marked"
env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
    "$DIRECTORY_BUILD/appimage-integrate" update --check --json "$DIRECTORY_TEMP/Notes.AppImage" \
    > "$DIRECTORY_TEMP/notes.json" 2>&1
grep -q '"latest_release_notes"' "$DIRECTORY_TEMP/notes.json" \
    || fail_test "the JSON carried no latest_release_notes: $(cat "$DIRECTORY_TEMP/notes.json")"
grep -qF 'Note line 21' "$DIRECTORY_TEMP/notes.json" \
    || fail_test "the JSON did not carry the whole release body"

echo "=== GitHub answers are cached, and a stale cache revalidates with the ETag ==="
DIRECTORY_CACHE="$DIRECTORY_TEMP/cache"
mkdir -p "$DIRECTORY_CACHE"
cat > "$DIRECTORY_TEMP/upd_info_cache" <<'VALUE'
gh-releases-zsync|CacheOwner|CacheRepo|latest|Probe*x86_64*.AppImage.zsync
VALUE
build_with_upd_info "$DIRECTORY_TEMP/upd_info_cache" "$DIRECTORY_TEMP/Cache.AppImage"
CACHE_LOG="$DIRECTORY_TEMP/fake-curl-cache.log"
cache_check() { # <extra env assignments> -> stdout, one check per call
    env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
        FAKE_CURL_LOG="$CACHE_LOG" XDG_CACHE_HOME="$DIRECTORY_CACHE" "$@" \
        "$DIRECTORY_BUILD/appimage-integrate" update --check "$DIRECTORY_TEMP/Cache.AppImage"
}

# The first check asks, and its answer with an ETag is cached.
: > "$CACHE_LOG"
cache_check > "$DIRECTORY_TEMP/cache1.txt" 2>&1
grep -q 'an update is available: 7.0.0' "$DIRECTORY_TEMP/cache1.txt" \
    || fail_test "the first check failed: $(cat "$DIRECTORY_TEMP/cache1.txt")"
if grep -q 'cached:' "$DIRECTORY_TEMP/cache1.txt"; then
    fail_test "the first check claimed a cached answer: $(cat "$DIRECTORY_TEMP/cache1.txt")"
fi
find "$DIRECTORY_CACHE" -name '*.cache' | grep -q . \
    || fail_test "no cache file was written under XDG_CACHE_HOME"

# Inside the window the cached answer answers without a request at all.
: > "$CACHE_LOG"
cache_check > "$DIRECTORY_TEMP/cache2.txt" 2>&1
grep -q 'an update is available: 7.0.0' "$DIRECTORY_TEMP/cache2.txt" \
    || fail_test "the cached check failed: $(cat "$DIRECTORY_TEMP/cache2.txt")"
grep -q 'cached: the answer came from the local cache' "$DIRECTORY_TEMP/cache2.txt" \
    || fail_test "the cached check did not say so: $(cat "$DIRECTORY_TEMP/cache2.txt")"
if [ -s "$CACHE_LOG" ]; then
    fail_test "the fresh cache re-hit the API: $(cat "$CACHE_LOG")"
fi

# A window of zero revalidates with the ETag, and the 304 serves the cache.
: > "$CACHE_LOG"
cache_check GITHUB_CACHE_SECONDS=0 > "$DIRECTORY_TEMP/cache3.txt" 2>&1
grep -q 'an update is available: 7.0.0' "$DIRECTORY_TEMP/cache3.txt" \
    || fail_test "the revalidated check failed: $(cat "$DIRECTORY_TEMP/cache3.txt")"
grep -q 'If-None-Match' "$CACHE_LOG" \
    || fail_test "the stale cache did not revalidate with the ETag: $(cat "$CACHE_LOG")"
grep -q 'cached: the answer came from the local cache' "$DIRECTORY_TEMP/cache3.txt" \
    || fail_test "the 304 answer was not reported as cached: $(cat "$DIRECTORY_TEMP/cache3.txt")"

env -u DESKTOPINTEGRATION PATH="$DIRECTORY_FAKE_CURL:$PATH" \
    FAKE_CURL_LOG="$CACHE_LOG" XDG_CACHE_HOME="$DIRECTORY_CACHE" \
    "$DIRECTORY_BUILD/appimage-integrate" update --check --json \
    "$DIRECTORY_TEMP/Cache.AppImage" > "$DIRECTORY_TEMP/cache.json" 2>&1
grep -q '"cached":true' "$DIRECTORY_TEMP/cache.json" \
    || fail_test "the JSON did not carry the cached flag: $(cat "$DIRECTORY_TEMP/cache.json")"

# A corrupt/oversized cache file is treated as a miss and atomically replaced.
CACHE_FILE=$(find "$DIRECTORY_CACHE" -name '*.cache' | head -n 1)
printf '100\nW/"bad"\n999999999999999999\n' > "$CACHE_FILE"
: > "$CACHE_LOG"
cache_check > "$DIRECTORY_TEMP/cache-corrupt.txt" 2>&1
grep -q 'an update is available: 7.0.0' "$DIRECTORY_TEMP/cache-corrupt.txt" \
    || fail_test "a corrupt cache file broke the check: $(cat "$DIRECTORY_TEMP/cache-corrupt.txt")"
grep -q 'url=' "$CACHE_LOG" \
    || fail_test "a corrupt cache file did not fall back to the API"
if find "$DIRECTORY_CACHE" -name '*.tmp.*' | grep -q .; then
    fail_test "atomic cache write left a temporary file behind"
fi

# A future-dated cache timestamp revalidates instead of staying fresh forever.
sed '1s/.*/4000000000/' "$CACHE_FILE" > "$CACHE_FILE.future"
mv "$CACHE_FILE.future" "$CACHE_FILE"
: > "$CACHE_LOG"
cache_check > "$DIRECTORY_TEMP/cache-future.txt" 2>&1
grep -q 'If-None-Match' "$CACHE_LOG" \
    || fail_test "a future-dated cache entry did not revalidate: $(cat "$CACHE_LOG")"
grep -q 'an update is available: 7.0.0' "$DIRECTORY_TEMP/cache-future.txt" \
    || fail_test "a future-dated cache entry did not serve the revalidated body: $(cat "$DIRECTORY_TEMP/cache-future.txt")"

# A malformed window is ignored and falls back to the default, so the fresh cache answers.
: > "$CACHE_LOG"
cache_check GITHUB_CACHE_SECONDS=0junk > "$DIRECTORY_TEMP/cache-window.txt" 2>&1
grep -q 'an update is available: 7.0.0' "$DIRECTORY_TEMP/cache-window.txt" \
    || fail_test "a malformed GITHUB_CACHE_SECONDS broke the check: $(cat "$DIRECTORY_TEMP/cache-window.txt")"
grep -q 'cached: the answer came from the local cache' "$DIRECTORY_TEMP/cache-window.txt" \
    || fail_test "a malformed GITHUB_CACHE_SECONDS did not fall back to the default: $(cat "$DIRECTORY_TEMP/cache-window.txt")"
if [ -s "$CACHE_LOG" ]; then
    fail_test "a malformed GITHUB_CACHE_SECONDS forced a request: $(cat "$CACHE_LOG")"
fi

echo "=== a relative XDG_CACHE_HOME falls back to HOME ==="
DIRECTORY_RELATIVE_HOME="$DIRECTORY_TEMP/relative-home"
DIRECTORY_RELATIVE_CWD="$DIRECTORY_TEMP/relative-cwd"
mkdir -p "$DIRECTORY_RELATIVE_HOME" "$DIRECTORY_RELATIVE_CWD"
(
    cd "$DIRECTORY_RELATIVE_CWD" &&
    env -u DESKTOPINTEGRATION -u GITHUB_TOKEN -u GH_TOKEN \
        HOME="$DIRECTORY_RELATIVE_HOME" XDG_CACHE_HOME=relative/cache \
        PATH="$DIRECTORY_FAKE_CURL:$PATH" FAKE_CURL_LOG="$CACHE_LOG" \
        "$DIRECTORY_BUILD/appimage-integrate" update --check \
        "$DIRECTORY_TEMP/Cache.AppImage" > "$DIRECTORY_TEMP/cache-relative.txt" 2>&1
) || fail_test "a check with a relative XDG_CACHE_HOME failed: $(cat "$DIRECTORY_TEMP/cache-relative.txt")"
grep -q 'an update is available: 7.0.0' "$DIRECTORY_TEMP/cache-relative.txt" \
    || fail_test "the relative-cache check did not succeed: $(cat "$DIRECTORY_TEMP/cache-relative.txt")"
if [ -e "$DIRECTORY_RELATIVE_CWD/relative" ]; then
    fail_test "the cache was written under a relative XDG_CACHE_HOME"
fi
if ! find "$DIRECTORY_RELATIVE_HOME/.cache/gnome-appimage-integration/github" \
        -name '*.cache' 2>/dev/null | grep -q .; then
    fail_test "the cache did not fall back to HOME/.cache"
fi

# The cache directory and its entries belong to the owner alone.
CACHE_DIRECTORY=$(dirname -- "$CACHE_FILE")
if [ "$(stat -c %a "$CACHE_DIRECTORY" 2>/dev/null)" != "700" ]; then
    fail_test "the cache directory is not owner-only: $(stat -c %a "$CACHE_DIRECTORY" 2>/dev/null)"
fi
if [ "$(stat -c %a "$CACHE_FILE" 2>/dev/null)" != "600" ]; then
    fail_test "the cache file is not owner-only: $(stat -c %a "$CACHE_FILE" 2>/dev/null)"
fi

echo "=== the launcher gets an Update item, because the file carries update information ==="
DIRECTORY_XDG="$DIRECTORY_TEMP/xdg"
DIRECTORY_APPLICATIONS="$DIRECTORY_XDG/home/.local/share/applications"
mkdir -p "$DIRECTORY_APPLICATIONS" "$DIRECTORY_XDG/share" "$DIRECTORY_XDG/etc"
env -u DESKTOPINTEGRATION HOME="$DIRECTORY_XDG/home" \
    XDG_DATA_HOME="$DIRECTORY_XDG/home/.local/share" \
    XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
    XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
    XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
    "$DIRECTORY_BUILD/appimage-integrate" install --no-move --yes \
    "$DIRECTORY_TEMP/ProbeUpdate.AppImage" > "$DIRECTORY_TEMP/install.txt" 2>&1
grep -q '^Actions=AppImage-Activator;Update-AppImage;Remove-AppImage;$' \
    "$DIRECTORY_APPLICATIONS/org.example.Probe.desktop" \
    || fail_test "the launcher does not list the update action"
grep -q '^\[Desktop Action Update-AppImage\]$' \
    "$DIRECTORY_APPLICATIONS/org.example.Probe.desktop" \
    || fail_test "the launcher has no update action group"
grep -q '^Name=Update$' "$DIRECTORY_APPLICATIONS/org.example.Probe.desktop" \
    || fail_test "the update item is not named Update"
grep -q ' handle --update ' "$DIRECTORY_APPLICATIONS/org.example.Probe.desktop" \
    || fail_test "the update item does not open the activator's Update action"

echo "=== audit reports the update information of what it manages ==="
env -u DESKTOPINTEGRATION HOME="$DIRECTORY_XDG/home" \
    XDG_DATA_HOME="$DIRECTORY_XDG/home/.local/share" \
    XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
    XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
    XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
    "$DIRECTORY_BUILD/appimage-integrate" audit > "$DIRECTORY_TEMP/audit.txt" 2>&1 || true
if grep -q 'has no update information' "$DIRECTORY_TEMP/audit.txt"; then
    fail_test "audit reported a missing value for an AppImage that carries one"
fi
if grep -q 'ProbeUpdate.AppImage' "$DIRECTORY_TEMP/audit.txt"; then
    UNEXPECTED_AUDIT=$(grep 'ProbeUpdate.AppImage' "$DIRECTORY_TEMP/audit.txt" \
        | grep -v 'AppDir conformance:' || true)
    if [ -n "$UNEXPECTED_AUDIT" ]; then
        fail_test "audit complained about a usable update information value"
    fi
fi

echo "=== audit --check points an available update at update ==="
env -u DESKTOPINTEGRATION HOME="$DIRECTORY_XDG/home" \
    XDG_DATA_HOME="$DIRECTORY_XDG/home/.local/share" \
    XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
    XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
    XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
    "$DIRECTORY_BUILD/appimage-integrate" audit --check \
    > "$DIRECTORY_TEMP/audit-check.txt" 2>&1 || true
grep -Fq 'warning: ProbeUpdate.AppImage: an update is available: 2.0.0, against the installed 1.0.0' \
    "$DIRECTORY_TEMP/audit-check.txt" \
    || fail_test "audit --check did not report the offered update: $(cat "$DIRECTORY_TEMP/audit-check.txt")"
grep -Eq '^    remedy: run: appimage-integrate update .*/ProbeUpdate.AppImage$' \
    "$DIRECTORY_TEMP/audit-check.txt" \
    || fail_test "audit --check did not name the update command: $(cat "$DIRECTORY_TEMP/audit-check.txt")"
if grep -q 'install --replace' "$DIRECTORY_TEMP/audit-check.txt"; then
    fail_test "audit --check still recommends the manual replacement path: $(cat "$DIRECTORY_TEMP/audit-check.txt")"
fi

echo "=== the zenity handler offers Update only when update information is usable ==="
DIRECTORY_FALLBACK="$DIRECTORY_TEMP/handler-fallback"
DIRECTORY_FAKE_ZENITY="$DIRECTORY_TEMP/fake-zenity"
DIRECTORY_HANDLER_RUNTIME="$DIRECTORY_TEMP/handler-runtime"
DIRECTORY_HANDLER_HOME="$DIRECTORY_TEMP/handler-home"
mkdir -p "$DIRECTORY_FALLBACK" "$DIRECTORY_FAKE_ZENITY" \
    "$DIRECTORY_HANDLER_RUNTIME" "$DIRECTORY_HANDLER_HOME"
chmod 700 "$DIRECTORY_HANDLER_RUNTIME"
cp "$DIRECTORY_BUILD/appimage-integrate" "$DIRECTORY_FALLBACK/appimage-integrate"
cat > "$DIRECTORY_FAKE_ZENITY/zenity" <<'SH'
#!/bin/sh
printf '%s\n' "$@" >> "$FAKE_ZENITY_LOG"
for argument in "$@"; do
    case "$argument" in
        --filename=*)
            printf 'report-begin\n' >> "$FAKE_ZENITY_LOG"
            cat "${argument#--filename=}" >> "$FAKE_ZENITY_LOG" 2>/dev/null || true
            printf '\nreport-end\n' >> "$FAKE_ZENITY_LOG"
            ;;
    esac
done
printf '%s\n' "${FAKE_ZENITY_CHOICE:-Cancel}"
SH
chmod 755 "$DIRECTORY_FAKE_ZENITY/zenity"

run_fallback_handler() { # <path> <choice> <log>
    env -u WAYLAND_DISPLAY -u DESKTOPINTEGRATION \
        HOME="$DIRECTORY_HANDLER_HOME" \
        XDG_RUNTIME_DIR="$DIRECTORY_HANDLER_RUNTIME" \
        PATH="$DIRECTORY_FAKE_ZENITY:$PATH" \
        DISPLAY=:99 \
        FAKE_ZENITY_CHOICE="$2" \
        FAKE_ZENITY_LOG="$3" \
        "$DIRECTORY_FALLBACK/appimage-integrate" handle "$1"
}

FILE_ZENITY_LOG="$DIRECTORY_TEMP/zenity-update.log"
: > "$FILE_ZENITY_LOG"
run_fallback_handler "$DIRECTORY_TEMP/ProbeUpdate.AppImage" Cancel "$FILE_ZENITY_LOG" \
    > "$DIRECTORY_TEMP/handler-update-choice.txt" 2>&1
awk '/^Inspect$/{i=NR} /^Update$/{u=NR} /^Cancel$/{c=NR} END {exit (i && u && c && i < u && u < c) ? 0 : 1}' \
    "$FILE_ZENITY_LOG" \
    || fail_test "the zenity handler did not offer Update between Inspect and Cancel: $(cat "$FILE_ZENITY_LOG")"

FILE_ZENITY_NO_UPDATE_LOG="$DIRECTORY_TEMP/zenity-no-update.log"
: > "$FILE_ZENITY_NO_UPDATE_LOG"
run_fallback_handler "$DIRECTORY_TEMP/Probe.AppImage" Cancel "$FILE_ZENITY_NO_UPDATE_LOG" \
    > "$DIRECTORY_TEMP/handler-no-update-choice.txt" 2>&1
if grep -qx 'Update' "$FILE_ZENITY_NO_UPDATE_LOG"; then
    fail_test "the zenity handler offered Update without usable update information: $(cat "$FILE_ZENITY_NO_UPDATE_LOG")"
fi

DIRECTORY_HANDLER_UPDATE="$DIRECTORY_TEMP/handler-update"
mkdir -p "$DIRECTORY_HANDLER_UPDATE"
FILE_HANDLER_UPDATE="$DIRECTORY_HANDLER_UPDATE/HandlerUpdate.AppImage"
cp "$DIRECTORY_TEMP/ProbeUpdate.AppImage" "$FILE_HANDLER_UPDATE"
HANDLER_SUM_BEFORE=$(sha256sum "$FILE_HANDLER_UPDATE" | cut -d' ' -f1)
FILE_ZENITY_RUN_LOG="$DIRECTORY_TEMP/zenity-run-update.log"
: > "$FILE_ZENITY_RUN_LOG"
if run_fallback_handler "$FILE_HANDLER_UPDATE" Update "$FILE_ZENITY_RUN_LOG" \
        > "$DIRECTORY_TEMP/handler-run-update.txt" 2>&1; then
    fail_test "the zenity handler update succeeded although the download is missing"
fi
grep -qx -- '--text-info' "$FILE_ZENITY_RUN_LOG" \
    || fail_test "the zenity handler did not show the update result: $(cat "$FILE_ZENITY_RUN_LOG")"
grep -q '^error: .*HandlerUpdate.AppImage' "$FILE_ZENITY_RUN_LOG" \
    || fail_test "the update report did not name the failed update: $(cat "$FILE_ZENITY_RUN_LOG")"
HANDLER_SUM_AFTER=$(sha256sum "$FILE_HANDLER_UPDATE" | cut -d' ' -f1)
if [ "$HANDLER_SUM_BEFORE" != "$HANDLER_SUM_AFTER" ]; then
    fail_test "a failed zenity handler update changed the AppImage"
fi

echo "=== the manifest, list, and audit carry the installed version and provenance ==="
FILE_MANIFEST=$(find "$DIRECTORY_XDG/home/.local/share/gnome-appimage-integration" \
    -maxdepth 1 -name '*.manifest' | head -1)
[ -n "$FILE_MANIFEST" ] || fail_test "no manifest was written for the installed Probe AppImage"
grep -q '^version=1.0.0$' "$FILE_MANIFEST" \
    || fail_test "the manifest does not record the installed version: $(cat "$FILE_MANIFEST")"
grep -q '^version_source=X-AppImage-Version$' "$FILE_MANIFEST" \
    || fail_test "the manifest does not record where the version came from"
grep -q '^update_information=zsync|http://127.0.0.1:8080/Probe-latest-x86_64.AppImage.zsync$' \
    "$FILE_MANIFEST" || fail_test "the manifest does not record the update provenance"
grep -Eq '^integrated_at=[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z$' \
    "$FILE_MANIFEST" || fail_test "the manifest does not record when it was integrated"
env -u DESKTOPINTEGRATION HOME="$DIRECTORY_XDG/home" \
    XDG_DATA_HOME="$DIRECTORY_XDG/home/.local/share" \
    XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
    XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
    XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
    "$DIRECTORY_BUILD/appimage-integrate" list --json > "$DIRECTORY_TEMP/list.json" 2>&1
python3 - "$DIRECTORY_TEMP/list.json" <<'PYTHON'
import json
import sys

data = json.load(open(sys.argv[1], encoding="utf-8"))
assert len(data) == 1, data
entry = data[0]
assert entry["version"] == "1.0.0", entry
assert entry["version_source"] == "X-AppImage-Version", entry
assert "zsync|http://127.0.0.1:8080/Probe-latest-x86_64.AppImage.zsync" == entry["update_information"], entry
assert entry["integrated_at"].endswith("Z"), entry
print("list provenance json ok")
PYTHON
cp "$FILE_MANIFEST" "$DIRECTORY_TEMP/manifest.orig"
sed -i 's/^version=.*/version=0.0.0/' "$FILE_MANIFEST"
env -u DESKTOPINTEGRATION HOME="$DIRECTORY_XDG/home" \
    XDG_DATA_HOME="$DIRECTORY_XDG/home/.local/share" \
    XDG_DATA_DIRS="$DIRECTORY_XDG/share" \
    XDG_CONFIG_HOME="$DIRECTORY_XDG/home/.config" \
    XDG_CONFIG_DIRS="$DIRECTORY_XDG/etc" \
    "$DIRECTORY_BUILD/appimage-integrate" audit > "$DIRECTORY_TEMP/audit-version.txt" 2>&1 || true
cp "$DIRECTORY_TEMP/manifest.orig" "$FILE_MANIFEST"
grep -q 'record says version 0.0.0 but the file states 1.0.0' \
    "$DIRECTORY_TEMP/audit-version.txt" \
    || fail_test "audit did not report stale version provenance: $(cat "$DIRECTORY_TEMP/audit-version.txt")"

pass_test "update check"
