// 3D audio: placeholder sound synthesis, the nanohrtf + Doppler mixer, and the XAudio2 device
// with its mixer thread. See audio.h.

#include "audio/audio.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <new>

#include <xaudio2.h>
#include <avrt.h>
#ifdef small
#undef small  // rpcndr.h (pulled in by the COM headers) defines `small` as char
#endif

#include "core/core_log.h"

// The owner's HRTF library, byte-identical to upstream; its warnings are not ours to fix.
#pragma warning(push, 0)
#pragma warning(disable : 4100 4127 4244 4245 4267 4305 4324 4389 4456 4457 4701 4702 4706)
#include "audio/nanohrtf/nanohrtf.cpp"
#pragma warning(pop)

AudioTuning audio_default_tuning() {
    AudioTuning t;
    t.master_volume = 0.8f;
    t.speed_of_sound = 343.0f;
    t.doppler_scale = 1.0f;
    t.rolloff_ref_m = 3.0f;
    t.max_distance_m = 250.0f;
    return t;
}

// ---------------------------------------------------------------------------------------------
// Placeholder sounds. Every component has a whole number of cycles per second, so each 1 s table
// loops without a seam.

static void synth_sound(u32 id, f32* out) {
    const f64 sr = (f64)AUDIO_SAMPLE_RATE;
    const f64 tau = 6.283185307179586;
    u32 noise = 0x12345678u + id * 0x9E3779B9u;
    f32 peak = 0.0f;
    for (u32 i = 0; i < AUDIO_SOUND_FRAMES; ++i) {
        f64 t = (f64)i / sr;
        f64 v = 0.0;
        if (id == SOUND_HUM) {
            v = 0.55 * std::sin(tau * 55.0 * t) + 0.35 * std::sin(tau * 110.0 * t) + 0.18 * std::sin(tau * 165.0 * t) +
                0.10 * std::sin(tau * 330.0 * t) + 0.05 * std::sin(tau * 440.0 * t);
            v *= 0.8 + 0.2 * std::sin(tau * 3.0 * t);
        } else if (id == SOUND_WHINE) {
            // Band-limited sawtooth at 330 Hz plus a little hiss: rich harmonics make pitch shifts obvious.
            for (u32 k = 1; k <= 22; ++k) v += std::sin(tau * 330.0 * k * t) / (f64)k;
            noise = noise * 1664525u + 1013904223u;
            v += 0.08 * ((f64)(noise >> 8) / 8388608.0 - 1.0);
        } else if (id == SOUND_BEACON) {
            f64 in_beep = std::fmod(t, 0.5);
            if (in_beep < 0.09) {
                f64 env = (in_beep < 0.003 ? in_beep / 0.003 : 1.0) * std::exp(-in_beep * 30.0);
                v = env * (std::sin(tau * 1000.0 * t) + 0.35 * std::sin(tau * 2000.0 * t) + 0.15 * std::sin(tau * 3000.0 * t));
            }
        }
        out[i] = (f32)v;
        if (absf((f32)v) > peak) peak = absf((f32)v);
    }
    f32 norm = peak > 0.0f ? 0.5f / peak : 0.0f;
    for (u32 i = 0; i < AUDIO_SOUND_FRAMES; ++i) out[i] *= norm;
}

// Movement sounds (M3, procedural like everything else for now). Returns the audible length.
static u32 synth_movement(u32 id, f32* out) {
    const f32 sr = (f32)AUDIO_SAMPLE_RATE;
    u32 noise = 0x2468ACE1u + id * 0x9E3779B9u;
    auto rnd = [&]() {
        noise = noise * 1664525u + 1013904223u;
        return (f32)(noise >> 8) / 8388608.0f - 1.0f;
    };
    for (u32 i = 0; i < AUDIO_SOUND_FRAMES; ++i) out[i] = 0.0f;
    u32 len = AUDIO_SOUND_FRAMES;
    if (id == SOUND_WIND || id == SOUND_SLIDE || id == SOUND_HOVER || id == SOUND_ROLL) {
        // Filtered noise, crossfaded over its last 0.15 s into its start so the 1 s table loops cleanly.
        // Tones added on top have whole-number frequencies, so they loop too.
        const u32 fade = AUDIO_SAMPLE_RATE * 15 / 100;
        static f32 tmp[AUDIO_SOUND_FRAMES + AUDIO_SAMPLE_RATE];
        f32 lp = 0.0f, lp2 = 0.0f;
        for (u32 i = 0; i < AUDIO_SOUND_FRAMES + fade; ++i) {
            f32 t = (f32)i / sr;
            f32 k = id == SOUND_WIND    ? 0.02f + 0.04f * (0.5f + 0.5f * std::sin(t * 6.2831853f * 2.0f))
                    : id == SOUND_SLIDE ? 0.3f + 0.15f * std::sin(t * 6.2831853f * 7.0f)
                    : id == SOUND_HOVER ? 0.45f
                                        : 0.015f;
            lp += (rnd() - lp) * k;
            lp2 += (lp - lp2) * k;
            if (id == SOUND_WIND) tmp[i] = lp2;              // low rumble
            else if (id == SOUND_SLIDE) tmp[i] = lp - lp2;   // brighter scrape
            else if (id == SOUND_HOVER)                      // jet hiss over a buzzing 90 Hz motor
                tmp[i] = (lp - lp2) * 0.8f + 0.25f * std::sin(t * 6.2831853f * 90.0f) + 0.1f * std::sin(t * 6.2831853f * 180.0f);
            else                                             // rolling: deep rumble with a 6 Hz wobble
                tmp[i] = lp2 * 3.0f * (0.75f + 0.25f * std::sin(t * 6.2831853f * 6.0f)) + 0.15f * std::sin(t * 6.2831853f * 48.0f);
        }
        for (u32 i = 0; i < AUDIO_SOUND_FRAMES; ++i) out[i] = tmp[i];
        for (u32 i = 0; i < fade; ++i) {
            f32 w = (f32)i / (f32)fade;
            out[i] = tmp[AUDIO_SOUND_FRAMES + i] * (1.0f - w) + tmp[i] * w;
        }
    } else if (id == SOUND_JUMP) {
        len = AUDIO_SAMPLE_RATE * 14 / 100;
        f32 phase = 0.0f;
        for (u32 i = 0; i < len; ++i) {
            f32 t = (f32)i / sr;
            phase += 6.2831853f * (260.0f + 520.0f * t / 0.14f) / sr;
            out[i] = (std::sin(phase) * 0.55f + rnd() * 0.08f) * std::exp(-t * 22.0f) * minf(t * 400.0f, 1.0f);
        }
    } else if (id == SOUND_LAND) {
        len = AUDIO_SAMPLE_RATE * 22 / 100;
        f32 phase = 0.0f, lp = 0.0f;
        for (u32 i = 0; i < len; ++i) {
            f32 t = (f32)i / sr;
            phase += 6.2831853f * (95.0f * std::exp(-t * 6.0f) + 40.0f) / sr;
            lp += (rnd() - lp) * 0.08f;
            out[i] = (std::sin(phase) * 0.7f + lp * 1.6f) * std::exp(-t * 18.0f) * minf(t * 1500.0f, 1.0f);
        }
    } else if (id == SOUND_STEP) {
        len = AUDIO_SAMPLE_RATE * 7 / 100;
        f32 lp = 0.0f, lp2 = 0.0f;
        for (u32 i = 0; i < len; ++i) {
            f32 t = (f32)i / sr;
            lp += (rnd() - lp) * 0.25f;
            lp2 += (lp - lp2) * 0.25f;
            out[i] = lp2 * 2.2f * std::exp(-t * 60.0f) * minf(t * 2000.0f, 1.0f);
        }
    } else if (id == SOUND_PICKUP || id == SOUND_CORE || id == SOUND_CHECKPOINT) {
        // Bell-like chimes: a shard is one quick high note, a core a rising major arpeggio, a
        // checkpoint two low notes.
        const f32 shard[] = {1567.98f, 2349.32f};
        const f32 core[] = {523.25f, 659.25f, 783.99f, 1046.5f};
        const f32 check[] = {392.0f, 587.33f};
        const f32* notes = id == SOUND_PICKUP ? shard : id == SOUND_CORE ? core : check;
        u32 count = id == SOUND_CORE ? 4 : 2;
        f32 gap = id == SOUND_PICKUP ? 0.05f : id == SOUND_CORE ? 0.09f : 0.12f;
        len = (u32)((gap * (f32)count + (id == SOUND_CORE ? 0.6f : 0.35f)) * sr);
        if (len > AUDIO_SOUND_FRAMES) len = AUDIO_SOUND_FRAMES;  // one-shots must end inside the 1 s table
        for (u32 n = 0; n < count; ++n) {
            u32 start = (u32)(gap * (f32)n * sr);
            for (u32 i = start; i < len; ++i) {
                f32 t = (f32)(i - start) / sr;
                f32 env = std::exp(-t * (id == SOUND_CORE ? 4.0f : 9.0f)) * minf(t * 600.0f, 1.0f);
                out[i] += (std::sin(6.2831853f * notes[n] * t) + 0.3f * std::sin(6.2831853f * notes[n] * 2.0f * t)) * env * 0.4f;
            }
        }
    } else if (id == SOUND_HURT) {
        len = AUDIO_SAMPLE_RATE * 30 / 100;
        f32 phase = 0.0f, lp = 0.0f;
        for (u32 i = 0; i < len; ++i) {
            f32 t = (f32)i / sr;
            phase += 6.2831853f * (330.0f - 600.0f * t) / sr;
            lp += (rnd() - lp) * 0.3f;
            f32 sq = std::sin(phase) > 0.0f ? 1.0f : -1.0f;
            out[i] = (sq * 0.35f + lp * 0.6f) * std::exp(-t * 9.0f) * minf(t * 800.0f, 1.0f);
        }
    } else if (id == SOUND_LAUNCH) {
        len = AUDIO_SAMPLE_RATE * 55 / 100;
        f32 phase = 0.0f, lp = 0.0f;
        for (u32 i = 0; i < len; ++i) {
            f32 t = (f32)i / sr;
            phase += 6.2831853f * (180.0f + 900.0f * t) / sr;
            lp += (rnd() - lp) * (0.05f + t * 0.4f);
            out[i] = (std::sin(phase) * 0.4f + lp * 1.5f) * std::exp(-t * 4.0f) * minf(t * 300.0f, 1.0f);
        }
    } else if (id == SOUND_FIRE) {
        // A soft thump and a whoosh that falls away.
        len = AUDIO_SAMPLE_RATE * 40 / 100;
        f32 phase = 0.0f, lp = 0.0f;
        for (u32 i = 0; i < len; ++i) {
            f32 t = (f32)i / sr;
            phase += 6.2831853f * (140.0f * std::exp(-t * 12.0f) + 60.0f) / sr;
            lp += (rnd() - lp) * (0.35f - 0.25f * t / 0.4f);
            out[i] = (std::sin(phase) * 0.6f * std::exp(-t * 25.0f) + lp * 0.9f * std::exp(-t * 6.0f)) * minf(t * 900.0f, 1.0f);
        }
    } else if (id == SOUND_BLAST) {
        // Low boom: a falling sine under noise that darkens as it decays.
        len = AUDIO_SAMPLE_RATE * 90 / 100;
        f32 phase = 0.0f, lp = 0.0f, lp2 = 0.0f;
        for (u32 i = 0; i < len; ++i) {
            f32 t = (f32)i / sr;
            phase += 6.2831853f * (70.0f * std::exp(-t * 4.0f) + 28.0f) / sr;
            f32 k = 0.5f * std::exp(-t * 5.0f) + 0.02f;
            lp += (rnd() - lp) * k;
            lp2 += (lp - lp2) * k;
            out[i] = (std::sin(phase) * 0.8f + lp2 * 2.5f + lp * 0.4f * std::exp(-t * 20.0f)) * std::exp(-t * 4.5f) * minf(t * 2000.0f, 1.0f);
        }
    } else if (id == SOUND_GRAPPLE) {
        // A rising zip and a metal clack when it bites.
        len = AUDIO_SAMPLE_RATE * 30 / 100;
        f32 phase = 0.0f;
        for (u32 i = 0; i < len; ++i) {
            f32 t = (f32)i / sr;
            phase += 6.2831853f * (600.0f + 2400.0f * t / 0.12f) / sr;
            f32 zip = t < 0.12f ? (std::sin(phase) > 0.0f ? 0.25f : -0.25f) * (0.4f + rnd() * 0.3f) : 0.0f;
            f32 tc = t - 0.12f;
            f32 clack = tc > 0.0f ? (std::sin(6.2831853f * 2200.0f * tc) + 0.6f * std::sin(6.2831853f * 3170.0f * tc)) * std::exp(-tc * 40.0f) * 0.5f : 0.0f;
            out[i] = (zip + clack) * minf(t * 800.0f, 1.0f);
        }
    } else if (id == SOUND_POWERUP) {
        // A quick rising whole-tone run with shimmer.
        const f32 notes[] = {587.33f, 659.25f, 739.99f, 830.61f, 932.33f, 1174.66f};
        len = AUDIO_SAMPLE_RATE * 85 / 100;
        for (u32 n = 0; n < 6; ++n) {
            u32 start = (u32)(0.06f * (f32)n * sr);
            for (u32 i = start; i < len; ++i) {
                f32 t = (f32)(i - start) / sr;
                f32 env = std::exp(-t * (n == 5 ? 3.5f : 10.0f)) * minf(t * 600.0f, 1.0f);
                out[i] += (std::sin(6.2831853f * notes[n] * t) + 0.25f * std::sin(6.2831853f * notes[n] * 3.0f * t) +
                           0.15f * std::sin(6.2831853f * (notes[n] * 2.0f + 6.0f) * t)) * env * 0.3f;
            }
        }
    } else if (id == SOUND_BOUNCE) {
        // Springy boing: pitch wobbles while it falls.
        len = AUDIO_SAMPLE_RATE * 35 / 100;
        f32 phase = 0.0f;
        for (u32 i = 0; i < len; ++i) {
            f32 t = (f32)i / sr;
            f32 f = (180.0f + 240.0f * std::exp(-t * 8.0f)) * (1.0f + 0.12f * std::sin(t * 6.2831853f * 28.0f) * std::exp(-t * 6.0f));
            phase += 6.2831853f * f / sr;
            out[i] = (std::sin(phase) * 0.6f + std::sin(phase * 2.0f) * 0.15f) * std::exp(-t * 9.0f) * minf(t * 800.0f, 1.0f);
        }
    } else if (id == SOUND_HOP) {
        len = AUDIO_SAMPLE_RATE * 18 / 100;
        for (u32 i = 0; i < len; ++i) {
            f32 t = (f32)i / sr;
            out[i] = (std::sin(6.2831853f * 1320.0f * t) * 0.25f + std::sin(6.2831853f * 1980.0f * t) * 0.12f) *
                     std::exp(-t * 20.0f) * minf(t * 800.0f, 1.0f);
        }
    }
    f32 peak = 0.0f;
    for (u32 i = 0; i < AUDIO_SOUND_FRAMES; ++i) peak = maxf(peak, absf(out[i]));
    f32 norm = peak > 0.0f ? 0.5f / peak : 0.0f;
    for (u32 i = 0; i < AUDIO_SOUND_FRAMES; ++i) out[i] *= norm;
    return len;
}

bool audio_mixer_init(AudioMixer* m, Arena* arena) {
    memset(m, 0, sizeof(*m));
    m->tuning = audio_default_tuning();
    for (u32 s = 0; s < SOUND_COUNT; ++s) {
        m->sounds[s] = (f32*)arena_try_push(arena, sizeof(f32) * AUDIO_SOUND_FRAMES);
        if (!m->sounds[s]) return false;
        if (s >= SOUND_WIND) {
            m->lengths[s] = synth_movement(s, m->sounds[s]);
        } else {
            synth_sound(s, m->sounds[s]);
            m->lengths[s] = AUDIO_SOUND_FRAMES;
        }
    }
    return true;
}

f32 audio_doppler_factor(vec3 listener_pos, vec3 listener_vel, vec3 emitter_pos, vec3 emitter_vel, f32 c, f32 scale) {
    if (scale <= 0.0f || c <= 1.0f) return 1.0f;
    vec3 n = emitter_pos - listener_pos;  // listener -> emitter
    f32 d = length(n);
    if (d < 1e-4f) return 1.0f;
    n = n / d;
    f32 limit = 0.9f * c;
    f32 toward = clampf(dot(listener_vel, n) * scale, -limit, limit);  // listener closing in
    f32 away = clampf(dot(emitter_vel, n) * scale, -limit, limit);     // emitter receding
    return clampf((c + toward) / (c + away), 0.25f, 4.0f);
}

static f32 soft_limit(f32 x) {
    f32 a = absf(x);
    if (a <= 0.8f) return x;
    f32 y = 0.8f + 0.2f * std::tanh((a - 0.8f) / 0.2f);
    return x < 0.0f ? -y : y;
}

// Fills m->mono with `frames` samples of the slot's sound, ramping the rate from r0 to r1.
static void read_sound(AudioMixer* m, AudioVoiceSlot* v, f32 r0, f32 r1, u32 frames) {
    const f32* tab = m->sounds[v->sound];
    const f64 n = (f64)AUDIO_SOUND_FRAMES;
    f64 phase = v->phase;
    f32 step = frames ? (r1 - r0) / (f32)frames : 0.0f;
    for (u32 i = 0; i < frames; ++i) {
        if (v->oneshot && (v->finished || phase >= (f64)m->lengths[v->sound] || phase < v->phase)) {  // ended, or wrapped
            v->finished = true;
            m->mono[i] = 0.0f;
            continue;
        }
        u32 i0 = (u32)phase;
        f32 frac = (f32)(phase - (f64)i0);
        u32 i1 = i0 + 1 == AUDIO_SOUND_FRAMES ? 0 : i0 + 1;
        m->mono[i] = tab[i0] + (tab[i1] - tab[i0]) * frac;
        phase += (f64)(r0 + step * (f32)i);
        while (phase >= n) phase -= n;
    }
    v->phase = phase;
}

void audio_mixer_render(AudioMixer* m, const AudioScene* scene, f32* out, u32 frames) {
    if (frames > AUDIO_BLOCK_FRAMES) frames = AUDIO_BLOCK_FRAMES;
    memset(out, 0, sizeof(f32) * 2 * frames);
    const AudioTuning& t = m->tuning;
    const quat& q = scene->listener_rot;
    if (!std::isfinite(scene->listener_pos.x + scene->listener_pos.y + scene->listener_pos.z + scene->listener_vel.x +
                       scene->listener_vel.y + scene->listener_vel.z + q.x + q.y + q.z + q.w))
        return;  // silence rather than garbage

    // The camera's full orientation: forward and up both follow gravity and look.
    vec3 fwd = quat_rotate(scene->listener_rot, V3(0, 0, -1));
    vec3 up = quat_rotate(scene->listener_rot, V3(0, 1, 0));
    nhListener lis = {{scene->listener_pos.x, scene->listener_pos.y, scene->listener_pos.z}, {fwd.x, fwd.y, fwd.z}, {up.x, up.y, up.z}};

    for (u32 i = 0; i < RENDER_MAX_EMITTERS; ++i) m->slots[i].seen = false;
    u32 active = 0;
    u32 count = scene->emitter_count < RENDER_MAX_EMITTERS ? scene->emitter_count : RENDER_MAX_EMITTERS;
    for (u32 e = 0; e < count; ++e) {
        const SoundEmitter& em = scene->emitters[e];
        if (em.id == 0 || em.sound >= SOUND_COUNT) continue;
        if (!std::isfinite(em.pos.x + em.pos.y + em.pos.z + em.vel.x + em.vel.y + em.vel.z + em.gain + em.pitch)) continue;
        AudioVoiceSlot* v = nullptr;
        AudioVoiceSlot* free_slot = nullptr;
        for (u32 i = 0; i < RENDER_MAX_EMITTERS; ++i) {
            if (m->slots[i].id == em.id) { v = &m->slots[i]; break; }
            if (!free_slot && m->slots[i].id == 0) free_slot = &m->slots[i];
        }
        if (!v) {
            if (!free_slot) continue;
            v = free_slot;
            memset(v, 0, sizeof(*v));
            v->id = em.id;
            v->oneshot = em.sound >= SOUND_FIRST_ONESHOT;
            v->phase = v->oneshot ? 0.0 : (f64)((em.id * 7919u) % AUDIO_SOUND_FRAMES);  // loops: no phase-lock
        }
        if (v->seen) continue;  // duplicate id in one scene
        v->seen = true;
        v->sound = em.sound;

        f32 dist = length(em.pos - scene->listener_pos);
        f32 gain = em.gain * t.master_volume;
        if (dist > t.rolloff_ref_m) gain *= t.rolloff_ref_m / dist;
        if (dist > t.max_distance_m) gain = 0.0f;
        f32 target = em.pitch > 0.0f ? em.pitch : 1.0f;
        target *= audio_doppler_factor(scene->listener_pos, scene->listener_vel, em.pos, em.vel, t.speed_of_sound, t.doppler_scale);
        target = clampf(target, 0.25f, 4.0f);
        f32 r0 = v->blocks ? v->rate : target;
        f32 r1 = r0 + (target - r0) * 0.5f;  // ~10 ms smoothing at 5 ms blocks: no zipper noise
        v->rate = r1;
        read_sound(m, v, r0, r1, frames);
        // The first block starts at gain 0; nanohrtf crossfades gain between calls, so it fades in.
        // Loops fade in over their first block; one-shots start at full gain so their attack stays sharp.
        nh_binauralize_mix(lis, &v->hrtf, {em.pos.x, em.pos.y, em.pos.z}, (v->blocks || v->oneshot) ? gain : 0.0f, m->mono,
                           frames, out);
        v->last_pos = em.pos;
        v->last_gain = gain;
        v->blocks += 1;
        active += 1;
    }
    // Emitters that left the scene: one last block crossfading to silence, then the slot is free.
    for (u32 i = 0; i < RENDER_MAX_EMITTERS; ++i) {
        AudioVoiceSlot* v = &m->slots[i];
        if (v->id == 0 || v->seen) continue;
        if (v->oneshot && !v->finished) {  // keep playing to the end where it was last heard
            read_sound(m, v, v->rate, v->rate, frames);
            nh_binauralize_mix(lis, &v->hrtf, {v->last_pos.x, v->last_pos.y, v->last_pos.z}, v->last_gain, m->mono, frames, out);
            active += 1;
            continue;
        }
        if (v->blocks && !v->oneshot) {
            read_sound(m, v, v->rate, v->rate, frames);
            nh_binauralize_mix(lis, &v->hrtf, {v->last_pos.x, v->last_pos.y, v->last_pos.z}, 0.0f, m->mono, frames, out);
        }
        v->id = 0;
    }
    f32 peak = 0.0f;
    for (u32 i = 0; i < frames * 2; ++i) {
        f32 x = out[i];
        if (!(x == x)) x = 0.0f;  // NaN guard
        if (absf(x) > peak) peak = absf(x);
        out[i] = soft_limit(x);
    }
    m->peak = peak;
    m->active_voices = active;
}

// ---------------------------------------------------------------------------------------------
// XAudio2 device and mixer thread

#define AUDIO_QUEUE 3u  // blocks queued ahead: 15 ms of latency
#define AUDIO_RING (AUDIO_QUEUE + 1u)

struct AudioVoiceCallback : IXAudio2VoiceCallback {
    HANDLE event;
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnStreamEnd() override {}
    void STDMETHODCALLTYPE OnBufferStart(void*) override {}
    void STDMETHODCALLTYPE OnBufferEnd(void*) override { SetEvent(event); }
    void STDMETHODCALLTYPE OnLoopEnd(void*) override {}
    void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT) override {}
};

struct AudioEngineCallback : IXAudio2EngineCallback {
    std::atomic<u32>* critical;
    HANDLE event;
    void STDMETHODCALLTYPE OnProcessingPassStart() override {}
    void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnCriticalError(HRESULT) override {
        critical->store(1);
        SetEvent(event);
    }
};

struct Audio {
    // Shared with the game thread under `lock`.
    SRWLOCK lock;
    AudioScene scene;
    AudioTuning tuning;
    u64 scene_serial;

    // Mixer thread only.
    AudioMixer mixer;
    AudioScene local;
    f32* ring[AUDIO_RING];
    u32 ring_next;
    IXAudio2* xa;
    IXAudio2MasteringVoice* master;
    IXAudio2SourceVoice* voice;
    AudioVoiceCallback voice_cb;
    AudioEngineCallback engine_cb;
    bool playing;

    HANDLE thread;
    HANDLE wake;  // buffer finished, critical error or quit
    std::atomic<u32> quit;
    std::atomic<u32> critical;
    std::atomic<u32> device_ok;
    std::atomic<u32> underruns;
    std::atomic<u32> voices;
    std::atomic<u32> device_opens;
    f64 last_underrun_log;
};

static void audio_device_close(Audio* a) {
    if (a->voice) {
        a->voice->Stop(0);
        a->voice->DestroyVoice();
        a->voice = nullptr;
    }
    if (a->master) {
        a->master->DestroyVoice();
        a->master = nullptr;
    }
    if (a->xa) {
        a->xa->StopEngine();
        a->xa->Release();
        a->xa = nullptr;
    }
    a->playing = false;
    a->device_ok.store(0);
}

static bool audio_device_open(Audio* a, bool log_failure) {
    HRESULT hr = XAudio2Create(&a->xa, 0, XAUDIO2_DEFAULT_PROCESSOR);
    if (FAILED(hr)) {
        if (log_failure) LOGW("audio: XAudio2Create failed (0x%08X); running silent", (u32)hr);
        a->xa = nullptr;
        return false;
    }
    a->engine_cb.critical = &a->critical;
    a->engine_cb.event = a->wake;
    a->xa->RegisterForCallbacks(&a->engine_cb);
    hr = a->xa->CreateMasteringVoice(&a->master, 2, AUDIO_SAMPLE_RATE);
    if (FAILED(hr)) {
        if (log_failure) LOGW("audio: no output device (CreateMasteringVoice 0x%08X); running silent, will retry", (u32)hr);
        audio_device_close(a);
        return false;
    }
    WAVEFORMATEX fmt = {};
    fmt.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    fmt.nChannels = 2;
    fmt.nSamplesPerSec = AUDIO_SAMPLE_RATE;
    fmt.wBitsPerSample = 32;
    fmt.nBlockAlign = (WORD)(fmt.nChannels * fmt.wBitsPerSample / 8);
    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
    a->voice_cb.event = a->wake;
    hr = a->xa->CreateSourceVoice(&a->voice, &fmt, XAUDIO2_VOICE_NOPITCH, 1.0f, &a->voice_cb);
    if (FAILED(hr)) {
        if (log_failure) LOGW("audio: CreateSourceVoice failed (0x%08X); running silent", (u32)hr);
        audio_device_close(a);
        return false;
    }
    XAUDIO2_VOICE_DETAILS md = {};
    a->master->GetVoiceDetails(&md);
    a->device_ok.store(1);
    a->device_opens.fetch_add(1);
    LOGI("audio: XAudio2 up, %u Hz %u ch output, %u-frame blocks x %u queued (%.1f ms), nanohrtf %s (%u Hz HRIRs)",
         md.InputSampleRate, md.InputChannels, AUDIO_BLOCK_FRAMES, AUDIO_QUEUE,
         AUDIO_QUEUE * AUDIO_BLOCK_FRAMES * 1000.0 / AUDIO_SAMPLE_RATE, nh_instruction_set(), nh_sample_rate());
    return true;
}

static DWORD WINAPI audio_thread_proc(void* param) {
    Audio* a = (Audio*)param;
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD task_index = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_index);
    if (!mmcss) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

    bool logged_failure = false;
    u64 seen_serial = 0;
    while (!a->quit.load()) {
        if (a->critical.exchange(0) && a->xa) {
            LOGW("audio: device lost (XAudio2 critical error); reopening");
            audio_device_close(a);
        }
        if (!a->xa) {
            if (!audio_device_open(a, !logged_failure)) {
                logged_failure = true;
                WaitForSingleObject(a->wake, 2000);  // retry until a device appears or we quit
                continue;
            }
            logged_failure = false;
        }

        XAUDIO2_VOICE_STATE st = {};
        a->voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        if (a->playing && st.BuffersQueued == 0) {
            u32 n = a->underruns.fetch_add(1) + 1;
            f64 now = (f64)GetTickCount64() * 0.001;
            if (now - a->last_underrun_log > 5.0) {
                a->last_underrun_log = now;
                LOGW("audio: underrun (%u so far)", n);
            }
        }
        while (st.BuffersQueued < AUDIO_QUEUE) {
            AcquireSRWLockShared(&a->lock);
            if (a->scene_serial != seen_serial) {
                memcpy(&a->local, &a->scene, sizeof(AudioScene));
                seen_serial = a->scene_serial;
            }
            a->mixer.tuning = a->tuning;
            ReleaseSRWLockShared(&a->lock);

            f32* buf = a->ring[a->ring_next];
            a->ring_next = (a->ring_next + 1) % AUDIO_RING;
            audio_mixer_render(&a->mixer, &a->local, buf, AUDIO_BLOCK_FRAMES);
            a->voices.store(a->mixer.active_voices);
            XAUDIO2_BUFFER xb = {};
            xb.AudioBytes = AUDIO_BLOCK_FRAMES * 2 * sizeof(f32);
            xb.pAudioData = (const BYTE*)buf;
            if (FAILED(a->voice->SubmitSourceBuffer(&xb))) break;
            st.BuffersQueued += 1;
        }
        if (!a->playing) {
            a->voice->Start(0);
            a->playing = true;
        }
        WaitForSingleObject(a->wake, 20);
    }
    if (a->xa) audio_device_close(a);
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    if (SUCCEEDED(co)) CoUninitialize();
    return 0;
}

Audio* audio_init(Arena* permanent) {
    // Placement new: the XAudio2 callback members are COM-style classes and need their vtables.
    Audio* a = new (arena_push_struct<Audio>(permanent)) Audio();
    InitializeSRWLock(&a->lock);
    a->tuning = audio_default_tuning();
    a->scene.listener_rot = quat_identity();
    if (!audio_mixer_init(&a->mixer, permanent)) {
        LOGW("audio: out of memory for sound tables; audio disabled");
        return nullptr;
    }
    for (u32 i = 0; i < AUDIO_RING; ++i) a->ring[i] = arena_push_array<f32>(permanent, AUDIO_BLOCK_FRAMES * 2);
    a->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    a->thread = CreateThread(nullptr, 0, audio_thread_proc, a, 0, nullptr);
    if (!a->thread) {
        LOGW("audio: could not start the mixer thread; audio disabled");
        CloseHandle(a->wake);
        return nullptr;
    }
    return a;
}

void audio_set_tuning(Audio* a, const AudioTuning* t) {
    if (!a) return;
    AcquireSRWLockExclusive(&a->lock);
    a->tuning = *t;
    ReleaseSRWLockExclusive(&a->lock);
}

void audio_submit(Audio* a, const AudioScene* scene) {
    if (!a) return;
    u32 n = scene->emitter_count < RENDER_MAX_EMITTERS ? scene->emitter_count : RENDER_MAX_EMITTERS;
    AcquireSRWLockExclusive(&a->lock);
    a->scene.listener_pos = scene->listener_pos;
    a->scene.listener_rot = scene->listener_rot;
    a->scene.listener_vel = scene->listener_vel;
    a->scene.emitter_count = n;
    memcpy(a->scene.emitters, scene->emitters, sizeof(SoundEmitter) * n);
    a->scene_serial += 1;
    ReleaseSRWLockExclusive(&a->lock);
}

void audio_shutdown(Audio* a) {
    if (!a) return;
    a->quit.store(1);
    SetEvent(a->wake);
    if (a->thread) {
        WaitForSingleObject(a->thread, 3000);
        CloseHandle(a->thread);
    }
    CloseHandle(a->wake);
    LOGI("audio: shut down (%u underruns)", a->underruns.load());
}

void audio_status(Audio* a, char* out, u32 cap) {
    if (!a) {
        str_format(out, cap, "audio: off");
        return;
    }
    str_format(out, cap, "audio: %s, nanohrtf %s, %u voices, %u underruns", a->device_ok.load() ? "XAudio2 48 kHz" : "NO DEVICE",
               nh_instruction_set(), a->voices.load(), a->underruns.load());
}
