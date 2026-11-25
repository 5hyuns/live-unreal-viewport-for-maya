"""Builds /LiveUnrealViewport/M_LuvDefault, the material of streamed meshes
whose Maya shading group names no UE material.

Run inside the editor:
  UnrealEditor-Cmd <uproject> -nullrhi -unattended -ExecutePythonScript=<this file>

Parameters:
  - BaseColor (vector, linear, default 0.5 gray like Maya's default shader)
  - Roughness (scalar, default 0.5)
"""
import unreal

FOLDER = "/LiveUnrealViewport"
NAME = "M_LuvDefault"
PATH = FOLDER + "/" + NAME

if unreal.EditorAssetLibrary.does_asset_exist(PATH):
    unreal.EditorAssetLibrary.delete_asset(PATH)

tools = unreal.AssetToolsHelpers.get_asset_tools()
material = tools.create_asset(NAME, FOLDER, unreal.Material, unreal.MaterialFactoryNew())
edit = unreal.MaterialEditingLibrary

base_color = edit.create_material_expression(material, unreal.MaterialExpressionVectorParameter, -400, -100)
base_color.set_editor_property("parameter_name", "BaseColor")
base_color.set_editor_property("default_value", unreal.LinearColor(0.5, 0.5, 0.5, 1.0))
edit.connect_material_property(base_color, "", unreal.MaterialProperty.MP_BASE_COLOR)

roughness = edit.create_material_expression(material, unreal.MaterialExpressionScalarParameter, -400, 150)
roughness.set_editor_property("parameter_name", "Roughness")
roughness.set_editor_property("default_value", 0.5)
edit.connect_material_property(roughness, "", unreal.MaterialProperty.MP_ROUGHNESS)

edit.recompile_material(material)
unreal.EditorAssetLibrary.save_asset(PATH, only_if_is_dirty=False)
unreal.log("LiveUnrealViewport: saved " + PATH)
unreal.SystemLibrary.quit_editor()
