# World 1, level 2: "Thicket". Teaches line gravity (log planetoids you run round and along),
# a hollow seed pod you climb inside, a moving platform over a gap, and a wall-jump chimney.
#   powershell -ExecutionPolicy Bypass -File code/tools/live/build_level.ps1 -Name garden2
#
# Layout (Blender coordinates, Z up):
#   Trunk     a fallen log along X (two pieces with a gap, one line field), the start. A slider
#             crosses the gap; a wall-jump chimney on the far piece holds a Core.
#   Seedpod   a hollow sphere ahead (+Y), open at the top: drop in and run round the inside wall
#             to the Core at the bottom.
#   Branch    a tilted log up and to the right; its far end cap holds the third Core.

import math
import os
import sys

import bpy

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from apo_level import Level  # noqa: E402
from mathutils import Vector  # noqa: E402

L = Level(sys.argv[sys.argv.index("--") + 1])
bark = L.mat("Bark", (0.50, 0.36, 0.24), 0.45)
moss = L.mat("Moss", (0.36, 0.58, 0.30), 0.5)
pod = L.mat("Pod", (0.80, 0.68, 0.42), 0.4)
twig = L.mat("Twig", (0.42, 0.30, 0.20), 0.3)
thorn = L.mat("Thorn", (0.65, 0.18, 0.22), 0.2)
stone = L.mat("Stone", (0.48, 0.47, 0.45), 0.6)
mover = L.mat("Mover", (0.90, 0.45, 0.35), 0.6)


def drop_field(name):
    bpy.data.objects.remove(bpy.data.objects[name])


# --- Trunk: the start ------------------------------------------------------------------------------
TR = 5.0
TRUNK_FIELD = (1.0, 0.0, 0.0)
L.log("TrunkA", (-12, 0, 0), TR, 24, bark, axis=(1, 0, 0))
L.log("TrunkB", (16, 0, 0), TR, 20, bark, axis=(1, 0, 0))
L.log("Twig", (3, 0, 0), TR - 1.2, 6.2, twig, axis=(1, 0, 0))  # the gap's floor, 1.2 m below the bark
for n in ("TrunkAGravity", "TrunkBGravity", "TwigGravity"):
    drop_field(n)  # one line field for the whole trunk instead
L.gravity("TrunkGravity", "line", TRUNK_FIELD, TR + 9.0, 26.0, 3.0, length=25.0).rotation_euler = (0, math.radians(90), 0)
L.slider("GapSlider", (3, 0, TR + 0.3), (1.6, 1.6, 0.25), mover, axis=(1, 0, 0), amplitude=3.0, period=4.0)
L.spawn((-20, 0, TR + 0.05), facing_deg=-90)  # faces +X along the log
L.ent("CheckpointTrunk", "checkpoint", (-15, 0, TR + 1.05))
L.shard_line("ShardTrunk", (-10, 0, TR + 1.0), (-1, 0, TR + 1.0), 5)
for i, x in enumerate((-22, -8, 10)):
    L.ent(f"ShardTrunkUnder{i}", "shard", (x, 0, -TR - 1.0))  # under the log: run round it
# Wall-jump chimney on TrunkB: two tall walls; the Core floats above the gap between them.
for i, y in enumerate((-1.9, 1.9)):
    L.wall(f"Chimney{i}", (20, y, TR + 4.0), (1.6, 0.35, 4.0), stone)
L.ent("CoreChimney", "core", (20, 0, TR + 9.0))
L.ent("ShardChimney", "shard", (20, 0, TR + 4.5))
for i, x in enumerate((9, 13)):  # thorns on the far piece's flank
    p = Vector((x, -TR * math.cos(math.radians(40)), TR * math.sin(math.radians(40)))) * 1.0
    L.rock(f"ThornTrunk{i}", p * ((TR + 0.5) / TR), 0.8, thorn).__setitem__("apo_collide", 0)
    L.ent(f"HazardTrunk{i}", "hazard", p * ((TR + 0.5) / TR))
L.ent("CheckpointTrunkB", "checkpoint", (24, 0, TR + 1.05))

# --- Seedpod: a hollow sphere ahead -------------------------------------------------------------
POD, PR = (0.0, 36.0, 8.0), 10.0
L.shell("Seedpod", POD, PR, pod, opening_deg=38.0)
L.pad("PadTrunkPod", (-6, TR, 0), (0, 1, 0), [POD])
L.ent("CheckpointPodRim", "checkpoint", Vector(POD) + Vector((0, -7.4, 7.4)) * ((PR + 1.05) / PR))
# Inside: a ring of shards round the inner wall and the Core at the bottom.
for i in range(10):
    t = 2 * math.pi * i / 10
    inner = Vector((math.cos(t), math.sin(t), -0.35)).normalized() * (PR - 1.4)
    L.ent(f"ShardPodInner{i}", "shard", Vector(POD) + inner)
L.ent("CorePod", "core", Vector(POD) + Vector((0, 0, -(PR - 0.3) + 1.6)))
for i, (lat, lon) in enumerate([(-10, 0), (-30, 120), (-20, 240)]):
    base, n = L.surface(POD, PR + 0.3, lat, lon)
    L.tree(f"PodTree{i}", base, n, height=3.5, bark=bark, leaves=moss)

# --- Branch: a tilted log up and right -------------------------------------------------------------
BR, BL = 3.0, 26.0
BRANCH = Vector((34.0, 34.0, 16.0))
BAXIS = Vector((0.35, 1.0, 0.55)).normalized()
L.log("Branch", BRANCH, BR, BL, moss, axis=BAXIS)
pod_out = Vector(POD) + (BRANCH - Vector(POD)).normalized() * PR
L.pad("PadPodBranch", pod_out, (BRANCH - Vector(POD)).normalized(), [BRANCH])
side = BAXIS.cross(Vector((0, 0, 1))).normalized()
up_side = side.cross(BAXIS).normalized()
if up_side.z < 0:
    up_side = -up_side
L.shard_line("ShardBranch", BRANCH - BAXIS * 9 + up_side * (BR + 1.0), BRANCH + BAXIS * 9 + up_side * (BR + 1.0), 6)
L.ent("CoreBranch", "core", BRANCH + BAXIS * (BL / 2 + 1.6))  # on the far end cap
L.ent("CheckpointBranch", "checkpoint", BRANCH - BAXIS * 6 + up_side * (BR + 1.05))
home = BRANCH - BAXIS * 10 - up_side * BR
L.pad("PadBranchHome", home, -up_side, [TRUNK_FIELD])

# --- Enemies ---------------------------------------------------------------------------------------
L.ent("WalkerTrunkB", "walker", (14, 0, TR + 0.6))
L.ent("WalkerTrunkUnder", "walker", (-14, 0, -TR - 0.6))
L.ent("FlyerPod", "flyer", Vector(POD) + Vector((0, 0, 2.0)))  # inside the pod, over the Core
L.ent("WalkerBranch", "walker", BRANCH + BAXIS * 4 + up_side * (BR + 0.6))

# Speed-challenge goal gate near the Branch's far end, facing along the log.
goal = L.ent("Goal", "goal", BRANCH + BAXIS * (BL / 2 - 3) + up_side * (BR + 1.6), apo_gold=40.0)
L.orient(goal, BAXIS)

L.export()
