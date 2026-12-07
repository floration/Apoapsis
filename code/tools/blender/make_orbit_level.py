# Builds the M4 test level "orbit" in Blender and exports it as assets_src/levels/orbit.glb.
# It doubles as an example of how levels are authored:
#   - meshes are level geometry (collision too, unless the object has apo_collide = 0);
#     the material's Base Color is the colour, the material property apo_checker the checker;
#   - empties with custom properties are gameplay data:
#       apo_spawn = 1                      the player start (faces the empty's +Y in Blender)
#       apo_gravity = "point" | "inverted" | "planar" | "line" | "ring" | "box" | "directional"
#         apo_radius, apo_strength, apo_priority, apo_blend, apo_length
#         the empty's scale is the half size of planar / directional / box fields
#
# Run headless (build.bat does not need it; the .glb is committed):
#   blender -b --factory-startup --python code/tools/blender/make_orbit_level.py -- assets_src/levels/orbit.glb
#
# Blender is Z-up; the game is Y-up. The glTF exporter converts: Blender (x, y, z) is game (x, z, -y).

import math
import sys

import bpy
from mathutils import Vector

out_path = sys.argv[sys.argv.index("--") + 1]

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene


def material(name, rgb, checker=0.6):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    bsdf = m.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = (rgb[0], rgb[1], rgb[2], 1.0)
    m["apo_checker"] = checker
    return m


def finish(obj, mat, smooth=False):
    obj.data.materials.append(mat)
    if smooth:
        for poly in obj.data.polygons:
            poly.use_smooth = True
    return obj


def empty(name, location, scale=(1, 1, 1), **props):
    e = bpy.data.objects.new(name, None)
    e.location = location
    e.scale = scale
    for k, v in props.items():
        e[k] = v
    scene.collection.objects.link(e)
    return e


grey = material("Platform", (0.36, 0.38, 0.42), 1.0)
green = material("Verdant", (0.35, 0.7, 0.4))
blue = material("Ember", (0.35, 0.55, 0.9))
orange = material("Block", (0.95, 0.6, 0.25), 0.8)
purple = material("Pillar", (0.6, 0.45, 0.9), 0.8)
pink = material("Ring", (0.85, 0.45, 0.7))
crate = material("Crate", (0.75, 0.62, 0.42), 0.4)

# Start platform with ordinary gravity (priority 1 beats the planets near it).
bpy.ops.mesh.primitive_cube_add(size=2, location=(0, 0, -0.5))
p = bpy.context.object
p.name = "StartPlatform"
p.scale = (6, 6, 0.5)
finish(p, grey)
empty("StartGravity", (0, 0, -5), (20, 12, 15), apo_gravity="planar", apo_strength=25.0, apo_priority=1, apo_blend=2.0)
empty("Spawn", (0, -4, 0.02), apo_spawn=1)

# Moving platforms: a cube (scaled 2 m cube) with apo_motion becomes a kinematic box.
#   apo_motion = "slide": apo_axis (Blender axes), apo_amplitude (m each way), apo_period (s)
#   apo_motion = "spin":  apo_axis, apo_rate (rad/s)
red = material("Mover", (0.9, 0.4, 0.4), 0.6)
bpy.ops.mesh.primitive_cube_add(size=2, location=(13, 0, -0.5))
d = bpy.context.object
d.name = "SpinDisc"
d.scale = (4, 4, 0.5)
d["apo_motion"] = "spin"
d["apo_axis"] = [0.0, 0.0, 1.0]
d["apo_rate"] = 0.6
finish(d, red)
bpy.ops.mesh.primitive_cube_add(size=2, location=(0, -9, 1.5))
sl = bpy.context.object
sl.name = "Slider"
sl.scale = (2, 2, 0.25)
sl["apo_motion"] = "slide"
sl["apo_axis"] = [1.0, 0.0, 0.0]
sl["apo_amplitude"] = 8.0
sl["apo_period"] = 6.0
finish(sl, red)
# Planet Verdant, ahead and below: run off the platform's far edge.
bpy.ops.mesh.primitive_uv_sphere_add(segments=64, ring_count=32, radius=9, location=(0, 34, -8))
finish(bpy.context.object, green, smooth=True).name = "Verdant"
empty("VerdantGravity", (0, 34, -8), apo_gravity="point", apo_radius=24.0, apo_strength=25.0, apo_blend=4.0)
# A few crates standing on Verdant (rotated to its surface).
for i, (lat, lon) in enumerate([(60, 0), (40, 70), (20, 150), (-10, 220), (50, 290)]):
    la, lo = math.radians(lat), math.radians(lon)
    n = (math.cos(la) * math.cos(lo), math.cos(la) * math.sin(lo), math.sin(la))
    r = 9 + 0.6
    bpy.ops.mesh.primitive_cube_add(size=1.2, location=(n[0] * r, 34 + n[1] * r, -8 + n[2] * r))
    c = bpy.context.object
    c.name = f"Crate{i}"
    c.rotation_mode = "QUATERNION"
    c.rotation_quaternion = Vector((0, 0, 1)).rotation_difference(Vector(n))
    finish(c, crate)

# Planet Ember: small, so it pulls harder.
bpy.ops.mesh.primitive_uv_sphere_add(segments=48, ring_count=24, radius=5, location=(24, 56, 4))
finish(bpy.context.object, blue, smooth=True).name = "Ember"
empty("EmberGravity", (24, 56, 4), apo_gravity="point", apo_radius=15.0, apo_strength=32.0, apo_blend=4.0)

# Cube planetoid with rounded-box gravity: every face is "down".
bpy.ops.mesh.primitive_cube_add(size=10, location=(-28, 60, -2))
finish(bpy.context.object, orange).name = "Block"
empty("BlockGravity", (-28, 60, -2), (5, 5, 5), apo_gravity="box", apo_radius=12.0, apo_strength=28.0, apo_blend=4.0)

# A pillar with line gravity toward its axis.
bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=1.5, depth=24, location=(26, 18, -4))
finish(bpy.context.object, purple, smooth=True).name = "Pillar"
empty("PillarGravity", (26, 18, -4), apo_gravity="line", apo_length=12.0, apo_radius=8.0, apo_strength=28.0, apo_blend=3.0)

# A ring world (torus around Blender's Z, which is the game's Y).
bpy.ops.mesh.primitive_torus_add(major_radius=12, minor_radius=3.6, major_segments=64, minor_segments=20, location=(-58, 100, 4))
finish(bpy.context.object, pink, smooth=True).name = "Ring"
empty("RingGravity", (-58, 100, 4), apo_gravity="ring", apo_length=12.0, apo_radius=13.0, apo_strength=28.0, apo_blend=3.0)

# Gameplay entities: empties with apo_entity = shard | core | checkpoint | hazard | launchpad | healthup
# (optional apo_radius; launch pads launch along the empty's local Z at apo_speed m/s).
def ent(name, kind, location, **props):
    return empty(name, location, apo_entity=kind, **props)


for i in range(12):  # a ring of shards around Verdant
    a = 2 * math.pi * i / 12
    ent(f"Shard{i}", "shard", (11 * math.cos(a), 34 + 11 * math.sin(a), -8))
ent("Checkpoint", "checkpoint", (0, 34, 1.05))
ent("CoreEmber", "core", (24, 56, 10.5))
# Speed challenge: a goal gate on Ember's far side (apo_gold = par seconds; the gate faces its local Z).
goal = ent("Goal", "goal", (24, 56 + 7.5, 4), apo_gold=35.0)
goal.rotation_euler = (math.radians(-90), 0, 0)
ent("HealthUp", "healthup", (28.5, 18, -4))
# Enemies: walkers patrol Verdant (they follow its gravity), a flyer guards Ember's Core.
ent("Walker1", "walker", (0, 34 - 9.6, -8))
ent("Walker2", "walker", (-6.8, 34, -8 + 6.8))
ent("Walker3", "walker", (-28, 60, 3.6))
ent("Flyer1", "flyer", (20, 52, 12))
ent("Hazard1", "hazard", (-28, 60, 3.8))
ent("Hazard2", "hazard", (-34.8, 60, -2))
# A launch pad on Verdant's flank, aimed between "up" and the direction of Ember.
pad_n = Vector((0.6, 0.6, 0.5)).normalized()
pad = Vector((0, 34, -8)) + pad_n * 9.05
to_ember = (Vector((24, 56, 4)) - pad).normalized()
launch = (to_ember + pad_n * 0.8).normalized()
lp = ent("LaunchPad", "launchpad", tuple(pad), apo_speed=26.0)
lp.rotation_mode = "QUATERNION"
lp.rotation_quaternion = Vector((0, 0, 1)).rotation_difference(launch)
bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=1.4, depth=0.3, location=tuple(pad))
pad_mesh = bpy.context.object
pad_mesh.name = "LaunchPadDisc"
pad_mesh.rotation_mode = "QUATERNION"
pad_mesh.rotation_quaternion = Vector((0, 0, 1)).rotation_difference(pad_n)
finish(pad_mesh, material("Pad", (0.3, 0.8, 1.0), 0.2))

bpy.ops.export_scene.gltf(filepath=out_path, export_format="GLB", export_extras=True, export_yup=True, export_apply=True)
print("exported", out_path)
