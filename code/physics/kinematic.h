#pragma once
// Kinematic bodies (M2): moving and rotating platforms. Their pose is a pure function of
// simulation time, so replays stay exact. Each tick kin_update moves their collision triangles
// and works out their velocities; the player rides them (position and view carried along) and
// keeps the platform's velocity at the contact point when leaving it.

#include "physics/collision.h"

enum KinMotion : u32 {
    KIN_SLIDE = 0,  // center0 + axis * amplitude * sin(2 pi t / period)
    KIN_SPIN,       // rotates about axis (through center0) at `rate` rad/s
};

struct KinBody {
    u32 motion;
    vec3 center0;
    quat rot0;
    vec3 half;
    vec3 axis;  // unit
    f32 amplitude, period, rate;
    u32 first_tri;  // its 12 triangles in the collision world
    // Updated by kin_update:
    vec3 pos, prev_pos;
    quat rot, prev_rot;
    vec3 lin_vel, ang_vel;
};

#define KIN_MAX_BODIES 16

struct KinSet {
    u32 count;
    KinBody b[KIN_MAX_BODIES];
};

inline void kin_pose(const KinBody* k, f32 t, vec3* pos, quat* rot) {
    if (k->motion == KIN_SPIN) {
        *pos = k->center0;
        *rot = quat_normalize(quat_axis_angle(k->axis, k->rate * t) * k->rot0);
    } else {
        f32 s = k->period > 0.0f ? std::sin(TAU32 * t / k->period) : 0.0f;
        *pos = k->center0 + k->axis * (k->amplitude * s);
        *rot = k->rot0;
    }
}

// Poses for time t (and t - dt as the previous pose), velocities, and the moved triangles.
inline void kin_update(KinSet* ks, CollWorld* w, f32 t, f32 dt) {
    for (u32 i = 0; i < ks->count; ++i) {
        KinBody* k = &ks->b[i];
        kin_pose(k, t - dt, &k->prev_pos, &k->prev_rot);
        kin_pose(k, t, &k->pos, &k->rot);
        k->lin_vel = (k->pos - k->prev_pos) / dt;
        k->ang_vel = k->motion == KIN_SPIN ? k->axis * k->rate : V3(0, 0, 0);
        coll_write_box(w, k->first_tri, k->pos, k->half, k->rot);
    }
}

inline vec3 kin_point_velocity(const KinBody* k, vec3 p) { return k->lin_vel + cross(k->ang_vel, p - k->pos); }

// Where a point riding on the body since the previous tick is now, and the rotation it made.
inline vec3 kin_carry(const KinBody* k, vec3 p, quat* delta) {
    *delta = quat_normalize(k->rot * quat_conjugate(k->prev_rot));
    return k->pos + quat_rotate(*delta, p - k->prev_pos);
}
