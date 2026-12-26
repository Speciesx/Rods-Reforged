import os
from conan import ConanFile
from conan.tools.cmake import CMakeConfigDeps, CMakeToolchain
from conan.tools.files import copy

class RoR(ConanFile):
    name = "Rigs of Rods"
    settings = "os", "compiler", "build_type", "arch"

    def layout(self):
        self.folders.generators = os.path.join(self.folders.build, "generators")

    def requirements(self):
        # A commit of the ror-dependencies repository, see 'tools/conan/recipes/ror-dependencies/config.yml'
        self.requires("ror-dependencies/550cef3b665a9d9f915f82c74db5a86c9a85da1f")
        self.requires("discord-rpc/3.4.0@anotherfoxguy/stable")

    def generate(self):
        CMakeToolchain(self).generate()
        deps = CMakeConfigDeps(self)
        deps.set_property("rapidjson", "cmake_find_mode", "none")  # For discord-rpc only, the game uses the one of ror-dependencies
        deps.generate()

        # Point ROR_DEPENDENCY_DIR to this folder
        copy(self, "*", self.dependencies["ror-dependencies"].package_folder, os.path.join(self.build_folder, "dependencies"))

        for dep in self.dependencies.values():
            for f in dep.cpp_info.bindirs:
                self.cp_data(f)
            for f in dep.cpp_info.libdirs:
                self.cp_data(f)

    def cp_data(self, src):
        bindir = os.path.join(self.build_folder, "bin")
        copy(self, "*.dll", src, bindir, False)
        copy(self, "*.so*", src, bindir, False)
