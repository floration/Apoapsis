# Worlds 2-5, the finale and the boss arenas, as compact cluster descriptions (see apo_cluster.py).
# build_level.ps1 runs this for any level without its own make_<name>_level.py:
#   powershell -ExecutionPolicy Bypass -File code/tools/live/build_level.ps1 -Name foundry2
#
# Themes follow the handoff ("garden/tutorial, foundry, ice ring, gas giant moons, derelict
# fleet; the finale is a gauntlet combining all mechanics"). Shapes and mechanics take ideas from
# the planetoid-platformer genre (rings, slabs, logs, peanuts, hollow shells, moving machinery);
# layouts are our own.
#
# Boss arenas (<world>boss) hold one arena body, a spawn, a checkpoint and an apo_boss marker; the
# bosses themselves come from the systems work.

import os
import sys

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from apo_level import Level, UP  # noqa: E402
import apo_cluster as C  # noqa: E402
from mathutils import Vector  # noqa: E402

out_path = sys.argv[sys.argv.index("--") + 1]
L = Level(out_path)
NAME = L.name

# --- palettes ------------------------------------------------------------------------------------
FOUNDRY = dict(main=((0.55, 0.53, 0.52), 0.7), rust=((0.72, 0.40, 0.22), 0.5), hot=((0.95, 0.50, 0.18), 0.3),
               hazard=((0.98, 0.35, 0.10), 0.1))
ICE = dict(main=((0.78, 0.90, 0.98), 0.4), deep=((0.45, 0.65, 0.88), 0.5), snow=((0.95, 0.96, 0.98), 0.2),
           hazard=((0.55, 0.85, 1.00), 0.1))
GAS = dict(main=((0.70, 0.52, 0.88), 0.4), band=((0.90, 0.72, 0.50), 0.5), moon=((0.62, 0.62, 0.68), 0.6),
           hazard=((0.95, 0.40, 0.75), 0.1))
FLEET = dict(main=((0.50, 0.52, 0.56), 0.8), hull=((0.36, 0.40, 0.46), 0.7), light=((0.85, 0.80, 0.55), 0.3),
             hazard=((0.95, 0.30, 0.25), 0.1))
FINALE = dict(main=((0.90, 0.78, 0.40), 0.5), dark=((0.30, 0.28, 0.40), 0.6), glow=((0.98, 0.95, 0.70), 0.2),
              hazard=((0.98, 0.35, 0.30), 0.1))
GARDEN = dict(main=((0.40, 0.70, 0.38), 0.5), hazard=((0.65, 0.18, 0.22), 0.2))


def sliders(*items):
    """extra: moving platforms near a body's top (offset, half, axis, amplitude, period)."""
    def add(L, b, mats):
        for j, (off, half, axis, amp, per) in enumerate(items):
            top, _ = C.surface_toward(b, Vector(b["center"]) + UP * 100)
            L.slider(f"{b['name']}Slider{j}", top + Vector(off), half, mats.get("hot", mats["main"]), axis=axis,
                     amplitude=amp, period=per)
    return add


def spinners(*items):
    def add(L, b, mats):
        for j, (off, half, rate) in enumerate(items):
            top, _ = C.surface_toward(b, Vector(b["center"]) + UP * 100)
            L.spinner(f"{b['name']}Spin{j}", top + Vector(off), half, mats.get("rust", mats["main"]), rate=rate)
    return add


def S(**kw):
    return kw


LEVELS = {
    # ---- World 2: the Foundry --------------------------------------------------------------------
    "foundry": dict(mats=FOUNDRY, bodies=[
        S(kind="box", name="Anvil", half=(8, 8, 3), shards=6, walkers=1),
        S(kind="log", name="Pipe", r=3.0, length=26, axis=(1, 0, 0), heading=0, climb=5, mat="rust", shards=8, walkers=1),
        S(kind="peanut", name="Ingot", r=6.0, sep=9.0, axis=(0, 0, 1), heading=40, climb=10, mat="hot", shards=8,
          flyers=1, hazards=2),
        S(kind="box", name="Furnace", half=(6, 6, 6), yaw=30, heading=-35, mat="rust", hazards=3, walkers=2, home=True),
    ], cores=[(1, "bottom"), (2, "far"), (3, "top")]),
    "foundry2": dict(mats=FOUNDRY, bodies=[
        S(kind="box", name="Dock", half=(6, 10, 2), shards=4,
          extra=sliders(((0, 4, 0.6), (1.5, 1.5, 0.3), (1, 0, 0), 4.0, 4.0))),
        S(kind="box", name="Belt", half=(10, 4, 0.6), heading=20, mat="rust", shards=8, walkers=2),
        S(kind="log", name="Chute", r=2.5, length=30, axis=(0, 1, 0.3), heading=-20, climb=15, shards=8, hazards=2),
        S(kind="ring", name="Flywheel", major=12, minor=2.5, axis=(1, 0, 0), heading=0, mat="hot", shards=10, flyers=1),
        S(kind="sphere", name="Hopper", r=6.0, heading=60, walkers=2, home=True),
    ], cores=[(1, "bottom"), (3, "far"), (4, "far")]),
    "foundry3": dict(mats=FOUNDRY, bodies=[
        S(kind="sphere", name="Hub", r=8.0, shards=6, extra=spinners(((0, 0, 0.6), (3.0, 0.4, 0.3), 0.8))),
        S(kind="ring", name="GearA", major=10, minor=2.0, axis=(0, 0, 1), heading=0, mat="rust", shards=10, walkers=1),
        S(kind="ring", name="GearB", major=8, minor=2.0, axis=(1, 0, 0), heading=70, climb=10, mat="hot", shards=8),
        S(kind="ring", name="GearC", major=12, minor=2.5, axis=(0, 1, 0), heading=-40, mat="rust", shards=10, flyers=2),
        S(kind="box", name="Housing", half=(5, 5, 5), heading=0, hazards=2, walkers=2, home=True),
    ], cores=[(1, "far"), (2, "bottom"), (4, "far")]),
    "foundry4": dict(mats=FOUNDRY, bodies=[
        S(kind="box", name="Ladle", half=(6, 6, 2), shards=4),
        S(kind="shell", name="Crucible", r=12.0, opening=40, heading=0, climb=15, mat="rust", shards=8, hazards=3),
        S(kind="peanut", name="Slag", r=5.0, sep=8.0, axis=(1, 0, 0), heading=50, mat="hot", walkers=2, shards=6),
        S(kind="log", name="Stack", r=3.0, length=22, axis=(0, 0, 1), heading=-50, climb=10, flyers=1, shards=6,
          home=True),
    ], cores=[(1, "inside"), (2, "far"), (3, "top")]),

    # ---- World 3: the Ice Ring -----------------------------------------------------------------
    "icering": dict(mats=ICE, bodies=[
        S(kind="box", name="Floe", half=(8, 8, 1.0), mat="snow", shards=6),
        S(kind="ring", name="Halo", major=14, minor=3.0, axis=(0, 0, 1), heading=0, shards=12, walkers=2),
        S(kind="sphere", name="Snowball", r=7.0, heading=50, climb=10, mat="snow", shards=8, flyers=1),
        S(kind="ring", name="Hoop", major=9, minor=2.0, axis=(1, 0, 0), heading=-30, mat="deep", shards=8, home=True),
    ], cores=[(1, "bottom"), (2, "far"), (3, "far")]),
    "icering2": dict(mats=ICE, bodies=[
        S(kind="box", name="FloeA", half=(7, 7, 0.8), mat="snow", shards=6),
        S(kind="box", name="FloeB", half=(9, 5, 0.8), yaw=30, heading=15, shards=6, walkers=1),
        S(kind="box", name="FloeC", half=(6, 10, 0.8), yaw=-20, heading=-25, climb=10, mat="snow", shards=6, hazards=2),
        S(kind="box", name="FloeD", half=(8, 8, 0.8), heading=10, climb=-10, shards=6, walkers=2),
        S(kind="sphere", name="Berg", r=6.0, heading=40, mat="deep", flyers=1, home=True),
    ], cores=[(1, "bottom"), (2, "bottom"), (4, "far")]),
    "icering3": dict(mats=ICE, bodies=[
        S(kind="sphere", name="Pole", r=7.0, mat="snow", shards=6),
        S(kind="ring", name="RingA", major=13, minor=2.5, axis=(0, 0, 1), heading=0, shards=10, walkers=1),
        S(kind="ring", name="RingB", major=13, minor=2.5, axis=(0, 1, 0), heading=0, climb=20, mat="deep", shards=10,
          flyers=1),
        S(kind="log", name="Icicle", r=2.0, length=24, axis=(0, 0, 1), heading=60, hazards=2, shards=6, home=True),
    ], cores=[(1, "far"), (2, "top"), (3, "bottom")]),
    "icering4": dict(mats=ICE, bodies=[
        S(kind="box", name="Shelf", half=(7, 7, 2), mat="snow", shards=4),
        S(kind="peanut", name="Glacier", r=7.0, sep=10.0, axis=(1, 0, 0), heading=0, shards=10, walkers=2, hazards=2),
        S(kind="shell", name="Geode", r=10.0, opening=40, heading=45, climb=10, mat="deep", shards=8),
        S(kind="ring", name="Crown", major=11, minor=2.2, axis=(0.3, 0, 1), heading=-30, flyers=2, shards=10, home=True),
    ], cores=[(1, "far"), (2, "inside"), (3, "far")]),

    # ---- World 4: the Gas Giant's moons -----------------------------------------------------------
    "gasmoons": dict(mats=GAS, bodies=[
        S(kind="sphere", name="Io", r=6.0, mat="moon", shards=6),
        S(kind="sphere", name="Giant", r=16.0, heading=0, climb=5, strength=18.0, shards=12, flyers=2, hazards=3),
        S(kind="sphere", name="Pebble", r=3.5, heading=70, climb=15, mat="moon", shards=6),
        S(kind="peanut", name="Twin", r=5.0, sep=8.0, axis=(0, 1, 0), heading=-40, mat="band", walkers=2, home=True),
    ], cores=[(1, "bottom"), (2, "far"), (3, "far")]),
    "gasmoons2": dict(mats=GAS, bodies=[
        S(kind="sphere", name="Moonlet", r=5.0, mat="moon", shards=6),
        S(kind="shell", name="Bubble", r=11.0, opening=45, heading=0, shards=8, hazards=2),
        S(kind="sphere", name="Cinder", r=4.0, heading=60, climb=20, mat="band", shards=6, walkers=1),
        S(kind="shell", name="Froth", r=8.0, opening=40, heading=-30, shards=6, flyers=1),
        S(kind="sphere", name="Ember", r=6.0, heading=0, mat="moon", walkers=2, home=True),
    ], cores=[(1, "inside"), (3, "inside"), (4, "far")]),
    "gasmoons3": dict(mats=GAS, bodies=[
        S(kind="sphere", name="Shepherd", r=6.0, mat="moon", shards=6),
        S(kind="ring", name="BandA", major=16, minor=2.5, axis=(0, 0.3, 1), heading=0, mat="band", shards=12, walkers=2),
        S(kind="ring", name="BandB", major=11, minor=2.0, axis=(1, 0, 0.3), heading=30, climb=15, shards=10, flyers=1),
        S(kind="log", name="Spire", r=2.5, length=26, axis=(0, 0, 1), heading=-40, mat="moon", hazards=2, home=True),
    ], cores=[(1, "bottom"), (2, "far"), (3, "top")]),
    "gasmoons4": dict(mats=GAS, bodies=[
        S(kind="box", name="Rock", half=(5, 5, 5), mat="moon", shards=4),
        S(kind="peanut", name="Contact", r=6.0, sep=9.0, axis=(0, 0, 1), heading=0, mat="band", shards=8, walkers=2),
        S(kind="sphere", name="Storm", r=12.0, heading=45, climb=10, strength=20.0, shards=10, hazards=4, flyers=2),
        S(kind="box", name="Shard", half=(3, 3, 9), yaw=20, heading=-50, mat="moon", walkers=1, home=True),
    ], cores=[(1, "far"), (2, "top"), (3, "top")]),

    # ---- World 5: the Derelict Fleet -------------------------------------------------------------
    "fleet": dict(mats=FLEET, bodies=[
        S(kind="box", name="Frigate", half=(4, 14, 3), shards=6, walkers=1),
        S(kind="log", name="Mast", r=2.0, length=28, axis=(0, 1, 0), heading=0, climb=10, mat="hull", shards=8),
        S(kind="box", name="Carrier", half=(6, 18, 2.5), yaw=15, heading=30, shards=8, walkers=2, hazards=2),
        S(kind="ring", name="Dock", major=10, minor=2.0, axis=(1, 0, 0), heading=-30, mat="light", flyers=1, home=True),
    ], cores=[(1, "bottom"), (2, "bottom"), (3, "far")]),
    "fleet2": dict(mats=FLEET, bodies=[
        S(kind="box", name="Tug", half=(4, 6, 3), shards=4,
          extra=sliders(((0, 0, 0.6), (1.4, 1.4, 0.3), (0, 1, 0), 3.0, 3.5))),
        S(kind="box", name="Hulk", half=(5, 16, 5), heading=10, mat="hull", shards=8, walkers=2),
        S(kind="log", name="Barrel", r=3.0, length=24, axis=(1, 0, 0), heading=-30, climb=10, shards=8, hazards=2),
        S(kind="box", name="Bridge", half=(6, 6, 4), heading=20, mat="light", flyers=2, shards=6),
        S(kind="sphere", name="Pod", r=5.0, heading=60, mat="hull", walkers=1, home=True),
    ], cores=[(1, "bottom"), (2, "far"), (4, "far")]),
    "fleet3": dict(mats=FLEET, bodies=[
        S(kind="box", name="Hangar", half=(7, 7, 2), shards=4),
        S(kind="shell", name="Reactor", r=10.0, opening=45, heading=0, mat="light", shards=8, hazards=2),
        S(kind="ring", name="Drive", major=12, minor=2.5, axis=(0, 1, 0), heading=40, mat="hull", shards=10, walkers=2),
        S(kind="box", name="Spine", half=(3, 20, 3), heading=-20, climb=10, shards=8, flyers=1, home=True),
    ], cores=[(1, "inside"), (2, "bottom"), (3, "far")]),
    "fleet4": dict(mats=FLEET, bodies=[
        S(kind="box", name="Wreck", half=(5, 5, 3), shards=4),
        S(kind="peanut", name="Tanks", r=5.0, sep=8.0, axis=(1, 0, 0), heading=0, mat="hull", shards=6, walkers=2),
        S(kind="log", name="Gantry", r=2.0, length=30, axis=(0.5, 1, 0), heading=30, climb=10, shards=8, hazards=2),
        S(kind="box", name="Flagship", half=(8, 20, 4), yaw=-15, heading=-10, shards=10, walkers=3, flyers=2),
        S(kind="ring", name="Beacon", major=8, minor=1.8, axis=(0, 0, 1), heading=50, climb=20, mat="light", home=True),
    ], cores=[(2, "bottom"), (3, "top"), (4, "far")]),

    # ---- Finale: a gauntlet of every shape ----------------------------------------------------
    "finale": dict(mats=FINALE, bodies=[
        S(kind="box", name="Gate", half=(6, 6, 2), shards=4),
        S(kind="log", name="Rail", r=2.5, length=30, axis=(0, 1, 0), heading=0, mat="dark", shards=8, walkers=1),
        S(kind="ring", name="Loop", major=12, minor=2.2, axis=(1, 0, 0), heading=20, climb=10, shards=10, flyers=1),
        S(kind="box", name="Slab", half=(9, 6, 0.6), heading=-20, mat="dark", shards=8, hazards=2),
        S(kind="shell", name="Core", r=10.0, opening=40, heading=30, climb=10, shards=8, hazards=2),
        S(kind="peanut", name="Twins", r=6.0, sep=9.0, axis=(0, 0, 1), heading=-30, mat="dark", walkers=2, flyers=1),
        S(kind="sphere", name="Summit", r=8.0, heading=0, climb=15, mat="glow", walkers=3, home=True),
    ], cores=[(2, "bottom"), (4, "inside"), (6, "top")]),
}

BOSSES = {
    "gardenboss": ("garden", "sphere", GARDEN, dict(r=9.0)),             # a walker on a small planetoid
    "foundryboss": ("foundry", "shell", FOUNDRY, dict(r=18.0, opening=50)),  # a drill worm in a hollow planet
    "iceringboss": ("icering", "ring", ICE, dict(major=20, minor=4.0, axis=(0, 0, 1))),  # a turret on a ring world
    "gasmoonsboss": ("gasmoons", "peanut", GAS, dict(r=9.0, sep=14.0, axis=(1, 0, 0))),  # gravity that flips
    "fleetboss": ("fleet", "box", FLEET, dict(half=(8, 22, 4))),           # moving hulls
    "finaleboss": ("finale", "sphere", FINALE, dict(r=14.0)),
}

if NAME in LEVELS:
    C.build(L, LEVELS[NAME], seed=sum(map(ord, NAME)))
elif NAME in BOSSES:
    world, kind, pal, params = BOSSES[NAME]
    mats = {k: L.mat(f"{NAME}_{k}", v[0], v[1]) for k, v in pal.items()}
    C.boss_arena(L, world, kind, mats, **params)
else:
    raise SystemExit(f"make_world_levels.py: no level named {NAME}")
L.export()
