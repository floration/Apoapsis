# The hub: "the Waystation" (handoff "Structure"). A small station planetoid circled by a tilted
# station ring, with a dome for each world (five round the upper half, the finale's at the south
# pole) and a movement playground round the spawn.
#   powershell -ExecutionPolicy Bypass -File code/tools/live/build_level.ps1 -Name waystation
#
# Each dome holds an empty with apo_warp = "<first level of that world>" and apo_cores = Cores
# needed to open it (handoff boss-door counts as placeholders). The game does not read these yet:
# they are for the warp entity the systems work will add.

import math
import os
import sys

import bpy

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from apo_level import Level, UP  # noqa: E402
from mathutils import Vector  # noqa: E402

L = Level(sys.argv[sys.argv.index("--") + 1])
hull = L.mat("Hull", (0.56, 0.59, 0.64), 0.7)
deck = L.mat("Deck", (0.40, 0.43, 0.48), 0.8)
ring_mat = L.mat("StationRing", (0.75, 0.78, 0.82), 0.5)
ramp_mat = L.mat("Ramp", (0.35, 0.65, 0.85), 0.5)
wall_mat = L.mat("WallRun", (0.85, 0.55, 0.30), 0.5)

WS, WR = (0.0, 0.0, 0.0), 14.0
L.sphere("Waystation", WS, WR, hull, grav_radius=34.0, strength=25.0)
L.spawn((0, -2.5, WR + 0.05), facing_deg=0)
L.ent("CheckpointHub", "checkpoint", (0, 2.5, WR + 1.05))
# Deck plate round the north pole.
bpy.ops.mesh.primitive_cylinder_add(vertices=48, radius=6.0, depth=0.8, location=(0, 0, WR - 0.2))
L.finish(bpy.context.object, "NorthDeck", deck)

# World domes: (warp target, Cores to open, colour).
WORLDS = [
    ("garden", 0, (0.40, 0.75, 0.40)),
    ("foundry", 8, (0.95, 0.55, 0.25)),
    ("icering", 18, (0.60, 0.85, 0.98)),
    ("gasmoons", 30, (0.70, 0.50, 0.90)),
    ("fleet", 42, (0.62, 0.62, 0.66)),
]
for i, (target, cores, rgb) in enumerate(WORLDS):
    lon = 90 + 72 * i
    base, n = L.surface(WS, WR, 28, lon, -0.1)
    # The doorway faces up the slope toward the north pole.
    to_pole = (Vector((0, 0, WR)) - base)
    door = (to_pole - n * to_pole.dot(n)).normalized()
    m = L.mat(f"Dome_{target}", rgb, 0.3)
    dome = L.dome(f"Dome_{target}", base, n, 4.2, m)
    local_door = dome.rotation_quaternion.inverted() @ door
    bpy.data.objects.remove(dome)
    L.dome(f"Dome_{target}", base, n, 4.2, m, door_dir=local_door)
    L.empty(f"Warp_{target}", base + n * 1.2, apo_warp=target, apo_cores=cores)
    L.ent(f"ShardDome{i}", "shard", base + n * 1.0 + door * 5.5)
# Finale dome at the south pole.
base, n = L.surface(WS, WR, -90, 0, -0.1)
fin = L.mat("Dome_finale", (0.98, 0.82, 0.35), 0.3)
L.dome("Dome_finale", base, n, 5.5, fin, door_dir=(1, 0, 0))
L.empty("Warp_finale", base + n * 1.2, apo_warp="finale", apo_cores=55)

# Movement playground round the north deck: a slide ramp, a wall-run wall, hop logs, and a
# bunny-hop shard lap round the 55th parallel.
p, n = L.surface(WS, WR, 70, 0, 0.6)
L.wall("SlideRamp", p, (1.6, 5.0, 0.3), ramp_mat, normal=n)
p, n = L.surface(WS, WR, 66, 180, 2.0)
L.wall("WallRunWall", p, (0.3, 6.0, 2.2), wall_mat, normal=n, yaw_deg=0)
for i, lon in enumerate((45, 135, 225, 315)):
    p, n = L.surface(WS, WR, 55, lon, 0.35)
    L.wall(f"HopLog{i}", p, (2.0, 0.35, 0.35), wall_mat, normal=n, yaw_deg=lon)
for i in range(18):
    L.ent(f"ShardLap{i}", "shard", L.surface(WS, WR, 55, i * 20 + 10, 1.0)[0])

# Station ring: tilted, with priority over the planet near the tube; a pad on the deck reaches it.
RING_AXIS = Vector((0.34, 0, 0.94)).normalized()
L.ring("StationRing", WS, 23.0, 2.0, ring_mat, strength=24.0, axis=RING_AXIS)
bpy.data.objects["StationRingGravity"]["apo_priority"] = 1
bpy.data.objects["StationRingGravity"]["apo_radius"] = 6.0
ring_point = Vector((0, 23.0, 0))  # on the ring (the ring tilts about Y, so this point is level)
L.pad("PadDeckRing", (0, 4.5, WR + 0.2), UP, [ring_point])
L.shard_ring("ShardRing", WS, 23.0 + 0, axis=RING_AXIS, count=1)  # placeholder removed below
bpy.data.objects.remove(bpy.data.objects["ShardRing0"])
a = RING_AXIS.orthogonal().normalized()
b = RING_AXIS.cross(a)
for i in range(16):
    t = 2 * math.pi * i / 16
    on = (a * math.cos(t) + b * math.sin(t)) * 23.0
    out = on.normalized()
    L.ent(f"ShardRing{i}", "shard", on + out * (2.0 + 1.0))
L.ent("CheckpointRing", "checkpoint", ring_point + Vector((0, 1, 0)) * 3.05)

L.export()
