#pragma once
// Own vector / quaternion / matrix library (no GLM, no DirectXMath).
//
// Conventions
// - Right-handed world. For the camera, view space looks down -Z with +Y up and +X right.
// - mat4 is column-major: element (row r, column c) is m[c * 4 + r]. Vectors are columns,
//   so a transform applies as M * v and A * B applies B first.
// - quat is (x, y, z, w) with w the scalar part; a * b applies b first.
// - Projection is Vulkan style: clip y points down, depth 0..1, and we use reverse-Z
//   with an infinite far plane (near maps to depth 1, infinity to 0).

#include <cmath>

#include "core/core_types.h"

constexpr f32 PI32 = 3.14159265358979323846f;
constexpr f32 TAU32 = 6.28318530717958647692f;

inline f32 deg_to_rad(f32 d) { return d * (PI32 / 180.0f); }
inline f32 rad_to_deg(f32 r) { return r * (180.0f / PI32); }
inline f32 minf(f32 a, f32 b) { return a < b ? a : b; }
inline f32 maxf(f32 a, f32 b) { return a > b ? a : b; }
inline f32 clampf(f32 v, f32 lo, f32 hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline f32 absf(f32 v) { return v < 0.0f ? -v : v; }
inline f32 lerpf(f32 a, f32 b, f32 t) { return a + (b - a) * t; }
inline f32 sqrtf32(f32 v) { return std::sqrt(v); }

// ---------------------------------------------------------------------------------------------
// vec2 / vec3 / vec4

struct vec2 {
    f32 x, y;
};
struct vec3 {
    f32 x, y, z;
    f32& operator[](int i) { return (&x)[i]; }
    f32 operator[](int i) const { return (&x)[i]; }
};
struct vec4 {
    f32 x, y, z, w;
};

inline vec2 V2(f32 x, f32 y) { return {x, y}; }
inline vec3 V3(f32 x, f32 y, f32 z) { return {x, y, z}; }
inline vec4 V4(f32 x, f32 y, f32 z, f32 w) { return {x, y, z, w}; }
inline vec4 V4(vec3 v, f32 w) { return {v.x, v.y, v.z, w}; }
inline vec3 xyz(vec4 v) { return {v.x, v.y, v.z}; }

inline vec2 operator+(vec2 a, vec2 b) { return {a.x + b.x, a.y + b.y}; }
inline vec2 operator-(vec2 a, vec2 b) { return {a.x - b.x, a.y - b.y}; }
inline vec2 operator*(vec2 a, f32 s) { return {a.x * s, a.y * s}; }
inline f32 dot(vec2 a, vec2 b) { return a.x * b.x + a.y * b.y; }
inline f32 length(vec2 a) { return sqrtf32(dot(a, a)); }

inline vec3 operator+(vec3 a, vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline vec3 operator-(vec3 a, vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline vec3 operator-(vec3 a) { return {-a.x, -a.y, -a.z}; }
inline vec3 operator*(vec3 a, f32 s) { return {a.x * s, a.y * s, a.z * s}; }
inline vec3 operator*(f32 s, vec3 a) { return {a.x * s, a.y * s, a.z * s}; }
inline vec3 operator/(vec3 a, f32 s) { return a * (1.0f / s); }
inline vec3 hadamard(vec3 a, vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
inline vec3& operator+=(vec3& a, vec3 b) { a = a + b; return a; }
inline vec3& operator-=(vec3& a, vec3 b) { a = a - b; return a; }
inline vec3& operator*=(vec3& a, f32 s) { a = a * s; return a; }

inline f32 dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline vec3 cross(vec3 a, vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline f32 length_sq(vec3 a) { return dot(a, a); }
inline f32 length(vec3 a) { return sqrtf32(dot(a, a)); }
inline vec3 lerp(vec3 a, vec3 b, f32 t) { return a + (b - a) * t; }

// Returns `fallback` when v is (near) zero length instead of producing NaNs.
inline vec3 normalize_or(vec3 v, vec3 fallback) {
    f32 len_sq = dot(v, v);
    if (len_sq < 1e-20f) return fallback;
    return v * (1.0f / sqrtf32(len_sq));
}
inline vec3 normalize_or_zero(vec3 v) { return normalize_or(v, V3(0, 0, 0)); }

// Component of v along unit vector n, and the remainder in n's perpendicular plane.
inline vec3 project_onto(vec3 v, vec3 n_unit) { return n_unit * dot(v, n_unit); }
inline vec3 reject_from(vec3 v, vec3 n_unit) { return v - n_unit * dot(v, n_unit); }

// Two unit vectors that, with unit n, form a right-handed orthonormal basis (t, b, n).
// Duff et al. 2017, "Building an Orthonormal Basis, Revisited".
inline void basis_from_normal(vec3 n, vec3* t, vec3* b) {
    f32 sign = n.z >= 0.0f ? 1.0f : -1.0f;
    f32 a = -1.0f / (sign + n.z);
    f32 bb = n.x * n.y * a;
    *t = V3(1.0f + sign * n.x * n.x * a, sign * bb, -sign * n.x);
    *b = V3(bb, sign + n.y * n.y * a, -n.y);
}

inline vec4 operator+(vec4 a, vec4 b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
inline vec4 operator-(vec4 a, vec4 b) { return {a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; }
inline vec4 operator*(vec4 a, f32 s) { return {a.x * s, a.y * s, a.z * s, a.w * s}; }
inline f32 dot(vec4 a, vec4 b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }

// ---------------------------------------------------------------------------------------------
// quat

struct quat {
    f32 x, y, z, w;
};

inline quat quat_identity() { return {0, 0, 0, 1}; }

inline quat quat_axis_angle(vec3 axis_unit, f32 radians) {
    f32 h = radians * 0.5f;
    f32 s = std::sin(h);
    return {axis_unit.x * s, axis_unit.y * s, axis_unit.z * s, std::cos(h)};
}

inline quat operator*(quat a, quat b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
}

inline f32 dot(quat a, quat b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
inline quat quat_conjugate(quat q) { return {-q.x, -q.y, -q.z, q.w}; }

inline quat quat_normalize(quat q) {
    f32 len_sq = dot(q, q);
    if (len_sq < 1e-20f) return quat_identity();
    f32 inv = 1.0f / sqrtf32(len_sq);
    return {q.x * inv, q.y * inv, q.z * inv, q.w * inv};
}

inline vec3 quat_rotate(quat q, vec3 v) {
    vec3 u = V3(q.x, q.y, q.z);
    vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}

// Shortest-path spherical interpolation.
inline quat quat_slerp(quat a, quat b, f32 t) {
    f32 d = dot(a, b);
    if (d < 0.0f) {
        b = {-b.x, -b.y, -b.z, -b.w};
        d = -d;
    }
    if (d > 0.9995f) {
        quat r = {lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.z, b.z, t), lerpf(a.w, b.w, t)};
        return quat_normalize(r);
    }
    f32 theta = std::acos(d);
    f32 sin_theta = std::sin(theta);
    f32 wa = std::sin((1.0f - t) * theta) / sin_theta;
    f32 wb = std::sin(t * theta) / sin_theta;
    return {a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb};
}

// Minimal rotation taking unit vector `from` onto unit vector `to`. This is the parallel
// transport step the camera uses when body up changes between gravity fields.
inline quat quat_from_to(vec3 from, vec3 to) {
    f32 d = dot(from, to);
    if (d < -0.999999f) {
        vec3 axis = cross(V3(1, 0, 0), from);
        if (length_sq(axis) < 1e-6f) axis = cross(V3(0, 1, 0), from);
        return quat_axis_angle(normalize_or_zero(axis), PI32);
    }
    vec3 c = cross(from, to);
    return quat_normalize({c.x, c.y, c.z, 1.0f + d});
}

// ---------------------------------------------------------------------------------------------
// mat4 (column-major)

struct mat4 {
    f32 m[16];
};

inline mat4 mat4_identity() {
    mat4 r = {};
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

inline mat4 operator*(const mat4& a, const mat4& b) {
    mat4 r;
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            f32 s = 0.0f;
            for (int k = 0; k < 4; ++k) s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    }
    return r;
}

inline vec4 operator*(const mat4& a, vec4 v) {
    return {
        a.m[0] * v.x + a.m[4] * v.y + a.m[8] * v.z + a.m[12] * v.w,
        a.m[1] * v.x + a.m[5] * v.y + a.m[9] * v.z + a.m[13] * v.w,
        a.m[2] * v.x + a.m[6] * v.y + a.m[10] * v.z + a.m[14] * v.w,
        a.m[3] * v.x + a.m[7] * v.y + a.m[11] * v.z + a.m[15] * v.w,
    };
}

inline vec3 mat4_transform_point(const mat4& a, vec3 p) { return xyz(a * V4(p, 1.0f)); }
inline vec3 mat4_transform_dir(const mat4& a, vec3 d) { return xyz(a * V4(d, 0.0f)); }

inline mat4 mat4_transpose(const mat4& a) {
    mat4 r;
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) r.m[c * 4 + row] = a.m[row * 4 + c];
    return r;
}

inline mat4 mat4_translation(vec3 t) {
    mat4 r = mat4_identity();
    r.m[12] = t.x;
    r.m[13] = t.y;
    r.m[14] = t.z;
    return r;
}

inline mat4 mat4_scale(vec3 s) {
    mat4 r = mat4_identity();
    r.m[0] = s.x;
    r.m[5] = s.y;
    r.m[10] = s.z;
    return r;
}

inline mat4 mat4_from_quat(quat q) {
    f32 xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    f32 xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    f32 wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    mat4 r = mat4_identity();
    r.m[0] = 1.0f - 2.0f * (yy + zz);
    r.m[1] = 2.0f * (xy + wz);
    r.m[2] = 2.0f * (xz - wy);
    r.m[4] = 2.0f * (xy - wz);
    r.m[5] = 1.0f - 2.0f * (xx + zz);
    r.m[6] = 2.0f * (yz + wx);
    r.m[8] = 2.0f * (xz + wy);
    r.m[9] = 2.0f * (yz - wx);
    r.m[10] = 1.0f - 2.0f * (xx + yy);
    return r;
}

// Translation * Rotation * Scale.
inline mat4 mat4_trs(vec3 t, quat q, vec3 s) {
    mat4 r = mat4_from_quat(q);
    for (int i = 0; i < 3; ++i) {
        r.m[0 + i] *= s.x;
        r.m[4 + i] *= s.y;
        r.m[8 + i] *= s.z;
    }
    r.m[12] = t.x;
    r.m[13] = t.y;
    r.m[14] = t.z;
    return r;
}

// General inverse by cofactors. Returns false (and identity) for singular matrices.
inline bool mat4_inverse(const mat4& a, mat4* out) {
    const f32* m = a.m;
    f32 inv[16];
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];

    f32 det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (absf(det) < 1e-12f) {
        *out = mat4_identity();
        return false;
    }
    f32 inv_det = 1.0f / det;
    for (int i = 0; i < 16; ++i) out->m[i] = inv[i] * inv_det;
    return true;
}

// Reverse-Z, infinite far plane, Vulkan clip space (y down, depth 0..1).
// fov_y in radians. View-space points at z = -near map to depth 1; z -> -inf maps to 0.
inline mat4 mat4_perspective_reverse_z(f32 fov_y, f32 aspect, f32 near_z) {
    f32 f = 1.0f / std::tan(fov_y * 0.5f);
    mat4 r = {};
    r.m[0] = f / aspect;
    r.m[5] = -f;
    r.m[11] = -1.0f;
    r.m[14] = near_z;
    return r;
}

// Horizontal FOV (the FPS convention used in settings) to vertical FOV, both radians.
inline f32 fov_horizontal_to_vertical(f32 fov_x, f32 aspect) {
    return 2.0f * std::atan(std::tan(fov_x * 0.5f) / aspect);
}

// View matrix for a camera at `pos` whose orientation is `rot` (camera looks down its local -Z).
inline mat4 mat4_view(vec3 pos, quat rot) {
    mat4 r = mat4_from_quat(quat_conjugate(rot));
    vec3 t = quat_rotate(quat_conjugate(rot), -pos);
    r.m[12] = t.x;
    r.m[13] = t.y;
    r.m[14] = t.z;
    return r;
}
