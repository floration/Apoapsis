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



def pond(off, half):
    """extra: a thin water sheet (apo_water) on a body's top: ice for Frost Skates."""
    def add(L, b, mats):
        top, n = C.surface_toward(b, Vector(b["center"]) + UP * 100)
        w = L.wall(f"{b['name']}Pond", top + Vector(off), half, L.mat("Water", (0.35, 0.60, 0.85), 0.1))
        w["apo_water"] = 1
    return add


def phase_cage():
    """extra: a cage of phase walls (apo_phase) round a Core on the body's top; the Phase Cloak
    walks through them."""
    def add(L, b, mats):
        top, n = C.surface_toward(b, Vector(b["center"]) + UP * 100)
        glass = L.mat("PhaseWall", (0.60, 0.40, 0.95), 0.1)
        for k, (dx, dy, hx, hy) in enumerate([(2.4, 0, 0.2, 2.6), (-2.4, 0, 0.2, 2.6), (0, 2.4, 2.6, 0.2), (0, -2.4, 2.6, 0.2)]):
            w = L.wall(f"{b['name']}Phase{k}", top + Vector((dx, dy, 1.8)), (hx, hy, 1.8), glass)
            w["apo_phase"] = 1
        L.wall(f"{b['name']}PhaseRoof", top + Vector((0, 0, 3.7)), (2.6, 2.6, 0.15), glass)["apo_phase"] = 1
        L.ent(f"CorePhase{b['name']}", "core", top + Vector((0, 0, 1.6)))
    return add

def S(**kw):
    return kw


LEVELS = {
    # ---- World 2: the Foundry --------------------------------------------------------------------
    "foundry": dict(mats=FOUNDRY, bodies=[
        S(kind="box", powerups=["grapple"], name="Anvil", half=(8, 8, 3), shards=6, walkers=1),
        S(kind="log", anchor_bridge=True, name="Pipe", r=3.0, length=26, axis=(1, 0, 0), heading=0, climb=5, mat="rust", shards=8, walkers=1),
        S(kind="peanut", anchors=4, name="Ingot", r=6.0, sep=9.0, axis=(0, 0, 1), heading=40, climb=10, mat="hot", shards=8,
          flyers=1, hazards=2),
        S(kind="box", name="Furnace", half=(6, 6, 6), yaw=30, heading=-35, mat="rust", hazards=3, walkers=2, home=True),
    ], cores=[(1, "bottom"), (2, "far"), (3, "top")]),
    "foundry2": dict(mats=FOUNDRY, bodies=[
        S(kind="box", powerups=["coil"], name="Dock", half=(6, 10, 2), shards=4,
          extra=sliders(((0, 4, 0.6), (1.5, 1.5, 0.3), (1, 0, 0), 4.0, 4.0))),
        S(kind="box", name="Belt", half=(10, 4, 2.0), heading=20, mat="rust", shards=8, walkers=2),
        S(kind="log", name="Chute", r=3.0, length=26, axis=(1, 0, 0), heading=-20, climb=20, shards=8, hazards=2),
        S(kind="ring", anchors=4, name="Flywheel", major=12, minor=2.5, axis=(1, 0, 0), heading=0, mat="hot", shards=10, flyers=1),
        S(kind="sphere", powerups=["grapple"], name="Hopper", r=6.0, heading=60, walkers=2, home=True),
    ], cores=[(1, "bottom"), (3, "far"), (4, "far")]),
    "foundry3": dict(mats=FOUNDRY, bodies=[
        S(kind="sphere", powerups=["grapple"], name="Hub", r=8.0, shards=6, extra=spinners(((0, 0, 0.6), (3.0, 0.4, 0.3), 0.8))),
        S(kind="ring", name="GearA", major=10, minor=2.0, axis=(0, 0, 1), heading=0, mat="rust", shards=10, walkers=1),
        S(kind="ring", anchor_bridge=True, name="GearB", major=8, minor=2.0, axis=(1, 0, 0), heading=70, climb=10, mat="hot", shards=8),
        S(kind="ring", anchors=3, name="GearC", major=12, minor=2.5, axis=(0, 1, 0), heading=-40, mat="rust", shards=10, flyers=2),
        S(kind="box", name="Housing", half=(5, 5, 5), heading=0, hazards=2, walkers=2, home=True),
    ], cores=[(1, "far"), (2, "bottom"), (4, "far")]),
    "foundry4": dict(mats=FOUNDRY, bodies=[
        S(kind="box", powerups=["blast"], name="Ladle", half=(6, 6, 2), shards=4),
        S(kind="shell", name="Crucible", r=12.0, opening=40, heading=0, climb=15, mat="rust", shards=8, hazards=3),
        S(kind="peanut", powerups=["coil"], name="Slag", r=5.0, sep=8.0, axis=(1, 0, 0), heading=50, mat="hot", walkers=2, shards=6),
        S(kind="log", anchor_bridge=True, name="Stack", r=3.0, length=22, axis=(0, 0, 1), heading=-50, climb=10, flyers=1, shards=6,
          home=True),
    ], cores=[(1, "inside"), (2, "far"), (3, "top")]),

    # ---- World 3: the Ice Ring -----------------------------------------------------------------
    "icering": dict(mats=ICE, bodies=[
        S(kind="box", powerups=["skates"], extra=pond((0, 0, 0.06), (4.5, 4.5, 0.05)), name="Floe", half=(8, 8, 1.0), mat="snow", shards=6),
        S(kind="ring", powerups=["shell"], name="Halo", major=14, minor=3.0, axis=(0, 0, 1), heading=0, shards=12, walkers=2),
        S(kind="sphere", name="Snowball", r=7.0, heading=50, climb=10, mat="snow", shards=8, flyers=1),
        S(kind="ring", name="Hoop", major=9, minor=2.0, axis=(1, 0, 0), heading=-30, mat="deep", shards=8, home=True),
    ], cores=[(1, "bottom"), (2, "far"), (3, "far")]),
    "icering2": dict(mats=ICE, bodies=[
        S(kind="box", powerups=["skates"], name="FloeA", half=(7, 7, 0.8), mat="snow", shards=6),
        S(kind="box", name="FloeB", gap=12.0, half=(9, 5, 0.8), yaw=30, heading=15, shards=6, walkers=1),
        S(kind="box", extra=pond((0, 0, 0.06), (3.5, 6.0, 0.05)), name="FloeC", gap=4.0, half=(6, 10, 0.8), yaw=-20, heading=-25, climb=30, mat="snow", shards=6, hazards=2),
        S(kind="box", name="FloeD", gap=12.0, half=(8, 8, 0.8), heading=10, climb=-10, shards=6, walkers=2),
        S(kind="sphere", powerups=["shell"], name="Berg", gap=4.0, r=6.0, heading=40, climb=30, mat="deep", flyers=1, home=True),
    ], cores=[(1, "bottom"), (2, "bottom"), (4, "far")]),
    "icering3": dict(mats=ICE, bodies=[
        S(kind="sphere", powerups=["shell"], name="Pole", r=7.0, mat="snow", shards=6),
        S(kind="ring", name="RingA", major=13, minor=2.5, axis=(0, 0, 1), heading=0, shards=10, walkers=1),
        S(kind="ring", anchors=4, name="RingB", major=13, minor=2.5, axis=(0, 1, 0), heading=0, climb=20, mat="deep", shards=10,
          flyers=1),
        S(kind="log", powerups=["grapple"], name="Icicle", r=2.0, length=24, axis=(0, 0, 1), heading=60, hazards=2, shards=6, home=True),
    ], cores=[(1, "far"), (2, "top"), (3, "bottom")]),
    "icering4": dict(mats=ICE, bodies=[
        S(kind="box", powerups=["skates"], name="Shelf", half=(7, 7, 2), mat="snow", shards=4),
        S(kind="peanut", powerups=["shell"], name="Glacier", r=7.0, sep=10.0, axis=(1, 0, 0), heading=0, shards=10, walkers=2, hazards=2),
        S(kind="shell", powerups=["coil"], name="Geode", r=10.0, opening=40, heading=45, climb=10, mat="deep", shards=8),
        S(kind="ring", name="Crown", major=11, minor=2.2, axis=(0.3, 0, 1), heading=-30, flyers=2, shards=10, home=True),
    ], cores=[(1, "far"), (2, "inside"), (3, "far")]),

    # ---- World 4: the Gas Giant's moons -----------------------------------------------------------
    "gasmoons": dict(mats=GAS, bodies=[
        S(kind="sphere", powerups=["hover"], name="Io", r=6.0, mat="moon", shards=6),
        S(kind="sphere", powerups=["phase"], name="Giant", r=16.0, heading=0, climb=5, strength=18.0, shards=12, flyers=2, hazards=3),
        S(kind="sphere", anchor_bridge=True, name="Pebble", r=3.5, heading=70, climb=15, mat="moon", shards=6),
        S(kind="peanut", name="Twin", r=5.0, sep=8.0, axis=(0, 1, 0), heading=-40, mat="band", walkers=2, home=True),
    ], cores=[(1, "bottom"), (2, "far"), (3, "far")]),
    "gasmoons2": dict(mats=GAS, bodies=[
        S(kind="sphere", powerups=["hover"], name="Moonlet", r=5.0, mat="moon", shards=6),
        S(kind="shell", name="Bubble", r=11.0, opening=45, heading=0, shards=8, hazards=2),
        S(kind="sphere", powerups=["grapple"], name="Cinder", r=4.0, heading=60, climb=20, mat="band", shards=6, walkers=1),
        S(kind="shell", name="Froth", r=8.0, opening=40, heading=-30, shards=6, flyers=1),
        S(kind="sphere", powerups=["overdrive"], name="Ember", r=6.0, heading=0, mat="moon", walkers=2, home=True),
    ], cores=[(1, "inside"), (3, "inside"), (4, "far")]),
    "gasmoons3": dict(mats=GAS, bodies=[
        S(kind="sphere", powerups=["hover"], name="Shepherd", r=6.0, mat="moon", shards=6),
        S(kind="ring", name="BandA", major=16, minor=2.5, axis=(0, 0.3, 1), heading=0, mat="band", shards=12, walkers=2),
        S(kind="ring", anchors=4, name="BandB", major=11, minor=2.0, axis=(1, 0, 0.3), heading=30, climb=15, shards=10, flyers=1),
        S(kind="log", powerups=["blast"], name="Spire", r=2.5, length=26, axis=(0, 0, 1), heading=-40, mat="moon", hazards=2, home=True),
    ], cores=[(1, "bottom"), (2, "far"), (3, "top")]),
    "gasmoons4": dict(mats=GAS, bodies=[
        S(kind="box", powerups=["phase"], name="Rock", half=(5, 5, 5), mat="moon", shards=4),
        S(kind="peanut", name="Contact", r=6.0, sep=9.0, axis=(0, 0, 1), heading=0, mat="band", shards=8, walkers=2),
        S(kind="sphere", extra=phase_cage(), name="Storm", r=12.0, heading=45, climb=10, strength=20.0, shards=10, hazards=4, flyers=2),
        S(kind="box", powerups=["hover"], name="Shard", half=(3, 3, 9), yaw=20, heading=-50, mat="moon", walkers=1, home=True),
    ], cores=[(1, "far"), (2, "top"), (3, "top")]),

    # ---- World 5: the Derelict Fleet -------------------------------------------------------------
    "fleet": dict(mats=FLEET, bodies=[
        S(kind="box", powerups=["grapple"], name="Frigate", half=(4, 14, 3), shards=6, walkers=1),
        S(kind="log", anchor_bridge=True, name="Mast", r=2.0, length=28, axis=(0, 1, 0), heading=0, climb=10, mat="hull", shards=8),
        S(kind="box", powerups=["skates"], name="Carrier", half=(6, 18, 2.5), yaw=15, heading=30, shards=8, walkers=2, hazards=2),
        S(kind="ring", powerups=["overdrive"], name="Dock", major=10, minor=2.0, axis=(1, 0, 0), heading=-30, mat="light", flyers=1, home=True),
    ], cores=[(1, "bottom"), (2, "bottom"), (3, "far")]),
    "fleet2": dict(mats=FLEET, bodies=[
        S(kind="box", powerups=["blast"], name="Tug", half=(4, 6, 3), shards=4,
          extra=sliders(((0, 0, 0.6), (1.4, 1.4, 0.3), (0, 1, 0), 3.0, 3.5))),
        S(kind="box", powerups=["shell"], name="Hulk", half=(5, 16, 5), heading=10, mat="hull", shards=8, walkers=2),
        S(kind="log", anchor_bridge=True, name="Barrel", r=3.0, length=24, axis=(1, 0, 0), heading=-30, climb=10, shards=8, hazards=2),
        S(kind="box", powerups=["hover"], name="Bridge", half=(6, 6, 4), heading=20, mat="light", flyers=2, shards=6),
        S(kind="sphere", name="Pod", r=5.0, heading=60, mat="hull", walkers=1, home=True),
    ], cores=[(1, "bottom"), (2, "far"), (4, "far")]),
    "fleet3": dict(mats=FLEET, bodies=[
        S(kind="box", powerups=["phase"], name="Hangar", half=(7, 7, 2), shards=4),
        S(kind="shell", name="Reactor", r=10.0, opening=45, heading=0, mat="light", shards=8, hazards=2),
        S(kind="ring", name="Drive", major=12, minor=2.5, axis=(0, 1, 0), heading=40, mat="hull", shards=10, walkers=2),
        S(kind="box", powerups=["overdrive"], extra=phase_cage(), name="Spine", half=(3, 20, 3), heading=-20, climb=10, shards=8, flyers=1, home=True),
    ], cores=[(1, "inside"), (2, "bottom"), (3, "far")]),
    "fleet4": dict(mats=FLEET, bodies=[
        S(kind="box", powerups=["grapple"], name="Wreck", half=(5, 5, 3), shards=4),
        S(kind="peanut", name="Tanks", r=5.0, sep=8.0, axis=(1, 0, 0), heading=0, mat="hull", shards=6, walkers=2),
        S(kind="log", anchor_bridge=True, name="Gantry", r=2.0, length=30, axis=(0.5, 1, 0), heading=30, climb=10, shards=8, hazards=2),
        S(kind="box", powerups=["overdrive", "coil"], name="Flagship", half=(8, 20, 4), yaw=-15, heading=-10, shards=10, walkers=3, flyers=2),
        S(kind="ring", name="Beacon", major=8, minor=1.8, axis=(0, 0, 1), heading=50, climb=20, mat="light", home=True),
    ], cores=[(2, "bottom"), (3, "top"), (4, "far")]),

    # ---- Finale: a gauntlet of every shape ----------------------------------------------------
    "finale": dict(mats=FINALE, bodies=[
        S(kind="box", powerups=["overdrive"], name="Gate", half=(6, 6, 2), shards=4),
        S(kind="log", powerups=["skates"], name="Rail", r=2.5, length=30, axis=(0, 1, 0), heading=0, mat="dark", shards=8, walkers=1),
        S(kind="ring", powerups=["shell"], name="Loop", major=12, minor=2.2, axis=(1, 0, 0), heading=20, climb=10, shards=10, flyers=1),
        S(kind="box", anchor_bridge=True, name="Slab", half=(9, 6, 0.6), heading=-20, mat="dark", shards=8, hazards=2),
        S(kind="shell", powerups=["phase"], name="Core", r=10.0, opening=40, heading=30, climb=10, shards=8, hazards=2),
        S(kind="peanut", powerups=["hover"], name="Twins", r=6.0, sep=9.0, axis=(0, 0, 1), heading=-30, mat="dark", walkers=2, flyers=1),
        S(kind="sphere", powerups=["blast"], name="Summit", r=8.0, heading=0, climb=15, mat="glow", walkers=3, home=True),
    ], cores=[(2, "bottom"), (4, "inside"), (6, "top")]),
}

# Boss arenas, built to the conventions of make_boss_arenas.py (the systems' reference arenas):
# apo_entity = "boss", apo_boss = kind, apo_radius = the arena size that boss needs.
import math  # noqa: E402

import bmesh  # noqa: E402
import bpy  # noqa: E402


def _mats(pal):
    return {k: L.mat(f"{NAME}_{k}", v[0], v[1]) for k, v in pal.items()}


def arena_strider():  # World 1: a walker on a small planetoid
    m = _mats(GARDEN)
    L.sphere("Dustball", (0, 0, 0), 14.0, m["main"], grav_radius=34.0)
    L.spawn((0, 0, 14.05))
    L.ent("ArenaCheckpoint", "checkpoint", (0, 0, 15.05))
    d = Vector((0, 1, 0.35)).normalized()
    L.ent("Strider", "boss", d * 16.0, apo_boss="strider")
    # The Strider is weak to rocket jumps onto its back (handoff "Bosses"): a Blast Launcher by the spawn.
    L.ent("PowerBlastArena", "powerup", (3.0, 0, 14.0 + 1.2), apo_power="blast")
    for i, (lat, lon) in enumerate([(-20, 60), (-40, 200), (10, 300)]):
        base, n = L.surface((0, 0, 0), 14.0, lat, lon)
        L.tree(f"ArenaTree{i}", base, n, height=4.0)


def arena_burrower():  # World 2: a drill worm inside a hollow planet
    m = _mats(FOUNDRY)
    for name, r, flip in (("HollowOuter", 16.0, False), ("HollowInner", 15.0, True)):
        bpy.ops.mesh.primitive_uv_sphere_add(segments=64, ring_count=32, radius=r, location=(0, 0, 0))
        o = bpy.context.object
        bm = bmesh.new()
        bm.from_mesh(o.data)
        doomed = [f for f in bm.faces if f.calc_center_median().z > r * math.cos(math.radians(14))]
        bmesh.ops.delete(bm, geom=doomed, context="FACES")
        if flip:
            bmesh.ops.reverse_faces(bm, faces=bm.faces[:])
        bm.to_mesh(o.data)
        bm.free()
        L.finish(o, name, m["rust"], smooth=True)
    L.gravity("HollowOutside", "point", (0, 0, 0), 40.0, 25.0, 4.0)
    L.gravity("HollowInside", "inverted", (0, 0, 0), 15.5, 25.0, 0.5, priority=1)
    L.spawn((0, -6, 16.05))
    L.ent("ArenaCheckpoint", "checkpoint", (0, -6, 15.4 + 1.0))
    L.ent("Burrower", "boss", (0, 0, 0), apo_boss="burrower", apo_radius=16.0)


def arena_lantern():  # World 3: a turret over a ring world
    m = _mats(ICE)
    L.ring("IceRing", (0, 0, 0), 14.0, 4.2, m["main"], strength=25.0)
    bpy.data.objects["IceRingGravity"]["apo_radius"] = 15.0
    L.spawn((-14, 0, 4.25))
    L.ent("ArenaCheckpoint", "checkpoint", (-14, 0, 5.25))
    L.ent("Lantern", "boss", (0, 0, 0), apo_boss="lantern", apo_radius=14.0)


def arena_inverter():  # World 4: a ship that flips which planetoid is down
    m = _mats(GAS)
    for name, z in (("Upper", 16.0), ("Lower", -16.0)):
        L.sphere(name, (0, 0, z), 8.0, m["moon"], grav_radius=15.0)
    L.spawn((0, 0, -16 + 8.05))
    L.ent("ArenaCheckpoint", "checkpoint", (0, 0, -16 + 9.05))
    L.ent("Inverter", "boss", (0, 0, 0), apo_boss="inverter", apo_radius=16.0)


def arena_admiral():  # World 5: a commander on moving hulls
    m = _mats(FLEET)
    L.gravity("FleetGravity", "planar", (0, 0, 0), 0.0, 25.0, 2.0, scale=(70, 70, 40))
    L.wall("FleetDock", (0, -22, 0), (5, 5, 0.5), m["hull"])
    L.spawn((0, -22, 0.55))
    L.ent("ArenaCheckpoint", "checkpoint", (0, -22, 1.55))
    for i, (y, period) in enumerate(((-10, 7.0), (0, 9.0), (10, 6.0))):
        L.slider(f"Hull{i}", (0, y, 0), (7, 3, 0.6), m["main"], axis=(1, 0, 0), amplitude=6.0, period=period)
    L.ent("Admiral", "boss", (0, 10, 0.6), apo_boss="admiral")


def arena_heart():  # Finale: the heart of Apoapsis
    m = _mats(FINALE)
    L.sphere("CorePlanet", (0, 0, 0), 12.0, m["dark"], grav_radius=40.0)
    L.spawn((0, -12.05, 0), facing_deg=0)
    L.ent("ArenaCheckpoint", "checkpoint", (0, 0, 13.05))
    L.ent("Heart", "boss", (0, 0, 0), apo_boss="heart", apo_radius=12.0)


BOSSES = {
    "gardenboss": arena_strider,
    "foundryboss": arena_burrower,
    "iceringboss": arena_lantern,
    "gasmoonsboss": arena_inverter,
    "fleetboss": arena_admiral,
    "finaleboss": arena_heart,
}

if NAME in LEVELS:
    C.build(L, LEVELS[NAME], seed=sum(map(ord, NAME)))
elif NAME in BOSSES:
    BOSSES[NAME]()
else:
    raise SystemExit(f"make_world_levels.py: no level named {NAME}")
L.export()
