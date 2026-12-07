# Cluster levels from a compact description (used by make_world_levels.py).
#
# A level is a chain of bodies (planetoids of different shapes). Each body after the first is
# placed relative to the previous one by a heading and a climb; the distance between them comes
# from their gravity reaches, so the void gap a launch has to cross stays short. Between
# consecutive bodies the builder puts a launch pad (tuned later by level_sim autotune), a
# checkpoint on the arrival side, a shard ring, and enemies; Cores go where the spec says.
#
# Body kinds and their parameters (sizes in metres):
#   sphere  r                     point gravity
#   box     half=(x, y, z), yaw   rounded-box gravity; a thin box is a slab walkable on both faces
#   log     r, length, axis       line gravity: run round it and along it
#   ring    major, minor, axis    ring gravity toward the tube's core circle
#   peanut  r, sep, axis          two overlapping spheres, a point field each
#   shell   r, opening            hollow sphere open at the top; inverted gravity inside
#   dome    (dressing only)
# Optional per body: mat=(r, g, b), checker, hazards=n, walkers=n, flyers=n, shards=n,
# movers=[...] (sliders / spinners in local offsets), extra=callable(L, body) for set pieces.

import math
import random

import bpy
from mathutils import Vector

from apo_level import UP


def _reach(b):
    k = b["kind"]
    if k == "sphere":
        return b.get("grav", max(b["r"] * 2.3, b["r"] + 8.0))
    if k == "box":
        return max(b["half"]) + b.get("grav", 9.0)
    if k == "log":
        return max(b["r"] + b.get("grav", 8.0), b["length"] / 2)
    if k == "ring":
        return b["major"] + b["minor"] + 7.0
    if k == "peanut":
        return b["r"] * 2.4 + b["sep"] / 2
    if k == "shell":
        return b["r"] * 2.1
    return 12.0


def _size(b):
    k = b["kind"]
    if k in ("sphere", "shell"):
        return b["r"]
    if k == "box":
        return max(b["half"])
    if k == "log":
        return max(b["r"], b["length"] / 2)
    if k == "ring":
        return b["major"] + b["minor"]
    if k == "peanut":
        return b["r"] + b["sep"] / 2
    return 6.0


def surface_toward(b, target, lift=0.0, height=0.0):
    """A point on body b's surface facing `target` (Blender coords), and the surface normal there.
    `lift` (0..1) tilts the direction toward world up."""
    c = Vector(b["center"])
    d = (Vector(target) - c)
    if d.length < 1e-6:
        d = UP.copy()
    d = (d.normalized() + UP * lift).normalized()
    k = b["kind"]
    if k in ("sphere", "shell"):
        return c + d * (b["r"] + height), d
    if k == "peanut":
        ax = Vector(b.get("axis", (1, 0, 0))).normalized()
        lobe = c + ax * (b["sep"] / 2) * (1 if d.dot(ax) >= 0 else -1)
        dd = (Vector(target) - lobe)
        dd = (dd.normalized() + UP * lift).normalized() if dd.length > 1e-6 else UP
        if dd.dot(ax) * (1 if d.dot(ax) >= 0 else -1) < -0.2:  # would be inside the other lobe
            dd = (dd - ax * dd.dot(ax)).normalized()
        return lobe + dd * (b["r"] + height), dd
    if k == "box":
        yaw = math.radians(b.get("yaw", 0.0))
        rot = Vector((math.cos(yaw), math.sin(yaw), 0)), Vector((-math.sin(yaw), math.cos(yaw), 0)), UP
        local = Vector((d.dot(rot[0]), d.dot(rot[1]), d.dot(rot[2])))
        h = Vector(b["half"])
        # The face the direction leaves through (largest ratio to the half size).
        ratios = [abs(local[i]) / max(h[i], 0.01) for i in range(3)]
        i = ratios.index(max(ratios))
        if i != 2 and h[2] < 1.5:  # a thin slab: never use its edge, use the top or bottom face
            i = 2
            if abs(local[2]) < 1e-3:
                local[2] = 1e-3
        n_local = Vector((0, 0, 0))
        n_local[i] = 1 if local[i] >= 0 else -1
        p_local = Vector((0, 0, 0))
        for j in range(3):
            if j == i:
                p_local[j] = h[j] * n_local[i]
            else:
                k = 0.85 if (i == 2 and h[2] < 1.5) else 0.6  # on a slab, toward its rim
                p_local[j] = max(-h[j] * k, min(h[j] * k, local[j] / max(ratios[i], 1e-6)))
        n = rot[0] * n_local.x + rot[1] * n_local.y + rot[2] * n_local.z
        p = c + rot[0] * p_local.x + rot[1] * p_local.y + rot[2] * p_local.z
        return p + n * height, n
    if k == "log":
        ax = Vector(b["axis"]).normalized()
        along = max(-(b["length"] / 2 - 2.0), min(b["length"] / 2 - 2.0, d.dot(ax) * b["length"]))
        radial = d - ax * d.dot(ax)
        if radial.length < 1e-3:
            radial = ax.orthogonal()
        n = radial.normalized()
        return c + ax * along + n * (b["r"] + height), n
    if k == "ring":
        ax = Vector(b["axis"]).normalized()
        flat = d - ax * d.dot(ax)
        if flat.length < 1e-3:
            flat = ax.orthogonal()
        on = c + flat.normalized() * b["major"]
        n = (Vector(target) - on)
        n = (n.normalized() + UP * lift).normalized() if n.length > 1e-6 else ax
        return on + n * (b["minor"] + height), n
    return c + d * 6.0, d


def make_body(L, b, mats):
    k, name, c = b["kind"], b["name"], Vector(b["center"])
    m = mats[b.get("mat", "main")] if isinstance(b.get("mat", "main"), str) else L.mat(name + "Mat", b["mat"], b.get("checker", 0.5))
    if k == "sphere":
        L.sphere(name, c, b["r"], m, grav_radius=_reach(b), strength=b.get("strength", 25.0))
    elif k == "box":
        L.box(name, c, b["half"], m, grav_radius=b.get("grav", 9.0), strength=b.get("strength", 25.0), yaw_deg=b.get("yaw", 0.0))
    elif k == "log":
        L.log(name, c, b["r"], b["length"], m, axis=b["axis"], grav_reach=b.get("grav", 8.0), strength=b.get("strength", 25.0))
    elif k == "ring":
        L.ring(name, c, b["major"], b["minor"], m, strength=b.get("strength", 25.0), axis=b["axis"])
    elif k == "peanut":
        ax = Vector(b.get("axis", (1, 0, 0))).normalized()
        L.peanut(name, [c - ax * b["sep"] / 2, c + ax * b["sep"] / 2], b["r"], m, strength=b.get("strength", 24.0))
    elif k == "shell":
        L.shell(name, c, b["r"], m, opening_deg=b.get("opening", 38.0))


def build(L, spec, seed=1):
    """spec: dict(mats={key: (rgb, checker)}, bodies=[...], cores=[(body index, where)],
    start_facing_deg). where: 'far' (side facing away from the previous body), 'top', 'bottom',
    'inside' (shells), or a callable(body) -> Blender point."""
    rnd = random.Random(seed)
    mats = {k: L.mat(f"{L.name}_{k}", v[0], v[1]) for k, v in spec["mats"].items()}
    hazard_mat = mats.get("hazard") or L.mat("Hazard", (0.85, 0.25, 0.15), 0.2)
    bodies = spec["bodies"]
    # Positions: chain each body off the previous one.
    for i, b in enumerate(bodies):
        b.setdefault("name", f"Body{i}")
        if i == 0:
            b["center"] = Vector(b.get("center", (0, 0, 0)))
            continue
        prev = bodies[b.get("from", i - 1)]
        head, climb = math.radians(b.get("heading", 0.0)), math.radians(b.get("climb", 0.0))
        dirv = Vector((math.sin(head) * math.cos(climb), math.cos(head) * math.cos(climb), math.sin(climb)))
        gap = b.get("gap", None)
        dist = _reach(prev) + _reach(b) - 8.0 if gap is None else _size(prev) + _size(b) + gap
        dist = max(dist, _size(prev) + _size(b) + 6.0)
        b["center"] = Vector(prev["center"]) + dirv * dist
    for b in bodies:
        make_body(L, b, mats)
    b0 = bodies[0]
    # Pads first, so spawn and checkpoints can keep clear of them.
    for i, b in enumerate(bodies):
        c = Vector(b["center"])
        if i > 0:
            prev = bodies[b.get("from", i - 1)]
            pp, pn = surface_toward(prev, c, lift=0.35)
            aim = None
            if b["kind"] == "ring":  # aim at the tube, not the empty middle
                aim = surface_toward(b, pp)[0]
            L.pad(f"Pad{i - 1}to{i}", pp, pn, [c] if b["kind"] != "peanut" else
                  [c - Vector(b.get("axis", (1, 0, 0))).normalized() * b["sep"] / 2,
                   c + Vector(b.get("axis", (1, 0, 0))).normalized() * b["sep"] / 2], aim=aim)
        if b.get("home") and i > 1:  # a pad back toward the start: to the nearest earlier body but the previous one
            back = min(bodies[:i - 1], key=lambda o: (Vector(o["center"]) - c).length)
            hp, hn = surface_toward(b, Vector(back["center"]), lift=0.2)
            L.pad(f"Pad{i}Home", hp, hn, [Vector(back["center"])],
                  aim=surface_toward(back, hp)[0] if back["kind"] == "ring" else None)
    # Spawn on top of the first body facing the second; checkpoints on each body's arrival side.
    # Both keep 4 m from every pad (a respawn onto a pad would launch you).
    pad_spots = [p for _, p, _, _ in L.pads]

    def clear_spot(b, toward, lift, height):
        """A surface spot near the side facing `toward` that is 4 m from every pad and outside the
        other bodies' gravity reach (where fields overlap, nobody stands still)."""
        c = Vector(b["center"])
        d0 = Vector(toward) - c
        best = None
        for lf in (lift, 0.0, 0.8, -0.5):
            for k in range(16):
                a = math.radians(22.5 * ((k + 1) // 2) * (1 if k % 2 else -1))
                d = Vector((d0.x * math.cos(a) - d0.y * math.sin(a), d0.x * math.sin(a) + d0.y * math.cos(a), d0.z))
                p, n = surface_toward(b, c + d, lift=lf, height=height)
                pad_clear = min([(p - q).length for q in pad_spots] or [99.0]) - 4.0
                field_clear = min([(p - Vector(o["center"])).length - _reach(o) for o in bodies if o is not b] or [99.0]) + 1.0
                score = min(pad_clear, field_clear)
                if score >= 0:
                    return p, n
                if best is None or score > best[2]:
                    best = (p, n, score)
        return best[0], best[1]

    sp, sn = clear_spot(b0, Vector(b0["center"]) + UP * 100 + Vector((0, -1, 0)), 0.0, 0.05)
    face = (Vector(bodies[1]["center"]) - Vector(b0["center"])) if len(bodies) > 1 else Vector((0, 1, 0))
    L.spawn(sp, facing_deg=math.degrees(math.atan2(-face.x, face.y)))
    pad_spots.append(sp)
    cp, _ = clear_spot(b0, Vector(b0["center"]) + UP * 100 + Vector((3, 0, 0)), 0.0, 1.05)
    L.ent("CheckpointStart", "checkpoint", cp)
    for i, b in enumerate(bodies):
        if i == 0:
            continue
        prev = bodies[b.get("from", i - 1)]
        ap, _ = clear_spot(b, Vector(prev["center"]), 0.5, 1.05)
        L.ent(f"Checkpoint{i}", "checkpoint", ap)
    # Shards, enemies, hazards, set pieces.
    for i, b in enumerate(bodies):
        c = Vector(b["center"])
        for s in range(b.get("shards", 6)):
            t = 2 * math.pi * s / max(1, b.get("shards", 6))
            target = c + Vector((math.cos(t), math.sin(t), 0.25)) * 100
            sp_, _ = surface_toward(b, target, height=1.0)
            L.ent(f"Shard{i}_{s}", "shard", sp_)
        for w in range(b.get("walkers", 0)):
            t = rnd.uniform(0, 2 * math.pi)
            wp, _ = surface_toward(b, c + Vector((math.cos(t), math.sin(t), rnd.uniform(-0.3, 0.8))) * 100, height=0.6)
            L.ent(f"Walker{i}_{w}", "walker", wp)
        for f in range(b.get("flyers", 0)):
            t = rnd.uniform(0, 2 * math.pi)
            fp, _ = surface_toward(b, c + Vector((math.cos(t), math.sin(t), 0.6)) * 100, height=5.0)
            L.ent(f"Flyer{i}_{f}", "flyer", fp)
        for h in range(b.get("hazards", 0)):
            t = 2 * math.pi * (h + 0.5) / max(1, b.get("hazards", 0)) + 0.4
            hp_, _ = surface_toward(b, c + Vector((math.cos(t), math.sin(t), -0.2)) * 100, height=0.7)
            L.rock(f"HazardRock{i}_{h}", hp_, 0.8, hazard_mat)["apo_collide"] = 0
            L.ent(f"Hazard{i}_{h}", "hazard", hp_)
        # Powerups (handoff "Powerups"): pickups on the surface, clear of pads and field overlaps.
        for k, kind in enumerate(b.get("powerups", [])):
            prev_c = Vector(bodies[i - 1]["center"]) if i > 0 else c + Vector((0, -50, 0))
            toward = c + (c - prev_c).normalized().cross(UP) * (1 if k % 2 == 0 else -1) * 100 + UP * 40
            pp_, _ = clear_spot(b, toward, 0.0, 1.2)
            L.ent(f"Power{i}_{k}_{kind}", "powerup", pp_, apo_power=kind)
        # Grapple anchors bridging the gap from the previous body: swing across instead of launching.
        if b.get("anchor_bridge") and i > 0:
            prev = bodies[i - 1]
            a0 = Vector(prev["center"])
            for k in (1, 2, 3):
                pt = a0.lerp(c, k / 4.0) + UP * (6.0 + 2.0 * (k == 2))
                L.ent(f"Anchor{i}_{k}", "anchor", pt)
                bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=1, radius=0.6, location=pt)
                L.finish(bpy.context.object, f"AnchorOrb{i}_{k}", L.mat("Anchor", (0.95, 0.85, 0.30), 0.1), collide=False)
        for k in range(b.get("anchors", 0)):  # anchors circling above the body
            t = 2 * math.pi * k / max(1, b.get("anchors", 0))
            pt, _ = surface_toward(b, c + Vector((math.cos(t), math.sin(t), 0.6)) * 100, height=7.0)
            L.ent(f"AnchorRing{i}_{k}", "anchor", pt)
            bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=1, radius=0.6, location=pt)
            L.finish(bpy.context.object, f"AnchorRingOrb{i}_{k}", L.mat("Anchor", (0.95, 0.85, 0.30), 0.1), collide=False)
        if b.get("extra"):
            b["extra"](L, b, mats)
    # Cores.
    for n, (i, where) in enumerate(spec.get("cores", [])):
        b = bodies[i]
        c = Vector(b["center"])
        prev_c = Vector(bodies[i - 1]["center"]) if i > 0 else c + Vector((0, -50, 0))
        if callable(where):
            p = where(b)
        elif where == "far":
            p, _ = surface_toward(b, c + (c - prev_c), height=1.6)
        elif where == "top":
            p, _ = surface_toward(b, c + UP * 100, height=1.6)
        elif where == "bottom":
            p, _ = surface_toward(b, c - UP * 100, height=1.6)
        elif where == "inside":
            p = c - UP * (b["r"] - 0.3 - 1.6)
        else:
            p, _ = surface_toward(b, c + Vector(where) * 100, height=1.6)
        L.ent(f"Core{n}", "core", p)
    add_goal(L, bodies)
    return bodies


def add_goal(L, bodies, gold=None):
    """Speed-challenge goal gate on the last body, on its flank (beside the route's arrival),
    facing along the surface. Par (gold) estimate: 10 s, plus 2.3 s per launch, plus about a
    third of a second per metre of body size (crossing each body at running speed)."""
    last = bodies[-1]
    c = Vector(last["center"])
    prev_c = Vector(bodies[-2]["center"]) if len(bodies) > 1 else c + Vector((0, -50, 0))
    arrive = (c - prev_c).normalized()
    side = arrive.cross(UP)
    if side.length < 1e-3:
        side = Vector((1, 0, 0))
    p, n = surface_toward(last, c + side.normalized() * 100 + UP * 30, height=1.6)
    tangent = (arrive - n * arrive.dot(n))
    if tangent.length < 1e-3:
        tangent = n.orthogonal()
    if gold is None:
        gold = 10.0 + 2.3 * (len(bodies) - 1) + sum(_size(b) for b in bodies) * 0.35
    g = L.ent("Goal", "goal", p, apo_gold=float(round(gold)))
    L.orient(g, tangent.normalized())
    return g


def boss_arena(L, world, kind, mats, **params):
    """A boss arena level: one body, a spawn and an apo_boss marker empty at the arena centre (the
    boss systems read it). Leaves the arena itself clear."""
    b = dict(kind=kind, name="Arena", center=(0, 0, 0), **params)
    make_body(L, b, mats)
    sp, _ = surface_toward(b, Vector((0, -1, 0.9)) * 100, height=0.05)
    L.spawn(sp, facing_deg=0)
    cp, _ = surface_toward(b, Vector((0.2, -1, 0.9)) * 100, height=1.05)
    L.ent("CheckpointArena", "checkpoint", cp)
    L.empty("BossMarker", (0, 0, 0), apo_boss=world)
    return b
