"""Shader-look check: what a Maya shader without a UE material shows in UE
beyond its base color, next to what Maya's own viewport shows.

Started by tools/run-e2e-check.ps1 -Script shader_look_check.py -Level /Game/LuvTests/L_MaterialTest
(see analyze_shader_look.py). Four 100 cm planes seen from above:
  texture    lambert with a 64 x 64 image file on its color (red, green, blue,
             white quadrants); result.json lists the quadrant colour Maya's
             UVs put under four sample points
  overwrite  lambert red, vertex colors green, shown with material blend
             Overwrite
  multiply   lambert yellow, vertex colors magenta, material blend Multiply
  uv1        UE material M_LuvTestUv1 (emissive = second UV channel); the
             second UV set is (1, 1) everywhere, which is red in UE
Saves UE's image (-debugSaveFrame) and Maya's own Viewport 2.0 image of the
same panel (maya.png), and the sample points in result.json.

Environment: LUV_PLUGIN_PATH, LUV_GUI_OUT (output folder), LUV_GUI_SCRIPT.
"""
import json
import os
import struct
import sys
import traceback
import zlib

import maya.api.OpenMaya as om
import maya.api.OpenMayaUI as omui
import maya.cmds as cmds
import maya.utils

sys.path.insert(0, os.path.dirname(os.environ["LUV_GUI_SCRIPT"]))
from luv_time_scene import connect, make_panel, refresh  # noqa: E402

OUT = os.environ["LUV_GUI_OUT"]
UV1_MATERIAL = "/Game/LuvTests/Materials/M_LuvTestUv1.M_LuvTestUv1"
X = {"texture": -300, "overwrite": -100, "multiply": 100, "uv1": 300}
# Image rows from the top: red green / blue white.
QUADRANTS = {(0, 1): "red", (1, 1): "green", (0, 0): "blue", (1, 0): "white"}  # (u > .5, v > .5)
SIZE = 64  # image width and height in pixels
OFFSETS = [(-25, -25), (25, -25), (-25, 25), (25, 25)]  # sample points around each centre (x, z)


def write_png(path, size=SIZE):
    # Large enough that texture filtering only blends a thin border between
    # the quadrants, so each quadrant shows its own colour as in Maya.
    half = size // 2
    top = b"\x00" + bytes([255, 0, 0]) * half + bytes([0, 255, 0]) * half
    bottom = b"\x00" + bytes([0, 0, 255]) * half + bytes([255, 255, 255]) * half
    rows = [top] * half + [bottom] * half

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


def lambert(name, color):
    shader = cmds.shadingNode("lambert", asShader=True, name=name)
    cmds.setAttr(shader + ".color", *color, type="double3")
    sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name=name + "SG")
    cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
    return shader, sg


def plane(name):
    p = cmds.polyPlane(width=100, height=100, subdivisionsX=1, subdivisionsY=1, name=name)[0]
    cmds.move(X[name], 0, 0, p)
    return p, cmds.listRelatives(p, shapes=True, fullPath=True)[0]


def vertex_colors(p, shape, rgb, blend):
    cmds.polyColorPerVertex(p, rgb=rgb, alpha=1.0)
    cmds.setAttr(shape + ".displayColors", 1)
    names = cmds.attributeQuery("materialBlend", node=shape, listEnum=True)[0].split(":")
    cmds.setAttr(shape + ".materialBlend", [n.lower() for n in names].index(blend.lower()))


def screen_point(view, point):
    x, y, _ = view.worldToView(om.MPoint(*point))
    return [x, view.portHeight() - 1 - y]  # image rows run down


def uv_at(shape, point):
    sel = om.MSelectionList()
    sel.add(shape)
    mesh = om.MFnMesh(sel.getDagPath(0))
    u, v, _ = mesh.getUVAtPoint(om.MPoint(*point), om.MSpace.kWorld)
    return u, v


def save_view(view, path):
    image = om.MImage()
    view.readColorBuffer(image, True)
    image.writeToFile(path, "png")


def run():
    result = {"ok": False}
    try:
        cmds.loadPlugin(os.environ["LUV_PLUGIN_PATH"], quiet=True)
        cmds.file(new=True, force=True)
        png = os.path.join(OUT, "quadrants.png")
        write_png(png)

        tex_plane, tex_shape = plane("texture")
        shader, sg = lambert("texL", (1, 1, 1))
        file_node = cmds.shadingNode("file", asTexture=True, isColorManaged=True)
        place = cmds.shadingNode("place2dTexture", asUtility=True)
        for a, b in (("outUV", "uvCoord"), ("repeatUV", "repeatUV"), ("offset", "offset")):
            cmds.connectAttr("%s.%s" % (place, a), "%s.%s" % (file_node, b))
        cmds.setAttr(file_node + ".fileTextureName", png, type="string")
        cmds.setAttr(file_node + ".filterType", 0)  # no filtering in Maya's view either
        cmds.connectAttr(file_node + ".outColor", shader + ".color")
        cmds.sets(tex_plane, edit=True, forceElement=sg)

        over_plane, over_shape = plane("overwrite")
        _, sg = lambert("overL", (1, 0, 0))
        cmds.sets(over_plane, edit=True, forceElement=sg)
        vertex_colors(over_plane, over_shape, (0, 1, 0), "Overwrite")

        mult_plane, mult_shape = plane("multiply")
        _, sg = lambert("multL", (1, 1, 0))
        cmds.sets(mult_plane, edit=True, forceElement=sg)
        vertex_colors(mult_plane, mult_shape, (1, 0, 1), "Multiply")

        uv1_plane, _ = plane("uv1")
        _, sg = lambert("uv1L", (0.5, 0.5, 0.5))
        cmds.liveUnrealViewport(materialAttrs=sg)
        cmds.setAttr(sg + ".luvUeMaterial", UV1_MATERIAL, type="string")
        cmds.sets(uv1_plane, edit=True, forceElement=sg)
        cmds.polyUVSet(uv1_plane, create=True, uvSet="second")
        cmds.polyUVSet(uv1_plane, copy=True, uvSet="map1", newUVSet="second")
        # polyEditUV edits the current UV set.
        cmds.polyUVSet(uv1_plane, currentUVSet=True, uvSet="second")
        cmds.polyEditUV(uv1_plane + ".map[*]", relative=False, uValue=1.0, vValue=1.0)
        cmds.polyUVSet(uv1_plane, currentUVSet=True, uvSet="map1")

        _, camera = cmds.camera(name="topCam")
        cmds.viewPlace(camera, eye=(0, 900, 1), lookAt=(0, 0, 0))
        connect()
        _, panel = make_panel(camera, "shader look")
        cmds.modelEditor(panel, edit=True, rendererOverrideName="liveUnrealViewportOverride")
        refresh(6.0)
        view = omui.M3dView.getM3dViewFromModelPanel(panel)
        result["size"] = [view.portWidth(), view.portHeight()]
        result["points"] = {}
        for name, x in X.items():
            pts = [(x + dx, 0, dz) for dx, dz in OFFSETS]
            result["points"][name] = [screen_point(view, p) for p in pts]
        result["texture_expected"] = []
        for dx, dz in OFFSETS:
            u, v = uv_at(tex_shape, (X["texture"] + dx, 0, dz))
            result["texture_expected"].append(QUADRANTS[(int(u > 0.5), int(v > 0.5))])
        folder = os.path.join(OUT, "ue")
        os.makedirs(folder, exist_ok=True)
        result["saved"] = cmds.liveUnrealViewport(debugSaveFrame=folder)
        refresh(1.0)
        result["saved"] = cmds.liveUnrealViewport(debugSaveFrame=folder)

        # Maya's own view of the same scene, for what Maya itself shows.
        cmds.modelEditor(panel, edit=True, rendererOverrideName="", displayTextures=True)
        refresh(2.0)
        save_view(view, os.path.join(OUT, "maya.png"))
        result["ok"] = True
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        with open(os.path.join(OUT, "result.json"), "w") as f:
            json.dump(result, f, indent=2)
        try:
            cmds.liveUnrealViewport(disconnect=True)
        except Exception:
            pass
        cmds.evalDeferred("import maya.cmds as cmds; cmds.quit(force=True)", lowestPriority=True)


if __name__ == "__main__":
    maya.utils.executeDeferred(run)
