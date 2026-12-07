#pragma once
// 3D audio (handoff "Audio"): an XAudio2 mastering voice fed by one stereo source voice, which a
// dedicated mixer thread fills in small blocks. Every emitter is binauralized with the owner's
// nanohrtf (code/audio/nanohrtf) relative to the camera's full orientation, so directions stay
// right when gravity turns the player upside down, and Doppler-shifted from the emitter's and
// listener's velocities by resampling its sound at the shifted rate.
//
// Nothing here allocates after init: sound tables, voice slots and mix buffers come from an arena.
// The game thread hands over the scene with audio_submit (a short lock and a copy); the mixer
// thread reads the newest scene once per block.

#include "core/core_arena.h"
#include "core/core_math.h"
#include "game/game_api.h"
#include "audio/nanohrtf/nanohrtf.h"

#define AUDIO_SAMPLE_RATE 48000u
#define AUDIO_BLOCK_FRAMES 240u  // 5 ms per block
#define AUDIO_SOUND_FRAMES 48000u  // every placeholder sound is a 1 s seamless loop

struct AudioTuning {
    f32 master_volume;   // 0..2
    f32 speed_of_sound;  // m/s
    f32 doppler_scale;   // 0 = off, 1 = physical, >1 exaggerated
    f32 rolloff_ref_m;   // full gain inside this distance, then 1/distance
    f32 max_distance_m;  // silent beyond this
};

AudioTuning audio_default_tuning();

struct AudioScene {
    vec3 listener_pos;
    quat listener_rot;  // camera rotation; the camera looks down local -Z, local +Y is up
    vec3 listener_vel;
    u32 emitter_count;
    SoundEmitter emitters[RENDER_MAX_EMITTERS];
};

struct AudioVoiceSlot {
    u32 id;      // 0 = free
    u32 sound;
    f64 phase;   // read position in the sound table, frames
    f32 rate;    // smoothed playback rate (Doppler * pitch)
    u32 blocks;  // blocks rendered so far (the first one fades in)
    bool seen;   // present in the latest scene
    vec3 last_pos;
    f32 last_gain;
    bool oneshot;   // plays once from the start and keeps playing after its emitter is gone
    bool finished;
    nhSource hrtf;
};

// The mixing core, usable without a device (the tests run it offline).
struct AudioMixer {
    f32* sounds[SOUND_COUNT];  // AUDIO_SOUND_FRAMES mono samples each
    u32 lengths[SOUND_COUNT];  // audible frames (one-shots end early; loops use the whole table)
    AudioVoiceSlot slots[RENDER_MAX_EMITTERS];
    f32 mono[AUDIO_BLOCK_FRAMES + 4];
    AudioTuning tuning;
    u32 active_voices;  // last block
    f32 peak;           // last block, before the limiter
};

bool audio_mixer_init(AudioMixer* m, Arena* arena);
// Renders `frames` (<= AUDIO_BLOCK_FRAMES) frames of interleaved stereo for the scene.
void audio_mixer_render(AudioMixer* m, const AudioScene* scene, f32* out_stereo, u32 frames);
// Doppler playback-rate factor for a listener and emitter (physical formula, clamped).
f32 audio_doppler_factor(vec3 listener_pos, vec3 listener_vel, vec3 emitter_pos, vec3 emitter_vel, f32 speed_of_sound,
                         f32 scale);

// The device. All calls come from the game thread.
struct Audio;
Audio* audio_init(Arena* permanent);  // null (and a logged warning) if there is no audio device
void audio_set_tuning(Audio* a, const AudioTuning* t);
void audio_submit(Audio* a, const AudioScene* scene);
void audio_shutdown(Audio* a);
// One line for the HUD / perf log.
void audio_status(Audio* a, char* out, u32 cap);
