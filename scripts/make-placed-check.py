#!/usr/bin/env python3
"""Generates levels/PlacedCheck.alvl, the picture test of placement lists, and
what it places: a small tree with three detail levels and a list of where trees,
stones and posts stand.

    python3 scripts/make-placed-check.py
    python3 scripts/make-placed-check.py --entities assets/levels/PlacedEntities.alvl

The second form writes only a level with every copy as an entity of its own, in
the same place and with the same model. The two must look the same but for the
copies far off, which are flat pictures in the first; draw both with
--capture-image to compare them. Everything is the same on every run.
"""

import argparse
import base64
import json
import math
import pathlib
import random
import struct
import uuid

ASSETS = pathlib.Path(__file__).resolve().parent.parent / "assets"
TREE = ASSETS / "meshes" / "placed_check_tree.gltf"
LIST = ASSETS / "placements" / "placed_check.aplc"
LEVEL = ASSETS / "levels" / "PlacedCheck.alvl"

BARK = {"guid": "47468be6-0ab9-4642-83f0-42a55ec5c042", "path": "materials/fog_rock.amat"}
LEAVES = {"guid": "0b859acb-82dd-43f6-8d19-8ad2e30beeab", "path": "materials/grass_cutout.amat"}
GRASS = {"guid": "911c776f-cfb3-4d45-969e-c35456627e19", "path": "materials/fog_grass.amat"}
CUBE = {"guid": "00000000-0000-0000-0000-000000000001", "path": "prim://cube"}

SEED = 725
TREES = 260
STONES = 60
POSTS = 20
# Where the list's entity stands. Away from the origin, so a copy placed from the
# world's origin instead of its list's shows.
LIST_POSITION = (4.0, 0.0, -6.0)
# Copies the level starts without.
HIDDEN = [1, 4, 262]

TRUNK_RADIUS = 0.18
TRUNK_HEIGHT = 4.0
CROWN_RADIUS = 1.9
CROWN_HEIGHT = 4.6
# Trunk sides and leaf cards at each detail level, and how wide a card is.
LEVELS = [(8, 70, 0.9), (5, 24, 1.4), (4, 8, 2.4)]

# glTF's codes for the data the buffers hold.
FLOAT = 5126
UNSIGNED_SHORT = 5123
ARRAY_BUFFER = 34962
ELEMENT_ARRAY_BUFFER = 34963


def asset_id(path):
    """The id of the generated file at @p path: the same on every machine."""
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "https://github.com/DaFrancc/Assisi/" + path))


def reference(path):
    name = path.relative_to(ASSETS).as_posix()
    return {"guid": asset_id(name), "path": name}


def trunk(sides):
    """A tapering tube's vertices and triangles."""
    points, triangles = [], []
    for ring, (height, radius) in enumerate(((0.0, TRUNK_RADIUS), (TRUNK_HEIGHT, TRUNK_RADIUS * 0.5))):
        for side in range(sides + 1):
            turn = 2.0 * math.pi * side / sides
            out = (math.cos(turn), 0.0, math.sin(turn))
            points.append(((out[0] * radius, height, out[2] * radius), out, (side / sides, float(ring))))
    for side in range(sides):
        low, high = side, side + sides + 1
        triangles += [low, high, high + 1, low, high + 1, low + 1]
    return points, triangles


def crown(cards, width, dice):
    """Upright cards scattered through a ball, shaded as the ball is."""
    points, triangles = [], []
    for _ in range(cards):
        turn, tilt = dice.uniform(0.0, 2.0 * math.pi), dice.uniform(-1.0, 1.0)
        reach = CROWN_RADIUS * dice.uniform(0.35, 1.0)
        flat = math.sqrt(1.0 - tilt * tilt)
        centre = (reach * flat * math.cos(turn), CROWN_HEIGHT + reach * tilt, reach * flat * math.sin(turn))
        facing = dice.uniform(0.0, 2.0 * math.pi)
        across = (math.cos(facing), 0.0, math.sin(facing))
        first = len(points)
        for u, v in ((0.0, 1.0), (1.0, 1.0), (1.0, 0.0), (0.0, 0.0)):
            position = (centre[0] + across[0] * (u - 0.5) * width, centre[1] + (0.5 - v) * width,
                        centre[2] + across[2] * (u - 0.5) * width)
            away = (position[0], position[1] - CROWN_HEIGHT, position[2])
            length = math.sqrt(sum(part * part for part in away)) or 1.0
            points.append((position, tuple(part / length for part in away), (u, v)))
        triangles += [first, first + 1, first + 2, first, first + 2, first + 3]
    return points, triangles


class GltfWriter:
    """Collects primitives into one buffer."""

    def __init__(self):
        self.blob, self.views, self.accessors = b"", [], []

    def _add(self, data, target, accessor):
        self.views.append({"buffer": 0, "byteOffset": len(self.blob), "byteLength": len(data), "target": target})
        self.accessors.append({"bufferView": len(self.views) - 1, **accessor})
        self.blob += data + b"\0" * (-len(data) % 4)
        return len(self.accessors) - 1

    def primitive(self, points, triangles, material):
        positions = [position for position, _, _ in points]
        count = len(points)
        attributes = {
            "POSITION": self._add(b"".join(struct.pack("<3f", *p) for p in positions), ARRAY_BUFFER,
                                  {"componentType": FLOAT, "count": count, "type": "VEC3",
                                   "min": [min(p[axis] for p in positions) for axis in range(3)],
                                   "max": [max(p[axis] for p in positions) for axis in range(3)]}),
            "NORMAL": self._add(b"".join(struct.pack("<3f", *n) for _, n, _ in points), ARRAY_BUFFER,
                                {"componentType": FLOAT, "count": count, "type": "VEC3"}),
            "TEXCOORD_0": self._add(b"".join(struct.pack("<2f", *t) for _, _, t in points), ARRAY_BUFFER,
                                    {"componentType": FLOAT, "count": count, "type": "VEC2"})}
        indices = self._add(b"".join(struct.pack("<H", i) for i in triangles), ELEMENT_ARRAY_BUFFER,
                            {"componentType": UNSIGNED_SHORT, "count": len(triangles), "type": "SCALAR"})
        return {"attributes": attributes, "indices": indices, "material": material}


def tree():
    dice = random.Random(SEED)
    writer, meshes = GltfWriter(), []
    for level, (sides, cards, width) in enumerate(LEVELS):
        meshes.append({"name": f"Tree_LOD{level}",
                       "primitives": [writer.primitive(*trunk(sides), 0),
                                      writer.primitive(*crown(cards, width, dice), 1)]})
    data = "data:application/octet-stream;base64," + base64.b64encode(writer.blob).decode()
    return {"asset": {"version": "2.0", "generator": "assisi-make-placed-check"},
            "scene": 0,
            "scenes": [{"nodes": list(range(len(meshes)))}],
            "nodes": [{"mesh": index, "name": mesh["name"]} for index, mesh in enumerate(meshes)],
            "materials": [{"name": "Bark"}, {"name": "Leaves", "alphaMode": "MASK", "doubleSided": True}],
            "meshes": meshes,
            "buffers": [{"byteLength": len(writer.blob), "uri": data}],
            "bufferViews": writer.views,
            "accessors": writer.accessors}


def placements():
    """Every copy as (kind, x, y, z, yaw, scale), measured from the list's entity."""
    dice = random.Random(SEED + 1)
    rows = []
    for kind, count, sizes, lift in (("tree", TREES, (0.7, 1.4), 0.0), ("stone", STONES, (0.4, 1.6), 0.2),
                                     ("post", POSTS, (0.3, 0.5), 0.5)):
        for _ in range(count):
            # Denser near the camera, out to 200 m, in a wedge in front of it.
            distance = 6.0 + 194.0 * dice.random() ** 1.6
            turn = dice.uniform(-0.6, 0.6)
            scale = dice.uniform(*sizes)
            rows.append((kind, round(distance * math.sin(turn), 3), round(lift * scale, 3),
                         round(-distance * math.cos(turn), 3), round(dice.uniform(0.0, 2.0 * math.pi), 4),
                         round(scale, 3)))
    return rows


def transform(position, yaw=0.0, scale=1.0, pitch=0.0):
    """Turned by @p yaw about y, then by @p pitch about its own x."""
    y, p = yaw / 2.0, pitch / 2.0
    return {"position": list(position),
            "rotation": [math.cos(y) * math.cos(p), math.cos(y) * math.sin(p), math.sin(y) * math.cos(p),
                         -math.sin(y) * math.sin(p)],
            "scale": [scale] * 3 if isinstance(scale, float) else list(scale)}


def around():
    """What the level holds besides the copies."""
    return [
        {"name": "Camera", "components": {
            "Camera": {"farZ": 400.0, "fovDegrees": 60.0, "isActive": True, "nearZ": 0.1},
            "Transform": transform((0.0, 5.0, 8.0), pitch=-0.12)}},
        {"name": "Sun", "components": {
            "DirectionalLight": {"color": [1.0, 0.95, 0.86], "direction": [0.7, -0.6, -0.35], "intensity": 3.0},
            "Skybox": {"preset": 0}}},
        {"name": "Lamp", "components": {
            "SpotLight": {"color": [1.0, 0.5, 0.2], "direction": [0.1, -1.0, -0.3], "innerAngle": 35.0,
                          "intensity": 900.0, "outerAngle": 45.0, "radius": 40.0},
            "Transform": transform((3.0, 14.0, -12.0))}},
        {"name": "Ground", "components": {
            "MeshRenderer": {"materialOverrides": [GRASS], "mesh": CUBE},
            "Transform": transform((0.0, -0.5, -150.0), scale=(500.0, 1.0, 500.0))}}]


def models():
    """Each kind's mesh, and whether it casts a shadow."""
    return {"tree": (reference(TREE), True), "stone": (CUBE, True), "post": (CUBE, False)}


def placed_model(kind, mesh, casts_shadows):
    return {"kind": kind, "mesh": mesh, "options": (["CastsShadows"] if casts_shadows else []) + ["Impostor"]}


def placed_level():
    placed = {"list": reference(LIST), "models": [placed_model(kind, *model) for kind, model in models().items()],
              "hidden": HIDDEN}
    # Turned and scaled, which must change nothing.
    copies = {"name": "Copies", "components": {"PlacedMeshes": placed,
                                               "Transform": transform(LIST_POSITION, yaw=1.0, scale=3.0)}}
    return {"entities": around() + [copies], "version": 2}


def entity_level():
    entities = around()
    for number, (kind, x, y, z, yaw, scale) in enumerate(placements()):
        if number in HIDDEN:
            continue
        mesh, casts_shadows = models()[kind]
        position = (LIST_POSITION[0] + x, LIST_POSITION[1] + y, LIST_POSITION[2] + z)
        entities.append({"name": f"{kind} {number}", "components": {
            "MeshRenderer": {"mesh": mesh, "castsShadows": casts_shadows},
            "Transform": transform(position, yaw=yaw, scale=scale)}})
    return {"entities": entities, "version": 2}


def write(path, text, sidecar=None):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")
    beside = path.with_name(path.name + ".aast")
    if sidecar is not None and not beside.exists():
        name = path.relative_to(ASSETS).as_posix()
        beside.write_text(json.dumps({"guid": asset_id(name), **sidecar, "type": "AssetSidecar", "version": 1}, indent=2)
                          + "\n", encoding="utf-8", newline="\n")
    print("wrote", path)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--entities", type=pathlib.Path, help="write only the level of entities, here")
    arguments = parser.parse_args()
    if arguments.entities is not None:
        write(arguments.entities, json.dumps(entity_level(), indent=1) + "\n")
        return
    write(TREE, json.dumps(tree(), separators=(",", ":")) + "\n",
          {"subAssets": [{"slot": 0, "material": BARK["guid"]}, {"slot": 1, "material": LEAVES["guid"]}],
           "uses": [{"kind": "mesh"}]})
    rows = ["kind,x,y,z,yaw_rad,scale"] + [",".join(str(value) for value in row) for row in placements()]
    write(LIST, "\n".join(rows) + "\n", {"uses": [{"kind": "placement list"}]})
    write(LEVEL, json.dumps(placed_level(), indent=2) + "\n", {"uses": [{"kind": "scene"}]})


if __name__ == "__main__":
    main()
