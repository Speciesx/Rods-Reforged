# Building Rods Reforged

These instructions are for Rods Reforged. The [wiki of Rigs of Rods](https://github.com/RigsOfRods/rigs-of-rods/wiki) describes the original game, which uses other dependencies.

## Requirements

* Windows: Visual Studio 2022
* Linux: GCC 13
* CMake 3.24 or newer
* Git
* Python, it applies the patches of the dependencies
* The [Vulkan SDK](https://vulkan.lunarg.com/sdk/home) on Windows, or the packages `libvulkan-dev` and `glslang-dev` on Linux. They are needed to build OGRE with its Vulkan renderer

The game is written in C++20. All packages for Ubuntu 24.04 are listed in the [build workflow](.github/workflows/build-game.yml).

## Windows

### 1. Dependencies

Rods Reforged needs its own [ror-dependencies](https://github.com/Speciesx/ror-dependencies/tree/OGRE-14.6), branch `OGRE-14.6`. Those of Rigs of Rods don't work.

```
git clone -b OGRE-14.6 https://github.com/Speciesx/ror-dependencies.git
cd ror-dependencies
cmake -S . -B build_x64 -G "Visual Studio 17 2022" -A x64
cmake --build build_x64 --config Release
```

The result is in the folder `build_x64\Dependencies_Windows_Visual-Studio-17-2022`.

### 2. Game

```
git clone --recursive -b reforged https://github.com/Speciesx/Rods-Reforged.git
cd Rods-Reforged
cmake -S . -B build_x64 -G "Visual Studio 17 2022" -A x64 -DROR_DEPENDENCY_DIR=<folder with the built dependencies>
cmake --build build_x64 --config Release
```

The game is in the folder `build_x64\bin`. Use `Release` to play: the other configurations are much slower.

After an update, run both `cmake` commands again. If the dependencies have changed as well, build them first.

## Linux

The dependencies are built with [Conan 2](https://conan.io/), like in the build workflow:

```
git clone --recursive -b reforged https://github.com/Speciesx/Rods-Reforged.git
cd Rods-Reforged
conan profile detect
conan remote add rigs-of-rods-deps https://nexus.anotherfoxguy.com/repository/rigs-of-rods/ -f
conan remote add reforged tools/conan -f
cmake . -GNinja -DCMAKE_BUILD_TYPE=Release -Bbuild -DCMAKE_PROJECT_TOP_LEVEL_INCLUDES=cmake/conan_provider.cmake -DROR_DEPENDENCY_DIR=build/conan/dependencies -DCMAKE_INSTALL_PREFIX=redist -DCREATE_CONTENT_FOLDER=ON
cd build
ninja install
```

The game is in the folder `redist`, start it with `RunRoR`.

Conan builds the commit of ror-dependencies which is named in `conanfile.py`. It also works on Windows, see the build workflow.

## Renderers

| Renderer | Windows | Linux |
|---|---|---|
| Direct3D 11 | yes | no |
| OpenGL 3+ | yes | yes |
| Vulkan (beta) | yes | not loaded, commented out in `plugins.cfg` |

Direct3D 9 and the old OpenGL are no longer supported.

## Dependencies

These are the versions in ror-dependencies. PagedGeometry, Hydrax and SkyX are part of the source code of the game.

### Required

| Library | Version | Purpose |
|---|---|---|
| OGRE | 14.6.7 in development, a fixed commit with patches | Graphics |
| SDL | 3.4 | Window, keyboard, mouse, gamepads, steering wheels |
| MyGUI | 3.5.4 | User interface |
| fmt | 12.2 | Text formatting |
| RapidJSON | a fixed commit | JSON files |

### Optional

| Library | Version | Purpose |
|---|---|---|
| OpenAL Soft | 1.25 | Sound |
| AngelScript | 2.38 | Scripts, races and the ImGui dashboards |
| SocketW | 3.11 | Multiplayer |
| cURL | 8.21, from the system on Linux | Online services, like the mod repository |
| discord-rpc | 3.4.0, only with Conan | Shows the game in the Discord profile |

The Cg toolkit is not needed: Cg shaders of mods are translated by the game.

For the licenses see [DEPENDENCIES.md](DEPENDENCIES.md).

## CMake options

| Option | Default | Meaning |
|---|---|---|
| `ROR_DEPENDENCY_DIR` | `dependencies` in the source folder | Folder with the built dependencies |
| `ROR_CREATE_CONTENT_FOLDER` | `ON` | Pack the base content from the submodule `content` |
| `ROR_USE_PCH` | `ON` | Precompiled header, for faster builds |
| `ROR_BUILD_DEV_VERSION` | `ON` | Mark the build as a development version |
| `ROR_BUILD_DOC_DOXYGEN` | `OFF` | Build the documentation of the source code with Doxygen |
| `ROR_BUILD_INSTALLER` | `Off` | Windows installer: `Off`, `Online`, `Offline` or `Bundled` |
| `ROR_OGRE_CG_PLUGIN` | `OFF` | Load OGRE's Cg plugin, only for dependencies which were built with Cg |
| `ROR_USE_OPENAL`, `ROR_USE_ANGELSCRIPT`, `ROR_USE_SOCKETW`, `ROR_USE_CURL`, `ROR_USE_DISCORD_RPC` | `ON` if found | Switch optional libraries off |
