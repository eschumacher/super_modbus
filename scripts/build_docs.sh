#!/bin/bash
# Generates the API documentation with Doxygen into docs/html, from Doxyfile.in and the version in CMakeLists.txt.

set -euo pipefail
cd "$(dirname "$0")/.."

VERSION=$(sed -n 's/^project(.* VERSION \([0-9][0-9.]*\).*/\1/p' CMakeLists.txt)
sed "s|@PROJECT_VERSION@|${VERSION}|g" Doxyfile.in > Doxyfile
trap 'rm -f Doxyfile' EXIT

doxygen Doxyfile
test -f docs/html/index.html
echo "Documentation for version ${VERSION}: $(find docs/html -name '*.html' | wc -l) pages in docs/html"
