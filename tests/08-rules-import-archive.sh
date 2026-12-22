#!/bin/sh
#
# Test: rules-import.sh refuses an archive member that escapes the unpack directory
# and restricts curl to HTTP(S) when downloading the bundle.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

for tool_name in tar gzip sha256sum python3; do
    skip_unless_tool "$tool_name"
done

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT
mkdir -p "$DIRECTORY_TEMP/tmp" "$DIRECTORY_TEMP/cache" "$DIRECTORY_TEMP/store"

make_bundle() { # <bundle> <manifest-hash-file> <with-escape>
    python3 - "$1" "$2" "$3" <<'PYTHON'
import hashlib
import io
import sys
import tarfile

bundle_path, hash_path, with_escape = sys.argv[1], sys.argv[2], sys.argv[3]
ok_data = b"ok\n"
manifest = (hashlib.sha256(ok_data).hexdigest() + "  ok.txt\n").encode()
version = b"2026-12-21.1\n"
with tarfile.open(bundle_path, "w:gz") as archive:
    for name, data in [("VERSION", version), ("MANIFEST.sha256", manifest), ("ok.txt", ok_data)]:
        info = tarfile.TarInfo(name)
        info.size = len(data)
        archive.addfile(info, io.BytesIO(data))
    if with_escape == "yes":
        info = tarfile.TarInfo("../escaped.txt")
        data = b"escaped\n"
        info.size = len(data)
        archive.addfile(info, io.BytesIO(data))
open(hash_path, "w").write(hashlib.sha256(manifest).hexdigest())
PYTHON
}

write_lock() { # <project> <bundle>
    mkdir -p "$1"
    bundle_sha=$(sha256sum "$2" | cut -d' ' -f1)
    manifest_sha=$(cat "$DIRECTORY_TEMP/manifest.sha")
    cat > "$1/rules.lock" <<LOCK
version = 2026-12-21.1
asset = bundle.tar.gz
sha256 = $bundle_sha
manifest_sha256 = $manifest_sha
LOCK
}

FILE_EVIL="$DIRECTORY_TEMP/evil.tar.gz"
make_bundle "$FILE_EVIL" "$DIRECTORY_TEMP/manifest.sha" yes
DIRECTORY_PROJECT_EVIL="$DIRECTORY_TEMP/project-evil"
write_lock "$DIRECTORY_PROJECT_EVIL" "$FILE_EVIL"
if env RULES_BUNDLE="$FILE_EVIL" RULES_CACHE_DIR="$DIRECTORY_TEMP/cache" \
        RULES_STORE_DIR="$DIRECTORY_TEMP/store" TMPDIR="$DIRECTORY_TEMP/tmp" \
        sh "$REPOSITORY_ROOT/scripts/rules-import.sh" "$DIRECTORY_PROJECT_EVIL" \
        > "$DIRECTORY_TEMP/evil.txt" 2>&1; then
    fail_test "rules-import accepted an archive with a parent-relative member"
fi
grep -q 'unsafe path' "$DIRECTORY_TEMP/evil.txt" \
    || fail_test "the refusal does not name the unsafe path: $(cat "$DIRECTORY_TEMP/evil.txt")"
if [ -d "$DIRECTORY_PROJECT_EVIL/common.in" ]; then
    fail_test "the unsafe archive was imported"
fi

FILE_LINK="$DIRECTORY_TEMP/link.tar.gz"
python3 - "$FILE_LINK" "$DIRECTORY_TEMP/manifest.sha" <<'PYTHON'
import hashlib
import io
import sys
import tarfile

bundle_path, hash_path = sys.argv[1], sys.argv[2]
ok_data = b"ok\n"
manifest = (hashlib.sha256(ok_data).hexdigest() + "  ok.txt\n").encode()
open(hash_path, "w").write(hashlib.sha256(manifest).hexdigest())
with tarfile.open(bundle_path, "w:gz") as archive:
    for name, data in [("VERSION", b"2026-12-21.1\n"),
                       ("MANIFEST.sha256", manifest), ("ok.txt", ok_data)]:
        info = tarfile.TarInfo(name)
        info.size = len(data)
        archive.addfile(info, io.BytesIO(data))
    link = tarfile.TarInfo("evil-link")
    link.type = tarfile.SYMTYPE
    link.linkname = "/etc/passwd"
    archive.addfile(link)
PYTHON
DIRECTORY_PROJECT_LINK="$DIRECTORY_TEMP/project-link"
write_lock "$DIRECTORY_PROJECT_LINK" "$FILE_LINK"
if env RULES_BUNDLE="$FILE_LINK" RULES_CACHE_DIR="$DIRECTORY_TEMP/cache" \
        RULES_STORE_DIR="$DIRECTORY_TEMP/store" TMPDIR="$DIRECTORY_TEMP/tmp" \
        sh "$REPOSITORY_ROOT/scripts/rules-import.sh" "$DIRECTORY_PROJECT_LINK" \
        > "$DIRECTORY_TEMP/link.txt" 2>&1; then
    fail_test "rules-import accepted an archive containing a symlink"
fi
grep -q 'unsafe member type' "$DIRECTORY_TEMP/link.txt" \
    || fail_test "the refusal does not name the unsafe member type: $(cat "$DIRECTORY_TEMP/link.txt")"
if [ -d "$DIRECTORY_PROJECT_LINK/common.in" ]; then
    fail_test "the archive containing a symlink was imported"
fi

FILE_GOOD="$DIRECTORY_TEMP/good.tar.gz"
make_bundle "$FILE_GOOD" "$DIRECTORY_TEMP/manifest.sha" no
DIRECTORY_PROJECT_FETCH="$DIRECTORY_TEMP/project-fetch"
write_lock "$DIRECTORY_PROJECT_FETCH" "$FILE_GOOD"

DIRECTORY_CURL_BIN="$DIRECTORY_TEMP/bin"
mkdir -p "$DIRECTORY_CURL_BIN"
cat > "$DIRECTORY_CURL_BIN/curl" <<'CURL_EOF'
#!/bin/sh
printf '%s\n' "$@" >> "$FAKE_CURL_LOG"
output=
while [ $# -gt 0 ]; do
    case "$1" in
        -o) output=$2; shift ;;
    esac
    shift
done
[ -n "$output" ] || exit 2
cp "$FAKE_CURL_BUNDLE" "$output"
CURL_EOF
chmod 755 "$DIRECTORY_CURL_BIN/curl"
FILE_CURL_LOG="$DIRECTORY_TEMP/curl.log"
: > "$FILE_CURL_LOG"
env -u RULES_BUNDLE \
    PATH="$DIRECTORY_CURL_BIN:$PATH" FAKE_CURL_LOG="$FILE_CURL_LOG" \
    FAKE_CURL_BUNDLE="$FILE_GOOD" \
    RULES_URL="https://example.invalid/rules" \
    RULES_CACHE_DIR="$DIRECTORY_TEMP/cache" RULES_STORE_DIR="$DIRECTORY_TEMP/store" \
    TMPDIR="$DIRECTORY_TEMP/tmp" \
    sh "$REPOSITORY_ROOT/scripts/rules-import.sh" "$DIRECTORY_PROJECT_FETCH" \
    > "$DIRECTORY_TEMP/fetch.txt" 2>&1 \
    || fail_test "rules-import failed through the logging curl: $(cat "$DIRECTORY_TEMP/fetch.txt")"
grep -q -- '^--proto$' "$FILE_CURL_LOG" \
    || fail_test "rules-import did not pass a protocol allowlist: $(cat "$FILE_CURL_LOG")"
grep -q -- '^=https,http$' "$FILE_CURL_LOG" \
    || fail_test "rules-import did not allow HTTP and HTTPS: $(cat "$FILE_CURL_LOG")"
grep -q -- '^--proto-redir$' "$FILE_CURL_LOG" \
    || fail_test "rules-import did not restrict redirect protocols: $(cat "$FILE_CURL_LOG")"

echo "=== a modified imported file is repaired instead of being treated as current ==="
printf 'tampered\n' > "$DIRECTORY_PROJECT_FETCH/common.in/ok.txt"
env RULES_BUNDLE="$FILE_GOOD" \
    RULES_CACHE_DIR="$DIRECTORY_TEMP/cache" RULES_STORE_DIR="$DIRECTORY_TEMP/store" \
    TMPDIR="$DIRECTORY_TEMP/tmp" \
    sh "$REPOSITORY_ROOT/scripts/rules-import.sh" "$DIRECTORY_PROJECT_FETCH" \
    > "$DIRECTORY_TEMP/repair.txt" 2>&1 \
    || fail_test "rules-import did not repair a modified imported file: $(cat "$DIRECTORY_TEMP/repair.txt")"
if [ "$(cat "$DIRECTORY_PROJECT_FETCH/common.in/ok.txt")" != "ok" ]; then
    fail_test "rules-import kept a modified imported file: $(cat "$DIRECTORY_PROJECT_FETCH/common.in/ok.txt")"
fi

echo "=== an unlisted file in common.in is removed by reimport ==="
printf 'stray\n' > "$DIRECTORY_PROJECT_FETCH/common.in/stray.txt"
env RULES_BUNDLE="$FILE_GOOD" \
    RULES_CACHE_DIR="$DIRECTORY_TEMP/cache" RULES_STORE_DIR="$DIRECTORY_TEMP/store" \
    TMPDIR="$DIRECTORY_TEMP/tmp" \
    sh "$REPOSITORY_ROOT/scripts/rules-import.sh" "$DIRECTORY_PROJECT_FETCH" \
    > "$DIRECTORY_TEMP/stray.txt" 2>&1 \
    || fail_test "rules-import failed when removing an unlisted file: $(cat "$DIRECTORY_TEMP/stray.txt")"
if [ -e "$DIRECTORY_PROJECT_FETCH/common.in/stray.txt" ]; then
    fail_test "rules-import kept an unlisted file in common.in"
fi

echo "=== an unlisted directory in common.in is removed by reimport ==="
mkdir "$DIRECTORY_PROJECT_FETCH/common.in/unlisted-dir"
env RULES_BUNDLE="$FILE_GOOD" \
    RULES_CACHE_DIR="$DIRECTORY_TEMP/cache" RULES_STORE_DIR="$DIRECTORY_TEMP/store" \
    TMPDIR="$DIRECTORY_TEMP/tmp" \
    sh "$REPOSITORY_ROOT/scripts/rules-import.sh" "$DIRECTORY_PROJECT_FETCH" \
    > "$DIRECTORY_TEMP/stray-dir.txt" 2>&1 \
    || fail_test "rules-import failed when removing an unlisted directory: $(cat "$DIRECTORY_TEMP/stray-dir.txt")"
if [ -e "$DIRECTORY_PROJECT_FETCH/common.in/unlisted-dir" ]; then
    fail_test "rules-import kept an unlisted directory in common.in"
fi

echo "=== an unlisted nested directory in common.in is removed by reimport ==="
mkdir -p "$DIRECTORY_PROJECT_FETCH/common.in/prompts/unlisted-nested-dir"
env RULES_BUNDLE="$FILE_GOOD" \
    RULES_CACHE_DIR="$DIRECTORY_TEMP/cache" RULES_STORE_DIR="$DIRECTORY_TEMP/store" \
    TMPDIR="$DIRECTORY_TEMP/tmp" \
    sh "$REPOSITORY_ROOT/scripts/rules-import.sh" "$DIRECTORY_PROJECT_FETCH" \
    > "$DIRECTORY_TEMP/stray-nested.txt" 2>&1 \
    || fail_test "rules-import failed when removing an unlisted nested directory: $(cat "$DIRECTORY_TEMP/stray-nested.txt")"
if [ -e "$DIRECTORY_PROJECT_FETCH/common.in/prompts/unlisted-nested-dir" ]; then
    fail_test "rules-import kept an unlisted nested directory in common.in"
fi

echo '08-rules-import-archive: ok'
exit 0
