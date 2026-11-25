"""The test character of the deform and speed checks, built in a new scene.

A cylinder 150 cm tall standing on the origin, on three joints (skinCluster),
with a blendShape target that bulges the middle and a lattice around the top.
The joint rotations, the blendShape weight and the lattice's top points are
keyed from `first` to `last`. Flat white surface shader.

  build_character(subdivisions_axis, subdivisions_height, first, last)
returns (transform, camera shape); the camera frames the whole animation.
Triangles: 2 * axis * height + 2 * axis (the caps).
"""
import math

import maya.api.OpenMaya as om
import maya.cmds as cmds


_NO_SIZE_QUESTION = "DISABLE_WARNING_PARAMETER_LIMITS"


def _cylinder_without_size_question(subdivisions_axis, subdivisions_height):
    """In the GUI, a cylinder with very many sides opens a modal "values are very
    large" question that blocks an unattended run. Maya's option variable turns
    it off; the user's own value is put back afterwards."""
    had = cmds.optionVar(exists=_NO_SIZE_QUESTION)
    old = cmds.optionVar(query=_NO_SIZE_QUESTION) if had else None
    cmds.optionVar(intValue=(_NO_SIZE_QUESTION, 1))
    try:
        return cmds.polyCylinder(name="luvCharacter", radius=20, height=150, subdivisionsAxis=subdivisions_axis,
                                 subdivisionsHeight=subdivisions_height, subdivisionsCaps=1)[0]
    finally:
        if had:
            cmds.optionVar(intValue=(_NO_SIZE_QUESTION, old))
        else:
            cmds.optionVar(remove=_NO_SIZE_QUESTION)


def build_character(subdivisions_axis, subdivisions_height, first, last, progress=None):
    progress = progress or (lambda step: None)
    cmds.file(new=True, force=True)
    cmds.playbackOptions(minTime=first, maxTime=last, animationStartTime=first, animationEndTime=last)

    body = _cylinder_without_size_question(subdivisions_axis, subdivisions_height)
    cmds.xform(body, translation=(0, 75, 0))
    cmds.makeIdentity(body, apply=True, translate=True)

    shader = cmds.shadingNode("surfaceShader", asShader=True, name="luvWhite")
    cmds.setAttr(shader + ".outColor", 1, 1, 1, type="double3")
    group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="luvWhiteSG")
    cmds.connectAttr(shader + ".outColor", group + ".surfaceShader", force=True)
    cmds.sets(body, edit=True, forceElement=group)
    progress("cylinder and shader")

    # blendShape target: the middle bulges out by up to 60 %.
    target = cmds.duplicate(body, name="luvBulge")[0]
    sel = om.MSelectionList()
    sel.add(target)
    mesh = om.MFnMesh(sel.getDagPath(0))
    points = mesh.getPoints(om.MSpace.kObject)
    for p in points:
        k = 1.0 + 0.6 * math.exp(-((p.y - 75.0) / 25.0) ** 2)
        p.x *= k
        p.z *= k
    mesh.setPoints(points, om.MSpace.kObject)
    progress("bulge target")
    blend = cmds.blendShape(target, body, name="luvBulgeBlend")[0]
    progress("blendShape")
    cmds.delete(target)
    cmds.setKeyframe(blend, attribute="w[0]", time=first, value=0)
    cmds.setKeyframe(blend, attribute="w[0]", time=last, value=1)

    # Lattice around the top 40 cm, acting on the rest pose; its top row of
    # points slides sideways.
    _, lattice, base = cmds.lattice(body, divisions=(2, 2, 2), objectCentered=False, frontOfChain=True,
                                    outsideLattice=0, name="luvTopLattice")
    for node in (lattice, base):
        cmds.xform(node, translation=(0, 130, 0), scale=(60, 44, 60))
    for i, x in ((0, -0.5), (1, 0.5)):
        top = lattice + ".pt[%d][1][0:1]" % i
        cmds.setKeyframe(top, attribute="xValue", time=first, value=x)
        cmds.setKeyframe(top, attribute="xValue", time=last, value=x + 0.4)

    progress("lattice")
    cmds.select(clear=True)
    j1 = cmds.joint(position=(0, 0, 0), name="luvHip")
    j2 = cmds.joint(position=(0, 75, 0), name="luvSpine")
    cmds.joint(position=(0, 150, 0), name="luvHead")
    cmds.skinCluster(j1, body, toSelectedBones=False, maximumInfluences=2, name="luvSkin")
    progress("skinCluster")
    cmds.setKeyframe(j2, attribute="rotateZ", time=first, value=0)
    cmds.setKeyframe(j2, attribute="rotateZ", time=last, value=60)
    cmds.setKeyframe(j1, attribute="rotateY", time=first, value=0)
    cmds.setKeyframe(j1, attribute="rotateY", time=last, value=45)

    _, shape = cmds.camera(focalLength=35.0, name="luvCharacterCam")
    # Close enough that the character fills most of a 16:9 frame's height.
    cmds.viewPlace(shape, eye=(178, 126, 251), lookAt=(-15, 80, 0))
    cmds.setAttr(shape + ".nearClipPlane", 1.0)
    cmds.setAttr(shape + ".farClipPlane", 100000.0)
    cmds.select(clear=True)
    return body, shape
