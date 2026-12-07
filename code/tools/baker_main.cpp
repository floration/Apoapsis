// bake.exe: the offline asset baker (M4). Turns Blender glTF exports into .pak levels.
//
//   bake.exe <source dir> <output dir>
//
// Every <name>.glb in the source directory becomes <name>.pak in the output directory (skipped
// when the .pak is newer than both the .glb and bake.exe). What it reads from the glTF:
//   - every mesh primitive (triangles) with its node's world transform: render geometry, and
//     collision unless the object has the custom property apo_collide = 0;
//   - material base colour (linear) per primitive; material custom property apo_checker sets the
//     checker strength (default 0.6);
//   - empties (nodes without a mesh) with custom properties, exported by Blender as glTF extras:
//       apo_gravity = "point" | "inverted" | "planar" | "line" | "ring" | "box" | "directional"
//           apo_radius, apo_strength (25), apo_priority (0), apo_blend (2), apo_length;
//           the empty's scale gives the half extents of planar / directional / box fields
//       apo_spawn = 1: the player spawn (its -Z axis, after Blender's Y-up conversion, is the facing)
// Only the C++ standard library and the Windows SDK, like the game.

#include "platform/win32_include.h"

#include "core/core_cfg.cpp"
#include "core/core_json.cpp"
#include "core/core_log.cpp"
#include "platform/win32_files.cpp"

#include <cstdio>

#include "core/core_math.h"
#include "core/pak.h"
#include "physics/gravity.h"
#include "game/entities.h"
#include "game/powerups.h"
#include "core/level_list.h"
#include "physics/collision.h"

static void stdout_sink(LogLevel level, const char* message) {
    printf("%s%s\n", level == LOG_ERROR ? "ERROR " : level == LOG_WARN ? "WARN  " : "", message);
}
static void assert_handler(const char* expr, const char* file, int line) {
    printf("ASSERT %s (%s:%d)\n", expr, file, line);
    ExitProcess(3);
}

// ---------------------------------------------------------------------------------------------

struct Glb {
    const JsonValue* json;
    const u8* bin;
    u64 bin_size;
};

static bool glb_open(Arena* arena, const FileData* f, Glb* out, char* err, u32 cap) {
    const u8* d = f->data;
    if (f->size < 20 || memcmp(d, "glTF", 4) != 0) {
        snprintf(err, cap, "not a .glb file");
        return false;
    }
    u32 version, length;
    memcpy(&version, d + 4, 4);
    memcpy(&length, d + 8, 4);
    if (version != 2 || length > f->size) {
        snprintf(err, cap, "unsupported glTF version %u or truncated file", version);
        return false;
    }
    u64 at = 12;
    out->json = nullptr;
    out->bin = nullptr;
    out->bin_size = 0;
    while (at + 8 <= length) {
        u32 chunk_len, chunk_type;
        memcpy(&chunk_len, d + at, 4);
        memcpy(&chunk_type, d + at + 4, 4);
        at += 8;
        if (at + chunk_len > length) break;
        if (chunk_type == 0x4E4F534Au) {  // "JSON"
            out->json = json_parse(arena, (const char*)d + at, chunk_len, err, cap);
            if (!out->json) return false;
        } else if (chunk_type == 0x004E4942u) {  // "BIN\0"
            out->bin = d + at;
            out->bin_size = chunk_len;
        }
        at += (chunk_len + 3) & ~3u;
    }
    if (!out->json) {
        snprintf(err, cap, "no JSON chunk");
        return false;
    }
    return true;
}

// Reads element i of an accessor as up to 4 floats (integers are converted, not normalised).
struct Accessor {
    const u8* base;
    u32 count, comps, comp_type, stride;
};

static bool accessor_open(const Glb* g, u32 index, Accessor* a) {
    const JsonValue* acc = json_at(json_get(g->json, "accessors"), index);
    if (!acc) return false;
    const JsonValue* view = json_at(json_get(g->json, "bufferViews"), (u32)json_number(json_get(acc, "bufferView"), -1));
    if (!view || !g->bin) return false;
    const char* type = json_string(json_get(acc, "type"), "");
    a->comps = strcmp(type, "SCALAR") == 0 ? 1 : strcmp(type, "VEC2") == 0 ? 2 : strcmp(type, "VEC3") == 0 ? 3 : strcmp(type, "VEC4") == 0 ? 4 : 0;
    a->comp_type = (u32)json_number(json_get(acc, "componentType"), 0);
    a->count = (u32)json_number(json_get(acc, "count"), 0);
    u32 comp_size = a->comp_type == 5126 || a->comp_type == 5125 ? 4 : a->comp_type == 5123 || a->comp_type == 5122 ? 2 : 1;
    u64 offset = (u64)json_number(json_get(view, "byteOffset"), 0) + (u64)json_number(json_get(acc, "byteOffset"), 0);
    a->stride = (u32)json_number(json_get(view, "byteStride"), 0);
    if (!a->stride) a->stride = comp_size * a->comps;
    if (!a->comps || offset + (u64)a->stride * (a->count ? a->count - 1 : 0) + comp_size * a->comps > g->bin_size) return false;
    a->base = g->bin + offset;
    return true;
}

static f32 accessor_get(const Accessor* a, u32 i, u32 c) {
    const u8* p = a->base + (u64)a->stride * i;
    switch (a->comp_type) {
        case 5126: { f32 v; memcpy(&v, p + c * 4, 4); return v; }
        case 5125: { u32 v; memcpy(&v, p + c * 4, 4); return (f32)v; }
        case 5123: { u16 v; memcpy(&v, p + c * 2, 2); return (f32)v; }
        case 5122: { i16 v; memcpy(&v, p + c * 2, 2); return (f32)v; }
        case 5121: return (f32)p[c];
        case 5120: return (f32)(i8)p[c];
    }
    return 0.0f;
}

static u32 accessor_index(const Accessor* a, u32 i) {
    const u8* p = a->base + (u64)a->stride * i;
    if (a->comp_type == 5125) { u32 v; memcpy(&v, p, 4); return v; }
    if (a->comp_type == 5123) { u16 v; memcpy(&v, p, 2); return v; }
    return p[0];
}

static mat4 node_local_matrix(const JsonValue* node) {
    const JsonValue* m = json_get(node, "matrix");
    if (m && m->count == 16) {
        mat4 r;
        for (u32 i = 0; i < 16; ++i) r.m[i] = (f32)json_number(json_at(m, i), 0);
        return r;
    }
    const JsonValue* t = json_get(node, "translation");
    const JsonValue* q = json_get(node, "rotation");
    const JsonValue* s = json_get(node, "scale");
    vec3 tv = t ? V3((f32)json_number(json_at(t, 0), 0), (f32)json_number(json_at(t, 1), 0), (f32)json_number(json_at(t, 2), 0)) : V3(0, 0, 0);
    quat qv = q ? quat{(f32)json_number(json_at(q, 0), 0), (f32)json_number(json_at(q, 1), 0), (f32)json_number(json_at(q, 2), 0), (f32)json_number(json_at(q, 3), 1)} : quat_identity();
    vec3 sv = s ? V3((f32)json_number(json_at(s, 0), 1), (f32)json_number(json_at(s, 1), 1), (f32)json_number(json_at(s, 2), 1)) : V3(1, 1, 1);
    return mat4_trs(tv, quat_normalize(qv), sv);
}

// Rotation part of a TRS matrix as a quaternion (columns normalised first).
static quat matrix_rotation(const mat4& m, vec3* scale) {
    vec3 c0 = V3(m.m[0], m.m[1], m.m[2]), c1 = V3(m.m[4], m.m[5], m.m[6]), c2 = V3(m.m[8], m.m[9], m.m[10]);
    *scale = V3(length(c0), length(c1), length(c2));
    c0 = normalize_or(c0, V3(1, 0, 0));
    c1 = normalize_or(c1, V3(0, 1, 0));
    c2 = normalize_or(c2, V3(0, 0, 1));
    f32 tr = c0.x + c1.y + c2.z;
    quat q;
    if (tr > 0.0f) {
        f32 s = sqrtf32(tr + 1.0f) * 2.0f;
        q = {(c1.z - c2.y) / s, (c2.x - c0.z) / s, (c0.y - c1.x) / s, 0.25f * s};
    } else if (c0.x > c1.y && c0.x > c2.z) {
        f32 s = sqrtf32(1.0f + c0.x - c1.y - c2.z) * 2.0f;
        q = {0.25f * s, (c1.x + c0.y) / s, (c2.x + c0.z) / s, (c1.z - c2.y) / s};
    } else if (c1.y > c2.z) {
        f32 s = sqrtf32(1.0f + c1.y - c0.x - c2.z) * 2.0f;
        q = {(c1.x + c0.y) / s, 0.25f * s, (c2.y + c1.z) / s, (c2.x - c0.z) / s};
    } else {
        f32 s = sqrtf32(1.0f + c2.z - c0.x - c1.y) * 2.0f;
        q = {(c2.x + c0.z) / s, (c2.y + c1.z) / s, 0.25f * s, (c0.y - c1.x) / s};
    }
    return quat_normalize(q);
}

// ---------------------------------------------------------------------------------------------

#define BAKE_MAX_VERTS (1u << 20)
#define BAKE_MAX_INDICES (3u << 20)
#define BAKE_MAX_SUBMESHES 1024
#define BAKE_MAX_FIELDS 64

struct Level {
    PakVertex* verts;
    u32 vert_count;
    u32* indices;
    u32 index_count;
    PakSubmesh submeshes[BAKE_MAX_SUBMESHES];
    u32 submesh_count;
    PakGravity fields[BAKE_MAX_FIELDS];
    u32 field_count;
    PakSpawn spawn;
    bool has_spawn;
    PakKinematic kin[16];
    u32 kin_count;
    PakEntity entities[512];
    u32 entity_count;
    u32 warnings;
};

static const JsonValue* extras_of(const JsonValue* node) { return json_get(node, "extras"); }

static vec3 blender_dir(const JsonValue* arr, vec3 fallback) {
    // Custom-property vectors are in Blender's Z-up axes: (x, y, z) -> game (x, z, -y).
    if (!arr || arr->count < 3) return fallback;
    vec3 b = V3((f32)json_number(json_at(arr, 0), 0), (f32)json_number(json_at(arr, 1), 0), (f32)json_number(json_at(arr, 2), 0));
    return normalize_or(V3(b.x, b.z, -b.y), fallback);
}

static void bake_mesh(const Glb* g, const JsonValue* node, const mat4& world, Level* lv) {
    const JsonValue* mesh = json_at(json_get(g->json, "meshes"), (u32)json_number(json_get(node, "mesh"), -1));
    if (!mesh) return;
    const char* name = json_string(json_get(node, "name"), "?");
    // Moving platforms: a cube (Blender's default 2 m cube, scaled) with apo_motion becomes a
    // kinematic box instead of static geometry.
    const char* motion = json_string(json_get(extras_of(node), "apo_motion"), nullptr);
    if (motion) {
        if (lv->kin_count >= ARRAY_COUNT(lv->kin)) {
            LOGW("%s: too many moving platforms", name);
            lv->warnings++;
            return;
        }
        const JsonValue* ex = extras_of(node);
        PakKinematic* k = &lv->kin[lv->kin_count++];
        memset(k, 0, sizeof(*k));
        vec3 scale;
        quat rot = matrix_rotation(world, &scale);
        k->motion = strcmp(motion, "spin") == 0 ? 1u : 0u;
        k->center[0] = world.m[12], k->center[1] = world.m[13], k->center[2] = world.m[14];
        k->rot[0] = rot.x, k->rot[1] = rot.y, k->rot[2] = rot.z, k->rot[3] = rot.w;
        k->half[0] = scale.x, k->half[1] = scale.y, k->half[2] = scale.z;  // a 2 m cube scaled by s has half size s
        vec3 axis = blender_dir(json_get(ex, "apo_axis"), k->motion ? V3(0, 1, 0) : V3(1, 0, 0));
        k->axis[0] = axis.x, k->axis[1] = axis.y, k->axis[2] = axis.z;
        k->amplitude = (f32)json_number(json_get(ex, "apo_amplitude"), 4);
        k->period = (f32)json_number(json_get(ex, "apo_period"), 6);
        k->rate = (f32)json_number(json_get(ex, "apo_rate"), 0.6);
        k->color[0] = k->color[1] = k->color[2] = 0.8f;
        k->color[3] = 0.6f;
        const JsonValue* prim = json_at(json_get(mesh, "primitives"), 0);
        const JsonValue* mat = json_at(json_get(g->json, "materials"), (u32)json_number(json_get(prim, "material"), -1));
        const JsonValue* bc = json_get(json_get(mat, "pbrMetallicRoughness"), "baseColorFactor");
        for (u32 i = 0; i < 3 && bc; ++i) k->color[i] = (f32)json_number(json_at(bc, i), 0.8);
        return;
    }
    u32 collide = (u32)json_number(json_get(extras_of(node), "apo_collide"), json_number(json_get(json_get(mesh, "extras"), "apo_collide"), 1));
    // Phase walls (the Phase Cloak passes through) and water (solid only for Frost Skates).
    u32 flags = 0;
    if (json_number(json_get(extras_of(node), "apo_phase"), 0) != 0) flags |= COLL_PHASE;
    if (json_number(json_get(extras_of(node), "apo_water"), 0) != 0) flags |= COLL_WATER;
    mat4 inv;
    mat4_inverse(world, &inv);
    mat4 normal_m = mat4_transpose(inv);
    f32 det_sign = 1.0f;
    {
        const f32* m = world.m;
        f32 det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
        det_sign = det < 0.0f ? -1.0f : 1.0f;
    }
    const JsonValue* prims = json_get(mesh, "primitives");
    for (u32 pi = 0; pi < (prims ? prims->count : 0); ++pi) {
        const JsonValue* prim = json_at(prims, pi);
        if ((u32)json_number(json_get(prim, "mode"), 4) != 4) {
            LOGW("%s: primitive %u is not triangles; skipped", name, pi);
            lv->warnings++;
            continue;
        }
        const JsonValue* attrs = json_get(prim, "attributes");
        Accessor pos, nrm, idx;
        bool has_pos = accessor_open(g, (u32)json_number(json_get(attrs, "POSITION"), -1), &pos);
        bool has_nrm = accessor_open(g, (u32)json_number(json_get(attrs, "NORMAL"), -1), &nrm);
        bool has_idx = accessor_open(g, (u32)json_number(json_get(prim, "indices"), -1), &idx);
        if (!has_pos || pos.comps != 3) {
            LOGW("%s: primitive %u has no positions; skipped", name, pi);
            lv->warnings++;
            continue;
        }
        u32 tri_indices = has_idx ? idx.count : pos.count;
        if (lv->vert_count + pos.count > BAKE_MAX_VERTS || lv->index_count + tri_indices > BAKE_MAX_INDICES ||
            lv->submesh_count >= BAKE_MAX_SUBMESHES) {
            LOGE("%s: level too big", name);
            lv->warnings++;
            return;
        }
        u32 base = lv->vert_count;
        for (u32 i = 0; i < pos.count; ++i) {
            vec3 p = mat4_transform_point(world, V3(accessor_get(&pos, i, 0), accessor_get(&pos, i, 1), accessor_get(&pos, i, 2)));
            vec3 n = has_nrm ? normalize_or(mat4_transform_dir(normal_m, V3(accessor_get(&nrm, i, 0), accessor_get(&nrm, i, 1), accessor_get(&nrm, i, 2))), V3(0, 1, 0))
                             : V3(0, 1, 0);
            PakVertex* v = &lv->verts[lv->vert_count++];
            v->pos[0] = p.x, v->pos[1] = p.y, v->pos[2] = p.z;
            v->normal[0] = n.x, v->normal[1] = n.y, v->normal[2] = n.z;
        }
        PakSubmesh* sm = &lv->submeshes[lv->submesh_count++];
        memset(sm, 0, sizeof(*sm));
        sm->first_index = lv->index_count;
        for (u32 i = 0; i + 2 < tri_indices; i += 3) {
            u32 a = has_idx ? accessor_index(&idx, i) : i, b = has_idx ? accessor_index(&idx, i + 1) : i + 1,
                c = has_idx ? accessor_index(&idx, i + 2) : i + 2;
            if (a >= pos.count || b >= pos.count || c >= pos.count) continue;
            if (det_sign < 0.0f) {  // a mirrored object: keep triangles counter-clockwise from outside
                u32 t = b;
                b = c;
                c = t;
            }
            lv->indices[lv->index_count++] = base + a;
            lv->indices[lv->index_count++] = base + b;
            lv->indices[lv->index_count++] = base + c;
        }
        sm->index_count = lv->index_count - sm->first_index;
        sm->collide = collide;
        sm->flags = flags;
        sm->color[0] = sm->color[1] = sm->color[2] = 0.8f;
        sm->color[3] = 0.6f;
        const JsonValue* mat = json_at(json_get(g->json, "materials"), (u32)json_number(json_get(prim, "material"), -1));
        if (mat) {
            const JsonValue* bc = json_get(json_get(mat, "pbrMetallicRoughness"), "baseColorFactor");
            for (u32 k = 0; k < 3 && bc; ++k) sm->color[k] = (f32)json_number(json_at(bc, k), 0.8);
            sm->color[3] = (f32)json_number(json_get(json_get(mat, "extras"), "apo_checker"), 0.6);
        }
    }
}

// levels.txt next to the .glb files: warp targets bake to indices into it.
static char g_level_names[64][LEVEL_NAME_MAX];
static u32 g_level_count;

static void bake_empty(const JsonValue* node, const mat4& world, Level* lv) {
    const JsonValue* ex = extras_of(node);
    if (!ex) return;
    const char* name = json_string(json_get(node, "name"), "?");
    vec3 scale;
    quat rot = matrix_rotation(world, &scale);
    vec3 pos = V3(world.m[12], world.m[13], world.m[14]);
    if (json_number(json_get(ex, "apo_spawn"), 0) != 0) {
        vec3 fwd = quat_rotate(rot, V3(0, 0, -1));
        lv->spawn = {{pos.x, pos.y, pos.z}, std::atan2(-fwd.x, -fwd.z)};
        lv->has_spawn = true;
    }
    const char* ent = json_string(json_get(ex, "apo_entity"), nullptr);
    if (ent) {
        u32 type = entity_type_from_name(ent);
        if (type == ENT_TYPE_COUNT) {
            LOGW("%s: unknown apo_entity '%s'", name, ent);
            lv->warnings++;
        } else if (lv->entity_count < ARRAY_COUNT(lv->entities)) {
            PakEntity* e = &lv->entities[lv->entity_count++];
            vec3 up = quat_rotate(rot, V3(0, 1, 0));
            e->type = type;
            e->pos[0] = pos.x, e->pos[1] = pos.y, e->pos[2] = pos.z;
            e->dir[0] = up.x, e->dir[1] = up.y, e->dir[2] = up.z;
            e->radius = (f32)json_number(json_get(ex, "apo_radius"), entity_default_radius(type));
            e->value = (f32)json_number(json_get(ex, "apo_speed"), 20);
            if (type == ENT_POWERUP) {  // apo_power names the powerup (game/powerups.h)
                const char* pw = json_string(json_get(ex, "apo_power"), "");
                u32 kind = power_kind_from_name(pw);
                if (kind == POWER_NONE) {
                    LOGW("%s: apo_entity 'powerup' needs apo_power = one of %s (got '%s')", name, power_name_list(), pw);
                    lv->warnings++;
                }
                e->value = (f32)kind;
            }
            if (type == ENT_GOAL) e->value = (f32)json_number(json_get(ex, "apo_gold"), 60);  // par seconds
            if (type == ENT_BOSS) {
                const char* kind = json_string(json_get(ex, "apo_boss"), "strider");
                u32 k = boss_kind_from_name(kind);
                if (k == BOSS_KIND_COUNT) {
                    LOGW("%s: unknown apo_boss '%s'", name, kind);
                    lv->warnings++;
                    k = 0;
                }
                e->value = (f32)k;
            }
        }
    }
    // Hub doors: apo_warp = "<level name>", apo_cores = Cores needed to open it.
    const char* warp = json_string(json_get(ex, "apo_warp"), nullptr);
    if (warp && lv->entity_count < ARRAY_COUNT(lv->entities)) {
        i32 index = level_list_find(g_level_names, g_level_count, warp);
        if (index < 0) LOGW("%s: apo_warp '%s' is not in levels.txt (yet); the door stays shut", name, warp);
        u32 cores = (u32)maxf((f32)json_number(json_get(ex, "apo_cores"), 0), 0.0f);
        PakEntity* e = &lv->entities[lv->entity_count++];
        vec3 up = quat_rotate(rot, V3(0, 1, 0));
        e->type = ENT_WARP;
        e->pos[0] = pos.x, e->pos[1] = pos.y, e->pos[2] = pos.z;
        e->dir[0] = up.x, e->dir[1] = up.y, e->dir[2] = up.z;
        e->radius = (f32)json_number(json_get(ex, "apo_radius"), entity_default_radius(ENT_WARP));
        e->value = warp_value(index < 0 ? WARP_NO_LEVEL : (u32)index, cores);
    }
    const char* kind = json_string(json_get(ex, "apo_gravity"), nullptr);
    if (!kind) return;
    u32 shape = strcmp(kind, "point") == 0         ? GRAV_POINT
                : strcmp(kind, "inverted") == 0    ? GRAV_INV_SPHERE
                : strcmp(kind, "planar") == 0      ? GRAV_PLANAR
                : strcmp(kind, "line") == 0        ? GRAV_LINE
                : strcmp(kind, "ring") == 0        ? GRAV_RING
                : strcmp(kind, "box") == 0         ? GRAV_ROUNDED_BOX
                : strcmp(kind, "directional") == 0 ? GRAV_DIRECTIONAL
                                                   : 0xFFFFFFFFu;
    if (shape == 0xFFFFFFFFu) {
        LOGW("%s: unknown apo_gravity '%s'", name, kind);
        lv->warnings++;
        return;
    }
    if (lv->field_count >= BAKE_MAX_FIELDS) {
        LOGW("%s: too many gravity fields", name);
        lv->warnings++;
        return;
    }
    PakGravity* f = &lv->fields[lv->field_count++];
    memset(f, 0, sizeof(*f));
    f->shape = shape;
    f->priority = (i32)json_number(json_get(ex, "apo_priority"), 0);
    f->center[0] = pos.x, f->center[1] = pos.y, f->center[2] = pos.z;
    f->rot[0] = rot.x, f->rot[1] = rot.y, f->rot[2] = rot.z, f->rot[3] = rot.w;
    f->half[0] = scale.x, f->half[1] = scale.y, f->half[2] = scale.z;
    f->length = (f32)json_number(json_get(ex, "apo_length"), 0);
    f->radius = (f32)json_number(json_get(ex, "apo_radius"), 0);
    f->strength = (f32)json_number(json_get(ex, "apo_strength"), 25);
    f->blend = (f32)json_number(json_get(ex, "apo_blend"), 2);
}

static void bake_node(const Glb* g, u32 index, const mat4& parent, Level* lv, u32 depth) {
    const JsonValue* node = json_at(json_get(g->json, "nodes"), index);
    if (!node || depth > 64) return;
    mat4 world = parent * node_local_matrix(node);
    if (json_get(node, "mesh")) bake_mesh(g, node, world, lv);
    else bake_empty(node, world, lv);
    const JsonValue* kids = json_get(node, "children");
    for (u32 i = 0; i < (kids ? kids->count : 0); ++i) bake_node(g, (u32)json_number(json_at(kids, i), -1), world, lv, depth + 1);
}

static bool write_pak(const wchar_t* path, const Level* lv) {
    struct Blob {
        const char* name;
        const void* data;
        u32 size;
    } blobs[] = {
        {PAK_LEVEL_VERTICES, lv->verts, lv->vert_count * (u32)sizeof(PakVertex)},
        {PAK_LEVEL_INDICES, lv->indices, lv->index_count * 4},
        {PAK_LEVEL_SUBMESHES, lv->submeshes, lv->submesh_count * (u32)sizeof(PakSubmesh)},
        {PAK_LEVEL_GRAVITY, lv->fields, lv->field_count * (u32)sizeof(PakGravity)},
        {PAK_LEVEL_SPAWN, &lv->spawn, lv->has_spawn ? (u32)sizeof(PakSpawn) : 0},
        {PAK_LEVEL_KINEMATIC, lv->kin, lv->kin_count * (u32)sizeof(PakKinematic)},
        {PAK_LEVEL_ENTITIES, lv->entities, lv->entity_count * (u32)sizeof(PakEntity)},
    };
    PakHeader h = {PAK_MAGIC, PAK_VERSION, (u32)ARRAY_COUNT(blobs), 0};
    PakEntry entries[ARRAY_COUNT(blobs)] = {};
    u32 offset = (u32)(sizeof(PakHeader) + sizeof(entries));
    for (u32 i = 0; i < ARRAY_COUNT(blobs); ++i) {
        strncpy(entries[i].name, blobs[i].name, sizeof(entries[i].name) - 1);
        entries[i].offset = offset;
        entries[i].size = blobs[i].size;
        offset += (blobs[i].size + 15) & ~15u;
    }
    wchar_t tmp[MAX_PATH];
    wsprintfW(tmp, L"%s.tmp", path);
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD w;
    bool ok = WriteFile(f, &h, sizeof(h), &w, nullptr) && WriteFile(f, entries, sizeof(entries), &w, nullptr);
    static const u8 zeros[16] = {};
    for (u32 i = 0; i < ARRAY_COUNT(blobs) && ok; ++i) {
        if (blobs[i].size) ok = WriteFile(f, blobs[i].data, blobs[i].size, &w, nullptr) != 0;
        u32 pad = ((blobs[i].size + 15) & ~15u) - blobs[i].size;
        if (pad && ok) ok = WriteFile(f, zeros, pad, &w, nullptr) != 0;
    }
    CloseHandle(f);
    if (ok) ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(tmp);
    return ok;
}

static bool bake_file(Arena* scratch, const wchar_t* src, const wchar_t* dst) {
    u64 mark = scratch->used;
    FileData f;
    if (!win32_read_file(scratch, src, &f)) {
        LOGE("cannot read %ls", src);
        return false;
    }
    char err[256];
    Glb g;
    if (!glb_open(scratch, &f, &g, err, sizeof(err))) {
        LOGE("%ls: %s", src, err);
        scratch->used = mark;
        return false;
    }
    static Level lv;
    memset(&lv, 0, sizeof(lv));
    lv.verts = (PakVertex*)arena_push(scratch, sizeof(PakVertex) * BAKE_MAX_VERTS, 16);
    lv.indices = (u32*)arena_push(scratch, 4ull * BAKE_MAX_INDICES, 16);
    const JsonValue* scenes = json_get(g.json, "scenes");
    const JsonValue* scene = json_at(scenes, (u32)json_number(json_get(g.json, "scene"), 0));
    const JsonValue* roots = json_get(scene, "nodes");
    for (u32 i = 0; i < (roots ? roots->count : 0); ++i) bake_node(&g, (u32)json_number(json_at(roots, i), -1), mat4_identity(), &lv, 0);
    if (!lv.has_spawn) {
        LOGW("%ls: no empty with apo_spawn = 1; spawning at the origin", src);
        lv.warnings++;
    }
    bool ok = write_pak(dst, &lv);
    LOGI("%ls -> %ls: %u vertices, %u triangles, %u submeshes, %u gravity fields, %u moving, %u entities%s%s", src, dst, lv.vert_count,
         lv.index_count / 3, lv.submesh_count, lv.field_count, lv.kin_count, lv.entity_count, lv.has_spawn ? ", spawn" : "", ok ? "" : "  WRITE FAILED");
    scratch->used = mark;
    return ok && lv.warnings == 0;
}

int wmain(int argc, wchar_t** argv) {
    log_set_sink(stdout_sink);
    core_set_assert_handler(assert_handler);
    if (argc < 3) {
        printf("usage: bake.exe <source dir> <output dir>\n");
        return 2;
    }
    u64 size = MEGABYTES(512);
    u8* mem = (u8*)VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!mem) return 1;
    Arena scratch;
    arena_init(&scratch, mem, size);
    CreateDirectoryW(argv[2], nullptr);
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    u64 exe_time = 0;
    win32_file_time(exe, &exe_time);
    {
        // The level order (for warps). A newer levels.txt re-bakes everything, like a newer bake.exe.
        wchar_t list[MAX_PATH];
        wsprintfW(list, L"%s\\levels.txt", argv[1]);
        static char text[16384];
        u64 got = 0;
        HANDLE h = CreateFileW(list, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD n = 0;
            if (ReadFile(h, text, sizeof(text) - 1, &n, nullptr)) got = n;
            CloseHandle(h);
        }
        text[got] = 0;
        g_level_count = level_list_parse(text, g_level_names, ARRAY_COUNT(g_level_names));
        u64 list_time = 0;
        if (win32_file_time(list, &list_time) && list_time > exe_time) exe_time = list_time;
    }

    wchar_t pattern[MAX_PATH];
    wsprintfW(pattern, L"%s\\*.glb", argv[1]);
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW(pattern, &fd);
    u32 baked = 0, skipped = 0, failed = 0;
    if (find != INVALID_HANDLE_VALUE) {
        do {
            wchar_t src[MAX_PATH], dst[MAX_PATH];
            wsprintfW(src, L"%s\\%s", argv[1], fd.cFileName);
            wsprintfW(dst, L"%s\\%s", argv[2], fd.cFileName);
            lstrcpyW(dst + lstrlenW(dst) - 4, L".pak");
            u64 src_time = 0, dst_time = 0;
            win32_file_time(src, &src_time);
            if (win32_file_time(dst, &dst_time) && dst_time > src_time && dst_time > exe_time) {
                skipped++;
                continue;
            }
            if (bake_file(&scratch, src, dst)) baked++;
            else failed++;
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    printf("[bake] %u baked, %u up to date, %u with problems\n", baked, skipped, failed);
    return failed ? 1 : 0;
}
