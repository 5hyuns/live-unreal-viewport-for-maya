"""Changes a UE material while Maya is connected, for checks that need an
edit made on the UE side.

Run in the editor at start-up: -ExecCmds="py <this file>" with the
environment variable LUV_UE_TRIGGER set to a file path. When that file
appears, M_LuvTestRed's Color parameter default becomes the colour written in
it ("r g b", default 0 0 1) and the material is recompiled; nothing is saved.
The file is then renamed to <path>.done.
"""
import os

import unreal

TRIGGER = os.environ.get("LUV_UE_TRIGGER", "")
MATERIAL = "/Game/LuvTests/Materials/M_LuvTestRed"


def apply(text):
    rgb = [float(x) for x in text.split()] if text.strip() else [0.0, 0.0, 1.0]
    material = unreal.EditorAssetLibrary.load_asset(MATERIAL)
    edit = unreal.MaterialEditingLibrary
    changed = 0
    for obj in unreal.ObjectIterator(unreal.MaterialExpressionVectorParameter):
        if obj.get_outer() == material and str(obj.get_editor_property("parameter_name")) == "Color":
            obj.set_editor_property("default_value", unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
            changed += 1
    edit.recompile_material(material)
    unreal.log("material_edit_watch: %s Color -> %s (%d parameters)" % (MATERIAL, rgb, changed))


def tick(_delta):
    if TRIGGER and os.path.exists(TRIGGER):
        with open(TRIGGER) as f:
            text = f.read()
        os.replace(TRIGGER, TRIGGER + ".done")
        apply(text)


if TRIGGER:
    unreal.register_slate_post_tick_callback(tick)
    unreal.log("material_edit_watch: watching " + TRIGGER)
