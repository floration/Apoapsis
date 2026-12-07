#pragma once

// nanohrtf: binaural (HRTF) rendering of mono sources, in the spirit of gghrtf.
// ~260 lines of C++17, no allocation, no mutable globals; each source can run on any thread.
// Same HRIR set, interpolation and crossfades as gghrtf, with the upstream ITD errors repaired.

#include <stddef.h>
#include <stdint.h>

struct nhVec3 { float x, y, z; };

struct nhListener {
	nhVec3 pos;
	nhVec3 forward, up; // need not be normalized, but must not be parallel
};

// Per-source state (980 bytes). Treat as opaque and zero-initialize it for a new source.
struct nhSource {
	float history[ 48 ];   // recent input, covers the longest HRIR onset delay
	float tail[ 2 ][ 63 ]; // filter output owed to the next call
	int16_t taps[ 2 ][ 64 ]; // current filter, quantized (tap = taps * tap_inv); faded out next call
	float tap_inv[ 2 ];
	uint8_t delay[ 2 ];
	float elevation, azimuth, gain; // previous call's values, crossfaded from to avoid clicks
	bool has_prev;
};

// Renders num_frames mono samples to interleaved stereo (L, R, L, R, ...).
void nh_binauralize( const nhListener & listener, nhSource * source, nhVec3 source_pos, float gain,
	const float * mono, size_t num_frames, float * interleaved_stereo );

// Same, but adds into interleaved_stereo instead of overwriting it, so many sources
// can be mixed into one bus without a temporary buffer per source.
void nh_binauralize_mix( const nhListener & listener, nhSource * source, nhVec3 source_pos, float gain,
	const float * mono, size_t num_frames, float * interleaved_stereo );

uint32_t nh_sample_rate(); // the HRIR set is baked for one sample rate

// The SIMD code path in use, e.g. "avx2", "avx512+vnni", "neon" (x86 picks the best at runtime).
const char * nh_instruction_set();
