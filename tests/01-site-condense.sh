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
cat > "$DIRECTORY_REPOSITORY/records/03 & more.md" <<'MARKDOWN_EOF'
# Ampersand Record

A file with an ampersand in its name.
MARKDOWN_EOF
cat > "$DIRECTORY_REPOSITORY/records/02 spaced file.md" <<'MARKDOWN_EOF'
# Spaced Record

A file whose name has spaces.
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

FILE_SPACED="$DIRECTORY_REPOSITORY/site.out/records-02 spaced file.html"
if [ ! -f "$FILE_SPACED" ]; then
    fail_test "site-condense did not write a record whose filename has a space: $(cat "$DIRECTORY_TEMP/build.txt")"
fi
grep -q '<title>Spaced Record</title>' "$FILE_SPACED" \
    || fail_test "the spaced record page has no title"
grep -qF 'records-02 spaced file.html' "$DIRECTORY_REPOSITORY/site.out/records.html" \
    || fail_test "the records index did not link the spaced file: $(cat "$DIRECTORY_REPOSITORY/site.out/records.html")"
if [ ! -f "$DIRECTORY_REPOSITORY/site.out/records-03 & more.html" ]; then
    fail_test "site-condense did not write a record whose filename has an ampersand"
fi
grep -qF 'href="records-03 &amp; more.html"' "$DIRECTORY_REPOSITORY/site.out/records.html" \
    || fail_test "the records index did not escape the href: $(cat "$DIRECTORY_REPOSITORY/site.out/records.html")"

echo "=== the app-images page escapes a home path with sed metacharacters ==="
DIRECTORY_WEIRD_HOME="$DIRECTORY_TEMP/home|pipe"
DIRECTORY_WEIRD_TOOL="$DIRECTORY_REPOSITORY/dataflow.out/build/appimage-integrate"
FAKE_HOME_IMAGE="$DIRECTORY_WEIRD_HOME/Applications/Probe.AppImage"
FAKE_HOME_LAUNCHER="$DIRECTORY_WEIRD_HOME/.local/share/applications/probe.desktop"
mkdir -p "$(dirname -- "$DIRECTORY_WEIRD_TOOL")"
cat > "$DIRECTORY_WEIRD_TOOL" <<EOF
#!/bin/sh
if [ "\$1" = "list" ]; then
    printf 'id\t%s\t%s\t\n' "$FAKE_HOME_IMAGE" "$FAKE_HOME_LAUNCHER"
else
    printf '{"name":"Probe App","version":"1.0","mode":"new integration"}\n'
fi
EOF
chmod 755 "$DIRECTORY_WEIRD_TOOL"
HOME="$DIRECTORY_WEIRD_HOME" TMPDIR="$DIRECTORY_TEMP/tmp" \
    PATH="$DIRECTORY_TEMP/bin:$PATH" \
    sh "$DIRECTORY_REPOSITORY/scripts/site-condense.sh" \
    > "$DIRECTORY_TEMP/build-home.txt" 2>&1 \
    || fail_test "site-condense failed with a HOME containing a pipe: $(cat "$DIRECTORY_TEMP/build-home.txt")"
grep -qF '~/Applications/Probe.AppImage' \
    "$DIRECTORY_REPOSITORY/site.out/appimages.html" \
    || fail_test "the app-images page did not replace the home prefix: $(cat "$DIRECTORY_REPOSITORY/site.out/appimages.html")"
grep -qF '~/.local/share/applications/probe.desktop' \
    "$DIRECTORY_REPOSITORY/site.out/appimages.html" \
    || fail_test "the app-images page did not replace the launcher home prefix"

echo "=== colliding page names are refused ==="
printf '# Collide One\n' > "$DIRECTORY_REPOSITORY/records/nested-collide.md"
mkdir -p "$DIRECTORY_REPOSITORY/records/nested"
printf '# Collide Two\n' > "$DIRECTORY_REPOSITORY/records/nested/collide.md"
if TMPDIR="$DIRECTORY_TEMP/tmp" HOME="$DIRECTORY_TEMP" \
    PATH="$DIRECTORY_TEMP/bin:$PATH" \
    sh "$DIRECTORY_REPOSITORY/scripts/site-condense.sh" \
    > "$DIRECTORY_TEMP/build-collide.txt" 2>&1; then
    fail_test "site-condense accepted two pages mapping to one output name"
fi
grep -q 'two files map to records-nested-collide.html' "$DIRECTORY_TEMP/build-collide.txt" \
    || fail_test "the collision refusal does not name the output page: $(cat "$DIRECTORY_TEMP/build-collide.txt")"
rm -f "$DIRECTORY_REPOSITORY/records/nested-collide.md"
rm -rf "$DIRECTORY_REPOSITORY/records/nested"

echo "=== temporary files are cleaned when a page cannot be written ==="
FILE_COLLIDE="$DIRECTORY_REPOSITORY/site.out/records-01-heading.html"
rm -f "$FILE_COLLIDE"
mkdir "$FILE_COLLIDE"
if TMPDIR="$DIRECTORY_TEMP/tmp" HOME="$DIRECTORY_TEMP" \
    PATH="$DIRECTORY_TEMP/bin:$PATH" \
    sh "$DIRECTORY_REPOSITORY/scripts/site-condense.sh" \
    > "$DIRECTORY_TEMP/build-fail.txt" 2>&1; then
    fail_test "site-condense succeeded although a page path was a directory"
fi
if [ -n "$(find "$DIRECTORY_TEMP/tmp" -mindepth 1 -print -quit)" ]; then
    fail_test "site-condense left temporary files behind: $(find "$DIRECTORY_TEMP/tmp" -mindepth 1 -print -quit)"
fi

echo '01-site-condense: ok'
exit 0
