# World 1, level 3: "Bloom". A flower-shaped cluster: a round Heart with six flat petals (slabs
# walkable on both faces, so you can run off a petal's tip and curl round to its underside), a
# stem log hanging below (line gravity), and a small Pollen moon above.
#   powershell -ExecutionPolicy Bypass -File code/tools/live/build_level.ps1 -Name garden3
#
# Cores: under the tip of the east petal (run off the edge), on the stem's bottom end cap, and
# on the far side of the Pollen moon.

import math
import os
import sys

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from apo_level import Level  # noqa: E402
from mathutils import Vector  # noqa: E402

L = Level(sys.argv[sys.argv.index("--") + 1])
heart_mat = L.mat("Heart", (0.95, 0.80, 0.30), 0.4)
petal_a = L.mat("PetalA", (0.92, 0.55, 0.70), 0.35)
petal_b = L.mat("PetalB", (0.85, 0.45, 0.62), 0.35)
stem_mat = L.mat("Stem", (0.35, 0.62, 0.32), 0.5)
pollen_mat = L.mat("Pollen", (0.98, 0.90, 0.45), 0.4)

HEART, HR = (0.0, 0.0, 0.0), 7.0
L.sphere("Heart", HEART, HR, heart_mat, grav_radius=17.0, strength=25.0)
L.spawn((0, -2.5, HR - 0.4 + 0.05), facing_deg=0)
L.ent("CheckpointHeart", "checkpoint", (0, 2.5, HR - 0.4 + 1.05))

# Six petals round the Heart's equator, each a slab with rounded-box gravity.
PH = (5.0, 2.4, 0.4)
for k in range(6):
    a = math.radians(60 * k)
    d = Vector((math.cos(a), math.sin(a), 0))
    c = d * (HR + PH[0] - 1.2)
    L.box(f"Petal{k}", c, PH, petal_a if k % 2 == 0 else petal_b, grav_radius=5.0, strength=24.0, yaw_deg=60 * k)
    L.ent(f"ShardPetal{k}", "shard", c + d * 2.0 + Vector((0, 0, PH[2] + 1.0)))
    L.ent(f"ShardPetalUnder{k}", "shard", c + d * 2.0 - Vector((0, 0, PH[2] + 1.0)))
tip = Vector((HR + 2 * PH[0] - 1.2, 0, 0))
L.ent("CorePetalTip", "core", tip - Vector((1.2, 0, PH[2] + 1.6)))  # under the east petal's tip
L.ent("WalkerPetal2", "walker", Vector((math.cos(math.radians(120)), math.sin(math.radians(120)), 0)) * 11 + Vector((0, 0, PH[2] + 0.6)))
L.ent("WalkerPetal4", "walker", Vector((math.cos(math.radians(240)), math.sin(math.radians(240)), 0)) * 11 + Vector((0, 0, PH[2] + 0.6)))

# The stem hangs below the Heart: line gravity, walk down it to the Core on its end cap.
STEM_C, STEM_L, STEM_R = Vector((0, 0, -HR - 10.0 + 0.5)), 20.0, 1.6
L.log("Stem", STEM_C, STEM_R, STEM_L, stem_mat, axis=(0, 0, 1), grav_reach=5.0)
L.shard_line("ShardStem", STEM_C + Vector((STEM_R + 1.0, 0, 7)), STEM_C + Vector((STEM_R + 1.0, 0, -7)), 5)
L.ent("CheckpointStem", "checkpoint", STEM_C + Vector((0, STEM_R + 1.05, 2)))
L.ent("CoreStem", "core", STEM_C - Vector((0, 0, STEM_L / 2 + 1.6)))
L.ent("FlyerStem", "flyer", STEM_C + Vector((4.0, 0, -4)))

# Pollen: a small moon above, reached from the Heart's top.
POLLEN, PLR = (0.0, 26.0, 15.0), 3.5
L.sphere("Pollen", POLLEN, PLR, pollen_mat, grav_radius=12.0, strength=22.0, segments=40)
L.pad_on_sphere("PadHeartPollen", HEART, HR, POLLEN, [POLLEN], lift_deg=35)
L.ent("CheckpointPollen", "checkpoint", L.surface(POLLEN, PLR, 60, -90, 1.05)[0])
L.ent("CorePollen", "core", L.surface(POLLEN, PLR, -40, 90, 1.6)[0])
L.shard_ring("ShardPollen", POLLEN, PLR + 1.0, axis=(1, 0, 0), count=8)
L.pad_on_sphere("PadPollenHome", POLLEN, PLR, HEART, [HEART], lift_deg=10)

# Speed-challenge goal gate on top of the Pollen moon.
goal = L.ent("Goal", "goal", L.surface(POLLEN, PLR, 90, 0, 1.6)[0], apo_gold=30.0)
L.orient(goal, Vector((1, 0, 0)))

# Overdrive before the long run down the stem.
L.ent("PowerOverdriveHeart", "powerup", Vector((0, -2.5, -HR + 0.4 - 1.2)) * 0 + L.surface(HEART, HR, -55, 90, 1.2)[0], apo_power="overdrive")

L.export()
