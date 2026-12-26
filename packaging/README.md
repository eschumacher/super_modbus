# Packaging

How the library reaches a project that does not copy or `add_subdirectory()` it. All of these give the same three
CMake targets (`super-modbus::core`, `super-modbus::super-modbus`, `super-modbus::transports`); CI builds each of
them and runs the programs of `test/package` against the result.

| | Where | Use |
|---|---|---|
| CMake package | installed by `cmake --install` | `find_package(super-modbus REQUIRED)` |
| pkg-config | installed along with it, in `lib/pkgconfig` | `pkg-config --cflags --libs super-modbus-transports` (or `super-modbus`, `super-modbus-core`) |
| Conan | `conanfile.py` in the top directory | `conan create .`, then require `super-modbus/<version>` |
| vcpkg | `packaging/vcpkg/super-modbus` | `vcpkg install super-modbus --overlay-ports=<checkout>/packaging/vcpkg` |

## Conan

`conan create .` builds the checkout it is run in and tests the package. Options: `shared` (off), `fPIC` (on), and
`transports` (on; off leaves out the TCP, UDP and serial transports and `TcpServer`). The version is read from
`CMakeLists.txt`.

## vcpkg

The port in `packaging/vcpkg/super-modbus` is an overlay port: it builds the checkout it sits in, so it needs no
release. To put a release into a registry, replace the first line of `portfile.cmake` with the sources of the tag,

```cmake
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO eschumacher/super_modbus
    REF "v${VERSION}"
    SHA512 <of the archive; vcpkg prints it when this is 0>
    HEAD_REF main
)
```

and the version in `vcpkg.json` is the one `scripts/check_version.sh` compares with `CMakeLists.txt`.

## Version numbers

`CMakeLists.txt` holds the version. `include/super_modbus/core/version.hpp` and `vcpkg.json` repeat it, and
`scripts/check_version.sh`, which CI runs, fails when they differ. Shared libraries carry it in their names:
`libsuper-modbus.so.0.3` for all of 0.3.x, and `libsuper-modbus.so.1` from 1.0 on.
