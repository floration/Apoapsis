# Builds the boss test level: six arenas in a row, one per boss (handoff "Bosses"), exported to
# assets_src/levels/bosses.glb. In the game, keys 1-6 warp to each arena on this map.
#
# Boss empties: apo_entity = "boss", apo_boss = strider | burrower | lantern | inverter | admiral | heart,
# apo_radius = the arena size each boss needs:
#   strider   on a planetoid's surface (it walks); apo_radius unused
#   burrower  at the hollow planet's centre; apo_radius = outer surface radius (shell 1 m thick)
#   lantern   at the ring's centre, Z along the ring axis; apo_radius = ring radius (tube = 0.3 x)
#   inverter  between two planetoids on its Z axis; apo_radius = distance to each planet centre
#   admiral   on top of a moving hull (it rides the nearest one)
#   heart     at the core planet's centre; apo_radius = planet radius
#
#   blender -b --factory-startup --python code/tools/blender/make_boss_arenas.py -- assets_src/levels/bosses.glb

import math
import sys

import bmesh
import bpy
from mathutils import Vector

out_path = sys.argv[sys.argv.index("--") + 1]
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene


def material(name, rgb, checker=0.6):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    m.node_tree.nodes.get("Principled BSDF").inputs["Base Color"].default_value = (rgb[0], rgb[1], rgb[2], 1.0)
    m["apo_checker"] = checker
    return m


def finish(obj, mat, smooth=True):
    obj.data.materials.append(mat)
    for p in obj.data.polygons:
        p.use_smooth = smooth
    return obj


def empty(name, location, scale=(1, 1, 1), **props):
    e = bpy.data.objects.new(name, None)
    e.location = location
    e.scale = scale
    for k, v in props.items():
        e[k] = v
    scene.collection.objects.link(e)
    return e


def sphere(name, center, radius, mat, segments=64, rings=32):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=segments, ring_count=rings, radius=radius, location=center)
    o = bpy.context.object
    o.name = name
    return finish(o, mat)


def point_gravity(name, center, radius, strength=25.0, priority=0):
    return empty(name, center, apo_gravity="point", apo_radius=radius, apo_strength=strength, apo_priority=priority, apo_blend=4.0)


rock = material("Rock", (0.5, 0.45, 0.4))
sand = material("Sand", (0.8, 0.7, 0.45))
ice = material("Ice", (0.65, 0.85, 1.0))
metal = material("Hull", (0.45, 0.5, 0.6), 0.8)
core = material("Core", (0.5, 0.25, 0.4))
pad = material("Pad", (0.3, 0.8, 1.0), 0.2)

# 1. Strider: a small planetoid. The player starts on top; the Strider stands on its flank.
c1 = Vector((0, 0, 0))
sphere("Dustball", c1, 14, sand)
point_gravity("DustballGravity", c1, 34)
empty("Spawn", c1 + Vector((0, 0, 14.05)), apo_spawn=1)
empty("Arena1", c1 + Vector((0, 0, 14.05)), apo_entity="checkpoint")
d = Vector((0, 1, 0.35)).normalized()
empty("Strider", c1 + d * 16.0, apo_entity="boss", apo_boss="strider")

# 2. Burrower: a hollow planet (outer surface 16, inner 15) with a hole at the top to get in.
c2 = Vector((250, 0, 0))
for name, r, flip in (("HollowOuter", 16.0, False), ("HollowInner", 15.0, True)):
    o = sphere(name, c2, r, rock)
    bm = bmesh.new()
    bm.from_mesh(o.data)
    doomed = [f for f in bm.faces if f.calc_center_median().z > r * math.cos(math.radians(14))]
    bmesh.ops.delete(bm, geom=doomed, context="FACES")
    if flip:
        bmesh.ops.reverse_faces(bm, faces=bm.faces[:])
    bm.to_mesh(o.data)
    bm.free()
point_gravity("HollowOutside", c2, 40)
empty("HollowInside", c2, apo_gravity="inverted", apo_radius=15.5, apo_strength=25.0, apo_priority=1, apo_blend=0.5)
empty("Arena2", c2 + Vector((0, -6, 15.4)), apo_entity="checkpoint")
empty("Burrower", c2, apo_entity="boss", apo_boss="burrower", apo_radius=16.0)

# 3. Lantern: a ring world (major radius 14, tube 4.2).
c3 = Vector((500, 0, 0))
bpy.ops.mesh.primitive_torus_add(major_radius=14, minor_radius=4.2, major_segments=96, minor_segments=24, location=c3)
finish(bpy.context.object, ice).name = "IceRing"
empty("RingGravity", c3, apo_gravity="ring", apo_length=14.0, apo_radius=15.0, apo_strength=25.0, apo_blend=3.0)
empty("Arena3", c3 + Vector((-14, 0, 4.25)), apo_entity="checkpoint")
empty("Lantern", c3, apo_entity="boss", apo_boss="lantern", apo_radius=14.0)

# 4. Inverter: two planetoids 32 m apart; the ship flips which one is down.
c4 = Vector((750, 0, 0))
for name, z in (("Upper", 16.0), ("Lower", -16.0)):
    sphere(name, c4 + Vector((0, 0, z)), 8, rock)
    point_gravity(name + "Gravity", c4 + Vector((0, 0, z)), 15)
empty("Arena4", c4 + Vector((0, 0, -16 + 8.05)), apo_entity="checkpoint")
empty("Inverter", c4, apo_entity="boss", apo_boss="inverter", apo_radius=16.0)

# 5. Admiral: three hulls sliding past each other over the void, a launch platform to start.
c5 = Vector((1000, 0, 0))
empty("FleetGravity", c5, (70, 70, 40), apo_gravity="planar", apo_strength=25.0)
bpy.ops.mesh.primitive_cube_add(size=2, location=c5 + Vector((0, -22, 0)))
start = bpy.context.object
start.name = "FleetDock"
start.scale = (5, 5, 0.5)
finish(start, metal, smooth=False)
empty("Arena5", c5 + Vector((0, -22, 0.55)), apo_entity="checkpoint")
for i, (y, period) in enumerate(((-10, 7.0), (0, 9.0), (10, 6.0))):
    bpy.ops.mesh.primitive_cube_add(size=2, location=c5 + Vector((0, y, 0)))
    h = bpy.context.object
    h.name = f"Hull{i}"
    h.scale = (7, 3, 0.6)
    h["apo_motion"] = "slide"
    h["apo_axis"] = [1.0, 0.0, 0.0]
    h["apo_amplitude"] = 6.0
    h["apo_period"] = period
    finish(h, metal, smooth=False)
empty("Admiral", c5 + Vector((0, 10, 0.6)), apo_entity="boss", apo_boss="admiral")

# 6. Heart: the finale core planet.
c6 = Vector((1250, 0, 0))
sphere("CorePlanet", c6, 12, core)
point_gravity("CoreGravity", c6, 40)
empty("Arena6", c6 + Vector((0, -12.05, 0)), (1, 1, 1), apo_entity="checkpoint")
empty("Heart", c6, apo_entity="boss", apo_boss="heart", apo_radius=12.0)

bpy.ops.export_scene.gltf(filepath=out_path, export_format="GLB", export_extras=True, export_yup=True, export_apply=True)
print("exported", out_path)
