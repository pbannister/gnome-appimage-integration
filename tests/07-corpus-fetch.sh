#!/bin/sh
#
# Portable test: corpus-fetch.sh restricts curl to HTTP(S) and bounds the download
# to the size the list names.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

skip_unless_tool sha256sum

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

DIRECTORY_BIN="$DIRECTORY_TEMP/bin"
mkdir -p "$DIRECTORY_BIN"
cat > "$DIRECTORY_BIN/curl" <<'CURL_EOF'
#!/bin/sh
printf '%s\n' "$@" > "$FAKE_CURL_LOG"
output=
max_size=
while [ $# -gt 0 ]; do
    case "$1" in
        -o) output=$2; shift ;;
        --max-filesize) max_size=$2; shift ;;
    esac
    shift
done
[ -n "$output" ] || exit 2
[ -n "$max_size" ] || max_size=0
[ -n "${FAKE_CURL_BYTES:-}" ] || FAKE_CURL_BYTES=$max_size
dd if=/dev/zero of="$output" bs=1 count="$FAKE_CURL_BYTES" 2>/dev/null
CURL_EOF
chmod 755 "$DIRECTORY_BIN/curl"

printf 'Probe\thttps://example.invalid/Probe.AppImage\t123\ttest\n' \
    > "$DIRECTORY_TEMP/list.tsv"
FAKE_CURL_LOG="$DIRECTORY_TEMP/curl.log" \
    APPIMAGE_CORPUS_DIR="$DIRECTORY_TEMP/corpus" \
    CORPUS_LIST="$DIRECTORY_TEMP/list.tsv" \
    PATH="$DIRECTORY_BIN:$PATH" \
    sh "$REPOSITORY_ROOT/scripts/corpus-fetch.sh" \
    > "$DIRECTORY_TEMP/fetch.txt" 2>&1 \
    || fail_test "corpus-fetch failed: $(cat "$DIRECTORY_TEMP/fetch.txt")"

FILE_LOG="$DIRECTORY_TEMP/curl.log"
grep -q -- '^--proto$' "$FILE_LOG" \
    || fail_test "corpus-fetch did not pass a protocol allowlist: $(cat "$FILE_LOG")"
grep -q -- '^=https,http$' "$FILE_LOG" \
    || fail_test "corpus-fetch did not allow HTTP and HTTPS: $(cat "$FILE_LOG")"
grep -q -- '^--proto-redir$' "$FILE_LOG" \
    || fail_test "corpus-fetch did not restrict redirect protocols: $(cat "$FILE_LOG")"
grep -q -- '^--max-filesize$' "$FILE_LOG" \
    || fail_test "corpus-fetch did not bound the download size: $(cat "$FILE_LOG")"
grep -q -- '^123$' "$FILE_LOG" \
    || fail_test "corpus-fetch did not pass the listed size to curl: $(cat "$FILE_LOG")"
grep -q -- '^https://example.invalid/Probe.AppImage$' "$FILE_LOG" \
    || fail_test "corpus-fetch did not request the listed URL: $(cat "$FILE_LOG")"

FILE_FETCHED="$DIRECTORY_TEMP/corpus/appimages/Probe.AppImage"
if [ ! -f "$FILE_FETCHED" ]; then
    fail_test "corpus-fetch did not keep the downloaded file"
fi
if [ "$(wc -c < "$FILE_FETCHED" | tr -d ' ')" != "123" ]; then
    fail_test "corpus-fetch kept a file of the wrong size"
fi

echo "=== a download of the wrong size is refused and not kept ==="
DIRECTORY_SHORT="$DIRECTORY_TEMP/corpus-short"
if FAKE_CURL_LOG="$DIRECTORY_TEMP/curl-short.log" FAKE_CURL_BYTES=7 \
    APPIMAGE_CORPUS_DIR="$DIRECTORY_SHORT" \
    CORPUS_LIST="$DIRECTORY_TEMP/list.tsv" \
    PATH="$DIRECTORY_BIN:$PATH" \
    sh "$REPOSITORY_ROOT/scripts/corpus-fetch.sh" \
    > "$DIRECTORY_TEMP/fetch-short.txt" 2>&1; then
    fail_test "corpus-fetch succeeded although the download was the wrong size"
fi
grep -q 'is 7 bytes, the list says 123' "$DIRECTORY_TEMP/fetch-short.txt" \
    || fail_test "the refusal does not name the wrong size: $(cat "$DIRECTORY_TEMP/fetch-short.txt")"
if [ -e "$DIRECTORY_SHORT/appimages/Probe.AppImage" ]; then
    fail_test "corpus-fetch kept a wrong-size download"
fi
if grep -q 'Probe' "$DIRECTORY_SHORT/corpus/fetched.tsv"; then
    fail_test "corpus-fetch recorded a wrong-size download as fetched"
fi

echo "=== a local source of the wrong size is refused and not copied ==="
DIRECTORY_LOCAL_HOME="$DIRECTORY_TEMP/local-home"
mkdir -p "$DIRECTORY_LOCAL_HOME/Applications"
printf 'short' > "$DIRECTORY_LOCAL_HOME/Applications/Local.AppImage"
printf 'Local\tlocal:Applications/Local.AppImage\t123\ttest\n' \
    > "$DIRECTORY_TEMP/list-local.tsv"
DIRECTORY_LOCAL_CORPUS="$DIRECTORY_TEMP/corpus-local"
if HOME="$DIRECTORY_LOCAL_HOME" \
    FAKE_CURL_LOG="$DIRECTORY_TEMP/curl-local.log" \
    APPIMAGE_CORPUS_DIR="$DIRECTORY_LOCAL_CORPUS" \
    CORPUS_LIST="$DIRECTORY_TEMP/list-local.tsv" \
    PATH="$DIRECTORY_BIN:$PATH" \
    sh "$REPOSITORY_ROOT/scripts/corpus-fetch.sh" \
    > "$DIRECTORY_TEMP/fetch-local.txt" 2>&1; then
    fail_test "corpus-fetch succeeded although a local source was the wrong size"
fi
grep -q 'is 5 bytes, the list says 123' "$DIRECTORY_TEMP/fetch-local.txt" \
    || fail_test "the refusal does not name the wrong local size: $(cat "$DIRECTORY_TEMP/fetch-local.txt")"
if [ -e "$DIRECTORY_LOCAL_CORPUS/appimages/Local.AppImage" ]; then
    fail_test "corpus-fetch kept a wrong-size local copy"
fi
if grep -q 'Local' "$DIRECTORY_LOCAL_CORPUS/corpus/fetched.tsv"; then
    fail_test "corpus-fetch recorded a wrong-size local copy as fetched"
fi

echo "=== a local source is copied and made executable ==="
dd if=/dev/zero of="$DIRECTORY_LOCAL_HOME/Applications/GoodLocal.AppImage" \
    bs=1 count=123 2>/dev/null
chmod 644 "$DIRECTORY_LOCAL_HOME/Applications/GoodLocal.AppImage"
printf 'GoodLocal\tlocal:Applications/GoodLocal.AppImage\t123\ttest\n' \
    > "$DIRECTORY_TEMP/list-local-ok.tsv"
DIRECTORY_LOCAL_OK="$DIRECTORY_TEMP/corpus-local-ok"
HOME="$DIRECTORY_LOCAL_HOME" \
    FAKE_CURL_LOG="$DIRECTORY_TEMP/curl-local-ok.log" \
    APPIMAGE_CORPUS_DIR="$DIRECTORY_LOCAL_OK" \
    CORPUS_LIST="$DIRECTORY_TEMP/list-local-ok.tsv" \
    PATH="$DIRECTORY_BIN:$PATH" \
    sh "$REPOSITORY_ROOT/scripts/corpus-fetch.sh" \
    > "$DIRECTORY_TEMP/fetch-local-ok.txt" 2>&1 \
    || fail_test "corpus-fetch failed for a good local source: $(cat "$DIRECTORY_TEMP/fetch-local-ok.txt")"
FILE_LOCAL_OK="$DIRECTORY_LOCAL_OK/appimages/GoodLocal.AppImage"
if [ ! -f "$FILE_LOCAL_OK" ]; then
    fail_test "corpus-fetch did not copy the local source"
fi
if [ "$(stat -c %a "$FILE_LOCAL_OK" 2>/dev/null)" != "755" ]; then
    fail_test "the copied local AppImage is not executable: $(stat -c %a "$FILE_LOCAL_OK" 2>/dev/null)"
fi
if ! grep -q 'local$' "$DIRECTORY_LOCAL_OK/corpus/fetched.tsv"; then
    fail_test "corpus-fetch did not record the local source: $(cat "$DIRECTORY_LOCAL_OK/corpus/fetched.tsv")"
fi
if [ -e "$DIRECTORY_LOCAL_OK/appimages/GoodLocal.AppImage.part" ]; then
    fail_test "corpus-fetch left a partial local copy behind"
fi

echo '07-corpus-fetch: ok'
exit 0
