"""Mesh and material slot records, Maya standalone.

Most tests read the request that `liveUnrealViewport -debugRequest <path>`
writes instead of sending it. The fake-ue tests send through a real
connection with the hidden `-debugSend <path>`, which also keeps a copy of
what it sent. Layouts: shared/protocol/LuvProtocol.h.

Environment (set by tools/run-maya-tests.ps1):
  LUV_PLUGIN_PATH   full path of liveUnrealViewport.mll
  LUV_FAKE_UE       full path of fake-ue.exe
"""
import os
import struct
import subprocess
import tempfile
import time
import unittest
import uuid

import maya.cmds as cmds

PLUGIN = os.environ["LUV_PLUGIN_PATH"]
FAKE_UE = os.environ["LUV_FAKE_UE"]

REQUEST_MAGIC = 0x5156554C  # 'LUVQ'
FULL_SYNC = 1
NODE_UPSERT, NODE_REMOVE, TRANSFORM = 0x10, 0x11, 0x12
MESH_TOPOLOGY, MESH_FRAME, MATERIAL_SLOT = 0x20, 0x21, 0x30
KIND_MESH = 1
FRAME_HAS_INDICES = 2


class Request:
    def __init__(self, data):
        magic, total, self.seq, self.flags, count, first = struct.unpack_from("<IIQIII", data, 0)
        assert magic == REQUEST_MAGIC, hex(magic)
        assert total == len(data), (total, len(data))
        self.data = data
        self.types = []
        self.names = {}       # id -> node name (from NodeUpsert)
        self.slots = {}       # slot id -> (r, g, b, a)
        self.topologies = {}  # id -> dict
        self.frames = {}      # id -> dict
        off = first
        for _ in range(count):
            rtype, _flags, size = struct.unpack_from("<HHI", data, off)
            self.types.append(rtype)
            body = off + 8
            if rtype == NODE_UPSERT:
                node_id, _parent, _kind, _pad, name_off, name_len = struct.unpack_from("<QQIIII", data, body)
                self.names[node_id] = data[name_off:name_off + name_len].decode("utf-8")
            elif rtype == MATERIAL_SLOT:
                slot_id = struct.unpack_from("<Q", data, body)[0]
                self.slots[slot_id] = struct.unpack_from("<4f", data, body + 24)
            elif rtype == MESH_TOPOLOGY:
                node_id, thash, vcount, icount = struct.unpack_from("<QQII", data, body)
                refs = struct.unpack_from("<10I", data, body + 24)
                sections = [struct.unpack_from("<QII", data, refs[0] + 16 * i) for i in range(refs[1])]
                self.topologies[node_id] = {
                    "hash": thash, "vertices": vcount, "indices": icount, "sections": sections,
                    "index_array": self.array("I", refs[2], refs[3]), "uv_count": refs[5],
                    "uv1": self.array("f", refs[6], refs[7]), "colors": self.array("f", refs[8], refs[9]),
                    "bbox": struct.unpack_from("<6f", data, body + 64),
                }
                self.check_inside(off, size, refs)
            elif rtype == MESH_FRAME:
                node_id, thash, vcount, flags = struct.unpack_from("<QQII", data, body)
                refs = struct.unpack_from("<8I", data, body + 24)
                self.frames[node_id] = {
                    "hash": thash, "vertices": vcount, "flags": flags,
                    "positions": self.array("f", refs[0], refs[1]), "normal_count": refs[3],
                    "index_count": refs[7],
                    "normals": self.array("f", refs[2], refs[3]),
                    "index_array": self.array("I", refs[6], refs[7]),
                }
                self.check_inside(off, size, refs)
            off += size
        assert off == total, (off, total)

    def array(self, fmt, offset, count):
        return struct.unpack_from("<%d%s" % (count, fmt), self.data, offset) if count else ()

    @staticmethod
    def check_inside(record, size, refs):
        for i in range(0, len(refs), 2):
            offset, count = refs[i], refs[i + 1]
            assert count == 0 or record < offset < record + size, (record, size, offset)

    @property
    def full_sync(self):
        return bool(self.flags & FULL_SYNC)

    def id_of(self, name):
        ids = [i for i, n in self.names.items() if n == name]
        assert len(ids) == 1, (name, self.names)
        return ids[0]


def read_request(path):
    with open(path, "rb") as f:
        return Request(f.read())


def through_file(**flags):
    fd, path = tempfile.mkstemp(suffix=".luvq")
    os.close(fd)
    try:
        key, = flags
        cmds.liveUnrealViewport(**{key: path})
        return read_request(path)
    finally:
        os.remove(path)


def request():
    return through_file(debugRequest=True)


def extracted(shape):
    """vertex count, index count, topology hash, indices hash from -debugExtract."""
    fd, path = tempfile.mkstemp(suffix=".luvg")
    os.close(fd)
    try:
        cmds.liveUnrealViewport(debugExtract=shape, file=path)
        with open(path, "rb") as f:
            _magic, v, n, _s, topo, _pose, tris = struct.unpack("<IIIIQQQ", f.read(40))
        return v, n, topo, tris
    finally:
        os.remove(path)


def extracted_arrays(shape):
    """Indices, positions and normals of a full extraction (-debugExtract)."""
    fd, path = tempfile.mkstemp(suffix=".luvg")
    os.close(fd)
    try:
        cmds.liveUnrealViewport(debugExtract=shape, file=path)
        with open(path, "rb") as f:
            data = f.read()
    finally:
        os.remove(path)
    _magic, v, n, sections = struct.unpack_from("<IIII", data, 0)
    off = 40 + 16 * sections
    indices = struct.unpack_from("<%dI" % n, data, off)
    off += 4 * n + 8 * v
    positions = struct.unpack_from("<%df" % (3 * v), data, off)
    normals = struct.unpack_from("<%df" % (3 * v), data, off + 12 * v)
    return indices, positions, normals


def surface(indices, positions):
    """Total area and area-weighted normal of a triangle list."""
    area, normal = 0.0, [0.0, 0.0, 0.0]
    for i in range(0, len(indices), 3):
        a, b, c = (positions[3 * k:3 * k + 3] for k in indices[i:i + 3])
        u = [b[j] - a[j] for j in range(3)]
        w = [c[j] - a[j] for j in range(3)]
        cross = (u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0])
        area += 0.5 * sum(x * x for x in cross) ** 0.5
        for j in range(3):
            normal[j] += 0.5 * cross[j]
    return area, normal


def mesh_frame_counts():
    words = dict(w.split("=", 1) for w in cmds.liveUnrealViewport(status=True, verbose=True).split() if "=" in w)
    return int(words["meshFramesMapped"]), int(words["meshFramesExtracted"])


def mesh_frames_from_layout():
    words = dict(w.split("=", 1) for w in cmds.liveUnrealViewport(status=True, verbose=True).split() if "=" in w)
    return int(words["meshFramesFromLayout"])


def make_cube(name="box"):
    transform = cmds.polyCube(name=name, constructionHistory=False)[0]
    return transform, cmds.listRelatives(transform, shapes=True, fullPath=True)[0]


class MeshRecords(unittest.TestCase):
    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)

    def cube(self, name="box"):
        return make_cube(name)

    def test_first_request_carries_topology_frame_and_slot(self):
        self.cube()
        r = request()
        m = r.id_of("boxShape")
        self.assertEqual(r.types[-3:], [MATERIAL_SLOT, MESH_TOPOLOGY, MESH_FRAME])
        topo, frame = r.topologies[m], r.frames[m]
        self.assertEqual((topo["vertices"], topo["indices"], topo["uv_count"]), (24, 36, 48))
        self.assertEqual(len(topo["sections"]), 1)
        slot_id, first, count = topo["sections"][0]
        self.assertEqual((first, count), (0, 36))
        # initialShadingGroup; Maya's default surface is an openPBR shader
        # (Maya 2024 and older: standardSurface or lambert).
        self.assertEqual(list(r.slots), [slot_id])
        (shader,) = cmds.listConnections("initialShadingGroup.surfaceShader")
        if cmds.attributeQuery("baseColor", node=shader, exists=True):
            weight_attr = "baseWeight" if cmds.attributeQuery("baseWeight", node=shader, exists=True) else "base"
            weight = cmds.getAttr(shader + "." + weight_attr)
            base = cmds.getAttr(shader + ".baseColor")[0]
        else:
            weight, base = 1.0, cmds.getAttr(shader + ".color")[0]
        want_color = tuple(c * weight for c in base) + (1.0,)
        for got, want in zip(r.slots[slot_id], want_color):
            self.assertAlmostEqual(got, want, places=5)
        self.assertEqual(topo["bbox"], (-0.5, -0.5, -0.5, 0.5, 0.5, 0.5))
        self.assertTrue(all(i < 24 for i in topo["index_array"]))
        self.assertEqual((frame["hash"], frame["vertices"], frame["flags"]), (topo["hash"], 24, 0))
        self.assertEqual(frame["normal_count"], 72)
        self.assertEqual({abs(c) for c in frame["positions"]}, {0.5})

        self.assertEqual(request().types, [])  # nothing changed

    def test_vertex_move_sends_only_the_frame(self):
        _, shape = self.cube()
        first = request()
        m = first.id_of("boxShape")
        cmds.move(0.0, 1.0, 0.0, shape + ".vtx[2]", relative=True)
        r = request()
        self.assertEqual(r.types, [MESH_FRAME])
        self.assertEqual(r.frames[m]["hash"], first.topologies[m]["hash"])
        self.assertIn(1.5, r.frames[m]["positions"])

    def test_face_deletion_sends_topology_again(self):
        _, shape = self.cube()
        first = request()
        m = first.id_of("boxShape")
        cmds.delete(shape + ".f[0]")
        r = request()
        self.assertEqual(r.types, [MESH_TOPOLOGY, MESH_FRAME])
        self.assertEqual(r.topologies[m]["indices"], 30)
        self.assertNotEqual(r.topologies[m]["hash"], first.topologies[m]["hash"])
        self.assertEqual(r.frames[m]["hash"], r.topologies[m]["hash"])

    def test_new_triangles_ride_on_the_frame(self):
        plane = cmds.polyPlane(name="quad", sx=1, sy=1, constructionHistory=False)[0]
        shape = cmds.listRelatives(plane, shapes=True, fullPath=True)[0]
        m = request().id_of("quadShape")
        flat = extracted(shape)
        # Bending the flat quad changes the diagonal it is split along.
        cmds.move(0.0, 0.4, 0.0, shape + ".vtx[1]", relative=True)
        r = request()
        bent = extracted(shape)
        self.assertEqual(flat[2], bent[2])  # same topology hash
        self.assertNotEqual(flat[3], bent[3], "the quad's diagonal did not change; pick another bend")
        self.assertEqual(r.types, [MESH_FRAME])
        self.assertEqual(r.frames[m]["flags"], FRAME_HAS_INDICES)
        self.assertEqual(r.frames[m]["index_count"], 6)

    def test_material_assignment_and_color(self):
        _, shape = self.cube()
        first = request()
        m = first.id_of("boxShape")
        shader = cmds.shadingNode("lambert", asShader=True, name="red")
        cmds.setAttr(shader + ".color", 0.8, 0.1, 0.05, type="double3")
        sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="redSG")
        cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
        cmds.sets(shape + ".f[0:1]", edit=True, forceElement=sg)

        r = request()
        # lambert1's slot was delivered before and did not change.
        self.assertEqual(r.types, [MATERIAL_SLOT, MESH_TOPOLOGY, MESH_FRAME])
        sections = r.topologies[m]["sections"]
        self.assertEqual(len(sections), 2)
        self.assertEqual(sorted(s[2] for s in sections), [12, 24])
        red_slot = [s[0] for s in sections if s[2] == 12][0]
        self.assertEqual(list(r.slots), [red_slot])
        for got, want in zip(r.slots[red_slot], (0.8, 0.1, 0.05, 1.0)):
            self.assertAlmostEqual(got, want, places=5)

        # A color change resends only that slot.
        cmds.setAttr(shader + ".color", 0.2, 0.3, 0.4, type="double3")
        r = request()
        self.assertEqual(r.types, [MATERIAL_SLOT])
        self.assertAlmostEqual(r.slots[red_slot][2], 0.4, places=5)

    def test_standard_surface_base_color_times_weight(self):
        _, shape = self.cube()
        shader = cmds.shadingNode("standardSurface", asShader=True)
        cmds.setAttr(shader + ".baseColor", 1.0, 0.5, 0.25, type="double3")
        cmds.setAttr(shader + ".base", 0.5)
        sg = cmds.sets(renderable=True, noSurfaceShader=True, empty=True)
        cmds.connectAttr(shader + ".outColor", sg + ".surfaceShader")
        cmds.sets(shape, edit=True, forceElement=sg)
        r = request()
        (color,) = r.slots.values()
        for got, want in zip(color, (0.5, 0.25, 0.125, 1.0)):
            self.assertAlmostEqual(got, want, places=5)

    def test_instances_are_separate_meshes(self):
        transform, _ = self.cube()
        cmds.instance(transform, name="box2")
        r = request()
        meshes = [i for i, n in r.names.items() if n == "boxShape"]
        self.assertEqual(len(meshes), 2)
        self.assertEqual(set(r.topologies), set(meshes))
        self.assertEqual(set(r.frames), set(meshes))


class PointMapFrames(unittest.TestCase):
    """While a mesh keeps its topology, frames after the first are read through
    the mesh's point map instead of being extracted again."""

    def setUp(self):
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        cmds.playbackOptions(minTime=1, maxTime=6)
        # Caps are 12-sided polygons; the bend makes the side quads non-planar.
        tube, self.maker = cmds.polyCylinder(name="tube", subdivisionsAxis=12, subdivisionsHeight=6, subdivisionsCaps=0,
                                 height=4)
        self.shape = cmds.listRelatives(tube, shapes=True, fullPath=True)[0]
        bend = cmds.nonLinear(tube, type="bend")[0]
        cmds.setKeyframe(bend, attribute="curvature", time=1, value=0)
        cmds.setKeyframe(bend, attribute="curvature", time=6, value=120)
        cmds.currentTime(1)

    def test_deformed_frames_match_a_full_extraction(self):
        r = request()
        m = r.id_of("tubeShape")
        held = r.topologies[m]["index_array"]  # the triangles UE holds
        mapped_before, _ = mesh_frame_counts()
        for f in range(2, 7):
            cmds.currentTime(f)
            r = request()
            self.assertEqual(r.types, [MESH_FRAME], f)
            frame = r.frames[m]
            if frame["flags"] & FRAME_HAS_INDICES:
                held = frame["index_array"]
            indices, positions, normals = extracted_arrays(self.shape)
            self.assertEqual(frame["positions"], positions, f)
            # Normals may be rebuilt from the faces by the same rule as Maya's.
            self.assertEqual(len(frame["normals"]), len(normals))
            worst = max(abs(a - b) for a, b in zip(frame["normals"], normals))
            self.assertLess(worst, 1e-4, f)
            # Quads may be split along the other diagonal than Maya picks
            # where both give (almost) the same surface.
            self.assertEqual(len(held), len(indices))
            area, normal = surface(held, positions)
            ref_area, ref_normal = surface(indices, positions)
            self.assertAlmostEqual(area, ref_area, delta=1e-4 * ref_area)
            for got, want in zip(normal, ref_normal):
                self.assertAlmostEqual(got, want, delta=1e-4 * ref_area)
        mapped_after, _ = mesh_frame_counts()
        self.assertEqual(mapped_after - mapped_before, 5)

    def assert_frames_match_extraction(self, m, frames):
        """Steps through `frames`; each request's frame equals a full extraction."""
        for f in frames:
            cmds.currentTime(f)
            r = request()
            self.assertEqual(r.types, [MESH_FRAME], f)
            frame = r.frames[m]
            indices, positions, normals = extracted_arrays(self.shape)
            self.assertEqual(frame["positions"], positions, f)
            self.assertEqual(len(frame["normals"]), len(normals))
            self.assertLess(max(abs(a - b) for a, b in zip(frame["normals"], normals)), 1e-5, f)
            if frame["flags"] & FRAME_HAS_INDICES:
                self.assertEqual(frame["index_array"], indices, f)

    def test_cached_playback_reads_with_the_layout(self):
        # Under cached playback the pose comes from the extractor alone, not
        # through the map, which would evaluate the mesh's history again.
        if "cache" not in (cmds.evaluator(query=True, name=True) or []):
            self.skipTest("no cache evaluator")
        was = cmds.evaluator(name="cache", query=True, enable=True)
        cmds.evaluator(name="cache", enable=True)
        try:
            m = request().id_of("tubeShape")
            mapped, extracted_before = mesh_frame_counts()
            layout = mesh_frames_from_layout()
            self.assert_frames_match_extraction(m, range(2, 7))
            self.assertEqual(mesh_frames_from_layout() - layout, 5)
            self.assertEqual(mesh_frame_counts(), (mapped, extracted_before))
            # An edit reads the mesh itself again.
            cmds.setAttr(self.maker + ".subdivisionsAxis", 10)
            r = request()
            self.assertIn(MESH_TOPOLOGY, r.types)
            self.assertEqual(mesh_frame_counts()[1], extracted_before + 1)
            self.assertEqual(r.frames[m]["positions"], extracted_arrays(self.shape)[1])
            self.assert_frames_match_extraction(m, [5, 4])
        finally:
            cmds.evaluator(name="cache", enable=was)

    def test_smooth_preview_frames_come_from_the_layout(self):
        # The smoothed result has no map to the cage's points; while only the
        # time changes it is extracted with the layout of the last read.
        cmds.setAttr(self.shape + ".displaySmoothMesh", 2)
        m = request().id_of("tubeShape")
        layout = mesh_frames_from_layout()
        self.assert_frames_match_extraction(m, range(2, 7))
        self.assertEqual(mesh_frames_from_layout() - layout, 5)

    def test_shading_changes_extract_again(self):
        r = request()
        m = r.id_of("tubeShape")
        cmds.currentTime(2)
        request()
        # A new shading group on some faces: new sections.
        shader = cmds.shadingNode("lambert", asShader=True)
        group = cmds.sets(renderable=True, noSurfaceShader=True, empty=True, name="redSG")
        cmds.connectAttr(shader + ".outColor", group + ".surfaceShader")
        cmds.sets(self.shape + ".f[0:5]", edit=True, forceElement=group)
        cmds.currentTime(3)
        r = request()
        self.assertIn(MESH_TOPOLOGY, r.types)
        self.assertEqual(sorted(s[2] for s in r.topologies[m]["sections"])[0], 6 * 6)  # 6 quads
        # Faces moved between groups that already exist.
        cmds.sets(self.shape + ".f[0:2]", edit=True, forceElement="initialShadingGroup")
        cmds.currentTime(4)
        r = request()
        self.assertIn(MESH_TOPOLOGY, r.types)
        self.assertEqual(sorted(s[2] for s in r.topologies[m]["sections"])[0], 3 * 6)
        # Back to frames through the map.
        mapped_before, _ = mesh_frame_counts()
        cmds.currentTime(5)
        self.assertEqual(request().types, [MESH_FRAME])
        self.assertEqual(mesh_frame_counts()[0], mapped_before + 1)

    def test_topology_change_extracts_again(self):
        r = request()
        m = r.id_of("tubeShape")
        cmds.currentTime(2)
        request()
        cmds.setAttr(self.maker + ".subdivisionsAxis", 10)
        cmds.currentTime(3)
        r = request()
        self.assertIn(MESH_TOPOLOGY, r.types)
        indices, positions, _ = extracted_arrays(self.shape)
        self.assertEqual(r.frames[m]["positions"], positions)


def wait_until(predicate, seconds):
    end = time.time() + seconds
    while time.time() < end:
        if predicate():
            return True
        time.sleep(0.05)
    return predicate()


class ThroughFakeUe(unittest.TestCase):
    def setUp(self):
        os.environ["LUV_IPC_SUFFIX"] = "MayaTest" + uuid.uuid4().hex[:8]
        cmds.file(new=True, force=True)
        cmds.loadPlugin(PLUGIN, quiet=True)
        self.ue = None

    def tearDown(self):
        cmds.liveUnrealViewport(disconnect=True)
        if self.ue and self.ue.poll() is None:
            self.ue.kill()
            self.ue.communicate()

    def start(self, *extra):
        self.ue = subprocess.Popen([FAKE_UE, "--suffix", os.environ["LUV_IPC_SUFFIX"]] + list(extra),
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(wait_until(lambda: cmds.liveUnrealViewport(connect=True) == "connected", 5.0))

    def finish(self):
        """Lets fake-ue take the last request, stops it, returns (stdout, stderr)."""
        through_file(debugSend=True)  # waits until the previous one was taken
        time.sleep(0.3)
        cmds.liveUnrealViewport(disconnect=True)
        self.ue.kill()
        return self.ue.communicate()

    def test_topology_request_brings_the_topology_back(self):
        _, shape = make_cube()
        self.start("--forget-topology-after", "1")
        first = through_file(debugSend=True)
        m = first.id_of("boxShape")
        self.assertIn(m, first.topologies)
        cmds.move(0.0, 1.0, 0.0, shape + ".vtx[2]", relative=True)
        dropped = through_file(debugSend=True)  # fake-ue forgot the topology: asks for it
        self.assertEqual(dropped.types, [MESH_FRAME])

        answer = None
        for _ in range(40):
            r = through_file(debugSend=True)
            if r.types:
                answer = r
                break
            time.sleep(0.05)
        self.assertIsNotNone(answer, "no request carried the topology")
        self.assertEqual(answer.types, [MESH_TOPOLOGY, MESH_FRAME])
        self.assertEqual(answer.topologies[m]["hash"], first.topologies[m]["hash"])

        out, err = self.finish()
        self.assertEqual(out.count("dropped: topology unknown"), 1, out)
        self.assertEqual(out.count("topology id %d " % m), 2, out)
        self.assertNotIn("bad", err)

    def test_ue_losing_the_scene_brings_a_full_sync(self):
        _, shape = make_cube()
        self.start("--lose-scene-after", "1")
        first = through_file(debugSend=True)
        self.assertTrue(first.full_sync)
        m = first.id_of("boxShape")
        cmds.move(0.0, 1.0, 0.0, shape + ".vtx[2]", relative=True)
        # UE lost the scene after the first request and asks for all of it:
        # the next request (or one soon after) carries everything again.
        answer = None
        for _ in range(40):
            r = through_file(debugSend=True)
            if r.full_sync:
                answer = r
                break
            time.sleep(0.05)
        self.assertIsNotNone(answer, "no full sync after UE lost the scene")
        self.assertIn(m, answer.topologies)

        out, err = self.finish()
        self.assertEqual(out.count("scene lost"), 1, out)
        self.assertEqual(out.count("full sync after the lost scene"), 1, out)
        self.assertNotIn("bad", err)

    def test_large_mesh_grows_the_request_region(self):
        plane = cmds.polyPlane(name="big", sx=547, sy=547, constructionHistory=False)[0]
        shape = cmds.listRelatives(plane, shapes=True, fullPath=True)[0]
        vertices = 548 * 548
        self.start()
        first = through_file(debugSend=True)
        m = first.id_of("bigShape")
        self.assertEqual(first.topologies[m]["vertices"], vertices)
        self.assertGreater(len(first.data), 1 << 20)  # larger than the first region
        cmds.move(0.0, 1.0, 0.0, shape + ".vtx[1000]", relative=True)
        second = through_file(debugSend=True)
        self.assertEqual(second.types, [MESH_FRAME])

        out, err = self.finish()
        self.assertIn("topology id %d  %d vertices" % (m, vertices), out)
        self.assertNotIn("dropped", out)
        self.assertNotIn("bad", err)
        self.assertNotIn("malformed", err)


if __name__ == "__main__":
    unittest.main()
