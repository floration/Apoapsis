#include "nanohrtf.h"

#include <float.h>
#include <math.h>
#include <string.h>

// On x86 the processing core (nanohrtf_core.inl) is compiled for SSE2, AVX2 and AVX-512 + VNNI, and
// the fastest one the CPU supports is picked on first use, so a default build still uses AVX2 or
// AVX-512. Define NH_NO_DISPATCH to build only for the instruction set the
// compiler targets, or NH_NO_SIMD for plain scalar code. ARM builds use NEON.
#if !defined( NH_NO_SIMD ) && ( defined( __SSE2__ ) || defined( _M_X64 ) || ( defined( _M_IX86_FP ) && _M_IX86_FP >= 2 ) )
	#define NH_X86 1
	#define NH_NEON 0
	#include <immintrin.h>
	#if defined( _MSC_VER ) && !defined( __clang__ )
		#include <intrin.h>
	#else
		#include <cpuid.h>
	#endif
#else
	#define NH_X86 0
	#if !defined( NH_NO_SIMD ) && ( defined( __ARM_NEON ) || defined( _M_ARM64 ) )
		#define NH_NEON 1
		#include <arm_neon.h>
	#else
		#define NH_NEON 0
	#endif
#endif

namespace {

constexpr int kTaps = 64;
constexpr int kHistory = int( sizeof( nhSource::history ) / sizeof( float ) );
constexpr int kBlock = 128; // frames per inner pass
constexpr int kPad = 80;    // room before z[ 0 ] for the 63 carried values and kernel reads
constexpr float kPi = 3.14159265358979f;
constexpr float kInvPi = float( 1.0 / 3.14159265358979323846 );

// One HRIR: square-law companded int8 taps (tap = scale * q|q| / 127^2), log2 scale in
// 1/16 octave steps, and onset delay in 6.2 fixed point. Left ear only; right is mirrored.
struct nhPackedHRIR {
	int8_t taps[ kTaps ];
	uint8_t delay;
	int8_t scale;
};

// 48 kHz by default; build with -DNH_DATA_HEADER=\"nanohrtf_data_44100Hz.h\" for 44.1 kHz.
#ifndef NH_DATA_HEADER
#define NH_DATA_HEADER "nanohrtf_data_48000Hz.h"
#endif
#include NH_DATA_HEADER

constexpr size_t kNumElevations = sizeof( kElevations ) / sizeof( kElevations[ 0 ] );
static_assert( sizeof( nhPackedHRIR ) == kTaps + 2, "" );
static_assert( ( kMaxDelayQ + 2 ) / 4 <= kHistory, "nhSource::history too short for this data" );
static_assert( sizeof( nhSource::tail[ 0 ] ) == ( kTaps - 1 ) * sizeof( float ), "" );

// ---------------------------------------------------------------------------------------------
// Filters

struct Filter {
	float taps[ 2 ][ kTaps ];
	int delay[ 2 ];
};

inline float exp2_sixteenths( int e ) { // 2^(e/16) without libm
	static const float frac[ 16 ] = {
		1.0f, 1.0442737340927124f, 1.0905077457427979f, 1.1387885808944702f, 1.1892070770263672f,
		1.2418577671051025f, 1.2968395948410034f, 1.3542555570602417f, 1.4142135381698608f,
		1.4768261909484863f, 1.5422108173370361f, 1.610490322113037f, 1.6817928552627563f,
		1.7562521696090698f, 1.8340080976486206f, 1.9152065515518188f,
	};
	int f = e & 15;
	uint32_t bits = uint32_t( 127 + ( e - f ) / 16 ) << 23;
	float whole;
	memcpy( &whole, &bits, sizeof( whole ) );
	return frac[ f ] * whole;
}

inline void add_hrir( const nhPackedHRIR & h, float weight, float * taps, float * delay ) {
	float k = weight * exp2_sixteenths( h.scale ) * ( 1.0f / ( 127.0f * 127.0f ) );
#if NH_X86 // spelled out in SSE2, as compilers don't reliably vectorize int8 -> float
	__m128 kv = _mm_set1_ps( k );
	for( int c = 0; c < kTaps; c += 16 ) {
		__m128i v = _mm_loadu_si128( (const __m128i *)( h.taps + c ) );
		for( int half = 0; half < 2; half++ ) {
			__m128i q = _mm_srai_epi16( half ? _mm_unpackhi_epi8( v, v ) : _mm_unpacklo_epi8( v, v ), 8 );
			__m128i sq = _mm_mullo_epi16( q, _mm_max_epi16( q, _mm_sub_epi16( _mm_setzero_si128(), q ) ) ); // q|q|
			float * t = taps + c + 8 * half;
			__m128 lo = _mm_cvtepi32_ps( _mm_srai_epi32( _mm_unpacklo_epi16( sq, sq ), 16 ) );
			__m128 hi = _mm_cvtepi32_ps( _mm_srai_epi32( _mm_unpackhi_epi16( sq, sq ), 16 ) );
			_mm_storeu_ps( t, _mm_add_ps( _mm_loadu_ps( t ), _mm_mul_ps( kv, lo ) ) );
			_mm_storeu_ps( t + 4, _mm_add_ps( _mm_loadu_ps( t + 4 ), _mm_mul_ps( kv, hi ) ) );
		}
	}
#else
	for( int i = 0; i < kTaps; i++ ) {
		float q = h.taps[ i ];
		taps[ i ] += k * ( q * fabsf( q ) ); // exact: |q| <= 127
	}
#endif
	*delay += float( h.delay ) * 0.25f * weight;
}

// Bilinear interpolation over the (elevation, azimuth) grid, like OpenAL Soft / gghrtf.
void build_filter( float elevation, float azimuth, Filter * f ) {
	memset( f, 0, sizeof( *f ) );
	float delay[ 2 ] = { };

	float ec = ( elevation + kPi / 2.0f ) * kInvPi * float( kNumElevations - 1 );
	size_t e0 = size_t( ec );
	float et = ec - float( e0 );
	size_t e1 = e0 + 1 < kNumElevations ? e0 + 1 : kNumElevations - 1;

	for( int row = 0; row < 2; row++ ) {
		size_t n = kElevations[ row ? e1 : e0 ].count;
		const nhPackedHRIR * hrirs = kHRIRs + kElevations[ row ? e1 : e0 ].base;
		float we = row ? et : 1.0f - et;

		float ac = ( azimuth + kPi ) * ( kInvPi * 0.5f ) * float( n );
		size_t a = size_t( ac );
		float at = ac - float( a );
		if( a >= n ) a -= n;
		size_t a1 = a + 1 == n ? 0 : a + 1;
		size_t m = a == 0 ? 0 : n - a; // mirror image of a, for the right ear
		size_t m1 = m == 0 ? n - 1 : m - 1;

		add_hrir( hrirs[ a ],  we * ( 1.0f - at ), f->taps[ 0 ], &delay[ 0 ] );
		add_hrir( hrirs[ a1 ], we * at,            f->taps[ 0 ], &delay[ 0 ] );
		add_hrir( hrirs[ m ],  we * ( 1.0f - at ), f->taps[ 1 ], &delay[ 1 ] );
		add_hrir( hrirs[ m1 ], we * at,            f->taps[ 1 ], &delay[ 1 ] );
	}

	f->delay[ 0 ] = int( roundf( delay[ 0 ] ) );
	f->delay[ 1 ] = int( roundf( delay[ 1 ] ) );
}

// ---------------------------------------------------------------------------------------------
// Quantized filters, cached in nhSource between calls

#if NH_X86

constexpr int kPairs = kTaps / 2;

// The kernels' input z[ m ] is stored as ( q( z[ m ] ), q( z[ m - 1 ] ) ), two int16 in an int32, so
// one pmaddwd does taps 2t and 2t + 1. q() maps the call's loudest possible input to 32767.

inline int32_t pack( int32_t lo, int32_t hi ) { return int32_t( uint32_t( lo & 0xffff ) | ( uint32_t( hi ) << 16 ) ); }
inline int32_t low( int32_t v ) { return int16_t( uint16_t( v & 0xffff ) ); }

struct Taps {
	int32_t pairs[ kPairs ]; // ( q[ 2t ], q[ 2t + 1 ] ) as two int16, tap = q * inv
	float inv;
};

// Quantizes a filter to int16, tap = q * inv. Cached in nhSource between calls.
void quantize_taps( const float * h, int16_t * q, float * inv ) {
	__m128 mask = _mm_castsi128_ps( _mm_set1_epi32( 0x7fffffff ) );
	__m128 sum4 = _mm_setzero_ps(), peak4 = _mm_setzero_ps();
	for( int i = 0; i < kTaps; i += 4 ) {
		__m128 a = _mm_and_ps( _mm_loadu_ps( h + i ), mask );
		sum4 = _mm_add_ps( sum4, a );
		peak4 = _mm_max_ps( peak4, a );
	}
	sum4 = _mm_add_ps( sum4, _mm_movehl_ps( sum4, sum4 ) );
	float sum = _mm_cvtss_f32( _mm_add_ss( sum4, _mm_shuffle_ps( sum4, sum4, 1 ) ) );
	peak4 = _mm_max_ps( peak4, _mm_movehl_ps( peak4, peak4 ) );
	float peak = _mm_cvtss_f32( _mm_max_ss( peak4, _mm_shuffle_ps( peak4, peak4, 1 ) ) );

	// sum |q| <= 65032 keeps sum |q| * 32767 below 2^31, so int32 accumulators never overflow
	float s = sum > 0.0f ? 65000.0f / sum : 0.0f;
	if( peak * s > 32767.0f ) s = 32767.0f / peak;
	*inv = s > 0.0f ? 1.0f / s : 0.0f;
	__m128 sv = _mm_set1_ps( s );
	for( int i = 0; i < kTaps; i += 8 ) {
		__m128i q0 = _mm_cvtps_epi32( _mm_mul_ps( _mm_loadu_ps( h + i ), sv ) );
		__m128i q1 = _mm_cvtps_epi32( _mm_mul_ps( _mm_loadu_ps( h + i + 4 ), sv ) );
		_mm_storeu_si128( (__m128i *)( q + i ), _mm_packs_epi32( q0, q1 ) );
	}
}

Taps load_taps( const int16_t * q, float inv ) {
	Taps t;
	memcpy( t.pairs, q, sizeof( t.pairs ) ); // little-endian: int32 t holds ( q[ 2t ], q[ 2t + 1 ] )
	t.inv = inv;
	return t;
}

#else

struct Taps {
	float h[ kTaps ];
};

void quantize_taps( const float * h, int16_t * q, float * inv ) {
	float peak = 0.0f;
	for( int i = 0; i < kTaps; i++ )
		peak = fabsf( h[ i ] ) > peak ? fabsf( h[ i ] ) : peak;
	float s = peak > 0.0f ? 32767.0f / peak : 0.0f;
	*inv = s > 0.0f ? 1.0f / s : 0.0f;
	for( int i = 0; i < kTaps; i++ ) {
		float v = h[ i ] * s;
		q[ i ] = int16_t( v + ( v >= 0.0f ? 0.5f : -0.5f ) );
	}
}

Taps load_taps( const int16_t * q, float inv ) {
	Taps t;
	for( int i = 0; i < kTaps; i++ )
		t.h[ i ] = float( q[ i ] ) * inv;
	return t;
}

#endif

typedef void ( *ProcessFn )( float elevation, float azimuth, nhSource * s, float gain,
	const float * mono, size_t num_frames, float * out, bool mix );

// ---------------------------------------------------------------------------------------------
// One core per instruction set

#if !NH_X86

namespace nh_float {
#define NH_ISA 0
#include "nanohrtf_core.inl"
#undef NH_ISA
}
ProcessFn select_process() { return nh_float::process; }
const char * kIsaName = NH_NEON ? "neon" : "scalar";
const char * select_name() { return kIsaName; }

#elif defined( NH_NO_DISPATCH )

namespace nh_fixed {
#if defined( __AVX512BW__ ) && defined( __AVX512VNNI__ )
	#define NH_ISA 4
#elif defined( __AVX2__ ) && ( defined( __FMA__ ) || defined( _MSC_VER ) )
	#define NH_ISA 2
#else
	#define NH_ISA 1
#endif
#include "nanohrtf_core.inl"
const char * name() { return NH_ISA == 4 ? "avx512+vnni" : NH_ISA == 2 ? "avx2" : "sse2"; }
#undef NH_ISA
}
ProcessFn select_process() { return nh_fixed::process; }
const char * select_name() { return nh_fixed::name(); }

#else

namespace nh_sse2 {
#define NH_ISA 1
#include "nanohrtf_core.inl"
#undef NH_ISA
}

#if defined( __clang__ )
	#pragma clang attribute push( __attribute__( ( target( "avx2,fma" ) ) ), apply_to = function )
#elif defined( __GNUC__ )
	#pragma GCC push_options
	#pragma GCC target( "avx2,fma" )
#endif
namespace nh_avx2 {
#define NH_ISA 2
#include "nanohrtf_core.inl"
#undef NH_ISA
}
#if defined( __clang__ )
	#pragma clang attribute pop
#elif defined( __GNUC__ )
	#pragma GCC pop_options
#endif

// The AVX-512 core needs GCC 11 / clang 12 for VNNI; left out under MSVC, which lacks per-function targets
#if ( defined( __clang__ ) && __clang_major__ >= 12 ) || ( !defined( __clang__ ) && defined( __GNUC__ ) && __GNUC__ >= 11 )
	#define NH_HAVE_AVX512 1
	#if defined( __clang__ )
		#pragma clang attribute push( __attribute__( ( target( "avx512f,avx512bw,avx512vnni,avx2,fma" ) ) ), apply_to = function )
	#else
		#pragma GCC push_options
		#pragma GCC target( "avx512f,avx512bw,avx512vnni,avx2,fma" )
	#endif
	namespace nh_avx512 {
	#define NH_ISA 4
	#include "nanohrtf_core.inl"
	#undef NH_ISA
	}
	#if defined( __clang__ )
		#pragma clang attribute pop
	#else
		#pragma GCC pop_options
	#endif
#else
	#define NH_HAVE_AVX512 0
#endif

#if !defined( NH_FORCE_ISA )
void cpuid( unsigned leaf, unsigned sub, unsigned r[ 4 ] ) {
#if defined( _MSC_VER ) && !defined( __clang__ )
	int v[ 4 ];
	__cpuidex( v, int( leaf ), int( sub ) );
	for( int i = 0; i < 4; i++ ) r[ i ] = unsigned( v[ i ] );
#else
	__cpuid_count( leaf, sub, r[ 0 ], r[ 1 ], r[ 2 ], r[ 3 ] );
#endif
}

unsigned long long xgetbv0() { // which register states the OS saves
#if defined( _MSC_VER ) && !defined( __clang__ )
	return _xgetbv( 0 );
#else
	unsigned lo, hi;
	__asm__ __volatile__( ".byte 0x0f, 0x01, 0xd0" : "=a"( lo ), "=d"( hi ) : "c"( 0 ) ); // xgetbv
	return ( (unsigned long long) hi << 32 ) | lo;
#endif
}
#endif

int detect_isa() {
#if defined( NH_FORCE_ISA ) // for testing
	return NH_FORCE_ISA;
#else
	unsigned r[ 4 ];
	cpuid( 0, 0, r );
	unsigned max_leaf = r[ 0 ];
	cpuid( 1, 0, r );
	bool fma = r[ 2 ] >> 12 & 1, osxsave = r[ 2 ] >> 27 & 1, avx = r[ 2 ] >> 28 & 1;
	if( max_leaf < 7 || !osxsave || !avx )
		return 1;
	unsigned long long xcr0 = xgetbv0();
	if( ( xcr0 & 0x6 ) != 0x6 ) // SSE and AVX state
		return 1;
	cpuid( 7, 0, r );
	bool avx2 = r[ 1 ] >> 5 & 1, avx512f = r[ 1 ] >> 16 & 1, avx512bw = r[ 1 ] >> 30 & 1, vnni512 = r[ 2 ] >> 11 & 1;
	if( NH_HAVE_AVX512 && avx512f && avx512bw && vnni512 && ( xcr0 & 0xe6 ) == 0xe6 ) // + opmask, zmm state
		return 4;
	if( avx2 && fma )
		return 2;
	return 1;
#endif
}

ProcessFn select_process() {
	switch( detect_isa() ) {
#if NH_HAVE_AVX512
		case 4: return nh_avx512::process;
#endif
		case 2: return nh_avx2::process;
		default: return nh_sse2::process;
	}
}

const char * select_name() {
	int isa = detect_isa();
	return isa == 4 ? "avx512+vnni" : isa == 2 ? "avx2" : "sse2";
}

#endif

void run( const nhListener & listener, nhSource * s, nhVec3 pos, float gain, const float * mono,
		size_t num_frames, float * out, bool mix ) {
	if( num_frames == 0 )
		return;

	// Direction in listener space -> elevation/azimuth
	nhVec3 d = { pos.x - listener.pos.x, pos.y - listener.pos.y, pos.z - listener.pos.z };
	float len = sqrtf( d.x * d.x + d.y * d.y + d.z * d.z );
	if( len != 0.0f ) {
		float inv = 1.0f / len;
		d = { d.x * inv, d.y * inv, d.z * inv };
	}
	const nhVec3 & f = listener.forward;
	const nhVec3 & u = listener.up;
	nhVec3 r = { f.y * u.z - f.z * u.y, f.z * u.x - f.x * u.z, f.x * u.y - f.y * u.x };
	float dx = d.x * r.x + d.y * r.y + d.z * r.z;
	float dy = d.x * u.x + d.y * u.y + d.z * u.z;
	float dz = -( d.x * f.x + d.y * f.y + d.z * f.z );
	float elevation = asinf( dy < -1.0f ? -1.0f : dy > 1.0f ? 1.0f : dy );
	float azimuth = atan2f( dx, -dz );

	static const ProcessFn process = select_process(); // once, thread-safe
	process( elevation, azimuth, s, gain, mono, num_frames, out, mix );
}

} // namespace

void nh_binauralize( const nhListener & listener, nhSource * source, nhVec3 source_pos, float gain,
		const float * mono, size_t num_frames, float * interleaved_stereo ) {
	run( listener, source, source_pos, gain, mono, num_frames, interleaved_stereo, false );
}

void nh_binauralize_mix( const nhListener & listener, nhSource * source, nhVec3 source_pos, float gain,
		const float * mono, size_t num_frames, float * interleaved_stereo ) {
	run( listener, source, source_pos, gain, mono, num_frames, interleaved_stereo, true );
}

uint32_t nh_sample_rate() {
	return kSampleRate;
}

const char * nh_instruction_set() {
	static const char * const name = select_name();
	return name;
}
