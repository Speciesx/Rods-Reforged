import glob
import os
from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get, replace_in_file


class RorDependencies(ConanFile):
    """All dependencies in the versions and with the patches of the ror-dependencies repository, as one package"""
    name = "ror-dependencies"
    url = "https://github.com/Speciesx/ror-dependencies"
    description = "Dependencies of Rods Reforged"
    settings = "os", "compiler", "build_type", "arch"

    def layout(self):
        cmake_layout(self)

    def source(self):
        get(self, f"{self.url}/archive/{self.version}.tar.gz", strip_root=True)

    def generate(self):
        CMakeToolchain(self).generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def package(self):
        # The name of the folder depends on the system and the compiler
        for folder in glob.glob(os.path.join(self.build_folder, "Dependencies_*")):
            copy(self, "*", folder, self.package_folder)
            self._make_relocatable(folder)

    def _make_relocatable(self, build_path):
        """Some CMake files contain the folder where they were built, which doesn't stay"""
        for file in glob.glob(os.path.join(self.package_folder, "**", "*.cmake"), recursive=True):
            package_path = os.path.relpath(self.package_folder, os.path.dirname(file))
            replace_in_file(self, file, build_path.replace("\\", "/"),
                            "${CMAKE_CURRENT_LIST_DIR}/" + package_path.replace("\\", "/"), strict=False)

    def package_info(self):
        # The libraries bring their own CMake files along
        self.cpp_info.set_property("cmake_find_mode", "none")
        self.cpp_info.libdirs = ["lib", "lib/OGRE"]
