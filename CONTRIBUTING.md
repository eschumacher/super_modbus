# Contributing

Changes are welcome: fixes, tests, examples for more platforms, and reports of devices the library does or does not
get along with.

## A change needs

1. Tests for what it changes. A fix comes with a test that fails without it. A test does not pass or fail by how
   fast the machine is: CI runs the tests side by side and under sanitizers, where a thread may get a few
   milliseconds now and then. Where a test needs another thread to have got somewhere, it waits until it has, with
   a limit of many seconds that only a real fault reaches.
2. All tests passing: `ctest --test-dir build --output-on-failure`.
3. Formatted code: see [Formatting](#formatting).
4. A line in [CHANGELOG.md](CHANGELOG.md) under the version in progress, if a user of the library would notice the
   change. A change that makes existing code fail to compile, or behave differently, is marked **Breaking** there,
   with what to use instead.
5. A pull request against `main`. CI runs on it; the check named "CI Summary" says whether everything passed.
   CI has no macOS job: if a change touches what macOS does differently (`src/transports`), say in the pull
   request whether it was built and run there.

## The rules the library keeps to

They are what make it fit into other people's code, so a change that breaks one needs a very good reason.

- **Three layers, and dependencies only downwards.** The core (`include/super_modbus/core/`) knows nothing of the
  masters and slaves (`blocking/`), which know nothing of the transports (`transports/`). Modbus itself (frames,
  function codes, the rules of a request and its answer) belongs in the core, so that every layer above gets it.
- **The core is C++11 without anything else**: no I/O, no heap, no exceptions, no RTTI, no threads, no clock of its
  own, and no header from outside its directory other than the freestanding ones. CI compiles it for a Cortex-M0
  and an AVR, and runs it as firmware on a Cortex-M3 with a size budget.
- **Nothing sleeps and nothing polls.** The library waits in one place only, inside a transport's `Read()`, and
  returns the moment there is something to do. Code that needs time is given the time by its caller. No call a
  user has to make periodically for the library to work, other than to serve requests.
- **Latency is measured.** A change to the request path, a transport or the API comes with the numbers of
  `bench/` before and after (`README.md`, "Latency").
- **Bytes from the wire are hostile.** Whatever parses them is covered by a fuzz target in `fuzz/`, and new parsing
  code gets one. After changing what is parsed, run `scripts/update_fuzz_corpus.sh`.
- **The API may still change before 1.0**, and then cleanly: no deprecated aliases, but an entry in the changelog.
  `README.md`, "Versions and stability", says what is promised.

## Building and testing

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTS=ON -DBUILD_EXAMPLES=ON
```

```bash
cmake --build build -j
```

```bash
ctest --test-dir build --output-on-failure -j
```

The README's "Testing" section describes the other kinds of test: fuzzing, interoperability with other Modbus
software, the soak test, and the latency benchmark. [INTEROP.md](INTEROP.md) lists what the library has been tested
against and the checks that are done by hand, on real hardware.

### Run CI locally

To run the same checks as CI (format, build, tests, E2E) locally:

```bash
./scripts/ci-local.sh
```

Options: `--no-e2e` (skip TCP E2E), `--no-rtu-e2e` (skip RTU mbpoll script), `--clang-tidy` (run clang-tidy),
`--release` (also run Release build). See `./scripts/ci-local.sh --help`.

The firmware examples have builds of their own, which CI runs in emulators:
[`examples/platforms/cortex-m`](examples/platforms/cortex-m/) and
[`examples/platforms/esp32`](examples/platforms/esp32/).

### Code coverage

CI measures line coverage of the test suite and reports it to Codecov. To generate the report locally (needs
`lcov`):

```bash
mkdir -p build-cov && cd build-cov
cmake .. -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTS=ON -DCOVERAGE=ON -DBUILD_EXAMPLES=ON
make -j$(nproc)
make coverage-super_modbus_tests
# HTML report: build-cov/coverage-super_modbus_tests/index.html
# Summary: lcov --list build-cov/filtered-super_modbus_tests.info
```

The target works with GCC (using `gcov`) and Clang (using `llvm-cov`), and with lcov 1.x and 2.x. The report leaves
out system headers and GoogleTest.

## Formatting

`clang-format -i <files>`. CI checks with clang-format 21.1.8 (the version in `.clang-format-version`), and other
versions format some code differently; `pipx install clang-format==21.1.8` or
`python -m pip install clang-format==21.1.8` gets you the same one.

### Git hooks (recommended)

The repository includes git hooks that check the formatting before commits and pushes. To install them:

```bash
./scripts/setup-git-hooks.sh
```

It makes git run the hooks in `.githooks` (`git config core.hooksPath .githooks`):

- **pre-commit hook**: formats the staged C++ files and stages them again
- **pre-push hook**: refuses a push with C++ files that are not formatted, in the commits the remote does not have
  yet

Both do so only with the clang-format version the repository is formatted with. With another version, or none, they
say so and leave the check to CI, because another version would complain about, or change, files that are fine. If
a hook reports the wrong version although you installed the right one, the old one comes first on your `PATH`
(`where clang-format` on Windows, `which -a clang-format` elsewhere).

To bypass the hooks (not recommended):

```bash
git commit --no-verify
git push --no-verify
```

## Examples

An example is built and run by CI, or it does not stay correct. The ones in `examples/core`, `examples/blocking`
and `examples/transports` are part of the main build. A project for a kind of hardware goes in
`examples/platforms/<name>/`, named by what people search for, with a build and a README of its own, and comes
with a CI job that at least builds it and, where an emulator exists, runs it.

## Releasing

Changes are recorded in [CHANGELOG.md](CHANGELOG.md). To release the version that `CMakeLists.txt` names:

1. Give the version's section of `CHANGELOG.md` its date: `## [x.y.z] - date`. `scripts/check_version.sh` checks
   that the version is the same everywhere, and CI runs it.
2. Tag that commit on `main` and push the tag, not a release made on github.com:
   `git tag vx.y.z && git push origin vx.y.z`.

The tag starts `.github/workflows/release.yml`, which checks the tag against both files, builds and tests, creates
the GitHub release with that changelog section as its notes, and publishes the API documentation to GitHub Pages.
Publishing needs two settings once: Pages enabled with "GitHub Actions" as the source (Settings > Pages), and a tag
rule `v*` under "Deployment branches and tags" of the environment `github-pages` (Settings > Environments), which
otherwise allows the default branch only. `scripts/build_docs.sh` generates the same documentation locally into
`docs/html`.
