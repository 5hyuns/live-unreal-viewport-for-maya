"""Builds the materials the material tests and checks use, in
/Game/LuvTests/Materials:

  M_LuvTestParams   lit; parameters of every kind the plugin sets:
                      Rough   (scalar, default 0.5)        -> roughness
                      Tint    (vector, default white)      -> base color, through UseTint
                      Albedo  (texture, engine default)    -> base color, through UseTint
                      UseTint (static switch, default off) -> base color: Tint x Albedo when on,
                                                              0.5 gray when off
  M_LuvTestRed      unlit; Color (vector) -> emissive, default (1, 0, 0)
  M_LuvTestGreen    unlit; Color (vector) -> emissive, default (0, 1, 0)
  M_LuvTestBlue     unlit; Color (vector) -> emissive, default (0, 0, 1)
  M_LuvTestUv1      unlit; emissive = (U, V, 0) of the mesh's second UV channel
  M_LuvTestGlassDepth  translucent unlit; emissive (0, 0.5, 0), opacity 0.5,
                       "Output Depth and Velocity" on
  M_LuvTestGlass       the same with "Output Depth and Velocity" off

Run inside the editor:
  UnrealEditor-Cmd <uproject> -nullrhi -unattended -ExecutePythonScript=<this file>
"""
import unreal

FOLDER = "/Game/LuvTests/Materials"
tools = unreal.AssetToolsHelpers.get_asset_tools()
edit = unreal.MaterialEditingLibrary


def new_material(name):
    path = FOLDER + "/" + name
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    material = tools.create_asset(name, FOLDER, unreal.Material, unreal.MaterialFactoryNew())
    # Deforming meshes draw through the geometry cache vertex factory.
    material.set_editor_property("used_with_geometry_cache", True)
    return path, material


def save(path, material):
    edit.recompile_material(material)
    unreal.EditorAssetLibrary.save_asset(path, only_if_is_dirty=False)
    unreal.log("LiveUnrealViewport: saved " + path)


def make_params():
    path, m = new_material("M_LuvTestParams")
    rough = edit.create_material_expression(m, unreal.MaterialExpressionScalarParameter, -600, 300)
    rough.set_editor_property("parameter_name", "Rough")
    rough.set_editor_property("default_value", 0.5)
    edit.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)

    tint = edit.create_material_expression(m, unreal.MaterialExpressionVectorParameter, -900, -200)
    tint.set_editor_property("parameter_name", "Tint")
    tint.set_editor_property("default_value", unreal.LinearColor(1.0, 1.0, 1.0, 1.0))

    albedo = edit.create_material_expression(m, unreal.MaterialExpressionTextureSampleParameter2D, -900, 0)
    albedo.set_editor_property("parameter_name", "Albedo")
    albedo.set_editor_property("texture", unreal.load_asset("/Engine/EngineResources/DefaultTexture"))

    multiply = edit.create_material_expression(m, unreal.MaterialExpressionMultiply, -600, -100)
    edit.connect_material_expressions(tint, "", multiply, "A")
    edit.connect_material_expressions(albedo, "RGB", multiply, "B")

    gray = edit.create_material_expression(m, unreal.MaterialExpressionConstant3Vector, -600, 100)
    gray.set_editor_property("constant", unreal.LinearColor(0.5, 0.5, 0.5, 1.0))

    switch = edit.create_material_expression(m, unreal.MaterialExpressionStaticSwitchParameter, -300, 0)
    switch.set_editor_property("parameter_name", "UseTint")
    switch.set_editor_property("default_value", False)
    edit.connect_material_expressions(multiply, "", switch, "True")
    edit.connect_material_expressions(gray, "", switch, "False")
    edit.connect_material_property(switch, "", unreal.MaterialProperty.MP_BASE_COLOR)
    save(path, m)


def make_unlit(name, rgb):
    path, m = new_material(name)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    color = edit.create_material_expression(m, unreal.MaterialExpressionVectorParameter, -400, 0)
    color.set_editor_property("parameter_name", "Color")
    color.set_editor_property("default_value", unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
    edit.connect_material_property(color, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    save(path, m)


make_params()
make_unlit("M_LuvTestRed", (1.0, 0.0, 0.0))
make_unlit("M_LuvTestGreen", (0.0, 1.0, 0.0))
make_unlit("M_LuvTestBlue", (0.0, 0.0, 1.0))


def make_uv1():
    path, m = new_material("M_LuvTestUv1")
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    uv = edit.create_material_expression(m, unreal.MaterialExpressionTextureCoordinate, -600, 0)
    uv.set_editor_property("coordinate_index", 1)
    zero = edit.create_material_expression(m, unreal.MaterialExpressionConstant, -600, 150)
    color = edit.create_material_expression(m, unreal.MaterialExpressionAppendVector, -300, 0)
    edit.connect_material_expressions(uv, "", color, "A")
    edit.connect_material_expressions(zero, "", color, "B")
    edit.connect_material_property(color, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    save(path, m)


make_uv1()


def make_glass(name, output_depth):
    path, m = new_material(name)
    m.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    m.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    m.set_editor_property("output_translucent_velocity", output_depth)
    color = edit.create_material_expression(m, unreal.MaterialExpressionConstant3Vector, -400, 0)
    color.set_editor_property("constant", unreal.LinearColor(0.0, 0.5, 0.0, 1.0))
    edit.connect_material_property(color, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    opacity = edit.create_material_expression(m, unreal.MaterialExpressionConstant, -400, 150)
    opacity.set_editor_property("r", 0.5)
    edit.connect_material_property(opacity, "", unreal.MaterialProperty.MP_OPACITY)
    save(path, m)


make_glass("M_LuvTestGlassDepth", True)
make_glass("M_LuvTestGlass", False)
unreal.SystemLibrary.quit_editor()
