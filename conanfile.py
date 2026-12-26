"""Conan recipe: builds the sources it sits in.

    conan create .                       builds the package and test/package against it
    conan create . -o "&:shared=True"    as shared libraries

A project then requires "super-modbus/<version>" and links super-modbus::transports, super-modbus::super-modbus or
super-modbus::core, as with find_package(super-modbus).
"""

import os
import re

from conan import ConanFile
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, load, rmdir


class SuperModbusConan(ConanFile):
    name = "super-modbus"
    description = "Modbus RTU, ASCII and TCP: a portable core without I/O, blocking masters and slaves, transports"
    license = "Apache-2.0"
    url = "https://github.com/eschumacher/super_modbus"
    homepage = "https://github.com/eschumacher/super_modbus"
    topics = ("modbus", "rtu", "tcp", "embedded", "industrial")
    package_type = "library"
    settings = "os", "arch", "compiler", "build_type"
    options = {"shared": [True, False], "fPIC": [True, False], "transports": [True, False]}
    default_options = {"shared": False, "fPIC": True, "transports": True}
    exports = "CMakeLists.txt"
    exports_sources = "CMakeLists.txt", "LICENSE", "cmake/*", "include/*", "src/*"
    test_package_folder = "test/package"

    def set_version(self):
        # The version is the one of the CMake project
        cmake_lists = load(self, os.path.join(self.recipe_folder, "CMakeLists.txt"))
        self.version = self.version or re.search(r"project\(.*VERSION ([0-9.]+)", cmake_lists).group(1)

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")

    def validate(self):
        check_min_cppstd(self, 17)

    def layout(self):
        cmake_layout(self)

    def generate(self):
        toolchain = CMakeToolchain(self)
        toolchain.variables["BUILD_TESTS"] = False
        toolchain.variables["BUILD_EXAMPLES"] = False
        toolchain.variables["SUPER_MODBUS_TRANSPORTS"] = bool(self.options.transports)
        toolchain.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        copy(self, "LICENSE", self.source_folder, os.path.join(self.package_folder, "licenses"))
        CMake(self).install()
        # Conan generates these for whoever uses the package
        rmdir(self, os.path.join(self.package_folder, "lib", "cmake"))
        rmdir(self, os.path.join(self.package_folder, "lib", "pkgconfig"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "super-modbus")

        core = self.cpp_info.components["core"]
        core.set_property("cmake_target_name", "super-modbus::core")
        core.set_property("pkg_config_name", "super-modbus-core")
        core.libdirs = []
        core.bindirs = []

        blocking = self.cpp_info.components["super-modbus"]
        blocking.set_property("cmake_target_name", "super-modbus::super-modbus")
        blocking.set_property("pkg_config_name", "super-modbus")
        blocking.libs = ["super-modbus"]
        blocking.requires = ["core"]

        if self.options.transports:
            transports = self.cpp_info.components["transports"]
            transports.set_property("cmake_target_name", "super-modbus::transports")
            transports.set_property("pkg_config_name", "super-modbus-transports")
            transports.libs = ["super-modbus-transports"]
            transports.requires = ["super-modbus"]
            if self.settings.os == "Windows":
                transports.system_libs = ["ws2_32"]
