#!/bin/sh
#
# site-build.sh: generate the static site in site.out/ from site.in/.
#
# Feature: prompts/features/01-site-build.md
#
# Usage: site-build.sh [DIRECTORY_INPUT] [DIRECTORY_OUTPUT]
#
# The default DIRECTORY_INPUT is site.in/ and the default DIRECTORY_OUTPUT is
# site.out/, both relative to the repository root.
# Every site.in/*.txt input file is converted to site.out/<name>.html, and every
# other authored asset (script, style, image) is copied verbatim.
# The HTML page structure lives in site.in/template.html, not in this script.
# The template marker <!-- SITE-CONTENT --> marks where page content is inserted.
#
# Live state (homelab conventions section 4): a __KEY__ placeholder in a page is
# replaced by the value of KEY in dataflow.out/site-state.txt (written by
# scripts/site-state-fetch.sh), and a placeholder with no value becomes
# "unavailable", so the pages build on a host that has no state file.
#
# Generated output is stamped with a generated-file marker and must not be
# edited manually.
set -eu

DIRECTORY_SCRIPT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPOSITORY_ROOT=$(CDPATH= cd -- "$DIRECTORY_SCRIPT/.." && pwd)

DIRECTORY_INPUT=${1:-"$REPOSITORY_ROOT/site.in"}
DIRECTORY_OUTPUT=${2:-"$REPOSITORY_ROOT/site.out"}
FILE_STATE=${SITE_STATE_FILE:-"$REPOSITORY_ROOT/dataflow.out/site-state.txt"}
FILE_TEMPLATE="$DIRECTORY_INPUT/template.html"
COMMENT_MARKER='<!-- SITE-CONTENT -->'

if [ ! -d "$DIRECTORY_INPUT" ]; then
    echo "site-build: input directory not found: $DIRECTORY_INPUT" >&2
    exit 1
fi

if [ ! -f "$FILE_TEMPLATE" ]; then
    echo "site-build: template not found: $FILE_TEMPLATE" >&2
    exit 1
fi

if ! grep -q "$COMMENT_MARKER" "$FILE_TEMPLATE"; then
    echo "site-build: template is missing the marker line: $COMMENT_MARKER" >&2
    exit 1
fi

# html_escape: escape & < > " for safe inclusion in HTML text and attributes.
html_escape() {
    sed 's/&/\&amp;/g; s/</\&lt;/g; s/>/\&gt;/g; s/"/\&quot;/g'
}

# Map a page basename to its display title: the index page is the
# project's title, everything else is the basename, title-cased.
page_title() {
    name_base=$1

    case "$name_base" in
        index) echo "Desktop AppImage Integration" ;;
        *)     echo "$name_base" | tr '_-' '  ' | awk '{for (i = 1; i <= NF; i++) $i = toupper(substr($i, 1, 1)) substr($i, 2); print}' ;;
    esac
}

# substitute_state: replace __KEY__ from the state file, in place.  Values are
# HTML-escaped once and inserted as literal text, so a value that happens to contain a
# placeholder is not expanded again; an input placeholder with no value becomes
# "unavailable".
substitute_state() {
    file_text=$1
    if [ -f "$FILE_STATE" ]; then
        file_state=$FILE_STATE
    else
        file_state=/dev/null
    fi
    if ! awk -v state_path="$file_state" '
        function html_escape_text(s,   out, i, c) {
            out = ""
            for (i = 1; i <= length(s); i++) {
                c = substr(s, i, 1)
                if ("&" == c) out = out "&amp;"
                else if ("<" == c) out = out "&lt;"
                else if (">" == c) out = out "&gt;"
                else if ("\"" == c) out = out "&quot;"
                else out = out c
            }
            return out
        }
        function replace_placeholders(s,   out, token) {
            out = ""
            while (match(s, /__[A-Z][A-Z0-9_]*__/)) {
                out = out substr(s, 1, RSTART - 1)
                token = substr(s, RSTART, RLENGTH)
                if (token in values) out = out values[token]
                else out = out "unavailable"
                s = substr(s, RSTART + RLENGTH)
            }
            return out s
        }
        FILENAME == state_path {
            if ($0 == "" || substr($0, 1, 1) == "#") {
                next
            }
            eq = index($0, "=")
            if (eq > 1) {
                key = substr($0, 1, eq - 1)
                values["__" key "__"] = html_escape_text(substr($0, eq + 1))
            }
            next
        }
        {
            print replace_placeholders($0)
        }
    ' "$file_state" "$file_text" > "$file_text.new"; then
        rm -f "$file_text.new"
        return 1
    fi
    mv -f "$file_text.new" "$file_text"
}

# Start from an empty output tree: site.out/ is generated-only, so a renamed or
# removed page must not linger as a published orphan.  Keep .gitkeep so the
# repository structure stays valid before the first build.
if [ -d "$DIRECTORY_OUTPUT" ]; then
    find "$DIRECTORY_OUTPUT" -mindepth 1 -maxdepth 1 ! -name '.gitkeep' -exec rm -rf {} +
fi
mkdir -p "$DIRECTORY_OUTPUT"
DIRECTORY_TEMP_FILES=$(mktemp -d)
trap 'rm -rf "$DIRECTORY_TEMP_FILES"' EXIT HUP INT TERM

make_temp_file() {
    mktemp "$DIRECTORY_TEMP_FILES/tmp.XXXXXX"
}

count_built=0
for file_input in "$DIRECTORY_INPUT"/*.txt; do
    if [ ! -f "$file_input" ]; then
        continue
    fi
    name_base=$(basename "$file_input" .txt)
    title_html=$(page_title "$name_base" | html_escape)
    title_escaped=$(printf '%s' "$title_html" | sed 's/\\/\\\\/g; s/&/\\&/g; s|/|\\/|g')
    file_output="$DIRECTORY_OUTPUT/$name_base.html"
    file_content=$(make_temp_file)
    cp "$file_input" "$file_content"
    substitute_state "$file_content"
    {
        echo '<!-- generated by scripts/site-build.sh; do not edit manually -->'
        sed "s/__TITLE__/$title_escaped/g" "$FILE_TEMPLATE" | sed "/$COMMENT_MARKER/q" | sed '$d'
        sed 's/^/    /' "$file_content"
        sed -n "/$COMMENT_MARKER/,\$p" "$FILE_TEMPLATE" | sed '1d'
    } > "$file_output"
    rm -f "$file_content"
    count_built=$((count_built + 1))
done

echo "site-build: built $count_built page(s) into $DIRECTORY_OUTPUT"

# Copy authored assets (non-.txt, non-template files such as scripts, styles,
# and images) verbatim, so a page can reference them by relative path.
# site.in/pages.nav is input for the page set, not a published asset.
count_assets=0
for file_asset in "$DIRECTORY_INPUT"/*; do
    if [ ! -f "$file_asset" ]; then
        continue
    fi
    name_asset=$(basename "$file_asset")
    case "$name_asset" in
        .*|*.txt|template.html|pages.nav)
            continue
            ;;
    esac
    cp "$file_asset" "$DIRECTORY_OUTPUT/$name_asset"
    count_assets=$((count_assets + 1))
done

echo "site-build: copied $count_assets asset(s) into $DIRECTORY_OUTPUT"
exit 0
