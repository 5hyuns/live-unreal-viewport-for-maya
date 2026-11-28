"""Builds the levels used by the end-to-end checks:
  /Game/LuvTests/L_AxisTest  the image-path checks
  /Game/LuvTests/L_MeshTest  the streamed-mesh checks: only sun, sky and the
                             exposure volume, so every finite depth pixel
                             belongs to a mesh streamed from Maya
  /Game/LuvTests/L_TimeTest  the time checks (playblast frames, repeated playblast): as L_MeshTest, plus one
                             LuvTimeTestActor (an unlit green 50 cm cube that
                             moves with Maya's time, origin UE (150, -150, 60),
                             i.e. Maya (150, 60, -150)) and the particle burst
                             at UE (-150, -300, 100); motion blur off
  /Game/LuvTests/L_MaterialTest  the material check: as L_MeshTest but
                             with exposure bias 0, so the unlit test materials
                             (/Game/LuvTests/Materials) show bright, clearly
                             separable colors
  /Game/LuvTests/L_LightTest the light check: no sun, sky or other light,
                             manual exposure bias 0 and no bloom, so only the
                             lights streamed from Maya light the scene
  /Game/LuvTests/L_NormalTest the normal-map check: as L_MeshTest, plus four
                             100 cm engine planes at UE (-300|-100|100|300, -300, 0)
                             turned 0/90/180/270 degrees about Z, with
                             M_LuvTestNormalTilt (lit gray, constant tangent-space
                             normal (0.6, 0, 0.8): leans toward +U), so each plane
                             faces the sun differently
  /Game/LuvTests/L_BigLevel1000, L_BigLevel5000  the large-level check: as
                             L_MeshTest, plus 1000 or 5000 50 cm cubes on a
                             grid 150 cm apart (UE z = 25), labelled
                             LuvGrid_<row>_<column>, ten rows to an outliner
                             folder Grid/Rows_<first row>

Run inside the editor:
  UnrealEditor-Cmd <uproject> -nullrhi -unattended -ExecutePythonScript=<this file>
Set LUV_LEVELS to a comma-separated list of level names (e.g. L_TimeTest) to
rebuild only those; the others stay untouched.

L_AxisTest contents (UE coordinates, cm):
  - a 100 cm cube centered at the origin, resting on a large floor at z = -50
  - spheres on the three Maya axes, converted with the Y-up basis:
      Maya +X (300, 0, 0) -> UE (300, 0, 0)
      Maya +Y (0, 300, 0) -> UE (0, 0, 300)
      Maya +Z (0, 0, 300) -> UE (0, 300, 0)
  - a looping Niagara burst at (150, 400, 60), to check the world keeps advancing
  - sun, sky light, sky atmosphere, and an unbound post process volume with
    fixed (manual) exposure so frames are comparable (both levels)
"""
import os

import unreal

level_subsystem = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)


def new_level(path):
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    level_subsystem.new_level(path)


def add_axis_props():
    cube_mesh = unreal.load_asset("/Engine/BasicShapes/Cube")
    plane_mesh = unreal.load_asset("/Engine/BasicShapes/Plane")
    sphere_mesh = unreal.load_asset("/Engine/BasicShapes/Sphere")

    cube = actors.spawn_actor_from_object(cube_mesh, unreal.Vector(0, 0, 0))
    cube.set_actor_label("LuvCube100")

    floor = actors.spawn_actor_from_object(plane_mesh, unreal.Vector(0, 0, -50))
    floor.set_actor_scale3d(unreal.Vector(60, 60, 1))
    floor.set_actor_label("LuvFloor")

    for label, location in (("LuvAxis_MayaX", (300, 0, 0)), ("LuvAxis_MayaY", (0, 0, 300)), ("LuvAxis_MayaZ", (0, 300, 0))):
        sphere = actors.spawn_actor_from_object(sphere_mesh, unreal.Vector(*location))
        sphere.set_actor_scale3d(unreal.Vector(0.4, 0.4, 0.4))
        sphere.set_actor_label(label)

    # A looping particle burst between the camera path and the cube, used to check
    # that the editor world keeps advancing while Maya is connected.
    burst = actors.spawn_actor_from_object(unreal.load_asset("/Niagara/DefaultAssets/Templates/Systems/RadialBurst"),
                                           unreal.Vector(150, 400, 60))
    burst.set_actor_label("LuvParticles")


def time_test_material():
    """An unlit material of flat green, bright enough to stay green under the
    levels' manual exposure."""
    path = "/Game/LuvTests/M_LuvTimeTestGreen"
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    mat = tools.create_asset("M_LuvTimeTestGreen", "/Game/LuvTests", unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    color = unreal.MaterialEditingLibrary.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector,
                                                                     -300, 0)
    color.set_editor_property("constant", unreal.LinearColor(0.0, 8.0, 0.0, 1.0))
    unreal.MaterialEditingLibrary.connect_material_property(color, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    unreal.MaterialEditingLibrary.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    return mat


def add_time_props():
    actor = actors.spawn_actor_from_class(unreal.LuvTimeTestActor, unreal.Vector(150, -150, 60))
    actor.set_actor_label("LuvTimeTestActor")
    actor.set_editor_property("origin", unreal.Vector(150, -150, 60))
    actor.get_editor_property("mesh").set_material(0, time_test_material())
    burst = actors.spawn_actor_from_object(unreal.load_asset("/Niagara/DefaultAssets/Templates/Systems/RadialBurst"),
                                           unreal.Vector(-150, -300, 100))
    burst.set_actor_label("LuvParticles")


def normal_tilt_material():
    path = "/Game/LuvTests/Materials/M_LuvTestNormalTilt"
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    edit = unreal.MaterialEditingLibrary
    mat = tools.create_asset("M_LuvTestNormalTilt", "/Game/LuvTests/Materials", unreal.Material,
                             unreal.MaterialFactoryNew())
    mat.set_editor_property("used_with_geometry_cache", True)
    base = edit.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -500, -200)
    base.set_editor_property("constant", unreal.LinearColor(0.5, 0.5, 0.5, 1.0))
    edit.connect_material_property(base, "", unreal.MaterialProperty.MP_BASE_COLOR)
    normal = edit.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -500, 100)
    normal.set_editor_property("constant", unreal.LinearColor(0.6, 0.0, 0.8, 1.0))
    edit.connect_material_property(normal, "", unreal.MaterialProperty.MP_NORMAL)
    rough = edit.create_material_expression(mat, unreal.MaterialExpressionConstant, -500, 0)
    rough.set_editor_property("r", 1.0)
    edit.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    edit.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    return mat


def add_normal_props():
    material = normal_tilt_material()
    plane_mesh = unreal.load_asset("/Engine/BasicShapes/Plane")
    for i, yaw in enumerate((0, 90, 180, 270)):
        plane = actors.spawn_actor_from_object(plane_mesh, unreal.Vector(-300 + 200 * i, -300, 0),
                                               unreal.Rotator(0, 0, yaw))
        plane.static_mesh_component.set_material(0, material)
        plane.set_actor_label("LuvNormalPlane%d" % yaw)


def add_grid(count):
    import math
    cube_mesh = unreal.load_asset("/Engine/BasicShapes/Cube")
    side = int(math.ceil(math.sqrt(count)))
    half = (side - 1) * 150.0 / 2.0
    with unreal.ScopedSlowTask(count, "LuvTests grid") as task:
        for i in range(count):
            row, column = divmod(i, side)
            cube = actors.spawn_actor_from_object(
                cube_mesh, unreal.Vector(column * 150.0 - half, row * 150.0 - half, 25.0))
            cube.set_actor_scale3d(unreal.Vector(0.5, 0.5, 0.5))
            cube.set_actor_label("LuvGrid_%03d_%03d" % (row, column))
            cube.set_folder_path("Grid/Rows_%03d" % (row - row % 10))
            task.enter_progress_frame(1)


def add_lighting(motion_blur=True, exposure_bias=-3.0, sun_and_sky=True, bloom=True):
    if sun_and_sky:
        sun = actors.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 500), unreal.Rotator(0, -50, 30))
        sun.light_component.set_editor_property("atmosphere_sun_light", True)
        actors.spawn_actor_from_class(unreal.SkyAtmosphere, unreal.Vector(0, 0, 0))
        sky = actors.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0, 0, 300))
        sky.light_component.set_editor_property("real_time_capture", True)

    ppv = actors.spawn_actor_from_class(unreal.PostProcessVolume, unreal.Vector(0, 0, 0))
    ppv.set_editor_property("unbound", True)
    settings = ppv.get_editor_property("settings")
    settings.set_editor_property("override_auto_exposure_method", True)
    settings.set_editor_property("auto_exposure_method", unreal.AutoExposureMethod.AEM_MANUAL)
    # Manual exposure without the physical camera; the bias is an exposure offset in stops.
    settings.set_editor_property("override_auto_exposure_apply_physical_camera_exposure", True)
    settings.set_editor_property("auto_exposure_apply_physical_camera_exposure", False)
    settings.set_editor_property("override_auto_exposure_bias", True)
    settings.set_editor_property("auto_exposure_bias", exposure_bias)
    if not bloom:
        settings.set_editor_property("override_bloom_intensity", True)
        settings.set_editor_property("bloom_intensity", 0.0)
    if not motion_blur:
        # The time checks measure where moving things are; blur would smear them.
        settings.set_editor_property("override_motion_blur_amount", True)
        settings.set_editor_property("motion_blur_amount", 0.0)
    ppv.set_editor_property("settings", settings)


LEVELS = (("/Game/LuvTests/L_AxisTest", add_axis_props), ("/Game/LuvTests/L_MeshTest", None),
          ("/Game/LuvTests/L_TimeTest", add_time_props), ("/Game/LuvTests/L_MaterialTest", None),
          ("/Game/LuvTests/L_LightTest", None), ("/Game/LuvTests/L_NormalTest", add_normal_props),
          ("/Game/LuvTests/L_BigLevel1000", lambda: add_grid(1000)),
          ("/Game/LuvTests/L_BigLevel5000", lambda: add_grid(5000)))
wanted = [n.strip() for n in os.environ.get("LUV_LEVELS", "").split(",") if n.strip()]
for level, add_props in LEVELS:
    if wanted and level.rsplit("/", 1)[1] not in wanted:
        continue
    new_level(level)
    if add_props:
        add_props()
    light_test = level == "/Game/LuvTests/L_LightTest"
    add_lighting(motion_blur=level != "/Game/LuvTests/L_TimeTest",
                 exposure_bias=0.0 if level in ("/Game/LuvTests/L_MaterialTest", "/Game/LuvTests/L_LightTest") else -3.0,
                 sun_and_sky=not light_test, bloom=not light_test)
    level_subsystem.save_current_level()
    unreal.log("LuvTests: saved " + level)
unreal.SystemLibrary.quit_editor()
