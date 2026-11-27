"""luvLightingChannels on meshes and lights -> NodeUpsert lighting channel
flags, Maya standalone. Layouts: shared/protocol/LuvProtocol.h."""
import os
import sys
import unittest

import maya.cmds as cmds

from test_collision import NODE_COLLISION, PLUGIN, upsert_flags

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "python"))
import luv_menu  # noqa: E402

CHANNELS_SET = 1 << 1
CHANNEL = (1 << 2, 1 << 3, 1 << 4)


class LightingChannels(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)

    def test_mesh_and_light_flags_follow_the_attribute(self):
        hero = cmds.polyCube(name="hero")[0]
        cmds.polyCube(name="prop")
        hero_shape = cmds.listRelatives(hero, shapes=True, fullPath=True)[0]
        rim = cmds.pointLight(name="rim")
        self.assertEqual(upsert_flags()["heroShape"], 0)  # no attribute: UE's default

        self.assertEqual(luv_menu.set_lighting_channels([1], [hero_shape, rim]), [hero_shape, rim])
        flags = upsert_flags()
        self.assertEqual(flags, {"heroShape": CHANNELS_SET | CHANNEL[1], "rimShape": CHANNELS_SET | CHANNEL[1]})

        cmds.addAttr(hero_shape, longName="luvCollision", attributeType="bool", defaultValue=True)
        luv_menu.set_lighting_channels([0, 2], [hero_shape])
        self.assertEqual(upsert_flags(), {"heroShape": NODE_COLLISION | CHANNELS_SET | CHANNEL[0] | CHANNEL[2]})
        self.assertEqual(upsert_flags(), {})  # nothing changed

        luv_menu.set_lighting_channels(None, [hero_shape])
        self.assertFalse(cmds.attributeQuery("luvLightingChannels", node=hero_shape, exists=True))
        self.assertEqual(upsert_flags(), {"heroShape": NODE_COLLISION})

    def test_selection_by_default(self):
        cube = cmds.polyCube(name="box")[0]
        cmds.select(cube)
        shapes = luv_menu.set_lighting_channels([2])
        self.assertEqual(len(shapes), 1)
        self.assertEqual(cmds.getAttr(shapes[0] + ".luvLightingChannels"), 4)
        cmds.select(clear=True)
        self.assertEqual(luv_menu.set_lighting_channels([0]), [])


if __name__ == "__main__":
    unittest.main()
