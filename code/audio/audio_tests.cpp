// Unit tests for the 3D audio mixer (offline, no device): HRTF direction follows the listener's
// full orientation, Doppler math, fade-in/out and silence.

#include "audio/audio.h"
#include "core/core_test.h"

struct AudioTestRig {
    void* memory;
    Arena arena;
    AudioMixer* mixer;
    AudioScene scene;
    f32 out[AUDIO_BLOCK_FRAMES * 2];
};

static bool rig_open(AudioTestRig* r) {
    memset(r, 0, sizeof(*r));
    u64 size = MEGABYTES(8);  // one 1 s table per SoundId
    r->memory = VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!r->memory) return false;
    arena_init(&r->arena, r->memory, size);
    r->mixer = arena_push_struct<AudioMixer>(&r->arena);
    r->scene.listener_rot = quat_identity();
    return audio_mixer_init(r->mixer, &r->arena);
}

static void rig_close(AudioTestRig* r) {
    if (r->memory) VirtualFree(r->memory, 0, MEM_RELEASE);
}

static void rig_one(AudioTestRig* r, vec3 pos, u32 sound) {
    r->scene.emitter_count = 1;
    SoundEmitter& e = r->scene.emitters[0];
    e = {};
    e.id = 7;
    e.sound = sound;
    e.pos = pos;
    e.gain = 1.0f;
    e.pitch = 1.0f;
}

// Left and right energy over `blocks` blocks after a warm-up block.
static void rig_energy(AudioTestRig* r, u32 blocks, f64* left, f64* right) {
    *left = *right = 0.0;
    audio_mixer_render(r->mixer, &r->scene, r->out, AUDIO_BLOCK_FRAMES);
    for (u32 b = 0; b < blocks; ++b) {
        audio_mixer_render(r->mixer, &r->scene, r->out, AUDIO_BLOCK_FRAMES);
        for (u32 i = 0; i < AUDIO_BLOCK_FRAMES; ++i) {
            *left += (f64)r->out[2 * i] * r->out[2 * i];
            *right += (f64)r->out[2 * i + 1] * r->out[2 * i + 1];
        }
    }
}

static void test_audio_hrtf_direction(TestContext* t) {
    AudioTestRig* r = (AudioTestRig*)VirtualAlloc(nullptr, sizeof(AudioTestRig), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    TEST_CHECK(t, r != nullptr);
    if (!r) return;
    TEST_CHECK(t, rig_open(r));
    f64 l, rr;
    // Listener at the origin looking down -Z with +Y up: +X is on the right.
    rig_one(r, V3(5, 0, 0), SOUND_WHINE);
    rig_energy(r, 8, &l, &rr);
    TEST_CHECK(t, rr > 2.0 * l);
    TEST_CHECK(t, rr > 1e-3);

    // Gravity flipped the player: same forward, up = -Y. Now +X is on the LEFT.
    AudioTestRig* r2 = r;
    r2->mixer->slots[0].id = 0;
    r2->scene.listener_rot = quat_axis_angle(V3(0, 0, 1), PI32);  // roll 180 degrees
    rig_energy(r2, 8, &l, &rr);
    TEST_CHECK(t, l > 2.0 * rr);

    // Turned around (yaw 180): +X is on the left as well.
    r2->scene.listener_rot = quat_axis_angle(V3(0, 1, 0), PI32);
    rig_energy(r2, 8, &l, &rr);
    TEST_CHECK(t, l > 2.0 * rr);

    // Nothing in the scene: silence, and the voice is released.
    r2->scene.emitter_count = 0;
    audio_mixer_render(r2->mixer, &r2->scene, r2->out, AUDIO_BLOCK_FRAMES);
    audio_mixer_render(r2->mixer, &r2->scene, r2->out, AUDIO_BLOCK_FRAMES);
    f32 peak = 0;
    for (u32 i = 0; i < AUDIO_BLOCK_FRAMES * 2; ++i) peak = maxf(peak, absf(r2->out[i]));
    TEST_CHECK(t, peak == 0.0f);
    TEST_CHECK(t, r2->mixer->slots[0].id == 0);
    rig_close(r);
    VirtualFree(r, 0, MEM_RELEASE);
}

static void test_audio_doppler(TestContext* t) {
    vec3 o = V3(0, 0, 0), z = V3(0, 0, 0);
    // Emitter 100 m ahead coming at us at 34.3 m/s: 343 / (343 - 34.3) = 1.111.
    TEST_NEAR(t, audio_doppler_factor(o, z, V3(0, 0, -100), V3(0, 0, 34.3f), 343.0f, 1.0f), 343.0 / (343.0 - 34.3), 1e-4);
    // Receding.
    TEST_NEAR(t, audio_doppler_factor(o, z, V3(0, 0, -100), V3(0, 0, -34.3f), 343.0f, 1.0f), 343.0 / (343.0 + 34.3), 1e-4);
    // Listener running toward a still emitter: (343 + 34.3) / 343 = 1.1.
    TEST_NEAR(t, audio_doppler_factor(o, V3(0, 0, -34.3f), V3(0, 0, -100), z, 343.0f, 1.0f), 1.1, 1e-4);
    // Sideways motion gives no shift; scale 0 turns it off; supersonic input stays bounded.
    TEST_NEAR(t, audio_doppler_factor(o, z, V3(0, 0, -100), V3(50, 0, 0), 343.0f, 1.0f), 1.0, 1e-5);
    TEST_NEAR(t, audio_doppler_factor(o, z, V3(0, 0, -100), V3(0, 0, 100), 343.0f, 0.0f), 1.0, 1e-6);
    f32 f = audio_doppler_factor(o, z, V3(0, 0, -100), V3(0, 0, 5000), 343.0f, 1.0f);
    TEST_CHECK(t, f <= 4.0f && f >= 1.0f);
}

static void test_audio_finite_output(TestContext* t) {
    AudioTestRig* r = (AudioTestRig*)VirtualAlloc(nullptr, sizeof(AudioTestRig), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    TEST_CHECK(t, r != nullptr);
    if (!r) return;
    TEST_CHECK(t, rig_open(r));
    // Many loud emitters, one exactly at the listener, one NaN position: output stays finite and limited.
    r->scene.emitter_count = RENDER_MAX_EMITTERS;
    for (u32 i = 0; i < RENDER_MAX_EMITTERS; ++i) {
        SoundEmitter& e = r->scene.emitters[i];
        e = {};
        e.id = i + 1;
        e.sound = i % SOUND_COUNT;
        e.pos = V3((f32)i - 16.0f, 0.5f, -2.0f);
        e.vel = V3(0, 0, (f32)i * 10.0f);
        e.gain = 4.0f;
        e.pitch = 1.0f;
    }
    r->scene.emitters[0].pos = V3(0, 0, 0);
    r->scene.emitters[1].pos = V3(NAN, 0, 0);
    bool finite = true;
    f32 peak = 0.0f;
    for (u32 b = 0; b < 20; ++b) {
        audio_mixer_render(r->mixer, &r->scene, r->out, AUDIO_BLOCK_FRAMES);
        for (u32 i = 0; i < AUDIO_BLOCK_FRAMES * 2; ++i) {
            if (!std::isfinite(r->out[i])) finite = false;
            peak = maxf(peak, absf(r->out[i]));
        }
    }
    TEST_CHECK(t, finite);
    TEST_CHECK(t, peak <= 1.0f);
    TEST_CHECK(t, r->mixer->active_voices == RENDER_MAX_EMITTERS - 1);  // the NaN one is skipped
    rig_close(r);
    VirtualFree(r, 0, MEM_RELEASE);
}

// One-shot sounds fit their table and play exactly once: after their length the mixer is silent
// even while the emitter is still in the scene (the Core chime used to loop).
static void test_audio_oneshots_end(TestContext* t) {
    static AudioTestRig r;
    TEST_CHECK(t, rig_open(&r));
    for (u32 s = SOUND_FIRST_ONESHOT; s < SOUND_COUNT; ++s) {
        TEST_CHECK(t, r.mixer->lengths[s] > 0 && r.mixer->lengths[s] <= AUDIO_SOUND_FRAMES);
        rig_one(&r, V3(2, 0, 0), s);
        r.scene.emitters[0].id = 100 + s;
        u32 blocks = AUDIO_SOUND_FRAMES / AUDIO_BLOCK_FRAMES + 40;  // longer than a whole table
        f64 tail = 0.0;
        for (u32 b = 0; b < blocks; ++b) {
            audio_mixer_render(r.mixer, &r.scene, r.out, AUDIO_BLOCK_FRAMES);
            if (b >= blocks - 20)
                for (u32 i = 0; i < AUDIO_BLOCK_FRAMES * 2; ++i) tail += (f64)r.out[i] * r.out[i];
        }
        TEST_CHECK(t, tail < 1e-9);
        r.scene.emitter_count = 0;
        audio_mixer_render(r.mixer, &r.scene, r.out, AUDIO_BLOCK_FRAMES);
    }
    rig_close(&r);
}

static const TestCase g_audio_tests[] = {
    {"audio_oneshots_end", test_audio_oneshots_end},
    {"audio_hrtf_direction", test_audio_hrtf_direction},
    {"audio_doppler", test_audio_doppler},
    {"audio_finite_output", test_audio_finite_output},
};
