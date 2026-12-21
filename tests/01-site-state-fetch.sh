#!/bin/sh
#
# Test: site-state-fetch.sh sanitizes home paths without pre-escaping HTML, and
# site-build.sh escapes the value exactly once when substituting it.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

DIRECTORY_REPOSITORY="$DIRECTORY_TEMP/repository"
mkdir -p "$DIRECTORY_REPOSITORY/scripts" "$DIRECTORY_REPOSITORY/site.in" \
    "$DIRECTORY_TEMP/bin" "$DIRECTORY_TEMP/tmp"
cp "$REPOSITORY_ROOT/scripts/site-state-fetch.sh" "$DIRECTORY_REPOSITORY/scripts/"
cp "$REPOSITORY_ROOT/scripts/site-build.sh" "$DIRECTORY_REPOSITORY/scripts/"
cat > "$DIRECTORY_REPOSITORY/site.in/template.html" <<'TEMPLATE_EOF'
<!DOCTYPE html>
<html>
<head><title>__TITLE__</title></head>
<body>
<!-- SITE-CONTENT -->
</body>
</html>
TEMPLATE_EOF
printf 'Host: __HOST__.\n' > "$DIRECTORY_REPOSITORY/site.in/dashboard.txt"
cat > "$DIRECTORY_TEMP/bin/uname" <<'UNAME_EOF'
#!/bin/sh
printf '%s\n' 'host & <x> "y"'
UNAME_EOF
chmod 755 "$DIRECTORY_TEMP/bin/uname"

TMPDIR="$DIRECTORY_TEMP/tmp" HOME="$DIRECTORY_TEMP/home" \
    PATH="$DIRECTORY_TEMP/bin:$PATH" \
    sh "$DIRECTORY_REPOSITORY/scripts/site-state-fetch.sh" \
    > "$DIRECTORY_TEMP/fetch.txt" 2>&1

FILE_STATE="$DIRECTORY_REPOSITORY/dataflow.out/site-state.txt"
if [ ! -f "$FILE_STATE" ]; then
    fail_test "site-state-fetch did not write the state file: $(cat "$DIRECTORY_TEMP/fetch.txt")"
fi
grep -qFx 'HOST=host & <x> "y"' "$FILE_STATE" \
    || fail_test "site-state-fetch pre-escaped the HTML: $(cat "$FILE_STATE")"

TMPDIR="$DIRECTORY_TEMP/tmp" HOME="$DIRECTORY_TEMP/home" \
    sh "$DIRECTORY_REPOSITORY/scripts/site-build.sh" \
    > "$DIRECTORY_TEMP/build.txt" 2>&1

FILE_PAGE="$DIRECTORY_REPOSITORY/site.out/dashboard.html"
if [ ! -f "$FILE_PAGE" ]; then
    fail_test "site-build did not write the dashboard: $(cat "$DIRECTORY_TEMP/build.txt")"
fi
grep -qF 'Host: host &amp; &lt;x&gt; &quot;y&quot;.' "$FILE_PAGE" \
    || fail_test "site-build did not escape the state value once: $(cat "$FILE_PAGE")"
if grep -q '&amp;amp;' "$FILE_PAGE"; then
    fail_test "the state value was escaped twice: $(cat "$FILE_PAGE")"
fi

echo '01-site-state-fetch: ok'
exit 0
