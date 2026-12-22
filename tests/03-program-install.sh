#!/bin/sh
#
# Portable test: program-install.sh removes its temporary binary when the install fails.
set -eu

. "$(dirname -- "$0")/lib/test_helpers.sh"

build_program

DIRECTORY_TEMP=$(test_output_directory)
trap 'code_scratch=$?; [ "$code_scratch" -eq 0 ] && test_output_cleanup "$DIRECTORY_TEMP"' EXIT

DIRECTORY_BIN="$DIRECTORY_TEMP/bin"
DIRECTORY_PREFIX="$DIRECTORY_TEMP/prefix"
mkdir -p "$DIRECTORY_BIN"
cat > "$DIRECTORY_BIN/mv" <<'MV_EOF'
#!/bin/sh
exit 1
MV_EOF
chmod 755 "$DIRECTORY_BIN/mv"

if env PREFIX="$DIRECTORY_PREFIX" PATH="$DIRECTORY_BIN:$PATH" \
        sh "$REPOSITORY_ROOT/scripts/program-install.sh" \
        > "$DIRECTORY_TEMP/install.txt" 2>&1; then
    fail_test "program-install succeeded with a failing mv"
fi
if find "$DIRECTORY_PREFIX" -name '*installing*' | grep -q .; then
    fail_test "program-install left a temporary binary behind: $(find "$DIRECTORY_PREFIX" -name '*installing*')"
fi

echo "=== a failing icon move leaves no temporary file ==="
DIRECTORY_BIN_ICON="$DIRECTORY_TEMP/bin-icon"
REAL_MV=$(command -v mv)
mkdir -p "$DIRECTORY_BIN_ICON"
cat > "$DIRECTORY_BIN_ICON/mv" <<EOF
#!/bin/sh
last=
for argument in "\$@"; do
    last=\$argument
done
case "\$last" in
    */icons/*|*/share/icons/*) exit 1 ;;
esac
exec "$REAL_MV" "\$@"
EOF
chmod 755 "$DIRECTORY_BIN_ICON/mv"
if env PREFIX="$DIRECTORY_TEMP/prefix-icon" PATH="$DIRECTORY_BIN_ICON:$PATH" \
        sh "$REPOSITORY_ROOT/scripts/program-install.sh" \
        > "$DIRECTORY_TEMP/install-icon.txt" 2>&1; then
    fail_test "program-install succeeded although an icon move failed"
fi
if find "$DIRECTORY_TEMP/prefix-icon" -name '*installing*' | grep -q .; then
    fail_test "program-install left a temporary icon behind: $(find "$DIRECTORY_TEMP/prefix-icon" -name '*installing*')"
fi

echo '03-program-install: ok'
exit 0
