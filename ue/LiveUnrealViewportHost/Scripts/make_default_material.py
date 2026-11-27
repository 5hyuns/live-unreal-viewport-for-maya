"""Builds /LiveUnrealViewport/M_LuvDefault, the material of streamed meshes
whose Maya shading group names no UE material.

Run inside the editor:
  UnrealEditor-Cmd <uproject> -nullrhi -unattended -ExecutePythonScript=<this file>

Parameters:
  - BaseColor (vector, linear, default 0.5 gray like Maya's default shader)
  - BaseColorTexture (texture, default white): Maya's file texture on the
    shader's color, multiplied with BaseColor
  - BaseColorUV (vector: scale R G, offset B A of UV0 for that texture,
    default 1 1 0 0)
  - VertexColorOverwrite (scalar from custom primitive data 0): 0 multiplies
    the color by the vertex color (white on meshes without colors), 1 puts
    the vertex color in its place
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
# Deforming meshes draw through the geometry cache vertex factory.
material.set_editor_property("used_with_geometry_cache", True)
edit = unreal.MaterialEditingLibrary

def node(cls, x, y, **props):
    expression = edit.create_material_expression(material, cls, x, y)
    for key, value in props.items():
        expression.set_editor_property(key, value)
    return expression


def link(a, a_out, b, b_in):
    edit.connect_material_expressions(a, a_out, b, b_in)


# Texture uv = UV0 * BaseColorUV.rg + BaseColorUV.ba
uv_param = node(unreal.MaterialExpressionVectorParameter, -1600, 0, parameter_name="BaseColorUV",
                default_value=unreal.LinearColor(1.0, 1.0, 0.0, 0.0))
scale = node(unreal.MaterialExpressionAppendVector, -1350, -50)
link(uv_param, "R", scale, "A")
link(uv_param, "G", scale, "B")
offset = node(unreal.MaterialExpressionAppendVector, -1350, 80)
link(uv_param, "B", offset, "A")
link(uv_param, "A", offset, "B")
uv0 = node(unreal.MaterialExpressionTextureCoordinate, -1350, -180, coordinate_index=0)
scaled = node(unreal.MaterialExpressionMultiply, -1150, -100)
link(uv0, "", scaled, "A")
link(scale, "", scaled, "B")
placed = node(unreal.MaterialExpressionAdd, -1000, -50)
link(scaled, "", placed, "A")
link(offset, "", placed, "B")

texture = node(unreal.MaterialExpressionTextureSampleParameter2D, -850, -50, parameter_name="BaseColorTexture",
               texture=unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture"))
link(placed, "", texture, "UVs")

base_color = node(unreal.MaterialExpressionVectorParameter, -850, -300, parameter_name="BaseColor",
                  default_value=unreal.LinearColor(0.5, 0.5, 0.5, 1.0))
shaded = node(unreal.MaterialExpressionMultiply, -550, -200)
link(base_color, "", shaded, "A")
link(texture, "RGB", shaded, "B")

vertex_color = node(unreal.MaterialExpressionVertexColor, -550, 50)
multiplied = node(unreal.MaterialExpressionMultiply, -350, -150)
link(shaded, "", multiplied, "A")
link(vertex_color, "", multiplied, "B")
overwrite = node(unreal.MaterialExpressionScalarParameter, -550, 200, parameter_name="VertexColorOverwrite",
                 default_value=0.0, use_custom_primitive_data=True, primitive_data_index=0)
blend = node(unreal.MaterialExpressionLinearInterpolate, -150, -50)
link(multiplied, "", blend, "A")
link(vertex_color, "", blend, "B")
link(overwrite, "", blend, "Alpha")
edit.connect_material_property(blend, "", unreal.MaterialProperty.MP_BASE_COLOR)

roughness = node(unreal.MaterialExpressionScalarParameter, -400, 350, parameter_name="Roughness", default_value=0.5)
edit.connect_material_property(roughness, "", unreal.MaterialProperty.MP_ROUGHNESS)

edit.recompile_material(material)
unreal.EditorAssetLibrary.save_asset(PATH, only_if_is_dirty=False)
unreal.log("LiveUnrealViewport: saved " + PATH)
unreal.SystemLibrary.quit_editor()
