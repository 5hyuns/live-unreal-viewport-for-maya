"""Scratch levels for the level save check (tools/run-level-save-check.ps1).

  LUV_SAVE_MODE=make  builds /Game/LuvScratch/L_SaveFlat (one file for the
                      whole level) and /Game/LuvScratch/L_SaveOFPA (World
                      Partition, one file per actor), each with two 50 cm
                      cubes: LuvSaveMoved at UE (0, 0, 50), which the check
                      moves from Maya, and LuvSaveStill at UE (300, 0, 50),
                      which it leaves alone
  LUV_SAVE_MODE=read  opens each level again and writes where the cubes are

Both modes write LUV_SAVE_OUT (JSON): per level, per cube label, its UE
location and the file that holds it.

Run inside the editor:
  UnrealEditor-Cmd <uproject> -nullrhi -unattended -ExecutePythonScript=<this file>
"""
import json
import os

import unreal

LEVELS = (("/Game/LuvScratch/L_SaveFlat", None),
          ("/Game/LuvScratch/L_SaveOFPA", "/Engine/Maps/Templates/OpenWorld"))
CUBES = (("LuvSaveMoved", (0.0, 0.0, 50.0)), ("LuvSaveStill", (300.0, 0.0, 50.0)))

level_subsystem = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)


def file_of(actor):
    package = actor.get_package().get_name()
    ext = ".umap" if package.startswith("/Game/LuvScratch/") else ".uasset"
    return package, os.path.normpath(unreal.Paths.convert_relative_path_to_full(
        unreal.Paths.project_content_dir() + package[len("/Game/"):] + ext))


def describe(level):
    found = {}
    for actor in actors.get_all_level_actors():
        label = actor.get_actor_label()
        if label in dict(CUBES):
            loc = actor.get_actor_location()
            package, path = file_of(actor)
            found[label] = {"location": [loc.x, loc.y, loc.z], "package": package, "file": path,
                            "external": package != level}
    return found


def make():
    cube_mesh = unreal.load_asset("/Engine/BasicShapes/Cube")
    for level, template in LEVELS:
        if unreal.EditorAssetLibrary.does_asset_exist(level):
            unreal.EditorAssetLibrary.delete_asset(level)
        if template:
            level_subsystem.new_level_from_template(level, template)
        else:
            level_subsystem.new_level(level)
        for label, location in CUBES:
            cube = actors.spawn_actor_from_object(cube_mesh, unreal.Vector(*location))
            cube.set_actor_scale3d(unreal.Vector(0.5, 0.5, 0.5))
            cube.set_actor_label(label)
            if template:
                # Always loaded, so the check sees it without loading a region.
                cube.set_editor_property("is_spatially_loaded", False)
        # Maps and content packages: in a World Partition level each actor
        # has its own package, which saving the levels alone leaves out.
        unreal.EditorLoadingAndSavingUtils.save_dirty_packages(True, True)
        unreal.log("LuvScratch: saved " + level)


def read():
    out = {}
    for level, _ in LEVELS:
        level_subsystem.load_level(level)
        out[level] = describe(level)
    return out


mode = os.environ.get("LUV_SAVE_MODE", "make")
if mode == "make":
    make()
    result = read()
else:
    result = read()
with open(os.environ["LUV_SAVE_OUT"], "w") as f:
    json.dump(result, f, indent=2)
unreal.SystemLibrary.quit_editor()
