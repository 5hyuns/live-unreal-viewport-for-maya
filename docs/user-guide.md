# Live Unreal Viewport for Maya – User Guide

Live Unreal Viewport shows an Unreal Engine render inside a Maya viewport. Maya sends its evaluated scene (deformed meshes, transforms, lights, camera, time) to the UE editor every frame; UE renders it in a level and its color and depth appear in the Maya panel, with Maya's own objects drawn on top where they are in front. A playblast waits for UE's image of every frame, so the movie is frame-accurate.

Requirements: Windows 10/11 (64-bit), Maya 2026, Unreal Engine 5.4, both on the same computer. Maya's Viewport 2.0 can run on DirectX 11 (fastest: the image is shared on the GPU) or OpenGL Core (the image is copied through memory).

## 1. Install

**With the installer (recommended).** Close Maya and Unreal Editor and run `LiveUnrealViewport-Setup.exe`. It installs both parts at once and asks for administrator rights to write to the engine folder and to Program Files:

- the UE plugin into the engine, `<UE 5.4>/Engine/Plugins/Marketplace/LiveUnrealViewport`, enabled in every project (in *Edit > Plugins* it is listed as *Live Unreal Viewport*);
- the Maya module into `Documents/maya/modules` (or the `modules` folder under `MAYA_APP_DIR` when that is set; `LiveUnrealViewport.mod` and the `LiveUnrealViewport/` folder), set to load when Maya starts;
- this guide and the third-party notices into `C:/Program Files/Live Unreal Viewport`.

UE 5.4 is found through the Epic Games Launcher; when it is not found, the installer asks for its folder. Running the installer again replaces the installed version. To remove both parts, use *Settings > Apps > Installed apps > Live Unreal Viewport > Uninstall*. A project that has its own copy of the plugin in its `Plugins/` folder uses that copy instead of the installed one; the installer lists such projects under `Documents/Unreal Projects`. The Maya and UE parts must come from the same installer: parts of different versions cannot connect: such an editor is not listed in the Live Panel, and *Start Live* says that its plugin is another version.

Start Maya: the **Live Unreal** menu appears in the main menu bar. The UE plugin only waits for Maya and changes nothing until Maya connects.

**By hand.** The package folder holds the two parts below, this guide and the third-party notices:

- `maya/` – a Maya module: `LiveUnrealViewport.mod` and the `LiveUnrealViewport/` folder (plug-in, shaders, scripts).
- `ue/LiveUnrealViewport/` – the UE plugin, built for UE 5.4 / Win64.

*Maya:* add the `maya` folder to `MAYA_MODULE_PATH` (for example in `Documents/maya/2026/Maya.env`: `MAYA_MODULE_PATH=C:/path/to/package/maya`), or copy `LiveUnrealViewport.mod` and `LiveUnrealViewport/` into `Documents/maya/modules`. Start Maya, open *Windows > Settings/Preferences > Plug-in Manager* and load `liveUnrealViewport.mll` (tick *Auto load* to keep it).

*UE:* copy `ue/LiveUnrealViewport` into your project's `Plugins/` folder (create it if needed) and open the project. The plugin is enabled with the project.

## 2. First connection

1. Open your UE project and the level you want to see (or let Maya choose it, see §6).
2. In Maya: *Live Unreal > Live Panel...*.
3. In the panel, choose the **Unreal Editor** (project name and process id; an editor another Maya uses is marked *in use*; with none running the list reads *No Unreal Editor with the plug-in*) and the **Maya viewport** (the visible viewports, by camera and panel name, the one with focus first; *Refresh* lists both again).
4. Press **Start Live**. When it cannot connect, the line under the button says why and what to do: no editor running, an editor without the plugin loaded, or an editor whose plugin is another version (for example an older copy in the project's `Plugins/` folder). It also says when another Maya session is already connected to that editor, when several editors are free and none is chosen, and when no Maya viewport is chosen. Editors started or closed while the panel is open appear in the list by themselves (while not live).

The viewport now shows UE's render from Maya's camera. **Stop Live** puts every viewport that shows UE back to Viewport 2.0 and disconnects. While live, the editor and viewport choices are locked; the badge at the top reads LIVE, CONNECTED or OFFLINE, and the line under the button tells the connected project and UE's frame rate while UE renders.

Below the button the panel has three folding sections of scene settings, **Unreal View** (open), **Render** and **Scene** (folded) (§9; the first change makes the scene's `luvSettings` node, starting from the values in use until then), and a fourth, **Not in Unreal**, listing what UE does not get (§3):

- **Unreal View:** how UE renders the view while you work. Each effect of the level can be turned off: *Motion blur*, *Bloom*, *Lens flares*, *Vignette*, *Fog* (height and volumetric fog), *Ambient occlusion*, *Film grain*. *Shutter from camera* sets the motion blur amount from the Maya camera's *Shutter Angle* (angle / 360: 180 degrees is UE's 0.5, Maya's default 144 is 0.4) instead of the level's amount; it applies to every camera you look through and to playblasts. *Auto exposure* on follows the level's exposure, with *Compensation* in EV on top; off uses a fixed exposure, *Fixed EV100* (as UE's own viewport, 1 by default; a higher value is darker). *As the level* turns every effect and *Auto exposure* back on, sets *Compensation* to 0 and *Fixed EV100* to 1, and turns *Shutter from camera* off. The options apply to playblasts too.
- **Render:** output (Lit, Unlit, Normal, Depth), screen percentage, warm-up passes, playblast start ticks.
- **Scene:** *Send Maya lights to UE*, *Light intensity*, the *UE level* with *Open* (empty: the level open in UE), or *Pick in UE* to choose it in UE's asset picker (it opens right away), and *Save UE level with Maya scene* (saving the Maya scene also saves, in UE, the level actors moved from Maya; §8).

The *Live Unreal* menu holds the *Live Panel*, the tools the panel does not cover (§5–§8) and *Help*, which opens this guide. The same steps from a script: `liveUnrealViewport -connect`, then set a panel's renderer: `modelEditor -e -rendererOverrideName liveUnrealViewportOverride <panel>`.

A line at the top of the viewport tells the connection state and timings. Polygon meshes are drawn by UE (with UE materials and lighting); curves, locators, manipulators and other Maya-only items are drawn by Maya over the UE image, hidden where UE geometry is in front.

**One panel at a time.** UE renders one view, so only one Maya panel shows it: the first panel set to the override that draws. Other panels set to the override draw Maya's own view, with a line naming the panel that shows UE (and a warning once). That panel gives the role up when it is closed, hidden behind another panel or set to another renderer; a playblast always takes it for its own panel.

Disconnecting (*Stop Live*, or `liveUnrealViewport -disconnect`) leaves UE running and restores its editor settings. `liveUnrealViewport -status` returns the connection state, `-lastError` why the last `-connect` failed (empty after one that worked); add `-verbose` for the scene settings and timing counters, and the editor (`editor=<process id> project=<name>`).

**Several UE editors.** Each running UE editor with the plugin can serve one Maya, so two Maya sessions can work with two editors side by side. The Live Panel lists them all (project name and process id); choose one before *Start Live*. From a script, `liveUnrealViewport -listEditors` returns one entry per editor: process id, project name, project file and the process id of the Maya connected to it (0 = free), separated by tabs. `liveUnrealViewport -connect -editor MyGame` connects to the editor with that project (a process id or a .uproject path works too); without `-editor` and with several free editors, `-connect` does not guess and warns with the list. Connecting to another editor while connected switches to it (the current connection stays when the other editor is in use). The UE editor shows its process id in the Live Unreal Viewport tab (*Tools > Live Unreal Viewport* in UE) and in its log ("Session ready ... process id N").

While connected, the UE editor keeps running at full speed in the background (its background throttling is turned off and put back on disconnect).

## 3. The viewport

- **What is sent:** visible polygon meshes (their deformed shape every frame), GPU caches, transforms, lights, Engine Actors and the camera. Hidden and intermediate shapes are not sent.
- **GPU caches** (`gpuCache` nodes): Maya sends only the cache's Alembic file; UE reads it itself and shows, at Maya's current time, the file's sample for that frame (the first and last samples hold before and after the file's range), placed by the node's transforms. Instances of one file share the reading. UE shows the cache with the default material and every polygon mesh of the file, even when the node's *Geometry Path* names only part of it (Maya warns once). A file UE cannot read is named in a Script Editor warning; a file rewritten on disk is read again within a second. The file must be on a path UE's computer can open (it is the same computer).
- **What is not sent:** NURBS surfaces, USD stages, Bifrost graph shapes, particle instancers, particles and nParticles, and hair (XGen, hair systems, Paint Effects hair). Maya draws them over the UE image, so they show without UE lighting, and UE shows no shadow or reflection of them. Polygon meshes Maya draws as wireframe only are not sent either, and are listed as *template* or *wireframe*: templated meshes (the Template attribute of the mesh or a parent, a drawing override or display layer set to Template) and meshes whose drawing override turns Shading off, as rigs use for cages and proxies. Turning that off sends them again at once. A display type of Reference keeps the shaded drawing, so such meshes are sent. While live, the viewport names them in an orange line (*Not in Unreal (drawn by Maya): NURBS 2, particles 1*), the Script Editor gets a warning naming up to five of them when you connect and again when a new kind appears, and the Live Panel's **Not in Unreal** section lists each one: *Select* selects the chosen items in Maya (all when none is chosen), *Show in the viewport* turns the orange line off and on (kept across sessions; never in playblasts). Curves, locators, joints, cameras and light icons are Maya's own UI and are not listed. From a script: `liveUnrealViewport -notSent` returns kind and DAG path pairs; `liveUnrealViewport -showNotSent off` hides the line. To see such an item in UE, convert it to a polygon mesh or a GPU cache.
- **Maya-only meshes:** select meshes and use *Maya Only On for Selection* (sets `luvMayaOnly` on the shape) for guides and proxies that Maya should draw and UE should not; *Maya Only Off for Selection* sends them again.
- **Selection:** a selected mesh shows Maya's wireframe over the UE image.
- **Motion blur:** UE blurs both meshes that move with their transforms and meshes whose shape changes (skinned characters, blend shapes, any deformer). A mesh counts as deforming from the first frame its vertices change on their own; it is then drawn with per-vertex velocities until its topology changes.
- **After a move:** while the camera or the scene moves, UE's motion blur and temporal anti-aliasing smear the image as in UE's own viewport. When it stops, Maya asks UE once more for the still view with `renderWarmup` extra passes (§4), so the image settles sharp within a fraction of a second. A still viewport then asks UE for nothing new; a redraw at least a second later fetches what changed on the UE side only (its sky, particles, edits in the editor).
- **Brightness:** the UE image is encoded for the display as UE's own viewport is, and its auto exposure adapts with the time that passes while you work, so the still view matches the editor viewport from the same camera. Effects and exposure can be changed in the Live Panel (§2).
- **Speed:** while you move the camera or edit, the UE image trails Maya by about one UE frame. While Maya plays back, see *Playback in UE*. When Maya runs faster than UE can render (free-running playback of a heavy scene), UE shows fewer distinct frames than Maya draws (on OpenGL Core see §12).
- **Cached playback:** while connected, Maya fills its playback cache only while it plays (cache fill mode `syncOnly`), not in the background: the first playback after a change fills the cache, the next ones play from it. Your own fill mode comes back when you disconnect or quit Maya.
- **Playback in UE:** while Maya plays back, every Maya frame gets its own UE frame, shown two frames after Maya's time. While the Unreal Editor is in the background, its own level viewports pause until Maya stops or the editor is brought to the front (`luv.PauseLevelViewportsDuringPlayback`).
- **Maya's time in UE:** Blueprints read Maya's time with *Get Maya Time* (seconds, frame, fps, playing, playblast, valid). To follow a playblast frame by frame, bind *On Maya Time Changed* on the Live Unreal Viewport subsystem.
- **GPU Override:** while connected, deformers run on the CPU (the GPU Override evaluator is turned off). Maya does not draw the meshes it streams to Unreal, and reading every deformed mesh back from the GPU costs more than deforming it on the CPU. GPU Override comes back on when you disconnect, unload the plug-in or quit Maya; if you turn it on yourself while connected, it stays on, at some cost in playback speed.

## 4. Playblasts

Playblast as usual from a panel that shows UE. Every playblast frame is sent to UE as a fixed time step and Maya waits for UE's image of exactly that frame, so the movie matches the scene frame for frame.

- **Warm-up:** temporal effects (anti-aliasing, Lumen) need several passes to settle. UE renders each playblast frame `renderWarmup` extra times (default 16) and holds the first frame for `engineWarmup` engine ticks (default 0). Both are on the scene settings node (§9), or set with `liveUnrealViewport -renderWarmup N` / `-engineWarmup M`.
- **Camera sequencer:** a playblast of the sequence (*Use Sequencer*, or `playblast -sequenceTime`) gets a camera cut at each shot that looks through another camera: that frame starts without the last shot's temporal history and with the camera-cut warm-up.
- **Shaders:** a playblast frame that UE draws with a shader it has not compiled yet (the first frame a character deforms, a new material) waits for the shader and is rendered again, so the movie never shows UE's stand-in material. Such a frame takes longer the first time.
- **Status line:** the viewport's status line is not drawn into playblast images; the warning about a stalled UE is.
- **If UE stops answering** (2 s without progress), the playblast goes on with the last UE image and a warning; it picks up again when UE answers.
- **Sequencer:** with `luv.SequencerSync 1` in UE, an open level sequence follows Maya's time (`luv.SequencerSyncOffset` adds seconds).

## 5. Materials

Each Maya shading group can point at a UE material asset, with parameter values set in Maya.

- *Live Unreal > Material Window* lists the scene's shading groups. For a group, *Pick in UE* opens UE's asset picker (UE comes to the front) and the chosen material is written to the group; *Assign to selection* makes a new shading group (with a lambert) for a UE material and assigns it to the selected objects or faces; *Clear* puts the group back on the default material and drops its parameter values. Each parameter row has a *Reset* button that drops the Maya value, so the material's own default applies. The window shows the material's parameters as UE reports them and lets you set values.
- The values live on the shading group (`luvUeMaterial`: the material path, e.g. `/Game/Materials/M_Car.M_Car`; `luvUeParams`: name, kind – scalar, vector, texture or static switch – and value). They are keyable, so parameters can be animated.
- A group without a UE material uses the plugin's default material with what the Maya shader shows: its color, or the image file on its color (a file node, with the place2dTexture's repeat and offset, its color gain as a tint, and its color space), times the mesh's vertex colors when *Display Colors* is on (*Material Blend* `overwrite`, Maya's default, shows the vertex colors in place of the shader's color). Other shading networks on the color (ramps, layered and procedural textures) show gray. A UE material can use the mesh's second UV set as UE's UV channel 1 and its vertex colors (on a deforming mesh UV channel 1 repeats the first UV set).
- **Materials on deforming meshes** need UE's *Used with Geometry Cache* usage flag. The plugin's default material has it; for your own materials UE turns it on and compiles the material the first time a deforming mesh uses it, and marks the asset as modified: save it to keep the flag. A material UE cannot give the flag shows UE's own default surface material (gray grid), not the plugin's default material, on deforming meshes.
- **Matching by name.** On connecting, Maya asks UE for its material and material instance assets under `/Game`, and every shading group without a UE material gets the one whose name matches. Groups in references are matched the same way when a reference is loaded or reloaded, so `hero:skin_SG` and `heroB:skin_SG` both find `MI_Skin`. Each reference keeps its own groups even when the same file is referenced twice, so a material chosen for `hero:skin_SG` leaves `heroB:skin_SG` as it is. Names are compared without namespace, case, `_`, `-`, `.` or spaces, without a `M_`, `MI_`, `MAT_` or `MTL_` prefix and without a `SG`, `_SG`, `_MAT`, `_MTL`, `_Shader` or `_SHD` suffix (on the UE side `M_`, `MI_`, `MIC_`, `MAT_` and `_Mat`, `_Inst`). Both the Maya material's (shader's) name and the shading group's name are tried, so a shader `M_Skin` on a group `blinn1SG` finds `M_Skin`. When neither name has a match, the number Maya adds to keep names unique is dropped and the names are tried again (`skin1`, `skin_SG1` find `M_Skin`; a UE material named `M_Skin1` would still win for `skin1`). With several candidates the match prefers, in order: a material under the reference's folder hint, the exact name, a match through the shader's name over one through the group's name, a material instance over a material, then the shorter path. A material you choose yourself (*Pick in UE*, *Assign to selection*, *Clear*, or typing the path) is never replaced; a matched one follows UE's list when it changes. While connected, UE sends its list again by itself about half a second after material or material instance assets are created, renamed, moved or deleted in UE, so a material you make in UE for a Maya material is used right away. The matched path is kept in the group's `luvUeMaterialAuto` attribute, the folder hints in the settings node's `luvMaterialFolders` (`namespace=/Game/Characters/Hero` per entry). Turn the matching off with `optionVar -iv luvAutoMaterials 0`.
- **Edits made in UE** while connected (a material's parameter or graph, a light, any property of the level) show in the Live view as soon as UE has applied them, also while Maya is idle; a material that has to compile shows once its shaders are compiled.
- The Material Window's **Mapping** tab lists every shading group by reference (namespace), with its shader, UE material and state: `auto` (matched by name), `auto-ambiguous (n)` (matched, with n candidates: the tooltip lists them, a double click offers them), `none` (no UE material with a matching name) or `manual` (chosen by you). The *In Unreal* column says what UE shows for the group, the first that applies: `UE material (chosen)` (a material you chose), `UE material (by name)` (the name match), `Maya texture` (no UE material: the image file on the Maya shader's color), `Maya colour` (no UE material: the shader's color, gray when the color comes from another shading network), with `, vertex colours (overwrite|multiply)` when the group's meshes show vertex colors on the default material. A group you *Clear* stays on the Maya texture or color and is not matched by name again. The search box filters all columns; *Unmatched only* keeps `none` and `auto-ambiguous` rows. Drag a material from UE's list on the right onto a group (or select groups and press *Use selected UE material*, or double-click the material) to choose it by hand. *Auto-match all* matches again, *Refresh UE list* asks UE for its materials again, *Clear selected* keeps the selected groups on the default material, *Back to automatic* hands them back to the matching, and *Folder hint...* sets the UE folder whose materials win for the selected group's reference.
- `liveUnrealViewport -listUeMaterials <folder>` asks UE again for the materials under a folder (`""` = `/Game`); `-ueMaterials` returns the last list UE sent (empty before the first). The matching runs again when the list arrives.
- Commands behind the window: `liveUnrealViewport -materialAttrs <group>` adds the two attributes to a group, `-pickMaterial <group>` opens UE's picker, `-materialInfo <group>` returns UE's answer (result, path and parameters as text), `-materialCallback <python>` names a function called when UE's material answers change (used by the window).
- **Texture parameters** take a UE texture asset (`/Game/Textures/T_Wood.T_Wood`) or an image file on disk (png, jpg, exr, tga, tif, bmp, hdr): *UE...* next to the field chooses a texture asset in UE's asset picker, *File...* an image file. A file path may be relative to the Maya project (`sourceimages/wood.png`) or use environment variables, as in Maya's file nodes. UE loads the file without importing it into the project, builds it like the parameter's default texture (colour map, mask or normal map, with mipmaps) and loads it again when the file changes on disk (checked once a second; the viewport shows the new image at its next redraw). UDIM sets are not read; use one image per parameter.

## 6. Level, camera and scene

- **Level:** `liveUnrealViewport -loadLevel /Game/Maps/MyLevel` asks UE to open that level and stores it on the scene settings node, so the scene opens the same level when it connects again.
- **UE's asset picker from a script:** `liveUnrealViewport -pickAsset level|texture|engineActor -pickCallback "import mymodule; mymodule.picked"` opens UE's asset picker for that kind of asset (over Maya) and returns a pick id; when you choose an asset, the callable is called with its object path. Closing the picker calls nothing.
- **Depth of field:** the Maya camera's *Depth of Field*, *F Stop* and *Focus Distance* (Attribute Editor > camera shape > Depth of Field) drive UE's depth of field with the camera's focal length and film back. Maya's default focus distance is 5 cm, which blurs everything farther away; Maya warns once per camera when depth of field is on with that distance. *Live Unreal > Focus Camera on Selection* sets the focus distance of the focused panel's camera to the depth of the selection's center along the camera's view axis, so the selection is sharp; if the camera's Depth of Field is off, the Script Editor says to turn it on.
- **Camera:** *Pull UE Camera to This Panel's Camera* (`-pullCamera <camera>`) copies the view of UE's active level viewport onto the Maya camera: position and rotation, and the field of view as the focal length for the camera's film back.
- **Full resend:** `liveUnrealViewport -fullSync` sends the whole scene again (normally done on connect and when a scene is opened).

## 7. Lights

Maya lights are sent to UE (directional, point, spot and area lights) with color and intensity converted to UE units; other light types (ambient, volume) are not sent.

- `luvSendToUe`: add this bool attribute to a light shape and turn it off to keep the light Maya-only; a light without it is sent.
- `luvUe<Property>` attributes on a light shape set the UE light property of that name (for example `luvUeAttenuationRadius`, `luvUeSourceRadius`); `luvUeIntensity` replaces the converted intensity.
- **Lighting channels:** *Live Unreal > Lighting Channels for Selection...* puts the selected meshes, GPU caches and lights in UE lighting channels 0, 1 and 2 (`luvLightingChannels` on the shape: 1 = channel 0, 2 = channel 1, 4 = channel 2). A light lights only meshes that share one of its channels, so a light in channel 1 can light a character in channel 1 and nothing else. *UE Default* removes the attribute (channel 0 only); a level's own lights stay in their channels.
- `lightIntensityScale` on the settings node (or `liveUnrealViewport -lightIntensityScale X`) scales all sent intensities; `sendLights` turns light sending off for the scene.

## 8. Engine Actors, collision and bake

- **Engine Actor:** *Create Engine Actor* makes a `luvEngineActor` locator. Set its `assetPath` to a UE asset, typed or with *Pick Engine Actor Asset in UE...* for the selected Engine Actors: a static mesh, skeletal mesh, Niagara system, actor Blueprint or actor class (e.g. `/Game/Props/SM_Chair.SM_Chair`). UE places a matching actor at the locator's transform and sets the properties listed in its `props` attribute on the actor or its root component (same name/kind/value entries as material parameters). The actor is temporary (not saved with the level); a path UE cannot find or place is reported in the Script Editor.
- **Level actors:** to move actors that are already in UE's level, select them in UE (outliner or viewport) and choose *Import Selected UE Actors*. Each becomes a `luvLevelActor` node in Maya, a wire box the size of the actor with its UE name, placed where the actor is. Moving, rotating or scaling the node (or a group above it) moves the actor in UE's level as you drag; moves without a pause of half a second or more are one step of UE's undo (*Move from Maya*, Ctrl+Z in UE). Moving the actor in UE, or undoing there, moves the node too, outside Maya's undo. The node finds its actor by the `actorGuid` attribute, so it keeps working after saving and reopening the Maya scene; on connect the node goes to where the actor is in the level. A node whose placement is keyed does not move the actor (a warning says so). A node whose placement is keyed, connected or locked does not follow moves made in UE (a warning says so once). Deleting the node or disconnecting leaves the actor where it is. Importing an actor that already has a node updates that node. From a script: `liveUnrealViewport -importUeActors`. An actor UE cannot move (not in the open level, or its location is locked) is reported in the Script Editor.
- **Saving moved actors with the Maya scene:** when you save the Maya scene (Save or Save As; not autosave, not export), UE saves the level actors you moved from Maya: in a level with one file per actor (World Partition) only those actors' files, otherwise the level's file. Files with nothing unsaved are left alone, and so are other levels and assets. Maya's save does not wait for UE; the Script Editor then names the saved packages and the time UE took. A level file also holds UE edits you have not saved; when that level already had unsaved changes before Maya first moved an actor in it, they are saved too and a warning says so (edits made in UE after that are saved without a warning). UE does not save a read-only file (for example one that needs a source control checkout) and a warning says which; those actors are tried again at the next Maya save. When no editor is connected, the save is asked for again on the next connection (an editor in which nothing was moved saves nothing; a restarted editor has no unsaved moves). *Save UE level with Maya scene* in the Live Panel's Scene section turns this off and on (on by default, kept across sessions); from a script: `liveUnrealViewport -saveLevelWithScene off`. A level never saved in UE is not saved from Maya: save it in UE once first.
- **UE level in the outliner, clicking UE actors:** while connected, the `|UE_Level` group in Maya's outliner holds a `luvLevelActor` node for every actor UE's outliner lists, inside groups named after UE's outliner folders. The list is sent on connect and kept up to date: actors added, deleted, renamed or moved to another folder in UE are added, deleted, renamed or moved in the group. A node's box shows only while it is selected. Click a UE actor in the live view to select its node, as with a Maya object: Shift-click adds to the selection, a drag box selects every actor inside it, and a click on empty space clears the selection. A Maya mesh in front of an actor wins the click. Each click asks UE which actor is under the cursor (about 15 ms; the selection follows within a few tens of milliseconds). Once selected, the node is moved, rotated and scaled with Maya's tools and moves the actor as described above. A node you move out of `|UE_Level` stays where you put it. From a script: `liveUnrealViewport -pickUeActors "x0 y0 x1 y1 single"` (a rectangle of the live view, 0–1 from the top left; `single` 1 for a click, 0 for a box) returns the GUIDs of the actors UE finds there, followed by the time UE took in milliseconds.
- **Collision:** *Collision On for Selection* sets `luvCollision` on the selected mesh shapes; UE builds collision for them (traces hit them in the editor); *Collision Off for Selection* turns it off (the attribute stays, set to off). The collision is rebuilt at most once per second while the mesh deforms, on a worker thread.
- **Bake:** *Bake Selection to Static Mesh* (`liveUnrealViewport -bake <mesh>`) saves the mesh's current shape as a static mesh asset in UE (`/Game/LiveUnrealViewport/Baked/<shape name>`), with material instances for slots that carry Maya parameter values. When that name is taken, a number is added (`_1`, `_2`, …); the Script Editor names the asset made. The mesh must have reached UE already.

## 9. Scene settings node

The Live Panel's sections (§2) edit the scene's `luvSettings` node; `liveUnrealViewport -settingsNode` selects it, creating it when missing. Its values travel with the scene file and win over the user preferences:

| Attribute | Default | Meaning |
|---|---|---|
| `levelPath` | empty | UE level to open on connect |
| `screenPercentage` | 100 | UE's render resolution in percent of the panel size (1–400) |
| `renderWarmup` | 16 | Extra UE passes per playblast frame, and for the still image after a move |
| `engineWarmup` | 0 | Engine ticks the first playblast frame is held for |
| `sendLights` | on | Send Maya lights |
| `lightIntensityScale` | 1.0 | Factor on sent light intensities |
| `outputMode` | Lit | Lit, Unlit, world Normal or scene Depth |
| `motionBlur`, `bloom`, `lensFlares`, `vignette`, `fog`, `ambientOcclusion`, `filmGrain` | on | The level's effect; off leaves it out of the UE view |
| `autoExposure` | on | The level's auto exposure; off uses `fixedEv100` |
| `exposureCompensation` | 0 | EV added to the auto exposure |
| `fixedEv100` | 1 | Exposure without auto exposure (higher is darker) |
| `shutterFromCamera` | off | On: the camera's *Shutter Angle* sets UE's motion blur amount; off: the level's amount |

## 10. UE console variables

Typed in UE's console (or passed with `-ExecCmds="..."` on the editor's command line):

| Variable | Default | Meaning |
|---|---|---|
| `luv.WorldAdvance` | 2 | How the editor world keeps ticking while Maya is connected (0 leave as is, 1 realtime level viewports, 2 an invisible realtime client) |
| `luv.LowLatency` | 1 | Render thread does not run a frame behind while connected (shorter delay); the previous setting comes back on disconnect |
| `luv.PauseLevelViewportsDuringPlayback` | 1 | While Maya plays back and the editor is in the background, UE's level viewports stop redrawing; they come back when Maya stops or the editor comes to the front (0: they keep redrawing); has no effect with `luv.WorldAdvance 0` |
| `luv.ReadbackPollMs` | 1 | How often, in ms, UE checks whether a frame is ready to send to Maya (0: once per editor tick) |
| `luv.CameraCutWarmup` | 64 | Warm-up passes for a playblast frame that starts a shot (the first frame and each camera switch), and for a frame redrawn after shaders compiled; at least `renderWarmup` |
| `luv.FrameHistoryReset` | 0 | N > 0: each frame with warm-up passes (playblast frames, the still image after a move) drops temporal history at warm-up pass N − 1 |
| `luv.PlayblastResetParticles` | 0 | 1: particle systems start over when a playblast starts and at each camera switch in it (not repeatable between runs) |
| `luv.SequencerSync` | 0 | 1: the level sequence open in Sequencer moves its playhead to Maya's time |
| `luv.SequencerSyncOffset` | 0 | Seconds added to Maya's time for Sequencer |
| `luv.CollisionCookAsync` | 1 | Collision built on a worker thread (0: on the game thread) |

## 11. Troubleshooting

- **"No Unreal Editor is running" / "the Live Unreal Viewport plugin is not loaded in it":** start UE 5.4 with the project, or enable the plugin in *Edit > Plugins* and restart the editor, then press *Start Live* again.
- **"a Live Unreal Viewport plugin of another version":** the Maya and UE parts come from different packages. Run the installer again; a project with its own copy in `Plugins/` uses that copy, so remove or update it.
- The message names both protocol numbers (for example *protocol 1, this Maya plug-in uses 2*). UE's Output Log shows the plugin's version when it loads: *Live Unreal Viewport loaded (protocol 2.9)*.
- **"the UE plug-in of this editor does not save levels for Maya":** the UE plugin is older than the Maya plug-in. Save the level in UE, or run the installer again.
- **"UE not connected"** in the viewport (badge OFFLINE): the editor was closed or ended. Start it again and press *Start Live*.
- **"shared GPU textures are off for this connection":** the GPU path could not be used, so images come through memory (slower, as on OpenGL Core). Reconnect to try the GPU path again.
- **"That Unreal Editor is not running or another Maya session is connected to it":** the editor named with `-editor` has gone or is in use; pick another.
- **"Several Unreal Editors are running":** more than one editor is free; pick one in the dialog, or use `-editor`. **"Another Maya session is already connected to that Unreal Editor":** each editor serves one Maya; disconnect the other Maya or connect to another editor.
- **"waiting for the first UE frame":** UE is still loading the level or compiling shaders (the first connection in a session can take a while).
- **UE busy (shader compiling, level loading):** the panel keeps the last image until UE answers.
- **"UE not responding: playblast frames show the last UE image":** UE stalled for more than 2 s during a playblast; the movie used the last UE image for those frames. The warning clears when UE answers again.
- **Black or dark image:** the level has no lights or a strong exposure setting; check the level in UE. A material shows the default material when its path is wrong (Maya warns: *UE could not use the material of <shading group>*).
- **Slow on OpenGL Core:** OpenGL Core copies each image through memory. Switch Viewport 2.0 to DirectX 11 (*Preferences > Display > Rendering engine*) for the GPU path.
- **An object looks flat or unlit, or casts no shadow in UE:** it is not a polygon mesh, so Maya draws it (§3, *What is not sent*); the orange viewport line and the panel's *Not in Unreal* section name it.
- **UE messages** (warnings about materials, properties, assets) are shown in Maya's Script Editor.

## 12. Known limits

- One Maya per UE editor, all on the same computer (several pairs can run side by side); Windows only; Maya 2026 and UE 5.4 only.
- Temporal anti-aliasing in UE can shift moving objects by a fraction of a pixel in playblasts; for exact registration, turn UE's anti-aliasing off (`r.AntiAliasingMethod 0`).
- Particle effects are not repeatable between playblasts.
- The global illumination of deforming meshes comes from screen traces only.
- Collision answers traces in the editor world; physics simulation (Play/Simulate) runs on a copy of the level, which does not include the streamed meshes.
- Very heavy meshes (around 500k triangles) on OpenGL Core with Maya's DG evaluation can skip a few UE frames at 24 fps.
- The UE image is a tone-mapped sRGB image (no HDR path).
- GPU caches show the sample of the nearest frame (no sub-frame blending) and UE's default material, not the colors stored in the cache.
- Texture files: one image per parameter (no UDIM sets). A normal map is read as it is, so one made for OpenGL-style normals (Maya's default) shows its green channel inverted in UE.
