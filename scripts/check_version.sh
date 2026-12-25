#!/bin/bash
# Checks that the version in CMakeLists.txt has an entry in CHANGELOG.md and, when a tag is given, that the tag is
# that version too.
#
# Usage: scripts/check_version.sh [tag]      e.g. scripts/check_version.sh v0.2.0
# With --notes it prints that version's changelog section instead (the text of the release notes).

set -euo pipefail
cd "$(dirname "$0")/.."

VERSION=$(sed -n 's/^project(.* VERSION \([0-9][0-9.]*\).*/\1/p' CMakeLists.txt)
if [ -z "$VERSION" ]; then
    echo "error: no version found in CMakeLists.txt" >&2
    exit 1
fi

# The lines between "## [VERSION]" and the next "## " heading or the link definitions at the end
NOTES=$(awk -v version="$VERSION" '
    index($0, "## [" version "]") == 1 { found = 1; next }
    found && (/^## / || /^\[[^]]*\]: /) { exit }
    found { print }
' CHANGELOG.md)

if [ "${1:-}" = "--notes" ]; then
    if [ -z "$NOTES" ]; then
        echo "error: CHANGELOG.md has no section for $VERSION" >&2
        exit 1
    fi
    echo "$NOTES"
    exit 0
fi

if [ -z "$NOTES" ]; then
    echo "error: CMakeLists.txt says version $VERSION, but CHANGELOG.md has no \"## [$VERSION]\" section" >&2
    exit 1
fi

if [ $# -ge 1 ] && [ "$1" != "v$VERSION" ]; then
    echo "error: the tag is $1, but CMakeLists.txt says version $VERSION (expected the tag v$VERSION)" >&2
    exit 1
fi

echo "Version $VERSION: CMakeLists.txt and CHANGELOG.md agree${1:+, and so does the tag $1}"
