![release](https://flat.badgen.net/github/release/RigsOfRods/rigs-of-rods)
![contributors](https://flat.badgen.net/github/contributors/RigsOfRods/rigs-of-rods)
![last commit](https://flat.badgen.net/github/last-commit/RigsOfRods/rigs-of-rods)
[![Translations](https://hosted.weblate.org/widgets/rigs-of-rods/-/game/svg-badge.svg)](https://hosted.weblate.org/projects/rigs-of-rods/)
[![Coverity Scan Status](https://img.shields.io/coverity/scan/16646.svg?style=flat-square)](https://scan.coverity.com/projects/rigsofrods-rigs-of-rods)
[![Build game](https://github.com/RigsOfRods/rigs-of-rods/workflows/Build%20game/badge.svg)](https://github.com/RigsOfRods/rigs-of-rods/actions?query=workflow%3A%22Build+game%22)


![Rigs of Rods](doc/images/RoR_Banner.png)

## Rods Reforged

**Rods Reforged** is an independent fork of [Rigs of Rods](https://github.com/RigsOfRods/rigs-of-rods). It is not an official Rigs of Rods release.

It is **fully compatible with Rigs of Rods content**: vehicles, terrains and mods from the [Rigs of Rods repository](https://forum.rigsofrods.org/resources/) work as they are.

To create and edit vehicles, see the new vehicle editor **[NodeBeamEditor](https://github.com/Speciesx/NodeBeamEditor)**.

**Contents:** [What's different](#whats-different-from-rigs-of-rods) - [Renderers](#renderers) - [Get and build it](#get-and-build-rods-reforged) - [Files and folders](#files-and-folders) - [Original README](#rigs-of-rods---open-source-soft-body-physics-sandbox)

### What's different from Rigs of Rods

**Engine**
* OGRE 14.6 instead of OGRE 1.11
* Direct3D 11, OpenGL 3+ and Vulkan instead of Direct3D 9 and the old OpenGL
* Cg shaders without the Cg plugin: compiled as HLSL on Direct3D, translated to GLSL on OpenGL and Vulkan, so old content keeps working
* SDL3 for the window, keyboard, mouse, gamepads, steering wheels and force feedback; it replaces OIS

**Terrain editor**

Opens from the main menu, single player only, with undo and redo.

* Maps: new ones from 1 to 8 km, or a copy of an existing one. They are saved as a project, or exported as a ZIP file with everything they need
* Ground: shape it with brushes, or generate hills, mountains, dunes and canyons with erosion, on the whole map or a part of it
* Textures: paint with 21 physically based grounds; the textures of old maps can be replaced with them
* Rivers and lakes: rivers flow downhill, join, branch and can end in a delta; lakes have their own water level. Colour, clarity, current and foam can be set
* Roads: two or four lanes with markings, bends, junctions, crossings and rings; the ground is fitted to them, and bridges and ramps are built where they are needed
* Railways: laid point by point with transition curves, turnouts which can be switched, bridges and level crossings, or from single pieces
* Objects and vehicles: with previews and search; they dock to each other and to roads, trains snap to tracks. Several can be selected, moved and turned together
* Vegetation: brushes for trees, bushes and ten kinds of grass, also as natural forests with clearings and groups of species
* Own content: models, trees, buildings and grass from the folder `editor_content`, loaded without a restart

**Soft ground, rivers and mud**
* Wheels and bodies sink into mud, sand and snow; dirt, grass and gravel give way when they are soaked
* How deep the tracks get depends on the load, the wheel, its speed and slip; blades cut channels and push the earth along
* Rivers carry boats and vehicles with their current
* Mud sticks to the wheels, flies off at speed and is washed off in water

Deformation of the ground is for single player only. Deformation and mud can be switched off.

**Sky and weather (SkyX)**
* SkyX replaces Caelum; maps with Caelum settings are lit and fogged like they were with Caelum
* New "Weather settings" window: time of day, clouds, fog on any map, precipitation, night brightness
* Dark nights by default, so headlights and street lights matter
* 3D rain with splashes and 3D snowflakes, which drift with the wind and stay out of buildings and cabs
* Rain wets the ground, roads and buildings and fills puddles; under roofs and bridges it stays dry
* Snow covers the ground, trees, buildings and vehicles, its height is adjustable, and wheels leave tracks in it
* Less grip on wet and snowy ground, and deep snow slows wheels down (single player only, can be switched off)
* Weather sounds for rain, wind and thunder; lightning strikes reach the ground
* Under water, the background and the fog take on the water colour

**Water (Hydrax)**
* New "Water settings" window with presets, also your own ones
* Waves get flatter at the shore
* Boats make bow and stern waves
* The water gets darker at night
* Water physics and particles follow the visible waves (single player only)

**Graphics**
* Physically based ground, lit by the sky
* Lighting per pixel, also for trees and grass, with up to 32 lights per surface
* Vehicle lights with a realistic reach
* Street lights which are only on at night (keyword `lights_at_night` in the `.odef` file)
* Reworked shadows: stable cascades, quality presets, soft edges; leaves and grass cast shadows, and trees and grass receive them
* Ambient occlusion with three levels (off by default)
* Trees sway in the wind, light shines through their leaves, and they change smoothly to simpler shapes in the distance
* Reversed depth buffer: distant surfaces don't flicker
* Heat haze behind jet and turboprop engines is back
* Survey map shows the Hydrax water and the changes made in the terrain editor
* Level-of-detail range adjustable in the menu

**Performance**
* Vehicle bodies are deformed on the graphics card (Direct3D 11, OpenGL 4.3), otherwise by the processor with AVX2 where it's available
* Soft-body beams batched into one draw call per material
* Trees are drawn with hardware instancing, and their distant shadows are simpler (adjustable)
* Static objects, roads and railways are batched, distant ones in large blocks
* Vegetation is prepared on another thread while the scene is rendered
* Distant shadow cascades take turns instead of being drawn in every frame
* Only the lights which reach an object are computed
* The water only draws the scene again while water is seen
* Wave heights computed on multiple cores, with SSE2
* Mirrors and video cameras render without shadows, with less detail and on alternating frames
* Separate FPS limit for the main menu

**Dashboards, controls and sound**
* New ImGui dashboards for cars/trucks, airplanes, boats and trains, with settings per vehicle; minimal views for cars and airplanes
* Odometer and trip meter; each vehicle keeps its mileage across sessions
* Adjustable speed limit for trains
* One set of bindings for all gamepads; controllers can be connected and disconnected during the game
* Windows stay where they were left
* New "Trains" spawn category
* Cabin sounds like the turn signal are muffled outside of the vehicle
* Engines torn off an aircraft fail, and engines drown in water

**For modders**
* Script API: individual wheels and differentials, odometer, speed limit, render statistics
* `.odef`: `lights_at_night`
* `.soundscript`: `interior` for cabin sounds
* `.terrn2`: `Description`, shown and searched in the map selector
* `ground_models.cfg`: how soft the ground is and how deep wheels dig
* Trees can have simpler meshes for the distance and normal maps, like objects

Besides that, many crashes, memory leaks and errors in physics, graphics, menus and content loading were fixed.

### Renderers

| Renderer | Status |
|---|---|
| Direct3D 11 | Windows, recommended there |
| OpenGL 3+ | Windows and Linux, all features |
| Vulkan | Windows, beta. Nearly all features, including physically based ground, wet and snowy surfaces, 3D snowflakes, tracks in soft ground and instanced trees. Ambient occlusion is missing, and the bodies of vehicles are deformed on the CPU |

### Get and build Rods Reforged

Test builds for Windows and Linux are on the **[releases page](https://github.com/Speciesx/Rods-Reforged/releases)**. They are made from time to time, while this README describes the current source code, so newer features may be missing in them. The downloads and build guides further below are for the original Rigs of Rods.

To build it from source you need:
* Visual Studio 2022 on Windows, or GCC 13 on Linux (C++20)
* CMake and Git
* The Vulkan SDK, to build OGRE
* The dependencies of Rods Reforged: [ror-dependencies](https://github.com/Speciesx/ror-dependencies/tree/OGRE-14.6), branch `OGRE-14.6`. Those of Rigs of Rods don't work

Build the dependencies in the `Release` configuration first, then the game:

```
git clone --recursive -b reforged https://github.com/Speciesx/Rods-Reforged.git
cd Rods-Reforged
cmake -S . -B build_x64 -DROR_DEPENDENCY_DIR=<folder with the built dependencies>
cmake --build build_x64 --config Release
```

See **[BUILDING.md](BUILDING.md)** for all steps on Windows and Linux, the dependencies and the CMake options.

### Files and folders

Rods Reforged uses the same user folder as Rigs of Rods (on Windows `Documents\My Games\Rigs of Rods`), so both share the installed mods and can be used side by side. These folders are its own:

| Folder | Content |
|---|---|
| `config-reforged` | Settings and key bindings |
| `cache-reforged` | Cached files |
| `editor_projects` | Maps of the terrain editor |
| `editor_content` | Your own models, trees and grass for the terrain editor |

Settings are not taken over from Rigs of Rods; files can be copied from `config` to `config-reforged`.

### Report a problem

Please report problems with Rods Reforged [here](https://github.com/Speciesx/Rods-Reforged/issues), not to the Rigs of Rods team. Attach `RoR.log` from the folder `logs` and name the renderer. Reports about steering wheels and force feedback are especially welcome, since they have hardly been tested so far.

The rest of this file is the original Rigs of Rods README.

## Rigs of Rods - open-source, soft-body physics sandbox

**Rigs of Rods (also known as RoR)** is an open-source physics sandbox simulation game that can simulate the motion and deformation of vehicles in real time. Originally started in 2005, it has grown into a flexible and powerful simulation sandbox that supports a wide range of vehicles, physical objects, and environments.

[Community Forums](https://forum.rigsofrods.org/) -
[Documentation](https://docs.rigsofrods.org/) -
[Developer Portal](https://developer.rigsofrods.org/) -
[What's New?](https://forum.rigsofrods.org/forums/announcements.44/)

## Features

* **Vehicles of all kinds:** cars, trucks, trains, boats, airplanes, helicopters, and heavy machinery
* **Intuitive  gameplay:** walk around, enter/exit vehicles, spawn multiple at once
* **Flexible playstyles:** arcade-style keyboard driving to full gamepad, wheel, and pedal setups
* **Community support:** built-in browser for mods, plus vehicle part swapping and scripting with [AngelScript](https://www.angelcode.com/angelscript/).
* **Multiplayer support:** dedicated servers, in-game server browser

## Getting started

### Get the game

Ready to drive? Grab the latest version from the **[Rigs of Rods website](https://www.rigsofrods.org/download)**.

### Build from source

Read the official guide for compilation instructions on every supported platform.

For detailed instructions on compiling from source, see the **[Guide to building Rigs of Rods](https://github.com/RigsOfRods/rigs-of-rods/wiki)** for Windows and Linux.

## Join the community

Rigs of Rods is a community of creators, players, and developers who share a passion for physics simulation. Whether you’re here to play, build, or contribute, you are welcome to be a part of our community.

* Join the discussion on the [community forums](https://forum.rigsofrods.org/).
* Chat with other players and developers on the [official Discord server](https://discord.gg/rigsofrods).

## Community Mods

### Where to get mods (AKA "resources", "content," etc)

Rigs of Rods, by default, includes only a small selection of built-in content. Most vehicles, terrains, and other additions are provided as user-generated mods available through the **[official Rigs of Rods repository](https://forum.rigsofrods.org/resources/)**. These community-created assets are separate from the core project and are not covered under the project's license, as they are contributed and licensed by their individual creators. As such, they will never be included with the game by default.

As of version 2022.04, resources can be installed from within the game itself. **[Read the Guide to Installing Mods](https://docs.rigsofrods.org/gameplay/installing-content/)**.

### How to create your own mods

Creating mods for Rigs of Rods can be a challenging yet highly rewarding experience. While it may take time to learn the tools, formats, and techniques involved, the [official documentation](https://docs.rigsofrods.org) provides step-by-step guidance to help you get started. The community is also active and welcoming, through the community forums, community Discord server, and other resources where you can ask questions and share your progress.

## Contributors

<a href="https://github.com/rigsofrods/rigs-of-rods/graphs/contributors">
  <img src="https://contrib.rocks/image?repo=rigsofrods/rigs-of-rods" />
</a>

For involved authors see [AUTHORS.md](AUTHORS.md).

## Sponsors

<a href="https://www.digitalocean.com/">
    <img src="https://opensource.nyc3.cdn.digitaloceanspaces.com/attribution/assets/SVG/DO_Logo_horizontal_blue.svg" width="201px">
</a>

## License

Copyright (c) 2005-2013 Pierre-Michel Ricordel  
Copyright (c) 2007-2013 Thomas Fischer  
Copyright (c) 2009-2025 Petr Ohlidal and Rigs of Rods contributors

Rigs of Rods went open source under GPLv2 or later on the 8th of February, 2009.

Rigs of Rods is now licensed under GPLv3 or later:
```
Rigs of Rods is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License version 3, as
published by the Free Software Foundation.

Rigs of Rods is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Rigs of Rods. If not, see <http://www.gnu.org/licenses/>.
```

For the full license text see [COPYING](COPYING).
For licenses of used libraries see [DEPENDENCIES.md](DEPENDENCIES.md).

