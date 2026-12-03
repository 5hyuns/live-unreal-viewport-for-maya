# Live Unreal Viewport for Maya
[![Maya](https://img.shields.io/badge/Maya-2022%20%7C%202024%20%7C%202026-00B4FF?style=flat-square&logo=autodesk)](https://www.autodesk.com/products/maya)
[![Unreal Engine](https://img.shields.io/badge/Unreal_Engine-5.4-0E1128?style=flat-square&logo=unrealengine&logoColor=white)](https://www.unrealengine.com/)
[![Windows](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6?style=flat-square)](#requirements)
[![License](https://img.shields.io/badge/License-MIT-green?style=flat-square)](LICENSE)
[![Version](https://img.shields.io/badge/Version-0.1.0-blue?style=flat-square)](https://github.com/5hyuns/live-unreal-viewport-for-maya/releases/latest)

🔗 **[Project Page](https://5hyuns.github.io/live-unreal-viewport-for-maya/)** · ⬇️ **[Download](https://github.com/5hyuns/live-unreal-viewport-for-maya/releases/latest)** · 📖 **[User Guide](docs/user-guide.md)**

**Your Maya viewport, rendered by Unreal.**

Keep your rigs, keys and deformers in Maya, and see the shot under the Unreal level's lights and shadows. No FBX export, no waiting for test renders.

Free · MIT license · Windows 10/11 · Maya 2022, 2024, 2026 · Unreal Engine 5.4

<img src="docs/images/playblast-astrobot.webp" width="100%" alt="A playblast rendered by Unreal of a robot character dancing on a platform in a desert level; bottom left, the same frames in Viewport 2.0">

*A playblast from the Live view, rendered by Unreal. Bottom left: the same frames in Viewport 2.0.*<br>
<sub>Astro Bot™ © Sony Interactive Entertainment. Unofficial fan remake. Environment: Stack O Bot (Unreal Engine sample).</sub>

## Contents

- [How it works](#how-it-works)
- [Your playblast is the render](#your-playblast-is-the-render)
- [Work in Maya, see it in Unreal](#work-in-maya-see-it-in-unreal)
- [Unreal levels and Fab assets in your Maya scene](#unreal-levels-and-fab-assets-in-your-maya-scene)
- [Details](#details)
- [Requirements](#requirements)
- [Install](#install)
- [Known limits](#known-limits)
- [FAQ](#faq)
- [Build from source](#build-from-source)
- [License](#license)

---

## How it works

1. **Maya** sends the deformed meshes, transforms, camera, time and lights.
2. **Unreal Engine** renders that frame inside the open level, through the Maya camera.
3. **The Maya viewport** draws its manipulators and selection on top of the Unreal image, matched by depth.

On one PC, with no network, this repeats every frame.

<img src="docs/images/how-start-live.webp" width="100%" alt="Maya's Live panel: Start Live turns the viewport into Unreal's picture, then a bend deformer bends the cylinder and the camera orbits while Unreal keeps up">

*Start Live, then bend the cylinder with a deformer in Maya: Unreal renders the deformed mesh as it changes.*

## Your playblast is the render

Playblast as usual from the panel showing the Live view, and you get a movie with Unreal's lighting, shadows, motion blur and depth of field. Maya waits for Unreal to render each frame, so the timing and camera match your animation frame for frame.

<table>
<tr>
<td width="50%"><img src="docs/images/compare-tree.gif" alt="A tree spirit's face in roots, split by a divider: Maya Viewport 2.0 wireframe on the left, the Unreal render on the right"></td>
<td width="50%"><img src="docs/images/playblast-soldiers.gif" alt="A playblast rendered by Unreal: soldiers move through tall grass under a stormy sky"></td>
</tr>
<tr>
<td><em>Viewport 2.0 on the left, Unreal on the right.</em></td>
<td><em>Unreal's lighting, motion blur and depth of field, straight out of a playblast.</em></td>
</tr>
</table>

- **Settled frames**: each frame is rendered 16 times first (64 at the start of a shot) so anti-aliasing and Lumen settle before capture.
- **Waits for shaders**: a frame whose shaders are still compiling is rendered again once they finish, so placeholder materials never reach the movie.
- **Camera sequencer**: every camera cut starts clean, with no ghosting carried over from the previous shot.
- **Output modes**: choose Lit, Unlit, World Normal or Scene Depth and playblast the same shot again.

What it's for:

- **Portfolios and prototypes**: show your animation lit and shadowed instead of as a grey playblast.
- **Previz**: the whole team reviews the same picture, close to the final frame. Every shot can use the same level, with the same set and lighting.
- **AI video**: show the lighting, mood and staging as footage instead of describing them in words. For AI input, turn off curves and locators in Maya's *Show* menu before the playblast.

## Work in Maya, see it in Unreal

Press *Start Live* once in the Live panel and Unreal Engine renders the Maya viewport you picked. All you need is an Unreal Editor with a level open on the same PC.

- **Rigs stay in Maya**: skin clusters, blend shapes or any other deformer; Unreal gets the deformed result Maya computes. No rebuilding the rig for Unreal.
- **Maya's tools stay on top**: Maya draws manipulators, selection wireframes, curves and locators over the Unreal image, matched by depth.
- **Unreal owns the look**: lighting, post-processing and exposure follow the Unreal level's settings. Change a light in Unreal and the Maya view updates right away.
- **Gaps are marked**: items that don't go to Unreal, such as NURBS and hair, are flagged in the viewport and listed in the panel, so you always know what is missing.

<img src="docs/images/how-maya-view.webp" width="100%" alt="Maya with the Live view on: an Unreal level of a gothic temple fills the viewport, and the Outliner lists the level's actors">

*The Unreal level fills Maya's viewport, and its actors show up in the Outliner.*<br>
<sub>Environment: IthrisCemetery (Unreal Engine asset).</sub>

## Unreal levels and Fab assets in your Maya scene

Unreal already has plenty of well-made levels, materials and effects. Instead of building a set, open the level you want and animate your character inside it.

- **Effects and props**: place an Engine Actor in Maya, pick a Niagara system, a Blueprint or a static or skeletal mesh, and Unreal places it right there. Fire, smoke and dust come from Unreal.
- **Unreal materials**: link an Unreal material to a Maya shading group and key its parameters. Materials with similar names are found and linked automatically.
- **Level editing**: click a level actor in the Live view and move it with Maya's tools. Saving the Maya scene saves the new position in the Unreal level too.
- **Project assets**: any asset in your Unreal project works, including ones you brought in from Fab.

<img src="docs/images/level-city.webp" width="100%" alt="A ruined city street in an Unreal level: wrecked buildings, a burning armored vehicle and debris under a stormy sky">

*Open a finished Unreal level and the set, lights and effects are already there.*

<table>
<tr>
<td width="50%"><img src="docs/images/fx-fire-wings.gif" alt="Fire wings from Unreal spread behind a character animated in Maya, at night in a city park"></td>
<td width="50%"><img src="docs/images/fx-flood.gif" alt="Grey house blocks stand in a churning flood rendered by Unreal"></td>
</tr>
<tr>
<td><em>Effects: fire wings around a character animated in Maya.</em></td>
<td><em>Effects: a flood surging between the houses.</em></td>
</tr>
</table>

## Details

Unreal owns the render settings; Maya sends only the scene.

**Lights and materials**
- Maya lights can be sent as Unreal lights. Lighting channels (0–2) let a light reach only certain characters.
- Material auto-match finds and links Unreal materials with similar names, even when prefixes, suffixes, case or namespaces differ. With no match, the Maya shader's color and texture are shown.
- An image file on disk can be used as a material's texture parameter, without importing it.
- Changes that need a shader compile show up in Maya once the compile finishes.

**Pipeline**
- Alembic GPU caches and collision are supported.
- Bake a Maya mesh to a static mesh to keep it in Unreal.
- Import Unreal cameras into Maya, sync Sequencer to Maya time, and read Maya time from Blueprints.
- Level edits save in World Partition levels too.

**Local operation**
- On DirectX 11 the image is shared directly on the GPU (recommended); on OpenGL Core it is copied through memory.
- Several Maya and Unreal pairs can run side by side.
- When you disconnect, the Unreal Editor's and Maya's runtime settings (background throttling, GPU Override, cached playback fill mode, viewport renderer) are restored.

## Requirements

| | |
|---|---|
| System | Windows 10 or 11; Maya and Unreal on the same PC |
| Maya | 2022, 2024 or 2026, DirectX 11 or OpenGL Core viewport |
| Unreal Engine | 5.4, installed with the Epic Games Launcher (another install: the installer asks for its folder) |
| Sent to Unreal | Polygon meshes after any deformer, lights, cameras, GPU caches (Alembic), Engine Actors |
| Drawn by Maya on top | NURBS, hair, Maya particles, USD, Bifrost and other Maya-only items: shown over the Unreal image, without Unreal lighting or shadows |
| Output | A tone-mapped sRGB image (no HDR) |

## Install

The installer sets up the Maya plug-in and the Unreal plug-in together.

<img src="docs/images/install-forest-deer.webp" width="100%" alt="A deer stands in light between misty cliffs, with grass and leaves moving in the wind, rendered by Unreal">

1. Close Maya and the Unreal Editor, then run `LiveUnrealViewport-Setup.exe` (it asks for administrator rights). It installs the Unreal plugin into the engine (enabled in every project) and the Maya module into `Documents/maya/modules`.
2. Open your project and a level in the Unreal Editor.
3. In Maya choose *Live Unreal > Live Panel...* and press *Start Live*.

To remove it: *Settings > Apps > Installed apps > Live Unreal Viewport > Uninstall*; this removes both parts. Running a newer installer replaces the installed version.

The full guide is [docs/user-guide.md](docs/user-guide.md): install, first connection, playblasts, materials, level actors, lights, settings, Unreal console variables, troubleshooting and known limits.

## Known limits

| Area | Limit |
|---|---|
| Setup | One Maya per Unreal Editor on the same PC (several pairs can run side by side); Windows, Maya 2022, 2024 and 2026 and Unreal Engine 5.4 only |
| Content | Polygon meshes, lights, cameras and GPU caches go to Unreal; other Maya items are drawn by Maya only |
| What stays in Unreal | Maya meshes are not kept as Unreal assets unless you bake them to static meshes; level actors moved from Maya stay where you moved them |
| Playblasts | Temporal anti-aliasing can shift moving edges by a fraction of a pixel; particle effects are not repeatable between playblasts |
| Lighting | Global illumination of deforming meshes comes from screen traces only |
| Physics | Collision answers traces in the editor world; Play/Simulate runs on a copy of the level without the streamed meshes |
| Heavy scenes | Around 500k triangles on OpenGL Core with DG evaluation can skip a few Unreal frames at 24 fps |
| GPU caches | Nearest-frame samples, Unreal's default material |
| Textures | One image per parameter (no UDIM sets); OpenGL-style normal maps show their green channel inverted |

## FAQ

**Is it really free?** Yes. It is free software under the MIT license.

**Do I need to know Unreal?** You only need a level open in the Unreal Editor. All animation work happens in Maya; you go to the Unreal Editor only when you want to change lighting or the look.

**Do I have to move my rig or character to Unreal?** No. The deformed result Maya computes goes across every frame, so the rig stays in Maya. No FBX export either.

**Does it need the internet or a server?** No. Maya and Unreal talk to each other on the same PC, with no network.

## Build from source

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
```

This builds the Maya plug-in (`liveUnrealViewport.mll`, against the Maya 2026 SDK; set `MAYA_LOCATION` when Maya is not in its default folder) and the protocol tests. The plug-in for another Maya version builds in a folder of its own, against that Maya:

```
cmake -S . -B build/maya2024 -G "Visual Studio 17 2022" -A x64 -DLUV_MAYA_VERSION=2024
cmake --build build/maya2024 --config Release --target liveUnrealViewport
```

`tools/package.ps1` builds it for Maya 2022, 2024 and 2026 (each must be installed). The Unreal plugin lives in `ue/LiveUnrealViewportHost/Plugins/LiveUnrealViewport` and builds with the host project in Unreal Engine 5.4. `tools/package.ps1` makes the package folder and `tools/make-installer.ps1` the installer.

## License

MIT; see [LICENSE](LICENSE). Third-party code keeps its own license in `third_party/`.
