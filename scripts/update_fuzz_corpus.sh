#!/bin/bash
# Fuzz every target for a while, starting from the corpus in fuzz/corpus, then reduce the corpus again to the
# smallest set of inputs that reaches the same code. Run it after changing what the targets or the library parse.
#
#   scripts/update_fuzz_corpus.sh [seconds per target, default 120]
#
# Needs Clang with libFuzzer. Builds in build-fuzz and leaves what it found in build-fuzz/found.

set -euo pipefail
cd "$(dirname "$0")/.."

SECONDS_PER_TARGET="${1:-120}"
TARGETS="fuzz_server fuzz_parsers fuzz_event_client fuzz_blocking"

cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER="${CXX:-clang++}" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DBUILD_FUZZERS=ON -DBUILD_TESTS=OFF -DBUILD_EXAMPLES=OFF > /dev/null
cmake --build build-fuzz -j"$(nproc)" > /dev/null

for target in $TARGETS; do
    found="build-fuzz/found/$target"
    mkdir -p "$found" "fuzz/corpus/$target"
    echo "== $target: fuzzing for $SECONDS_PER_TARGET s"
    "./build-fuzz/fuzz/$target" -max_total_time="$SECONDS_PER_TARGET" -timeout=10 "$found" "fuzz/corpus/$target" \
        2>&1 | tail -n 1

    # Into a fresh directory each time: the reduced set replaces the old corpus, it is not added to it
    reduced="build-fuzz/reduced/$target.$(date +%s)"
    mkdir -p "$reduced"
    "./build-fuzz/fuzz/$target" -set_cover_merge=1 -use_counters=0 "$reduced" "$found" "fuzz/corpus/$target" \
        > "$reduced.log" 2>&1
    find "fuzz/corpus/$target" -type f -delete
    cp "$reduced"/* "fuzz/corpus/$target/"
    echo "   $(find "fuzz/corpus/$target" -type f | wc -l) inputs, $(cat "fuzz/corpus/$target"/* | wc -c) bytes"
done
echo "Review with 'git status fuzz/corpus', then 'git add -A fuzz/corpus' and commit."
