# Live Unreal Viewport for Maya

A live Unreal Engine 5.4 viewport inside Maya 2026, for previz on Windows. While you work, Maya sends its evaluated scene (meshes from any deformer, transforms, camera, time, lights and materials) to a running Unreal Editor, and the Maya viewport shows UE's image with Maya's manipulators and selection drawn on top. Playblasts get one exact UE frame per Maya frame. Everything stays on one computer; nothing is exported.

## Requirements

- Windows 10 or 11
- Autodesk Maya 2026
- Unreal Engine 5.4 (Epic Games Launcher install)
- DirectX 11 in Maya shares UE's image on the GPU; OpenGL Core copies it through memory

## Install and use

Run `LiveUnrealViewport-Setup.exe` with Maya and the Unreal Editor closed. Then open your UE project, start Maya and choose *Live Unreal > Live Panel...* > *Start Live*. The full guide is [docs/user-guide.md](docs/user-guide.md): install, first connection, playblasts, materials, level actors, lights, settings, UE console variables, troubleshooting and known limits.

## Build from source

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
```

This builds the Maya plug-in (`liveUnrealViewport.mll`, against the Maya 2026 SDK; set `MAYA_LOCATION` when Maya is not in its default folder) and the protocol tests. The UE plugin lives in `ue/LiveUnrealViewportHost/Plugins/LiveUnrealViewport` and builds with the host project in UE 5.4. `tools/package.ps1` makes the package folder and `tools/make-installer.ps1` the installer.

## License

See [LICENSE](LICENSE). Third-party code keeps its own license in `third_party/`.
