# Live Unreal Viewport for Maya

A live Unreal Engine 5.4 viewport inside Maya 2026, for previz on Windows. While you work, Maya sends its evaluated scene (meshes from any deformer, transforms, camera, time, lights and materials) to a running Unreal Editor, and the Maya viewport shows UE's image with Maya's manipulators and selection drawn on top. Playblasts get one exact UE frame per Maya frame. Everything stays on one computer; nothing is exported.

![The Maya viewport showing UE's image of the scene, with Maya's move manipulator, selection wireframe and a curve drawn over it](docs/images/live-view.png)

*Above: a Maya viewport with the Live view on. The ground, boxes and the deforming character are rendered by UE 5.4 with its lighting and shadows; the selection wireframe, the move manipulator and the curve are Maya's, drawn over UE's image where they are in front. Below: a playblast of the same scene; every Maya frame waits for UE's frame of that time.*

![A playblast of the deforming character rendered by UE](docs/images/live-playblast.gif)

## Supported

| | |
|---|---|
| Maya | 2026, DirectX 11 (UE's image shared on the GPU) or OpenGL Core (copied through memory) |
| Unreal Engine | 5.4, installed with the Epic Games Launcher (another install: the installer asks for its folder) |
| System | Windows 10 or 11, Maya and UE on the same computer |
| Sent to UE | polygon meshes after any deformer, transforms, visibility, camera position, rotation and field of view, time, lights, UE materials per shading group, GPU caches (Alembic) |
| Drawn by Maya | curves, locators, manipulators, selection and everything else Maya-only, over UE's image |
| Rendering | UE's: the level's lighting, post process, exposure, motion blur and depth of field |

## Install

Close Maya and the Unreal Editor and run `LiveUnrealViewport-Setup.exe` (it asks for administrator rights). It installs the UE plugin into the engine (enabled in every project) and the Maya module into `Documents/maya/modules`. Then open your UE project, start Maya and choose *Live Unreal > Live Panel...* > *Start Live*.

To remove it: *Settings > Apps > Installed apps > Live Unreal Viewport > Uninstall*; this removes both parts. Running a newer installer replaces the installed version. Installing by hand from the package folder is described in the guide.

The full guide is [docs/user-guide.md](docs/user-guide.md): install, first connection, playblasts, materials, level actors, lights, settings, UE console variables, troubleshooting and known limits.

## Known limits

| Area | Limit |
|---|---|
| Setup | One Maya per UE editor on the same computer (several pairs can run side by side); Windows, Maya 2026 and UE 5.4 only |
| Content | Polygon meshes, lights, cameras and GPU caches go to UE; other Maya items are drawn by Maya only |
| Playblasts | Temporal anti-aliasing can shift moving edges by a fraction of a pixel; particle effects are not repeatable between playblasts |
| Lighting | Global illumination of deforming meshes comes from screen traces only; the image is tone-mapped sRGB (no HDR path) |
| Physics | Collision answers traces in the editor world; Play/Simulate runs on a copy of the level without the streamed meshes |
| Heavy scenes | Around 500k triangles on OpenGL Core with DG evaluation can skip a few UE frames at 24 fps |
| GPU caches | Nearest-frame samples, UE's default material |
| Textures | One image per parameter (no UDIM sets); OpenGL-style normal maps show their green channel inverted |

## Build from source

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
```

This builds the Maya plug-in (`liveUnrealViewport.mll`, against the Maya 2026 SDK; set `MAYA_LOCATION` when Maya is not in its default folder) and the protocol tests. The UE plugin lives in `ue/LiveUnrealViewportHost/Plugins/LiveUnrealViewport` and builds with the host project in UE 5.4. `tools/package.ps1` makes the package folder and `tools/make-installer.ps1` the installer.

## License

See [LICENSE](LICENSE). Third-party code keeps its own license in `third_party/`.
