# Live level editing: applies a small batch of edits to a level .glb in headless Blender, with
# safety rules, while the game is running (play_live.bat). The running game re-bakes the .glb
# and reloads the level in place, so the edits appear around the player within a second.
#
#   blender -b --factory-startup --python code/tools/blender/live_apply.py -- <level.glb> <ops.json> [<live dir>]
#   blender -b --factory-startup --python code/tools/blender/live_apply.py -- <level.glb> describe [<live dir>]
#   blender -b --factory-startup --python code/tools/blender/live_apply.py -- <level.glb> undo [<live dir>]
#
# ops.json is a list of edits in GAME coordinates (Y up, metres; the same numbers as the "pos"
# lines in live\player.txt and the shot sidecars). Blender is Z up: game (x, y, z) = Blender (x, -z, y).
#   {"op": "box", "name": "Ledge", "center": [x, y, z], "size": [sx, sy, sz], "yaw_deg": 0,
#    "color": [r, g, b], "checker": 0.6, "collide": true,
#    "motion": {"type": "slide", "axis": [1, 0, 0], "amplitude": 4, "period": 5}}   (or spin: axis, rate)
#   {"op": "sphere", "name": "Moon", "center": [...], "radius": 4, "color": [...],
#    "gravity": {"strength": 25, "radius": 12, "blend": 4}}                         (adds a point field)
#   {"op": "cylinder", "name": "Post", "center": [...], "radius": 1, "length": 6, "axis": "y", "color": [...]}
#   {"op": "torus", "name": "Hoop", "center": [...], "major": 5, "minor": 0.6, "axis": "y", "color": [...]}
#   {"op": "gravity", "name": "Well", "type": "point", "center": [...], "radius": 10, "strength": 25,
#    "blend": 3, "priority": 0, "length": 0, "half_size": [hx, hy, hz]}
#   {"op": "move", "name": "Ledge", "to": [x, y, z]}   or  "by": [dx, dy, dz]
#   {"op": "scale", "name": "Ledge", "factor": 1.5}
#   {"op": "color", "name": "Ledge", "color": [r, g, b], "checker": 0.5}
#   {"op": "delete", "name": "Ledge"}
#   {"op": "entity", "name": "Shard", "kind": "shard|core|checkpoint|hazard|launchpad|healthup", "center": [...],
#    "dir": [x, y, z] (launch pads: launch direction), "speed": 25 (launch pads), "radius": 1}
#
# Safety rules (an edit that breaks one is skipped and reported; the rest still apply):
#   - nothing is created, moved, scaled or deleted within CLEARANCE m of the player (player.txt,
#     if it is fresh) or of the spawn point; the spawn itself is never moved or deleted;
#   - no gravity field is added, changed or removed where it would act on the player right now,
#     or on the spawn; strengths stay in 5..60 m/s^2, radii up to 150 m;
#   - at most MAX_OPS edits per batch, objects up to 200 m, within 1000 m of the origin.
# Every change backs the previous .glb up to <live dir>\history (undo restores the newest), and
# the new .glb replaces the old one atomically so the game's auto-bake never reads half a file.

import json
import math
import os
import shutil
import sys
import time

import bpy
from mathutils import Euler, Vector

CLEARANCE = 4.0
MAX_OPS = 8
MAX_SIZE = 200.0
MAX_DIST = 1000.0
POSE_MAX_AGE = 5.0

args = sys.argv[sys.argv.index("--") + 1:]
glb_path = os.path.abspath(args[0])
command = args[1]
live_dir = os.path.abspath(args[2]) if len(args) > 2 else os.path.join(os.path.dirname(glb_path), "..", "..", "live")
history_dir = os.path.join(live_dir, "history")
level_name = os.path.splitext(os.path.basename(glb_path))[0]


def g2b(v):  # game -> Blender
    return Vector((v[0], -v[2], v[1]))


def b2g(v):
    return [v[0], v[2], -v[1]]


def report(result):
    text = json.dumps(result, indent=1)
    print("LIVE_RESULT " + json.dumps(result))
    os.makedirs(live_dir, exist_ok=True)
    with open(os.path.join(live_dir, "edits.log"), "a", encoding="utf-8") as f:
        f.write(time.strftime("%Y-%m-%d %H:%M:%S ") + text + "\n")


if command == "undo":
    backups = sorted(f for f in os.listdir(history_dir) if f.startswith(level_name + "_")) if os.path.isdir(history_dir) else []
    if not backups:
        report({"undo": False, "why": "no history"})
    else:
        src = os.path.join(history_dir, backups[-1])
        tmp = os.path.join(history_dir, "_undo_tmp.glb")
        shutil.copyfile(src, tmp)
        os.replace(tmp, glb_path)
        os.remove(src)
        report({"undo": True, "restored": backups[-1]})
    sys.exit(0)

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=glb_path)
scene = bpy.context.scene


# ---------------------------------------------------------------------------------------------
# What is where (game coordinates).

def aabb(obj):
    """World AABB in Blender coordinates, as (min, max)."""
    if obj.type == "MESH":
        pts = [obj.matrix_world @ Vector(c) for c in obj.bound_box]
    else:
        pts = [obj.matrix_world.translation]
    lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
    hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
    if obj.type == "MESH" and "apo_motion" in obj.keys():
        # A moving platform covers its whole path.
        if obj["apo_motion"] == "slide":
            axis = Vector(list(obj.get("apo_axis", [1, 0, 0])))
            sweep = axis.normalized() * float(obj.get("apo_amplitude", 0))
            sweep = Vector((abs(sweep.x), abs(sweep.y), abs(sweep.z)))
            lo, hi = lo - sweep, hi + sweep
        else:
            c = (lo + hi) / 2
            r = (hi - lo).length / 2
            lo, hi = c - Vector((r, r, r)), c + Vector((r, r, r))
    return lo, hi


def gravity_reach(obj):
    """Conservative AABB (Blender coords) of where a gravity empty acts."""
    c = obj.matrix_world.translation
    kind = obj.get("apo_gravity")
    radius = float(obj.get("apo_radius", 0))
    blend = float(obj.get("apo_blend", 0))
    length = float(obj.get("apo_length", 0))
    s = obj.matrix_world.to_scale()
    if kind in ("point", "inverted"):
        e = Vector((radius + blend,) * 3)
    elif kind in ("line", "ring"):
        e = Vector((length + radius + blend,) * 3)
    else:  # planar, directional, box: half size from the scale
        e = Vector((abs(s.x), abs(s.y), abs(s.z))) + Vector((radius + blend,) * 3)
    return c - e, c + e


def contains(box, p, margin=0.0):
    lo, hi = box
    return all(lo[i] - margin <= p[i] <= hi[i] + margin for i in range(3))


def spawn_point():
    for o in scene.objects:
        if o.get("apo_spawn"):
            return o, o.matrix_world.translation.copy()
    return None, None


def read_player():
    path = os.path.join(live_dir, "player.txt")
    try:
        if time.time() - os.path.getmtime(path) > POSE_MAX_AGE:
            return None
        for line in open(path, encoding="utf-8"):
            parts = line.split()
            if parts and parts[0] == "pos":
                return g2b([float(x) for x in parts[1:4]])
    except (OSError, ValueError):
        return None
    return None


if command == "describe":
    lines = [f"# {level_name}: objects in GAME coordinates (Y up). AABB min .. max; gravity shows its reach.", ""]
    for o in sorted(scene.objects, key=lambda o: o.name):
        props = {k: (o[k].to_list() if hasattr(o[k], "to_list") else o[k]) for k in o.keys()}
        if o.type == "EMPTY" and not props:
            continue
        lo, hi = gravity_reach(o) if o.get("apo_gravity") else aabb(o)
        glo, ghi = b2g(lo), b2g(hi)
        glo, ghi = [min(glo[i], ghi[i]) for i in range(3)], [max(glo[i], ghi[i]) for i in range(3)]
        center = b2g(o.matrix_world.translation)
        col = ""
        if o.type == "MESH" and o.active_material:
            bc = o.active_material.node_tree.nodes.get("Principled BSDF") if o.active_material.use_nodes else None
            if bc:
                col = " color " + " ".join(f"{v:.2f}" for v in list(bc.inputs["Base Color"].default_value)[:3])
        lines.append(f"{o.name:<18} {o.type.lower():<6} center {center[0]:7.1f} {center[1]:7.1f} {center[2]:7.1f}  "
                     f"aabb {glo[0]:.1f} {glo[1]:.1f} {glo[2]:.1f} .. {ghi[0]:.1f} {ghi[1]:.1f} {ghi[2]:.1f}{col}  {props if props else ''}")
    out = os.path.join(live_dir, "level_objects.txt")
    os.makedirs(live_dir, exist_ok=True)
    with open(out, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print("described", out)
    sys.exit(0)


# ---------------------------------------------------------------------------------------------
# Edits.

ops = json.load(open(command, encoding="utf-8"))
if isinstance(ops, dict):
    ops = ops.get("ops", [])
player = read_player()
spawn_obj, spawn = spawn_point()
applied, skipped = [], []


def unique_name(name):
    base = name if name.startswith("Live") else "Live" + name
    n, i = base, 2
    while n in bpy.data.objects:
        n, i = f"{base}{i}", i + 1
    return n


def make_material(name, color, checker):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    c = list(color or [0.6, 0.6, 0.65])
    m.node_tree.nodes.get("Principled BSDF").inputs["Base Color"].default_value = (c[0], c[1], c[2], 1.0)
    m["apo_checker"] = float(0.6 if checker is None else checker)
    return m


def axis_rotation(axis):
    # Blender primitives point along Blender Z (= game Y).
    return {"y": Euler((0, 0, 0)), "x": Euler((0, math.radians(90), 0)), "z": Euler((math.radians(90), 0, 0))}[axis]


def check_clear(box, what):
    """Raises if a geometry box (Blender coords) is too close to the player or the spawn."""
    if player is not None and contains(box, player, CLEARANCE):
        raise ValueError(f"{what} is within {CLEARANCE:.0f} m of the player")
    if spawn is not None and contains(box, spawn + Vector((0, 0, 1)), 2.0):
        raise ValueError(f"{what} is at the spawn")


def check_gravity(box, what):
    if player is not None and contains(box, player, 1.0):
        raise ValueError(f"{what} would change gravity on the player right now")
    if spawn is not None and contains(box, spawn, 1.0):
        raise ValueError(f"{what} would change gravity at the spawn")


def check_bounds(obj):
    lo, hi = aabb(obj)
    if (hi - lo).length > MAX_SIZE * 1.8:
        raise ValueError(f"{obj.name} would be larger than {MAX_SIZE:.0f} m")
    if ((lo + hi) / 2).length > MAX_DIST:
        raise ValueError(f"{obj.name} would be more than {MAX_DIST:.0f} m from the origin")


def find(name):
    o = bpy.data.objects.get(name)
    if o is None:
        raise ValueError(f"no object named {name}")
    if o.get("apo_spawn"):
        raise ValueError("the spawn is never edited")
    return o


def clamp_gravity(o):
    o["apo_strength"] = max(5.0, min(60.0, float(o.get("apo_strength", 25.0))))
    o["apo_radius"] = max(0.0, min(150.0, float(o.get("apo_radius", 10.0))))
    o["apo_blend"] = max(0.0, min(20.0, float(o.get("apo_blend", 3.0))))


def add_gravity(name, kind, center_b, radius, strength, blend, priority=0, length=0.0, half=None):
    e = bpy.data.objects.new(name, None)
    e.location = center_b
    if half:
        e.scale = (half[0], half[2], half[1])  # game half sizes -> Blender axes
    e["apo_gravity"] = kind
    e["apo_radius"] = float(radius)
    e["apo_strength"] = float(strength)
    e["apo_blend"] = float(blend)
    if priority:
        e["apo_priority"] = int(priority)
    if length:
        e["apo_length"] = float(length)
    clamp_gravity(e)
    scene.collection.objects.link(e)
    bpy.context.view_layer.update()
    try:
        check_gravity(gravity_reach(e), f"gravity {name}")
    except ValueError:
        bpy.data.objects.remove(e)
        raise
    return e


def finish_new(o, op):
    o.data.materials.append(make_material(o.name + "Mat", op.get("color"), op.get("checker")))
    if op.get("smooth", op["op"] in ("sphere", "cylinder", "torus")):
        for p in o.data.polygons:
            p.use_smooth = True
    if op.get("collide") is False:
        o["apo_collide"] = 0
    bpy.context.view_layer.update()
    try:
        check_bounds(o)
        check_clear(aabb(o), o.name)
    except ValueError:
        bpy.data.objects.remove(o)
        raise


def apply(op):
    kind = op["op"]
    if kind in ("box", "sphere", "cylinder", "torus"):
        name = unique_name(op["name"])
        c = g2b(op["center"])
        if kind == "box":
            sx, sy, sz = op["size"]
            bpy.ops.mesh.primitive_cube_add(size=2, location=c)
            o = bpy.context.object
            o.scale = (sx / 2, sz / 2, sy / 2)
            o.rotation_euler = Euler((0, 0, math.radians(op.get("yaw_deg", 0.0))))
            m = op.get("motion")
            if m:
                o["apo_motion"] = m["type"]
                o["apo_axis"] = list(g2b(m.get("axis", [0, 1, 0])).normalized())
                if m["type"] == "slide":
                    o["apo_amplitude"] = float(max(0.5, min(30.0, m.get("amplitude", 4.0))))
                    o["apo_period"] = float(max(1.0, min(30.0, m.get("period", 5.0))))
                else:
                    o["apo_rate"] = float(max(-3.0, min(3.0, m.get("rate", 0.5))))
        elif kind == "sphere":
            bpy.ops.mesh.primitive_uv_sphere_add(segments=48, ring_count=24, radius=op["radius"], location=c)
            o = bpy.context.object
        elif kind == "cylinder":
            bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=op["radius"], depth=op["length"], location=c,
                                                rotation=axis_rotation(op.get("axis", "y")))
            o = bpy.context.object
        else:
            bpy.ops.mesh.primitive_torus_add(major_radius=op["major"], minor_radius=op["minor"], major_segments=48,
                                             minor_segments=16, location=c, rotation=axis_rotation(op.get("axis", "y")))
            o = bpy.context.object
        o.name = name
        o.data.name = name
        finish_new(o, op)
        g = op.get("gravity")
        if g and kind == "sphere":
            try:
                add_gravity(name + "Gravity", "point", c, g.get("radius", op["radius"] * 2.5), g.get("strength", 25.0),
                            g.get("blend", 4.0), g.get("priority", 0))
            except ValueError as e:
                bpy.data.objects.remove(o)
                raise ValueError(f"{e} (planet {name} not added)")
        return f"added {kind} {name}"
    if kind == "entity":
        ek = op["kind"]
        if ek not in ("shard", "core", "checkpoint", "hazard", "launchpad", "healthup"):
            raise ValueError(f"unknown entity kind {ek}")
        name = unique_name(op["name"])
        c = g2b(op["center"])
        if ek in ("hazard", "launchpad"):
            check_clear((c - Vector((1.5,) * 3), c + Vector((1.5,) * 3)), name)
        e = bpy.data.objects.new(name, None)
        e.location = c
        e["apo_entity"] = ek
        if "radius" in op:
            e["apo_radius"] = float(max(0.2, min(5.0, op["radius"])))
        if ek == "launchpad":
            e["apo_speed"] = float(max(8.0, min(45.0, op.get("speed", 25.0))))
            d = g2b(op.get("dir", [0, 1, 0])).normalized()
            e.rotation_mode = "QUATERNION"
            e.rotation_quaternion = Vector((0, 0, 1)).rotation_difference(d)
        scene.collection.objects.link(e)
        return f"added {ek} {name}"
    if kind == "gravity":
        name = unique_name(op["name"])
        add_gravity(name, op.get("type", "point"), g2b(op["center"]), op.get("radius", 10.0), op.get("strength", 25.0),
                    op.get("blend", 3.0), op.get("priority", 0), op.get("length", 0.0), op.get("half_size"))
        return f"added gravity {name}"

    o = find(op["name"])
    is_gravity = bool(o.get("apo_gravity"))
    before = gravity_reach(o) if is_gravity else aabb(o)
    check = check_gravity if is_gravity else check_clear
    if kind != "color":  # a colour change moves nothing
        check(before, o.name)  # never touch what the player is standing on or inside
    # A planet's gravity field sits on its centre: moving, scaling or deleting the planet takes
    # the field along.
    companions = [] if is_gravity or kind == "color" else [
        g for g in scene.objects
        if g.get("apo_gravity") and (g.matrix_world.translation - o.matrix_world.translation).length < 0.1]
    for g in companions:
        check_gravity(gravity_reach(g), g.name)
    if kind == "delete":
        for g in companions:
            bpy.data.objects.remove(g)
        bpy.data.objects.remove(o)
        return f"deleted {op['name']}" + (f" and {len(companions)} gravity field(s)" if companions else "")
    if kind == "color":
        if o.type != "MESH":
            raise ValueError(f"{o.name} has no material")
        o.data.materials.clear()
        o.data.materials.append(make_material(o.name + "Mat", op.get("color"), op.get("checker")))
        return f"recoloured {o.name}"
    moved = [o] + companions
    saved = [(m, m.location.copy(), m.scale.copy(), m.get("apo_radius")) for m in moved]
    if kind == "move":
        delta = (g2b(op["to"]) - o.location) if "to" in op else g2b(op["by"])
        for m in moved:
            m.location = m.location + delta
    elif kind == "scale":
        f = float(op["factor"])
        if not 0.25 <= f <= 4.0:
            raise ValueError("scale factor must be 0.25..4")
        for m in moved:
            m.scale = m.scale * f
            if m.get("apo_gravity"):
                m["apo_radius"] = float(m.get("apo_radius", 0)) * f
                clamp_gravity(m)
    else:
        raise ValueError(f"unknown op {kind}")
    bpy.context.view_layer.update()
    try:
        for m in moved:
            if m.get("apo_gravity"):
                check_gravity(gravity_reach(m), m.name)
            else:
                check_bounds(m)
                check_clear(aabb(m), m.name)
    except ValueError:
        for m, loc, scale, radius in saved:
            m.location, m.scale = loc, scale
            if radius is not None:
                m["apo_radius"] = radius
        raise
    return f"{kind} {o.name}" + (f" with {len(companions)} gravity field(s)" if companions else "")


for i, op in enumerate(ops):
    if i >= MAX_OPS:
        skipped.append({"op": op, "why": f"more than {MAX_OPS} edits in one batch"})
        continue
    try:
        applied.append(apply(op))
    except (ValueError, KeyError, TypeError) as e:
        skipped.append({"op": op, "why": str(e)})

if applied:
    os.makedirs(history_dir, exist_ok=True)
    stamp = time.strftime("%Y%m%d-%H%M%S")
    shutil.copyfile(glb_path, os.path.join(history_dir, f"{level_name}_{stamp}.glb"))
    tmp = os.path.join(history_dir, "_export_tmp.glb")  # not in the levels folder: auto-bake would see it
    bpy.ops.export_scene.gltf(filepath=tmp, export_format="GLB", export_extras=True, export_yup=True, export_apply=True)
    os.replace(tmp, glb_path)

report({"applied": applied, "skipped": skipped,
        "player": b2g(player) if player is not None else None})
