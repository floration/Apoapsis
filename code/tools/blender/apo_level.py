# Shared helpers for Apoapsis level generators (headless Blender). A generator does:
#
#   import sys, os; sys.path.append(os.path.dirname(__file__)); from apo_level import *
#   L = Level(out_path)                    # starts an empty scene
#   ... build with the helpers below ...
#   L.export()                             # applies pad tuning, writes the .glb and the pad list
#
# Coordinates are Blender's (Z up); the game is Y up: Blender (x, y, z) = game (x, z, -y).
# Gameplay data is custom properties on objects (see make_orbit_level.py for the full list).
#
# Launch pads: L.pad(...) records each pad and the body it should land on. L.export() writes
# code/tools/blender/tuning/<level>.pads.txt; code/tools/live/build_level.ps1 runs level_sim
# autotune on it and writes <level>.tuned.txt, which the next export applies by pad name.
# So a pad's speed and direction always come from the game's own movement code.

import math
import os

import bpy
from mathutils import Euler, Vector

UP = Vector((0, 0, 1))
HERE = os.path.dirname(os.path.abspath(__file__))
TUNING_DIR = os.path.join(HERE, "tuning")


def g2b(v):
    return Vector((v[0], -v[2], v[1]))


def b2g(v):
    return (v[0], v[2], -v[1])


class Level:
    def __init__(self, out_path):
        self.out_path = out_path
        self.name = os.path.splitext(os.path.basename(out_path))[0]
        bpy.ops.wm.read_factory_settings(use_empty=True)
        self.scene = bpy.context.scene
        self.pads = []  # (name, pad position, [target centres]) in Blender coordinates
        self.mats = {}

    # --- materials and objects --------------------------------------------------------------
    def mat(self, name, rgb, checker=0.5):
        if name in self.mats:
            return self.mats[name]
        m = bpy.data.materials.new(name)
        m.use_nodes = True
        m.node_tree.nodes.get("Principled BSDF").inputs["Base Color"].default_value = (rgb[0], rgb[1], rgb[2], 1.0)
        m["apo_checker"] = checker
        self.mats[name] = m
        return m

    def finish(self, obj, name, mat, smooth=False, collide=True):
        obj.name = name
        obj.data.name = name
        obj.data.materials.append(mat)
        if smooth:
            for p in obj.data.polygons:
                p.use_smooth = True
        if not collide:
            obj["apo_collide"] = 0
        return obj

    def empty(self, name, location, scale=(1, 1, 1), **props):
        e = bpy.data.objects.new(name, None)
        e.location = tuple(location)
        e.scale = scale
        for k, v in props.items():
            e[k] = v
        self.scene.collection.objects.link(e)
        return e

    def ent(self, name, kind, location, **props):
        return self.empty(name, location, apo_entity=kind, **props)

    def spawn(self, location, facing_deg=0.0):
        """facing_deg: rotation about Blender Z; 0 faces Blender +Y."""
        e = self.empty("Spawn", location, apo_spawn=1)
        e.rotation_euler = (0, 0, math.radians(facing_deg))
        return e

    def gravity(self, name, kind, center, radius, strength=25.0, blend=3.0, scale=(1, 1, 1), length=0.0, priority=0,
                rotation=None):
        props = dict(apo_gravity=kind, apo_radius=float(radius), apo_strength=float(strength), apo_blend=float(blend))
        if length:
            props["apo_length"] = float(length)
        if priority:
            props["apo_priority"] = int(priority)
        e = self.empty(name, center, scale, **props)
        if rotation is not None:
            e.rotation_mode = "QUATERNION"
            e.rotation_quaternion = rotation
        return e

    # --- placing things on surfaces ----------------------------------------------------------
    @staticmethod
    def surface(center, radius, lat, lon, height=0.0):
        la, lo = math.radians(lat), math.radians(lon)
        n = Vector((math.cos(la) * math.cos(lo), math.cos(la) * math.sin(lo), math.sin(la)))
        return Vector(center) + n * (radius + height), n

    @staticmethod
    def orient(obj, n):
        obj.rotation_mode = "QUATERNION"
        obj.rotation_quaternion = UP.rotation_difference(Vector(n).normalized())

    # --- planetoid shapes ----------------------------------------------------------------------
    def sphere(self, name, center, radius, mat, grav_radius=None, strength=25.0, segments=56):
        bpy.ops.mesh.primitive_uv_sphere_add(segments=segments, ring_count=segments // 2, radius=radius, location=center)
        o = self.finish(bpy.context.object, name, mat, smooth=True)
        self.gravity(name + "Gravity", "point", center, grav_radius or radius * 2.4, strength, 4.0)
        return o

    def box(self, name, center, half, mat, grav_radius=12.0, strength=26.0, yaw_deg=0.0):
        """A box planetoid: rounded-box gravity makes every face 'down' (a thin box is a slab
        walkable on both faces)."""
        bpy.ops.mesh.primitive_cube_add(size=2, location=center)
        o = self.finish(bpy.context.object, name, mat)
        o.scale = half
        o.rotation_euler = (0, 0, math.radians(yaw_deg))
        g = self.gravity(name + "Gravity", "box", center, grav_radius, strength, 4.0, scale=half)
        g.rotation_euler = (0, 0, math.radians(yaw_deg))
        return o

    def log(self, name, center, radius, length, mat, axis=(1, 0, 0), grav_reach=8.0, strength=26.0):
        """A cylinder planetoid with line gravity along its axis: run round it or along it.
        Capped ends are walkable too (the line field's ends round off)."""
        axis = Vector(axis).normalized()
        bpy.ops.mesh.primitive_cylinder_add(vertices=40, radius=radius, depth=length, location=center)
        o = self.finish(bpy.context.object, name, mat, smooth=True)
        self.orient(o, axis)
        g = self.gravity(name + "Gravity", "line", center, radius + grav_reach, strength, 3.0, length=length / 2)
        g.rotation_mode = "QUATERNION"
        # The line field runs along the empty's local Y in the game (Blender local Z after export).
        g.rotation_quaternion = UP.rotation_difference(axis)
        return o

    def ring(self, name, center, major, minor, mat, strength=26.0, axis=(0, 0, 1)):
        """A ring world (torus) with ring gravity toward the tube's core circle."""
        bpy.ops.mesh.primitive_torus_add(major_radius=major, minor_radius=minor, major_segments=72, minor_segments=20,
                                         location=center)
        o = self.finish(bpy.context.object, name, mat, smooth=True)
        self.orient(o, axis)
        g = self.gravity(name + "Gravity", "ring", center, minor + 9.0, strength, 3.0, length=major)
        g.rotation_mode = "QUATERNION"
        g.rotation_quaternion = UP.rotation_difference(Vector(axis).normalized())
        return o

    def peanut(self, name, centers, radius, mat, strength=24.0):
        """Overlapping spheres, each with its own point field: 'down' swings between lobes."""
        for i, c in enumerate(centers):
            self.sphere(f"{name}{i}", c, radius, mat, grav_radius=radius * 2.5, strength=strength, segments=48)

    def shell(self, name, center, radius, mat, opening_deg=40.0, thickness=0.6, strength=22.0, outside=True):
        """A hollow sphere with a round opening at the top. Inverted gravity inside pushes you
        onto the inner wall; with outside=True the outer surface has normal point gravity too
        (the inner field wins inside through priority)."""
        bpy.ops.mesh.primitive_uv_sphere_add(segments=56, ring_count=28, radius=radius, location=center)
        o = bpy.context.object
        cut = math.cos(math.radians(opening_deg))
        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.select_all(action="DESELECT")
        bpy.ops.object.mode_set(mode="OBJECT")
        for f in o.data.polygons:
            if f.center.normalized().z > cut:
                f.select = True
        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.delete(type="FACE")
        bpy.ops.object.mode_set(mode="OBJECT")
        mod = o.modifiers.new("Solidify", "SOLIDIFY")
        mod.thickness = thickness
        mod.offset = 0.0
        self.finish(o, name, mat, smooth=True)
        # Inverted field up to the wall's middle with a short blend: full strength on the inner
        # face, nothing on the outer face.
        self.gravity(name + "Inner", "inverted", center, radius, strength, 0.3, priority=2)
        if outside:
            self.gravity(name + "Outer", "point", center, radius * 2.2, strength, 3.0)
        return o

    def slider(self, name, center, half, mat, axis=(1, 0, 0), amplitude=4.0, period=5.0):
        """A moving platform (a box that slides back and forth)."""
        bpy.ops.mesh.primitive_cube_add(size=2, location=center)
        o = self.finish(bpy.context.object, name, mat)
        o.scale = half
        o["apo_motion"] = "slide"
        o["apo_axis"] = list(axis)
        o["apo_amplitude"] = float(amplitude)
        o["apo_period"] = float(period)
        return o

    def spinner(self, name, center, half, mat, axis=(0, 0, 1), rate=0.6):
        bpy.ops.mesh.primitive_cube_add(size=2, location=center)
        o = self.finish(bpy.context.object, name, mat)
        o.scale = half
        o["apo_motion"] = "spin"
        o["apo_axis"] = list(axis)
        o["apo_rate"] = float(rate)
        return o

    def wall(self, name, center, half, mat, yaw_deg=0.0, normal=None):
        """A plain box (walls for wall-runs and wall-jumps, steps, ledges). `normal` tilts the box
        so its local Z follows a surface normal."""
        bpy.ops.mesh.primitive_cube_add(size=2, location=center)
        o = self.finish(bpy.context.object, name, mat)
        o.scale = half
        if normal is not None:
            o.rotation_mode = "QUATERNION"
            o.rotation_quaternion = UP.rotation_difference(Vector(normal).normalized()) @ \
                Euler((0, 0, math.radians(yaw_deg))).to_quaternion()
        else:
            o.rotation_euler = (0, 0, math.radians(yaw_deg))
        return o

    def dome(self, name, base, normal, radius, mat, door_dir=(1, 0, 0), thickness=0.4):
        """A hollow half-sphere standing on a surface at `base` (facing `normal`), with a doorway on
        the `door_dir` side (in the dome's local frame before orienting: x is the door side)."""
        bpy.ops.mesh.primitive_uv_sphere_add(segments=40, ring_count=20, radius=radius, location=(0, 0, 0))
        o = bpy.context.object
        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.select_all(action="DESELECT")
        bpy.ops.object.mode_set(mode="OBJECT")
        d = Vector(door_dir).normalized()
        for f in o.data.polygons:
            c = f.center / radius
            door = c.dot(d) > 0.55 and c.z < 0.55
            f.select = c.z < -0.02 or door
        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.delete(type="FACE")
        bpy.ops.object.mode_set(mode="OBJECT")
        mod = o.modifiers.new("Solidify", "SOLIDIFY")
        mod.thickness = thickness
        o.location = Vector(base)
        self.orient(o, normal)
        return self.finish(o, name, mat, smooth=True)

    # --- dressing ------------------------------------------------------------------------------
    def tree(self, name, base, n, height=4.0, bark=None, leaves=None):
        bark = bark or self.mat("Bark", (0.45, 0.32, 0.22), 0.3)
        leaves = leaves or self.mat("Leaves", (0.25, 0.55, 0.28), 0.3)
        n = Vector(n).normalized()
        bpy.ops.mesh.primitive_cylinder_add(vertices=12, radius=0.45, depth=height, location=Vector(base) + n * (height / 2 - 0.2))
        self.orient(self.finish(bpy.context.object, name + "Trunk", bark, smooth=True), n)
        bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=2, radius=1.9, location=Vector(base) + n * (height + 0.9))
        self.finish(bpy.context.object, name + "Leaves", leaves)

    def rock(self, name, location, radius, mat=None):
        mat = mat or self.mat("Rock", (0.47, 0.46, 0.43), 0.6)
        bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=2, radius=radius, location=location)
        return self.finish(bpy.context.object, name, mat)

    def shard_ring(self, prefix, center, radius, axis=(0, 0, 1), count=8):
        """Shards on a circle of `radius` around `center` in the plane normal to `axis`."""
        axis = Vector(axis).normalized()
        a = axis.orthogonal().normalized()
        b = axis.cross(a)
        for i in range(count):
            t = 2 * math.pi * i / count
            self.ent(f"{prefix}{i}", "shard", Vector(center) + (a * math.cos(t) + b * math.sin(t)) * radius)

    def shard_line(self, prefix, start, end, count):
        for i in range(count):
            t = i / max(1, count - 1)
            self.ent(f"{prefix}{i}", "shard", Vector(start).lerp(Vector(end), t))

    # --- launch pads -----------------------------------------------------------------------------
    def pad(self, name, location, normal, targets, speed=30.0, aim=None):
        """A launch pad at `location` on a surface with `normal`, meant to land on the body whose
        gravity field centre(s) are `targets` (list of Blender points). Speed and direction come
        from the tuning file (build_level.ps1); until then it launches along the normal."""
        n = Vector(normal).normalized()
        e = self.ent(name, "launchpad", Vector(location) + n * 0.05, apo_speed=float(speed))
        self.orient(e, n)
        bpy.ops.mesh.primitive_cylinder_add(vertices=24, radius=1.4, depth=0.3, location=Vector(location) + n * 0.05)
        self.orient(self.finish(bpy.context.object, name + "Disc", self.mat("Pad", (0.30, 0.80, 1.00), 0.2)), n)
        self.pads.append((name, Vector(location) + n * 0.05, [Vector(t) for t in targets], aim))
        return e

    def pad_on_sphere(self, name, center, radius, toward, targets, lift_deg=20.0):
        """A pad on a sphere, on the side facing `toward` (raised by lift_deg of latitude)."""
        d = (Vector(toward) - Vector(center)).normalized()
        d = (d + UP * math.sin(math.radians(lift_deg))).normalized()
        return self.pad(name, Vector(center) + d * radius, d, targets)

    # --- export --------------------------------------------------------------------------------
    def export(self):
        os.makedirs(TUNING_DIR, exist_ok=True)
        with open(os.path.join(TUNING_DIR, self.name + ".pads.txt"), "w", encoding="utf-8") as f:
            f.write("# <pad> <pad x y z> <target centre x y z>... in game coordinates (written by apo_level.py)\n")
            for name, p, targets, aim in self.pads:
                vals = list(b2g(p))
                for t in targets:
                    vals += list(b2g(t))
                line = name + " " + " ".join(f"{v:.3f}" for v in vals)
                if aim is not None:  # aim point when it is not the field centre (a ring's tube)
                    line += " aim " + " ".join(f"{v:.3f}" for v in b2g(aim))
                f.write(line + "\n")
        tuned = os.path.join(TUNING_DIR, self.name + ".tuned.txt")
        applied = 0
        if os.path.exists(tuned):
            for line in open(tuned, encoding="utf-8"):
                parts = line.split()
                if len(parts) == 2 and parts[1] == "FAILED" and parts[0].endswith("Home") and parts[0] in bpy.data.objects:
                    # An optional return pad with no robust launch: leave it out of the level.
                    bpy.data.objects.remove(bpy.data.objects[parts[0]])
                    if parts[0] + "Disc" in bpy.data.objects:
                        bpy.data.objects.remove(bpy.data.objects[parts[0] + "Disc"])
                    print(f"dropped {parts[0]} (no robust launch)")
                    continue
                if len(parts) != 5 or parts[0] not in bpy.data.objects:
                    continue
                e = bpy.data.objects[parts[0]]
                e["apo_speed"] = float(parts[1])
                d = g2b([float(x) for x in parts[2:5]])
                self.orient(e, d)
                applied += 1
        bpy.ops.export_scene.gltf(filepath=self.out_path, export_format="GLB", export_extras=True, export_yup=True,
                                  export_apply=True)
        print(f"exported {self.out_path} ({len(self.pads)} pads, {applied} tuned)")
