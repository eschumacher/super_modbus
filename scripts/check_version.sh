#!/bin/bash
# Checks that the version in CMakeLists.txt is also the one in include/super_modbus/core/version.hpp and in the vcpkg
# port (the Conan recipe reads it from CMakeLists.txt), that it is the newest version in CHANGELOG.md and, when a tag is
# given, that the tag is that version too.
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

# The places that repeat the version
HEADER=include/super_modbus/core/version.hpp
HEADER_VERSION=$(sed -n 's/^#define SUPER_MODBUS_VERSION "\(.*\)"$/\1/p' "$HEADER")
HEADER_PARTS=$(sed -n 's/^#define SUPER_MODBUS_VERSION_\(MAJOR\|MINOR\|PATCH\) \([0-9]*\)$/\2/p' "$HEADER" | paste -sd. -)
VCPKG_VERSION=$(sed -n 's/^ *"version": "\(.*\)",$/\1/p' packaging/vcpkg/super-modbus/vcpkg.json)
for PLACE in "$HEADER (SUPER_MODBUS_VERSION):$HEADER_VERSION" "$HEADER (MAJOR, MINOR, PATCH):$HEADER_PARTS" \
             "packaging/vcpkg/super-modbus/vcpkg.json:$VCPKG_VERSION"; do
    if [ "${PLACE##*:}" != "$VERSION" ]; then
        echo "error: CMakeLists.txt says version $VERSION, but ${PLACE%:*} says \"${PLACE##*:}\"" >&2
        exit 1
    fi
done

# The first "## [x.y.z]" heading is the newest release; "## [Unreleased]" does not count. Without this, a release that
# is written up in the changelog but bumped nowhere else passes, as the section of the version before is still there.
NEWEST=$(sed -n 's/^## \[\([0-9][0-9.]*\)\].*/\1/p' CHANGELOG.md | sed -n '1p')
if [ -n "$NEWEST" ] && [ "$NEWEST" != "$VERSION" ]; then
    echo "error: CMakeLists.txt says version $VERSION, but the newest section in CHANGELOG.md is $NEWEST" >&2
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

echo "Version $VERSION: CMakeLists.txt, version.hpp, the vcpkg port and CHANGELOG.md agree${1:+, and so does the tag $1}"
