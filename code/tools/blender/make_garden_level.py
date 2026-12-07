# World 1, level 1: "Garden". A first, gentle cluster of planetoids that teaches running around a
# planet, launch pads and switching gravity. Builds assets_src/levels/garden.glb headless:
#   blender -b --factory-startup --python code/tools/blender/make_garden_level.py -- assets_src/levels/garden.glb
# See make_orbit_level.py for the authoring conventions (apo_* custom properties). Blender is Z up.
#
# Layout (Blender coordinates):
#   Meadow   R 14 at the origin: the start. Trees, a ring of shards around its equator, pads out.
#   Pond     R 8 ahead (+Y): lily pads, Core on its far side, pad home.
#   Orchard  a 14 m cube planetoid to the right (+X): crate steps, thorn bushes, Core on a crate stack.
#   Vine     a ring world behind-left: shards along the ring, Core and a health upgrade.
# Every satellite has a checkpoint where you land and a pad back to the Meadow.

import math
import sys

import bpy
from mathutils import Vector

out_path = sys.argv[sys.argv.index("--") + 1]

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
UP = Vector((0, 0, 1))


def material(name, rgb, checker=0.5):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    m.node_tree.nodes.get("Principled BSDF").inputs["Base Color"].default_value = (rgb[0], rgb[1], rgb[2], 1.0)
    m["apo_checker"] = checker
    return m


def finish(obj, name, mat, smooth=False, collide=True):
    obj.name = name
    obj.data.name = name
    obj.data.materials.append(mat)
    if smooth:
        for p in obj.data.polygons:
            p.use_smooth = True
    if not collide:
        obj["apo_collide"] = 0
    return obj


def empty(name, location, scale=(1, 1, 1), **props):
    e = bpy.data.objects.new(name, None)
    e.location = location
    e.scale = scale
    for k, v in props.items():
        e[k] = v
    scene.collection.objects.link(e)
    return e


def ent(name, kind, location, **props):
    return empty(name, tuple(location), apo_entity=kind, **props)


def surface(center, radius, lat, lon, height=0.0):
    """Point and normal on a sphere: lat/lon in degrees, lat 90 = Blender +Z."""
    la, lo = math.radians(lat), math.radians(lon)
    n = Vector((math.cos(la) * math.cos(lo), math.cos(la) * math.sin(lo), math.sin(la)))
    return Vector(center) + n * (radius + height), n


def orient(obj, n):
    obj.rotation_mode = "QUATERNION"
    obj.rotation_quaternion = UP.rotation_difference(n)


def planet(name, center, radius, mat, grav_radius, strength=25.0, segments=64):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=segments, ring_count=segments // 2, radius=radius, location=center)
    finish(bpy.context.object, name, mat, smooth=True)
    empty(name + "Gravity", center, apo_gravity="point", apo_radius=grav_radius, apo_strength=strength, apo_blend=4.0)


def tree(name, center, radius, lat, lon, height=4.0):
    base, n = surface(center, radius, lat, lon)
    bpy.ops.mesh.primitive_cylinder_add(vertices=12, radius=0.45, depth=height, location=base + n * (height / 2 - 0.2))
    trunk = finish(bpy.context.object, name + "Trunk", bark, smooth=True)
    orient(trunk, n)
    bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=2, radius=1.9, location=base + n * (height + 0.9))
    finish(bpy.context.object, name + "Leaves", leaves)


def flower(name, center, radius, lat, lon, mat):
    p, n = surface(center, radius, lat, lon, 0.25)
    bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=1, radius=0.3, location=p)
    finish(bpy.context.object, name, mat, collide=False)


def pad(name, center, radius, lat, lon, target, speed, lift):
    """A launch pad on a sphere, aimed at the target with `lift` times the surface normal added.
    The speed must beat the home planet's field: v^2 > 2 * strength * (field radius - planet radius),
    about 32 m/s for the Meadow (tuned in the first live session: weaker pads bounced the player
    straight back onto the pad)."""
    p, n = surface(center, radius, lat, lon, 0.05)
    to = (Vector(target) - p).normalized()
    launch = (to + n * lift).normalized()
    e = ent(name, "launchpad", p, apo_speed=round(speed, 1))
    orient(e, launch)
    bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=1.4, depth=0.3, location=p)
    orient(finish(bpy.context.object, name + "Disc", pad_mat), n)
    return p


# Palette: soft garden colours, kept placeholder-neutral (the art style is still open).
grass = material("Grass", (0.42, 0.72, 0.38), 0.5)
pond_mat = material("Pond", (0.30, 0.62, 0.70), 0.35)
soil = material("Soil", (0.62, 0.48, 0.32), 0.7)
vine_mat = material("Vine", (0.48, 0.66, 0.30), 0.6)
bark = material("Bark", (0.45, 0.32, 0.22), 0.3)
leaves = material("Leaves", (0.25, 0.55, 0.28), 0.3)
crate = material("Crate", (0.78, 0.64, 0.42), 0.4)
lily = material("Lily", (0.36, 0.70, 0.36), 0.2)
thorn = material("Thorn", (0.65, 0.18, 0.22), 0.2)
pad_mat = material("Pad", (0.30, 0.80, 1.00), 0.2)
petal_a = material("PetalA", (0.95, 0.85, 0.30), 0.0)
petal_b = material("PetalB", (0.90, 0.45, 0.65), 0.0)
boulder = material("Boulder", (0.47, 0.46, 0.43), 0.6)
stone = material("Stone", (0.33, 0.30, 0.27), 0.6)  # lighter grey glared at the spawn

MEADOW, MR = (0.0, 0.0, 0.0), 14.0
POND, PR = (0.0, 50.0, 10.0), 8.0
ORCHARD, OH = (50.0, 14.0, -8.0), 7.0  # cube half size
VINE, VR, VT = (-40.0, -34.0, 6.0), 12.0, 3.0  # ring centre, major radius, tube radius

# --- Meadow: the start --------------------------------------------------------------------------
planet("Meadow", MEADOW, MR, grass, grav_radius=34.0)
empty("Spawn", (0, 0, MR + 0.3), apo_spawn=1)  # unrotated, the player starts facing the Pond (checked in game)
ent("CheckpointMeadow", "checkpoint", surface(MEADOW, MR, 80, -90, 1.05)[0])
# A flat stone landing ring around the spawn so the first steps feel solid.
bpy.ops.mesh.primitive_cylinder_add(vertices=32, radius=2.4, depth=0.8, location=(0, 0, MR - 0.15))
finish(bpy.context.object, "StartStone", stone)
for i, (lat, lon) in enumerate([(55, 20), (40, 140), (25, 200), (60, 250), (10, 330), (-20, 100), (-35, 260), (-60, 30)]):
    tree(f"Tree{i}", MEADOW, MR, lat, lon, height=3.5 + (i % 3))
for i in range(18):
    lat, lon = (i * 37) % 140 - 70, i * 61
    flower(f"Flower{i}", MEADOW, MR, lat, lon, petal_a if i % 2 else petal_b)
for i, lat in enumerate((80, 70, 60)):  # a trail from the spawn to the Pond pad
    ent(f"ShardTrail{i}", "shard", surface(MEADOW, MR, lat, 90, 1.0)[0])
for i, x in enumerate((MR + 0.3, -MR - 0.3)):  # low logs across the equator lap, to hop mid-run
    bpy.ops.mesh.primitive_cube_add(size=1, location=(x, 0, 0))
    log = finish(bpy.context.object, f"HopLog{i}", bark)
    log.scale = (1.0, 0.9, 4.0)
for i, (lat, lon, r) in enumerate([(-45, 180, 1.3), (-50, 140, 1.0)]):  # a reward spot on the bare south side
    bpy.ops.mesh.primitive_uv_sphere_add(segments=24, ring_count=12, radius=r, location=surface(MEADOW, MR, lat, lon, 0.6)[0])
    finish(bpy.context.object, f"Boulder{i}", boulder, smooth=True)
for i, (lat, lon) in enumerate([(-45, 160), (-55, 160)]):
    ent(f"ShardSouth{i}", "shard", surface(MEADOW, MR, lat, lon, 1.0)[0])
for i in range(16):  # shards around the equator: the first lap teaches running around a planet
    ent(f"ShardMeadow{i}", "shard", surface(MEADOW, MR, 0, i * 22.5, 1.0)[0])

# --- Pond: ahead ----------------------------------------------------------------------------------
planet("Pond", POND, PR, pond_mat, grav_radius=20.0, strength=24.0)
pad("PadToPond", MEADOW, MR, 50, 90, POND, speed=44.0, lift=0.5)
for i, (lat, lon) in enumerate([(-40, -90), (-10, -60), (20, -120), (0, 180), (35, 150), (60, 30)]):
    p, n = surface(POND, PR, lat, lon, 0.05)
    bpy.ops.mesh.primitive_cylinder_add(vertices=20, radius=1.3 + 0.2 * (i % 2), depth=0.15, location=p)
    orient(finish(bpy.context.object, f"LilyPad{i}", lily), n)
ent("CheckpointPond", "checkpoint", surface(POND, PR, -30, -90, 1.05)[0])
ent("CorePond", "core", surface(POND, PR, 30, 90, 1.6)[0])  # the far side: walk around to find it
for i in range(6):
    ent(f"ShardPond{i}", "shard", surface(POND, PR, 0, -90 + i * 30, 1.0)[0])
pad("PadPondHome", POND, PR, -60, -90, MEADOW, speed=34.0, lift=0.8)

# --- Orchard: a cube planetoid to the right -------------------------------------------------------
bpy.ops.mesh.primitive_cube_add(size=OH * 2, location=ORCHARD)
finish(bpy.context.object, "Orchard", soil)
empty("OrchardGravity", ORCHARD, (OH, OH, OH), apo_gravity="box", apo_radius=14.0, apo_strength=26.0, apo_blend=4.0)
pad("PadToOrchard", MEADOW, MR, 10, 15, ORCHARD, speed=42.0, lift=0.5)
top = Vector(ORCHARD) + Vector((0, 0, OH))
for i, (dx, dy, h) in enumerate([(-3, -3, 1.0), (-0.5, -3, 2.0), (2, -3, 3.0), (2, -0.5, 4.0), (2, 2, 5.0)]):
    bpy.ops.mesh.primitive_cube_add(size=1, location=top + Vector((dx, dy, h / 2)))
    c = finish(bpy.context.object, f"CrateStep{i}", crate)
    c.scale = (2.0, 2.0, h)
ent("CoreOrchard", "core", top + Vector((2, 2, 6.6)))
ent("CheckpointOrchard", "checkpoint", top + Vector((-4.5, 4.5, 1.05)))
for i, (dx, dy) in enumerate([(0.5, 4.5), (-4.5, 0.5), (4.5, -4.5)]):
    p = top + Vector((dx, dy, 0.7))
    bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=1, radius=0.8, location=p)
    finish(bpy.context.object, f"ThornBush{i}", thorn, collide=False)
    ent(f"HazardThorn{i}", "hazard", p)
# Sides of the cube: shards down one face lead round to its underside.
for i in range(5):
    ent(f"ShardOrchard{i}", "shard", Vector(ORCHARD) + Vector((OH + 1.0, -4 + 2 * i, 4 - 2 * i)))
side = Vector(ORCHARD) + Vector((0, -OH - 0.05, 0))
e = ent("PadOrchardHome", "launchpad", side, apo_speed=34.0)
orient(e, ((Vector(MEADOW) - side).normalized() + Vector((0, -1, 0)) * 0.8).normalized())
bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=1.4, depth=0.3, location=side)
orient(finish(bpy.context.object, "PadOrchardHomeDisc", pad_mat), Vector((0, -1, 0)))
ent("CheckpointOrchardSide", "checkpoint", side + Vector((3, -1.05, 0)))

# --- Vine: a ring world behind-left ----------------------------------------------------------------
bpy.ops.mesh.primitive_torus_add(major_radius=VR, minor_radius=VT, major_segments=72, minor_segments=20, location=VINE)
finish(bpy.context.object, "Vine", vine_mat, smooth=True)
empty("VineGravity", VINE, apo_gravity="ring", apo_length=VR, apo_radius=VT + 9.0, apo_strength=26.0, apo_blend=3.0)
pad("PadToVine", MEADOW, MR, 15, 220, (VINE[0] + VR * 0.7, VINE[1] + VR * 0.7, VINE[2]), speed=40.0, lift=0.0)
for i in range(16):  # shards along the top of the ring: run the loop
    a = 2 * math.pi * i / 16
    ent(f"ShardVine{i}", "shard", (VINE[0] + VR * math.cos(a), VINE[1] + VR * math.sin(a), VINE[2] + VT + 1.0))
ent("CoreVine", "core", (VINE[0] - VR, VINE[1], VINE[2] - VT - 1.6))  # under the far side of the ring
ent("HealthUpVine", "healthup", (VINE[0], VINE[1] - VR, VINE[2] + VT + 1.2))
ent("CheckpointVine", "checkpoint", (VINE[0] + VR * 0.7, VINE[1] + VR * 0.7, VINE[2] + VT + 1.05))
ring_top = Vector((VINE[0] + VR * 0.7, VINE[1] - VR * 0.7, VINE[2] + VT + 0.05))
e = ent("PadVineHome", "launchpad", ring_top, apo_speed=30.0)  # 34 with more lift overshot the Meadow
orient(e, ((Vector(MEADOW) - ring_top).normalized() + UP * 0.3).normalized())
bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=1.4, depth=0.3, location=ring_top)
finish(bpy.context.object, "PadVineHomeDisc", pad_mat)

# --- Acorn: a hidden moon past the Orchard ----------------------------------------------------------
# The shard line down the Orchard's +X face leads round to its underside, where a pad launches
# to the Acorn, a small moon holding the hidden Core. A pad on the Acorn returns to the Orchard.
ACORN, AR = (80.0, 14.0, -30.0), 4.5
acorn_mat = material("Acorn", (0.72, 0.52, 0.30), 0.5)
planet("Acorn", ACORN, AR, acorn_mat, grav_radius=13.0, strength=22.0, segments=40)
under = Vector(ORCHARD) + Vector((3.0, 0, -OH - 0.05))
e = ent("PadToAcorn", "launchpad", under, apo_speed=30.0)
orient(e, (Vector(ACORN) - under).normalized())
bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=1.4, depth=0.3, location=under)
finish(bpy.context.object, "PadToAcornDisc", pad_mat)
ent("CheckpointOrchardUnder", "checkpoint", under + Vector((-4.0, 0, -1.05)))
for i in range(3):  # finish the shard line round the bottom edge to the pad
    ent(f"ShardOrchardUnder{i}", "shard", Vector(ORCHARD) + Vector((OH - 1.5 * i, 0, -OH - 1.0)))
ent("CoreAcorn", "core", surface(ACORN, AR, -60, 0, 1.6)[0])  # the hidden Core, on the moon's far side
ent("CheckpointAcorn", "checkpoint", surface(ACORN, AR, 40, 200, 1.05)[0])
for i, (lat, lon) in enumerate([(10, 90), (10, 270), (-20, 0)]):
    tree(f"AcornTree{i}", ACORN, AR, lat, lon, height=2.5)
p_home, n_home = surface(ACORN, AR, 30, 180, 0.05)
e = ent("PadAcornHome", "launchpad", p_home, apo_speed=30.0)
orient(e, n_home)
bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=1.4, depth=0.3, location=p_home)
orient(finish(bpy.context.object, "PadAcornHomeDisc", pad_mat), n_home)

# --- Leaf: a flat floating slab, walkable on both faces ---------------------------------------------
# Rounded-box gravity on a thin slab makes both faces "down": run off the edge and you curl round
# to the underside. Reached from the Pond; shards trace the rim.
LEAF, LH = (-36.0, 66.0, 18.0), (8.0, 5.0, 0.5)  # centre, half size
leaf_mat = material("Leaf", (0.40, 0.68, 0.30), 0.5)
bpy.ops.mesh.primitive_cube_add(size=2, location=LEAF)
leaf = finish(bpy.context.object, "Leaf", leaf_mat)
leaf.scale = LH
empty("LeafGravity", LEAF, LH, apo_gravity="box", apo_radius=7.0, apo_strength=24.0, apo_blend=3.0)
pad("PadPondLeaf", POND, PR, 11, 156, LEAF, speed=30.0, lift=0.6)
ent("CheckpointLeaf", "checkpoint", Vector(LEAF) + Vector((5.5, -2.5, LH[2] + 1.05)))
for i in range(8):  # rim shards, half on top and half underneath
    t = i / 8.0 * 2 * math.pi
    side = 1 if i % 2 == 0 else -1
    ent(f"ShardLeaf{i}", "shard", Vector(LEAF) + Vector((6.5 * math.cos(t), 3.8 * math.sin(t), side * (LH[2] + 1.0))))
ent("HazardLeafUnder", "hazard", Vector(LEAF) + Vector((0, 0, -LH[2] - 0.7)))
bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=1, radius=0.8, location=Vector(LEAF) + Vector((0, 0, -LH[2] - 0.7)))
finish(bpy.context.object, "ThornLeafUnder", thorn, collide=False)

# --- Gourd: a peanut-shaped planetoid ---------------------------------------------------------------
# Two overlapping spheres, each with its own point field: walking over the waist the "down" swings
# from one lobe to the other. A shard ring sits on the waist.
GOURD_A, GOURD_B, GR = (-53.0, 30.0, 4.0), (-43.0, 30.0, 4.0), 6.0
gourd_mat = material("Gourd", (0.85, 0.66, 0.30), 0.5)
for name, c in (("GourdWest", GOURD_A), ("GourdEast", GOURD_B)):
    planet(name, c, GR, gourd_mat, grav_radius=15.0, strength=24.0, segments=48)
waist = (Vector(GOURD_A) + Vector(GOURD_B)) / 2
wr = math.sqrt(GR * GR - ((Vector(GOURD_B) - Vector(GOURD_A)).length / 2) ** 2)
for i in range(8):
    t = i / 8.0 * 2 * math.pi
    ent(f"ShardGourd{i}", "shard", waist + Vector((0, (wr + 1.0) * math.cos(t), (wr + 1.0) * math.sin(t))))
# The pad to the Gourd is on the Leaf's underside: the Gourd lies below, so you have to curl
# round the rim to find it (a launch from the top face would leave the slab's field upward).
p_leaf_out = Vector(LEAF) + Vector((-5.0, -2.5, -LH[2] - 0.05))
e = ent("PadLeafGourd", "launchpad", p_leaf_out, apo_speed=30.0)
orient(e, -UP)
bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=1.4, depth=0.3, location=p_leaf_out)
finish(bpy.context.object, "PadLeafGourdDisc", pad_mat)
ent("CheckpointGourd", "checkpoint", surface(GOURD_A, GR, 60, 90, 1.05)[0])
pad("PadGourdHome", GOURD_B, GR, -4, -35, MEADOW, speed=30.0, lift=0.6)
for i, (c, lat, lon) in enumerate([(GOURD_A, 20, 180), (GOURD_A, -50, 120), (GOURD_B, 40, -60)]):
    tree(f"GourdTree{i}", c, GR, lat, lon, height=3.0)

# --- Enemies (M5): a few walkers patrol the planetoids, a flyer guards the Gourd's waist -----------
# Placed away from spawns, checkpoints and pads so a first visit is not an ambush.
ent("WalkerMeadow", "walker", surface(MEADOW, MR, -30, 300, 0.6)[0])
ent("WalkerPond", "walker", surface(POND, PR, 10, 30, 0.6)[0])
ent("WalkerOrchard", "walker", Vector(ORCHARD) + Vector((-3.0, -3.5, OH + 0.6)))
ent("WalkerVine", "walker", (VINE[0] - VR, VINE[1], VINE[2] + VT + 0.6))
ent("FlyerGourd", "flyer", waist + Vector((0, 0, wr + 4.0)))

# Speed-challenge goal gate (trials): on top of the Gourd's waist, facing along the peanut.
goal = ent("Goal", "goal", waist + Vector((0, 0, wr + 1.6)), apo_gold=75.0)
orient(goal, Vector((1, 0, 0)))

# Launch tuning from the game's own movement code (build/release/level_sim.exe <pak> tune <pad> <field>):
# each pad gets the robust launch (+/-2 m/s still lands) whose flight is closest to 2.2 s. Directions
# are in game coordinates (Y up). Re-run the tuner after moving a pad or a planet.
PAD_TUNING = {
    "PadToPond": (39.0, (0.000, 0.054, -0.999)),
    "PadPondHome": (25.0, (0.000, -0.504, 0.864)),
    "PadToOrchard": (40.0, (0.964, -0.017, -0.265)),
    "PadOrchardHome": (34.0, (-0.793, 0.127, 0.596)),
    "PadToVine": (43.0, (-0.759, 0.079, 0.647)),
    "PadVineHome": (33.0, (0.552, 0.317, -0.771)),
    "PadToAcorn": (43.0, (0.788, -0.616, 0.000)),
    "PadAcornHome": (18.0, (-0.810, 0.587, 0.000)),
    "PadPondLeaf": (36.0, (-0.895, 0.201, -0.398)),
    "PadLeafGourd": (37.0, (-0.183, -0.448, 0.875)),
    "PadGourdHome": (22.0, (0.818, -0.077, 0.570)),
}
for name, (speed, d) in PAD_TUNING.items():
    e = bpy.data.objects[name]
    e["apo_speed"] = speed
    e.rotation_mode = "QUATERNION"
    e.rotation_quaternion = UP.rotation_difference(Vector((d[0], -d[2], d[1])))

bpy.ops.export_scene.gltf(filepath=out_path, export_format="GLB", export_extras=True, export_yup=True, export_apply=True)
print("exported", out_path)
