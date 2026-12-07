# World 1, level 4: "Canopy". The world's last level: a chain of stepping-stone moons from a
# landing block up to the Crown, a big planetoid crowded with enemies and circled by the Halo,
# a thin ring world (the boss arena once bosses exist: the handoff's World 1 boss is a walker
# on a small planetoid).
#   powershell -ExecutionPolicy Bypass -File code/tools/live/build_level.ps1 -Name garden4
#
# Cores: under the second stepping stone, on the stump at the Crown's summit, and under the Halo.

import math
import os
import sys

import bpy

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from apo_level import Level  # noqa: E402
from mathutils import Vector  # noqa: E402

L = Level(sys.argv[sys.argv.index("--") + 1])
stone = L.mat("Stone", (0.55, 0.55, 0.52), 0.7)
moss = L.mat("Moss", (0.33, 0.60, 0.32), 0.5)
crown_mat = L.mat("Crown", (0.30, 0.52, 0.30), 0.5)
halo_mat = L.mat("Halo", (0.95, 0.85, 0.50), 0.4)
bark = L.mat("Bark", (0.45, 0.32, 0.22), 0.35)

# Landing block, the start.
LANDING, LHALF = (0.0, 0.0, 0.0), (6.0, 6.0, 2.0)
L.box("Landing", LANDING, LHALF, stone, grav_radius=10.0)
L.spawn((0, -3, LHALF[2] + 0.05), facing_deg=0)
L.ent("CheckpointLanding", "checkpoint", (3, -3, LHALF[2] + 1.05))

# Stepping stones.
STONES = [Vector((0, 26, 6)), Vector((14, 46, 12)), Vector((-6, 66, 16))]
SR = 4.0
for i, c in enumerate(STONES):
    L.sphere(f"Stone{i}", c, SR, moss, grav_radius=12.0, strength=24.0, segments=40)
    L.shard_ring(f"ShardStone{i}_", c, SR + 1.0, axis=(0, 0, 1), count=6)
L.ent("CoreStone", "core", STONES[1] - Vector((0, 0, SR + 1.6)))  # underneath the second stone
L.ent("CheckpointStone1", "checkpoint", STONES[1] + Vector((0, 0, SR + 1.05)))
L.pad(f"PadLandingStone", (0, LHALF[1], 0), (0, 1, 0), [STONES[0]])
for i in range(len(STONES) - 1):
    L.pad_on_sphere(f"PadStone{i}", STONES[i], SR, STONES[i + 1], [STONES[i + 1]], lift_deg=25)

# The Crown and its Halo.
CROWN, CR = Vector((0, 96, 10)), 12.0
L.sphere("Crown", CROWN, CR, crown_mat, grav_radius=24.0, strength=25.0)
L.pad_on_sphere("PadStoneCrown", STONES[-1], SR, CROWN, [CROWN], lift_deg=25)
L.ent("CheckpointCrown", "checkpoint", L.surface(CROWN, CR, 30, -100, 1.05)[0])
for i, (lat, lon) in enumerate([(50, 0), (40, 90), (60, 180), (45, 270), (10, 45), (-20, 135), (-40, 225), (0, 315)]):
    base, n = L.surface(CROWN, CR, lat, lon)
    L.tree(f"CrownTree{i}", base, n, height=4.0 + (i % 3), bark=bark)
for i, (lat, lon) in enumerate([(20, 20), (30, 160), (-10, 250), (-50, 60)]):
    L.ent(f"WalkerCrown{i}", "walker", L.surface(CROWN, CR, lat, lon, 0.6)[0])
for i, lon in enumerate((80, 260)):
    L.ent(f"FlyerCrown{i}", "flyer", L.surface(CROWN, CR, 35, lon, 5.0)[0])
# Summit stump with a Core on top.
L.wall("Stump", CROWN + Vector((0, 0, CR + 2.6)), (1.8, 1.8, 3.0), bark)
for i, (dx, dy) in enumerate([(2.6, 0), (2.6, 2.6), (0, 2.6), (-2.6, 2.6)]):  # steps 1.2 m apart up to the top
    h = 0.6 * (i + 1)
    L.wall(f"StumpStep{i}", CROWN + Vector((dx, dy, CR - 0.4 + h)), (1.2, 1.2, h), bark)
L.ent("CoreSummit", "core", CROWN + Vector((0, 0, CR + 7.2)))
# Halo: a thin ring world round the Crown's equator; its field outranks the Crown's near the tube,
# so the Crown's equator hands you over to it (there is no pad: the level ends on the Crown).
HALO_R, HALO_T = 16.0, 1.8  # 2.2 m above the Crown's surface: walk to the equator and the Halo catches you
L.ring("Halo", CROWN, HALO_R, HALO_T, halo_mat, strength=24.0)
bpy.data.objects["HaloGravity"]["apo_priority"] = 1
bpy.data.objects["HaloGravity"]["apo_radius"] = HALO_T + 3.0
L.shard_ring("ShardHalo", CROWN + Vector((0, 0, HALO_T + 1.0)), HALO_R, axis=(0, 0, 1), count=12)
L.ent("CoreHalo", "core", CROWN + Vector((-HALO_R, 0, -HALO_T - 1.6)))

# Speed-challenge goal gate on the Crown's upper slope, by the summit stump.
goal = L.ent("Goal", "goal", L.surface(CROWN, CR, 70, -90, 1.6)[0], apo_gold=45.0)
L.orient(goal, Vector((1, 0, 0)))

# Blast Launcher (World 1's powerup): rocket-jump up the summit stump, and the World 1 boss next.
L.ent("PowerBlastCrown", "powerup", L.surface(CROWN, CR, 35, -60, 1.2)[0], apo_power="blast")

L.export()
