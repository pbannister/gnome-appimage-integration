#!/bin/sh
#
# Test for scripts/site-condense.sh: generated pages escape titles and fallback links.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

DIRECTORY_REPOSITORY="$DIRECTORY_TEMP/repository"
mkdir -p "$DIRECTORY_REPOSITORY/scripts" "$DIRECTORY_REPOSITORY/site.in" \
    "$DIRECTORY_REPOSITORY/documents" "$DIRECTORY_REPOSITORY/prompts" \
    "$DIRECTORY_REPOSITORY/records" "$DIRECTORY_TEMP/bin" "$DIRECTORY_TEMP/tmp"
cp "$REPOSITORY_ROOT/scripts/site-condense.sh" "$DIRECTORY_REPOSITORY/scripts/"
cat > "$DIRECTORY_REPOSITORY/site.in/template.html" <<'TEMPLATE_EOF'
<!DOCTYPE html>
<html>
<head><title>__TITLE__</title></head>
<body>
<!-- SITE-CONTENT -->
</body>
</html>
TEMPLATE_EOF
cat > "$DIRECTORY_REPOSITORY/records/01-heading.md" <<'MARKDOWN_EOF'
# A & B <C> "D"

See [the link](https://example.invalid/?a="b"&c=1) and <script>alert(1)</script>.
MARKDOWN_EOF
cat > "$DIRECTORY_TEMP/bin/pandoc" <<'PANDOC_EOF'
#!/bin/sh
exit 1
PANDOC_EOF
chmod 755 "$DIRECTORY_TEMP/bin/pandoc"

TMPDIR="$DIRECTORY_TEMP/tmp" HOME="$DIRECTORY_TEMP" \
    PATH="$DIRECTORY_TEMP/bin:$PATH" \
    sh "$DIRECTORY_REPOSITORY/scripts/site-condense.sh" \
    > "$DIRECTORY_TEMP/build.txt" 2>&1

FILE_PAGE="$DIRECTORY_REPOSITORY/site.out/records-01-heading.html"
if [ ! -f "$FILE_PAGE" ]; then
    fail_test "site-condense did not write the record page: $(cat "$DIRECTORY_TEMP/build.txt")"
fi
grep -q '<title>A &amp; B &lt;C&gt; &quot;D&quot;</title>' "$FILE_PAGE" \
    || fail_test "the page title was not HTML-escaped: $(cat "$FILE_PAGE")"
grep -q '<a href="https://example.invalid/?a=&quot;b&quot;&amp;c=1">the link</a>' "$FILE_PAGE" \
    || fail_test "the markdown link was not HTML-escaped: $(cat "$FILE_PAGE")"
if grep -q '<script>alert(1)</script>' "$FILE_PAGE"; then
    fail_test "raw HTML from markdown survived unescaped"
fi
grep -q '&lt;script&gt;alert(1)&lt;/script&gt;' "$FILE_PAGE" \
    || fail_test "the script-like text was not escaped"

echo '01-site-condense: ok'
exit 0
