#!/bin/sh
#
# install.sh: install the products of gnome-appimage-integration from a GitHub release.
#
#   curl -fsSL https://raw.githubusercontent.com/pbannister/gnome-appimage-integration/master/scripts/install.sh | sh
#
# It fetches the release tarball for this machine, checks it against the release's
# SHA256SUMS, and installs into $PREFIX (default $HOME/.local).  Where no prebuilt build
# exists for this machine it builds from the source archive instead.  It then registers
# the *.AppImage handler, so double-clicking an AppImage opens the AppImage Activator;
# that step rewrites the user's MIME defaults and records what they were, so it can be
# declined with APPIMAGE_INTEGRATION_NO_HANDLER=1 and reversed with
# "appimage-integrate handler uninstall".
#
# Environment:
#   PREFIX                              where to install (default $HOME/.local)
#   VERSION                             a release tag, or "latest" (default)
#   REPOSITORY                          owner/repo to fetch from
#   APPIMAGE_INTEGRATION_RELEASE_URL    base URL to fetch assets from, instead of GitHub
#   APPIMAGE_INTEGRATION_TARBALL        instal from this local tarball instead
#   APPIMAGE_INTEGRATION_SKIP_VERIFY=1  install although SHA256SUMS is missing or uncheckable
#   APPIMAGE_INTEGRATION_NO_BUILD=1     do not fall back to building from source
#   APPIMAGE_INTEGRATION_NO_HANDLER=1   install the tools, register no handler
#
# This script is POSIX sh on purpose: it may be piped into any shell.
set -eu

REPOSITORY=${REPOSITORY:-pbannister/gnome-appimage-integration}
PREFIX=${PREFIX:-$HOME/.local}
VERSION=${VERSION:-latest}
PROGRAM_NAME="gnome-appimage-integration"
FILE_TARBALL_LOCAL=${APPIMAGE_INTEGRATION_TARBALL:-}
BASE_URL=${APPIMAGE_INTEGRATION_RELEASE_URL:-}
SKIP_VERIFY=${APPIMAGE_INTEGRATION_SKIP_VERIFY:-0}
NO_BUILD=${APPIMAGE_INTEGRATION_NO_BUILD:-0}
NO_HANDLER=${APPIMAGE_INTEGRATION_NO_HANDLER:-0}

say() {
    echo "install: $1"
}

fail() {
    echo "install: $1" >&2
    exit 1
}

have() {
    command -v "$1" > /dev/null 2>&1
}

# ---------------------------------------------------------------------------
# Platform

machine=$(uname -s -m 2>/dev/null || echo unknown)
case "$machine" in
    Linux\ x86_64 | Linux\ amd64)
        ARCHITECTURE=x86_64
        ;;
    Linux\ aarch64 | Linux\ arm64)
        ARCHITECTURE=aarch64
        ;;
    *)
        fail "no build is published for '$machine'; this project targets Linux on x86_64 and aarch64"
        ;;
esac
ASSET="$PROGRAM_NAME-linux-$ARCHITECTURE.tar.gz"

# ---------------------------------------------------------------------------
# Tools

if have curl; then
    fetch() { # <url> <destination>
        curl -fsSL --proto =http,https --proto-redir =http,https \
            --connect-timeout 20 --max-time 600 -o "$2" "$1"
    }
elif have wget; then
    fetch() { # <url> <destination>
        wget -q -T 20 -O "$2" "$1"
    }
else
    fail "curl or wget is needed to download anything"
fi

sha256_of() { # <file>
    if have sha256sum; then
        sha256sum "$1" | awk '{print $1}'
    elif have shasum; then
        shasum -a 256 "$1" | awk '{print $1}'
    else
        echo ""
    fi
}

if [ -z "$BASE_URL" ]; then
    if [ "latest" = "$VERSION" ]; then
        BASE_URL="https://github.com/$REPOSITORY/releases/latest/download"
    else
        BASE_URL="https://github.com/$REPOSITORY/releases/download/$VERSION"
    fi
fi

DIRECTORY_WORK=$(mktemp -d "${TMPDIR:-/tmp}/$PROGRAM_NAME-install.XXXXXX")
cleanup() {
    rm -rf "$DIRECTORY_WORK"
}
trap cleanup EXIT

# ---------------------------------------------------------------------------
# Fetch and verify

verify_tarball() { # <tarball> <sums-file>
    file_tarball=$1
    file_sums=$2
    # A sums file made with a bare name, a ./ path, or a directory path all work, but
    # a different file whose name merely ends with or contains this one does not.
    expected=$(awk -v name="$(basename "$file_tarball")" '
        {
            candidate = $2
            sub(/^\*/, "", candidate)
            sub(/^.*\//, "", candidate)
            if (candidate == name) {
                print $1
                exit
            }
        }' "$file_sums")
    if [ -z "$expected" ]; then
        fail "$(basename "$file_sums") has no digest for $(basename "$file_tarball")"
    fi
    actual=$(sha256_of "$file_tarball")
    if [ -z "$actual" ]; then
        if [ "1" = "$SKIP_VERIFY" ]; then
            say "no sha256sum or shasum is available, and verification was skipped on request"
            return 0
        fi
        fail "no sha256sum or shasum is installed, so the download cannot be checked; set APPIMAGE_INTEGRATION_SKIP_VERIFY=1 to install anyway"
    fi
    if [ "$expected" != "$actual" ]; then
        fail "the download does not match SHA256SUMS: expected $expected but got $actual"
    fi
    say "the download matches its published digest"
}

check_tarball() { # <tarball>
    file_tarball=$1
    command -v awk > /dev/null 2>&1 || fail "awk is needed to check the tarball"
    # Refuse an archive that could write outside its destination before unpacking anything.
    members_tarball=$(tar --list --file "$file_tarball") \
        || fail "cannot read the tarball $file_tarball"
    if printf '%s\n' "$members_tarball" | awk '
        /(^|\/)\.\.(\/|$)|^\// { found = 1 }
        END { exit found ? 0 : 1 }
    '; then
        fail "the tarball contains an unsafe path"
    fi
    verbose_members=$(tar --list --verbose --file "$file_tarball") \
        || fail "cannot list the tarball $file_tarball"
    if printf '%s\n' "$verbose_members" \
        | awk '$1 !~ /^[-d]/ { found = 1 } END { exit found ? 0 : 1 }'; then
        fail "the tarball contains an unsafe member type"
    fi
}

require_tarball_member() { # <path>
    case "
$members_tarball
" in
        *"
$1
"*|*"
./$1
"*)
            return 0
            ;;
    esac
    fail "the tarball does not contain $1"
}

install_tarball() { # <tarball>
    file_tarball=$1
    check_tarball "$file_tarball"
    for program_name in appimage-inspect desktop-inspect appimage-integrate; do
        require_tarball_member "bin/$program_name"
    done
    mkdir -p "$PREFIX" "$PREFIX/bin"
    # Unpack into the prefix: the tarball holds bin/ and share/, which is the layout
    # $PREFIX is meant to have.
    tar --extract --file "$file_tarball" --directory "$PREFIX" --no-same-owner
    chmod 755 "$PREFIX/bin"/* 2>/dev/null || true
    say "installed into $PREFIX"
}

# ---------------------------------------------------------------------------
# Build from source, when no prebuilt build matches this machine

build_from_source() {
    for tool_name in cmake c++ tar; do
        if ! have "$tool_name"; then
            fail "no prebuilt build for linux-$ARCHITECTURE, and building needs $tool_name; install it and try again, or set APPIMAGE_INTEGRATION_RELEASE_URL to a mirror"
        fi
    done
    if [ "latest" = "$VERSION" ]; then
        source_url="https://github.com/$REPOSITORY/archive/refs/heads/master.tar.gz"
    else
        source_url="https://github.com/$REPOSITORY/archive/refs/tags/$VERSION.tar.gz"
    fi
    say "no prebuilt build for linux-$ARCHITECTURE: building from $source_url"
    fetch "$source_url" "$DIRECTORY_WORK/source.tar.gz" \
        || fail "could not download the source archive"
    check_tarball "$DIRECTORY_WORK/source.tar.gz"
    tar --extract --file "$DIRECTORY_WORK/source.tar.gz" --directory "$DIRECTORY_WORK" \
        --no-same-owner
    DIRECTORY_SOURCE=
    source_count=0
    for directory_candidate in "$DIRECTORY_WORK/$PROGRAM_NAME"-*; do
        [ -d "$directory_candidate" ] || continue
        DIRECTORY_SOURCE=$directory_candidate
        source_count=$((source_count + 1))
    done
    if [ "$source_count" -ne 1 ] \
        || [ ! -f "$DIRECTORY_SOURCE/scripts/program-build.sh" ] \
        || [ ! -f "$DIRECTORY_SOURCE/scripts/program-install.sh" ]; then
        fail "the source archive is not shaped as expected"
    fi
    say "building; this needs zlib development files, and GTK4 for the window"
    (
        cd "$DIRECTORY_SOURCE"
        sh scripts/program-build.sh
        PREFIX="$PREFIX" sh scripts/program-install.sh
    ) || fail "the build failed"
    for program_name in appimage-inspect desktop-inspect appimage-integrate; do
        [ -x "$PREFIX/bin/$program_name" ] \
            || fail "the build did not install $program_name"
    done
}

# ---------------------------------------------------------------------------
# Go

if [ -n "$FILE_TARBALL_LOCAL" ]; then
    if [ ! -f "$FILE_TARBALL_LOCAL" ]; then
        fail "$FILE_TARBALL_LOCAL is not there"
    fi
    say "installing from $FILE_TARBALL_LOCAL"
    install_tarball "$FILE_TARBALL_LOCAL"
else
    FILE_TARBALL="$DIRECTORY_WORK/$ASSET"
    if fetch "$BASE_URL/$ASSET" "$FILE_TARBALL" 2>/dev/null; then
        if fetch "$BASE_URL/SHA256SUMS" "$DIRECTORY_WORK/SHA256SUMS" 2>/dev/null; then
            verify_tarball "$FILE_TARBALL" "$DIRECTORY_WORK/SHA256SUMS"
        elif [ "1" = "$SKIP_VERIFY" ]; then
            say "SHA256SUMS could not be fetched, and verification was skipped on request"
        else
            fail "SHA256SUMS could not be fetched, so the download cannot be checked; set APPIMAGE_INTEGRATION_SKIP_VERIFY=1 to install anyway"
        fi
        install_tarball "$FILE_TARBALL"
    elif [ "1" = "$NO_BUILD" ]; then
        fail "there is no $ASSET in $VERSION; nothing was installed"
    else
        build_from_source
    fi
fi

# ---------------------------------------------------------------------------
# Register the handler
#
# The handler is what makes double-clicking an AppImage open the Activator, and what
# gives AppImage files their icon.  It rewrites the user's MIME defaults and records
# the previous ones, which is why it stays a step of its own -- but a user who has just
# installed these tools has asked for the tool, so it runs here, says what it did, and
# says how to undo it.  A failure is reported rather than fatal: the tools are
# installed either way, and the command to finish the job is printed.

if [ "1" = "$NO_HANDLER" ]; then
    say "the *.AppImage handler was not registered, on request (APPIMAGE_INTEGRATION_NO_HANDLER=1)"
elif [ -x "$PREFIX/bin/appimage-integrate" ]; then
    if "$PREFIX/bin/appimage-integrate" handler install > "$DIRECTORY_WORK/handler.txt" 2>&1; then
        say "the AppImage Activator is now the *.AppImage handler"
    else
        say "the *.AppImage handler could not be registered; the tool said:"
        cat "$DIRECTORY_WORK/handler.txt" 2>/dev/null || true
        say "run it yourself with: $PREFIX/bin/appimage-integrate handler install"
    fi
fi

# ---------------------------------------------------------------------------
# Report

VERSION_INSTALLED="unknown"
if [ -f "$PREFIX/VERSION" ]; then
    VERSION_INSTALLED=$(cat "$PREFIX/VERSION")
fi

echo
say "installed version $VERSION_INSTALLED into $PREFIX"
for program_name in appimage-inspect desktop-inspect appimage-integrate appimage-activator; do
    if [ -x "$PREFIX/bin/$program_name" ]; then
        echo "  $PREFIX/bin/$program_name"
    fi
done
if [ -f "$PREFIX/share/icons/hicolor/scalable/apps/appimage-activator.svg" ]; then
    echo "  $PREFIX/share/icons/hicolor/scalable/apps/appimage-activator.svg"
fi

case ":$PATH:" in
    *":$PREFIX/bin:"*)
        ;;
    *)
        echo
        say "$PREFIX/bin is not on your PATH; add it, for example:"
        echo "  export PATH=\"$PREFIX/bin:\$PATH\""
        ;;
esac

echo
if [ "1" = "$NO_HANDLER" ]; then
    say "to make the AppImage Activator the *.AppImage handler, which this run skipped:"
    echo "  $PREFIX/bin/appimage-integrate handler install"
else
    say "to stop the AppImage Activator being the *.AppImage handler, and restore the"
    say "handler that was there before:"
    echo "  $PREFIX/bin/appimage-integrate handler uninstall"
fi
say "to integrate one AppImage:"
echo "  $PREFIX/bin/appimage-integrate install ~/Downloads/Thing.AppImage"
