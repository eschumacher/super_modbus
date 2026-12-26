"""What `conan create .` runs against the package it has just built: the programs of this directory."""

import os

from conan import ConanFile
from conan.tools.build import can_run
from conan.tools.cmake import CMake, cmake_layout


class SuperModbusPackageTest(ConanFile):
    settings = "os", "arch", "compiler", "build_type"
    generators = "CMakeDeps", "CMakeToolchain"

    def requirements(self):
        self.requires(self.tested_reference_str)

    def layout(self):
        cmake_layout(self)

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def test(self):
        if can_run(self):
            for program in ("use_core", "use_lib", "use_transports"):
                path = os.path.join(self.cpp.build.bindir, program)
                if program != "use_transports" or os.path.exists(path) or os.path.exists(path + ".exe"):
                    self.run(path, env="conanrun")
