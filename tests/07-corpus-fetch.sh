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
dd if=/dev/zero of="$output" bs=1 count="$max_size" 2>/dev/null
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

echo '07-corpus-fetch: ok'
exit 0
