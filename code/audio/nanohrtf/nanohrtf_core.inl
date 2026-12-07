// nanohrtf's processing core, compiled once per instruction set by nanohrtf.cpp:
//   NH_ISA 1 = SSE2, 2 = AVX2 + FMA, 4 = AVX-512 BW + VNNI, 0 = float (ARM NEON, or scalar).
// x86 convolves in 16-bit integers (pmaddwd / VNNI), twice the multiply-adds per instruction of
// float FMAs; each call's input is scaled to the full 16-bit range first, so rounding stays ~80 dB
// below the signal. Float builds convolve in float.

#if NH_ISA == 4
	typedef __m512 V; typedef __m512i VI; enum { W = 16 };
	static inline V splat( float x ) { return _mm512_set1_ps( x ); }
	static inline V loadu( const float * p ) { return _mm512_loadu_ps( p ); }
	static inline void storeu( float * p, V v ) { _mm512_storeu_ps( p, v ); }
	static inline V mul( V a, V b ) { return _mm512_mul_ps( a, b ); }
	static inline V add( V a, V b ) { return _mm512_add_ps( a, b ); }
	static inline V vmin( V a, V b ) { return _mm512_min_ps( a, b ); }
	static inline V vmax( V a, V b ) { return _mm512_max_ps( a, b ); }
	static inline V madd( V acc, V a, V b ) { return _mm512_fmadd_ps( a, b, acc ); }
	static inline V maxabs( V m, V x ) { return _mm512_max_ps( m, _mm512_abs_ps( x ) ); }
	static inline float hmax( V v ) { return _mm512_reduce_max_ps( v ); }
	static inline VI izero() { return _mm512_setzero_si512(); }
	static inline VI iload( const int32_t * p ) { return _mm512_loadu_si512( p ); }
	static inline void istore( int32_t * p, VI v ) { _mm512_storeu_si512( p, v ); }
	static inline VI iset( int32_t x ) { return _mm512_set1_epi32( x ); }
	static inline VI iadd( VI a, VI b ) { return _mm512_add_epi32( a, b ); }
	static inline V tofloat( VI v ) { return _mm512_cvtepi32_ps( v ); }
	static inline VI toint( V v ) { return _mm512_cvtps_epi32( v ); }
	static inline VI pairs( VI lo, VI hi ) {
		return _mm512_or_si512( _mm512_and_si512( lo, _mm512_set1_epi32( 0xffff ) ), _mm512_slli_epi32( hi, 16 ) );
	}
	#if defined( __clang__ ) // clang splits the intrinsic back into vpmaddwd + vpaddd, which is ~1.4x slower
		static inline VI dot( VI acc, VI x, VI h ) { __asm__( "vpdpwssd %2, %1, %0" : "+v"( acc ) : "v"( x ), "v"( h ) ); return acc; }
	#else
		static inline VI dot( VI acc, VI x, VI h ) { return _mm512_dpwssd_epi32( acc, x, h ); }
	#endif
#elif NH_ISA == 2
	typedef __m256 V; typedef __m256i VI; enum { W = 8 };
	static inline V splat( float x ) { return _mm256_set1_ps( x ); }
	static inline V loadu( const float * p ) { return _mm256_loadu_ps( p ); }
	static inline void storeu( float * p, V v ) { _mm256_storeu_ps( p, v ); }
	static inline V mul( V a, V b ) { return _mm256_mul_ps( a, b ); }
	static inline V add( V a, V b ) { return _mm256_add_ps( a, b ); }
	static inline V vmin( V a, V b ) { return _mm256_min_ps( a, b ); }
	static inline V vmax( V a, V b ) { return _mm256_max_ps( a, b ); }
	static inline V madd( V acc, V a, V b ) { return _mm256_fmadd_ps( a, b, acc ); }
	static inline V maxabs( V m, V x ) { return _mm256_max_ps( m, _mm256_andnot_ps( _mm256_set1_ps( -0.0f ), x ) ); }
	static inline float hmax( V v ) {
		__m128 m = _mm_max_ps( _mm256_castps256_ps128( v ), _mm256_extractf128_ps( v, 1 ) );
		m = _mm_max_ps( m, _mm_movehl_ps( m, m ) );
		return _mm_cvtss_f32( _mm_max_ss( m, _mm_shuffle_ps( m, m, 1 ) ) );
	}
	static inline VI izero() { return _mm256_setzero_si256(); }
	static inline VI iload( const int32_t * p ) { return _mm256_loadu_si256( (const __m256i *) p ); }
	static inline void istore( int32_t * p, VI v ) { _mm256_storeu_si256( (__m256i *) p, v ); }
	static inline VI iset( int32_t x ) { return _mm256_set1_epi32( x ); }
	static inline VI iadd( VI a, VI b ) { return _mm256_add_epi32( a, b ); }
	static inline V tofloat( VI v ) { return _mm256_cvtepi32_ps( v ); }
	static inline VI toint( V v ) { return _mm256_cvtps_epi32( v ); }
	static inline VI pairs( VI lo, VI hi ) {
		return _mm256_or_si256( _mm256_and_si256( lo, _mm256_set1_epi32( 0xffff ) ), _mm256_slli_epi32( hi, 16 ) );
	}
	static inline VI dot( VI acc, VI x, VI h ) { return _mm256_add_epi32( acc, _mm256_madd_epi16( x, h ) ); }
#elif NH_ISA == 1
	typedef __m128 V; typedef __m128i VI; enum { W = 4 };
	static inline V splat( float x ) { return _mm_set1_ps( x ); }
	static inline V loadu( const float * p ) { return _mm_loadu_ps( p ); }
	static inline void storeu( float * p, V v ) { _mm_storeu_ps( p, v ); }
	static inline V mul( V a, V b ) { return _mm_mul_ps( a, b ); }
	static inline V add( V a, V b ) { return _mm_add_ps( a, b ); }
	static inline V vmin( V a, V b ) { return _mm_min_ps( a, b ); }
	static inline V vmax( V a, V b ) { return _mm_max_ps( a, b ); }
	static inline V madd( V acc, V a, V b ) { return _mm_add_ps( acc, _mm_mul_ps( a, b ) ); }
	static inline V maxabs( V m, V x ) { return _mm_max_ps( m, _mm_andnot_ps( _mm_set1_ps( -0.0f ), x ) ); }
	static inline float hmax( V m ) {
		m = _mm_max_ps( m, _mm_movehl_ps( m, m ) );
		return _mm_cvtss_f32( _mm_max_ss( m, _mm_shuffle_ps( m, m, 1 ) ) );
	}
	static inline VI izero() { return _mm_setzero_si128(); }
	static inline VI iload( const int32_t * p ) { return _mm_loadu_si128( (const __m128i *) p ); }
	static inline void istore( int32_t * p, VI v ) { _mm_storeu_si128( (__m128i *) p, v ); }
	static inline VI iset( int32_t x ) { return _mm_set1_epi32( x ); }
	static inline VI iadd( VI a, VI b ) { return _mm_add_epi32( a, b ); }
	static inline V tofloat( VI v ) { return _mm_cvtepi32_ps( v ); }
	static inline VI toint( V v ) { return _mm_cvtps_epi32( v ); }
	static inline VI pairs( VI lo, VI hi ) {
		return _mm_or_si128( _mm_and_si128( lo, _mm_set1_epi32( 0xffff ) ), _mm_slli_epi32( hi, 16 ) );
	}
	static inline VI dot( VI acc, VI x, VI h ) { return _mm_add_epi32( acc, _mm_madd_epi16( x, h ) ); }
#elif NH_NEON
	typedef float32x4_t V; enum { W = 4 };
	static inline V splat( float x ) { return vdupq_n_f32( x ); }
	static inline V loadu( const float * p ) { return vld1q_f32( p ); }
	static inline void storeu( float * p, V v ) { vst1q_f32( p, v ); }
	static inline V madd( V acc, V a, V b ) { return vmlaq_f32( acc, a, b ); }
#else
	typedef float V; enum { W = 1 };
	static inline V splat( float x ) { return x; }
	static inline V loadu( const float * p ) { return *p; }
	static inline void storeu( float * p, V v ) { *p = v; }
	static inline V madd( V acc, V a, V b ) { return acc + a * b; }
#endif

constexpr int kAcc = 8;                // output vectors per kernel group
constexpr int kChunk = 4;              // taps held in registers at once
constexpr int kGroup = kAcc * W;       // outputs per kernel group
constexpr int kOut = ( kBlock + kTaps - 1 + kGroup - 1 ) / kGroup * kGroup; // max outputs per pass
static_assert( kBlock % kGroup == 0 && kBlock >= 2 * kTaps, "fade must fit in the first block" );
static_assert( kPad >= kTaps + 1 && kPad >= 64 + W, "" );

// ---------------------------------------------------------------------------------------------
// Convolution: y[ i ] += scale * sum_j h[ j ] * z[ i - j ] for i in [ 0, count ), where z is zero
// outside [ -prefix, nz ). Vectorized across outputs. Groups that need every tap use a
// register-blocked kernel: a few taps stay in registers and each input vector loaded is reused
// for several outputs, so the kernel is bound by arithmetic rather than loads. Groups at the
// edges, where some taps only touch zeros, use a simpler kernel that skips those taps.
//
// z is the filter's input, gain( m ) * x[ m - delay ], built by fill_new/fill_old into a buffer
// that is readable on [ -kPad, kOut ); z[ -63, 0 ) is carried over between blocks of one call.

#if NH_ISA != 0

typedef int32_t Elem; // see pack()

// Largest |x| among everything this call reads, so one scale serves both ears and every block
float input_peak( const float * history, const float * mono, size_t n ) {
	V m = splat( 0.0f );
	for( int i = 0; i < kHistory; i += W )
		m = maxabs( m, loadu( history + i ) );
	size_t i = 0;
	for( ; i + W <= n; i += W )
		m = maxabs( m, loadu( mono + i ) );
	float peak = hmax( m );
	for( ; i < n; i++ )
		peak = fabsf( mono[ i ] ) > peak ? fabsf( mono[ i ] ) : peak;
	return peak;
}

// Maps the loudest possible filter input, |gain| * peak, to 32767
float input_scale( float gain, float peak ) { return 32767.0f / ( fabsf( gain ) * peak ); }

// Writes z[ i ] = c * clamp( a + b * i, 0, 1 ) * src[ i ] for i in [ i0, end ) as packed pairs,
// with z[ i - 1 ] computed the same way. Vectorized; ramps are only a few vectors long.
inline void fill_ramp( Elem * z, const float * src, int i0, int end, float c, float a, float b ) {
	static const float iota[ 16 ] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	V cv = splat( c ), av = splat( a ), bv = splat( b ), one = splat( 1.0f ), zero = splat( 0.0f );
	for( int i = i0; i < end; i += W ) {
		V wlo = add( av, mul( bv, add( splat( float( i ) ), loadu( iota ) ) ) );
		V whi = add( av, mul( bv, add( splat( float( i - 1 ) ), loadu( iota ) ) ) );
		wlo = vmin( one, vmax( zero, wlo ) );
		whi = vmin( one, vmax( zero, whi ) );
		istore( z + i, pairs( toint( mul( mul( loadu( src + i ), cv ), wlo ) ),
		                      toint( mul( mul( loadu( src + i - 1 ), cv ), whi ) ) ) );
	}
}

// z[ i ] = c * ramp( i ) * src[ i ] for i in [ 0, n ), ramping in over the first fade - done frames
void fill_new( Elem * z, const float * src, int n, size_t done, size_t fade, float c, bool last ) {
	int i = 0;
	if( done < fade ) { // ramp weight ( done + i ) / fade
		int ramp = int( fade - done ) + 1; // + 1: the hi half of the next vector still ramps
		i = ( ramp < n ? ramp : n ) + W - 1;
		i -= i % W;
		fill_ramp( z, src, 0, i, c, float( done ) / float( fade ), 1.0f / float( fade ) );
	}
	V cv = splat( c );
	for( ; i < n; i += W )
		istore( z + i, pairs( toint( mul( loadu( src + i ), cv ) ), toint( mul( loadu( src + i - 1 ), cv ) ) ) );
	if( done == 0 ) // z[ -1 ] belongs to the previous filter
		z[ 0 ] = pack( low( z[ 0 ] ), 0 );
	if( last ) { // the tail reads past n
		z[ n ] = pack( 0, low( z[ n - 1 ] ) );
		memset( z + n + 1, 0, size_t( kOut - n - 1 ) * sizeof( Elem ) );
	}
}

// z[ i ] = c * ( 1 - i / fade ) * src[ i ] for i in [ 0, nf ), zero after
void fill_old( Elem * z, const float * src, int nf, size_t fade, float c ) {
	fill_ramp( z, src, 0, nf, c, 1.0f, -1.0f / float( fade ) );
	z[ 0 ] = pack( low( z[ 0 ] ), 0 );
	z[ nf ] = pack( 0, low( z[ nf - 1 ] ) );
	memset( z + nf + 1, 0, size_t( kOut - nf - 1 ) * sizeof( Elem ) );
}

// Accumulators and taps are named variables (not arrays) so every compiler keeps them in registers:
// 8 output vectors a0..a7, 4 taps h0..h3, and 11 input loads per 32 multiply-adds.
#if NH_ISA == 4
// AVX-512: VNNI multiply-adds have 5 cycles of latency, so alternate phases between two sets of
// accumulators (a and b) to halve the dependency chains; 32 registers leave room for both.
void block_kernel( const int32_t * hp, const int32_t * p, float * y, float scale ) {
	constexpr int H = W / 2;
	static_assert( kAcc == 8 && kChunk == 4 && kPairs / H == kChunk && H % 2 == 0, "kernel is written for 8x4" );
	VI a0 = izero(), a1 = a0, a2 = a0, a3 = a0, a4 = a0, a5 = a0, a6 = a0, a7 = a0;
	VI b0 = a0, b1 = a0, b2 = a0, b3 = a0, b4 = a0, b5 = a0, b6 = a0, b7 = a0, x;
	for( int q = 0; q < H; q += 2 ) {
		{
			VI h0 = iset( hp[ q ] ), h1 = iset( hp[ q + H ] ), h2 = iset( hp[ q + 2 * H ] ), h3 = iset( hp[ q + 3 * H ] );
			const int32_t * base = p - 2 * q;
			{ x = iload( base + -3 * W ); a0 = dot( a0, x, h3 ); }
			{ x = iload( base + -2 * W ); a0 = dot( a0, x, h2 ); a1 = dot( a1, x, h3 ); }
			{ x = iload( base + -1 * W ); a0 = dot( a0, x, h1 ); a1 = dot( a1, x, h2 ); a2 = dot( a2, x, h3 ); }
			{ x = iload( base +  0 * W ); a0 = dot( a0, x, h0 ); a1 = dot( a1, x, h1 ); a2 = dot( a2, x, h2 ); a3 = dot( a3, x, h3 ); }
			{ x = iload( base +  1 * W ); a1 = dot( a1, x, h0 ); a2 = dot( a2, x, h1 ); a3 = dot( a3, x, h2 ); a4 = dot( a4, x, h3 ); }
			{ x = iload( base +  2 * W ); a2 = dot( a2, x, h0 ); a3 = dot( a3, x, h1 ); a4 = dot( a4, x, h2 ); a5 = dot( a5, x, h3 ); }
			{ x = iload( base +  3 * W ); a3 = dot( a3, x, h0 ); a4 = dot( a4, x, h1 ); a5 = dot( a5, x, h2 ); a6 = dot( a6, x, h3 ); }
			{ x = iload( base +  4 * W ); a4 = dot( a4, x, h0 ); a5 = dot( a5, x, h1 ); a6 = dot( a6, x, h2 ); a7 = dot( a7, x, h3 ); }
			{ x = iload( base +  5 * W ); a5 = dot( a5, x, h0 ); a6 = dot( a6, x, h1 ); a7 = dot( a7, x, h2 ); }
			{ x = iload( base +  6 * W ); a6 = dot( a6, x, h0 ); a7 = dot( a7, x, h1 ); }
			{ x = iload( base +  7 * W ); a7 = dot( a7, x, h0 ); }
		}
		{
			VI h0 = iset( hp[ q + 1 ] ), h1 = iset( hp[ q + 1 + H ] ), h2 = iset( hp[ q + 1 + 2 * H ] ), h3 = iset( hp[ q + 1 + 3 * H ] );
			const int32_t * base = p - 2 * ( q + 1 );
			{ x = iload( base + -3 * W ); b0 = dot( b0, x, h3 ); }
			{ x = iload( base + -2 * W ); b0 = dot( b0, x, h2 ); b1 = dot( b1, x, h3 ); }
			{ x = iload( base + -1 * W ); b0 = dot( b0, x, h1 ); b1 = dot( b1, x, h2 ); b2 = dot( b2, x, h3 ); }
			{ x = iload( base +  0 * W ); b0 = dot( b0, x, h0 ); b1 = dot( b1, x, h1 ); b2 = dot( b2, x, h2 ); b3 = dot( b3, x, h3 ); }
			{ x = iload( base +  1 * W ); b1 = dot( b1, x, h0 ); b2 = dot( b2, x, h1 ); b3 = dot( b3, x, h2 ); b4 = dot( b4, x, h3 ); }
			{ x = iload( base +  2 * W ); b2 = dot( b2, x, h0 ); b3 = dot( b3, x, h1 ); b4 = dot( b4, x, h2 ); b5 = dot( b5, x, h3 ); }
			{ x = iload( base +  3 * W ); b3 = dot( b3, x, h0 ); b4 = dot( b4, x, h1 ); b5 = dot( b5, x, h2 ); b6 = dot( b6, x, h3 ); }
			{ x = iload( base +  4 * W ); b4 = dot( b4, x, h0 ); b5 = dot( b5, x, h1 ); b6 = dot( b6, x, h2 ); b7 = dot( b7, x, h3 ); }
			{ x = iload( base +  5 * W ); b5 = dot( b5, x, h0 ); b6 = dot( b6, x, h1 ); b7 = dot( b7, x, h2 ); }
			{ x = iload( base +  6 * W ); b6 = dot( b6, x, h0 ); b7 = dot( b7, x, h1 ); }
			{ x = iload( base +  7 * W ); b7 = dot( b7, x, h0 ); }
		}
	}
	V sc = splat( scale );
	storeu( y + 0 * W, madd( loadu( y + 0 * W ), sc, tofloat( iadd( a0, b0 ) ) ) );
	storeu( y + 1 * W, madd( loadu( y + 1 * W ), sc, tofloat( iadd( a1, b1 ) ) ) );
	storeu( y + 2 * W, madd( loadu( y + 2 * W ), sc, tofloat( iadd( a2, b2 ) ) ) );
	storeu( y + 3 * W, madd( loadu( y + 3 * W ), sc, tofloat( iadd( a3, b3 ) ) ) );
	storeu( y + 4 * W, madd( loadu( y + 4 * W ), sc, tofloat( iadd( a4, b4 ) ) ) );
	storeu( y + 5 * W, madd( loadu( y + 5 * W ), sc, tofloat( iadd( a5, b5 ) ) ) );
	storeu( y + 6 * W, madd( loadu( y + 6 * W ), sc, tofloat( iadd( a6, b6 ) ) ) );
	storeu( y + 7 * W, madd( loadu( y + 7 * W ), sc, tofloat( iadd( a7, b7 ) ) ) );
}
#else
void block_kernel( const int32_t * hp, const int32_t * p, float * y, float scale ) {
	constexpr int H = W / 2, kPerPhase = kPairs / H;
	static_assert( kAcc == 8 && kChunk == 4 && kPerPhase % kChunk == 0, "kernel is written for 8x4" );
	VI a0 = izero(), a1 = a0, a2 = a0, a3 = a0, a4 = a0, a5 = a0, a6 = a0, a7 = a0, x;
	for( int q = 0; q < H; q++ ) {
		for( int c = 0; c < kPerPhase; c += kChunk ) {
			// pair q + k*H for output vector a is at base + ( a - k ) * W
			VI h0 = iset( hp[ q + c * H ] ), h1 = iset( hp[ q + ( c + 1 ) * H ] );
			VI h2 = iset( hp[ q + ( c + 2 ) * H ] ), h3 = iset( hp[ q + ( c + 3 ) * H ] );
			const int32_t * base = p - 2 * q - c * W;
			{ x = iload( base + -3 * W ); a0 = dot( a0, x, h3 ); }
			{ x = iload( base + -2 * W ); a0 = dot( a0, x, h2 ); a1 = dot( a1, x, h3 ); }
			{ x = iload( base + -1 * W ); a0 = dot( a0, x, h1 ); a1 = dot( a1, x, h2 ); a2 = dot( a2, x, h3 ); }
			{ x = iload( base +  0 * W ); a0 = dot( a0, x, h0 ); a1 = dot( a1, x, h1 ); a2 = dot( a2, x, h2 ); a3 = dot( a3, x, h3 ); }
			{ x = iload( base +  1 * W ); a1 = dot( a1, x, h0 ); a2 = dot( a2, x, h1 ); a3 = dot( a3, x, h2 ); a4 = dot( a4, x, h3 ); }
			{ x = iload( base +  2 * W ); a2 = dot( a2, x, h0 ); a3 = dot( a3, x, h1 ); a4 = dot( a4, x, h2 ); a5 = dot( a5, x, h3 ); }
			{ x = iload( base +  3 * W ); a3 = dot( a3, x, h0 ); a4 = dot( a4, x, h1 ); a5 = dot( a5, x, h2 ); a6 = dot( a6, x, h3 ); }
			{ x = iload( base +  4 * W ); a4 = dot( a4, x, h0 ); a5 = dot( a5, x, h1 ); a6 = dot( a6, x, h2 ); a7 = dot( a7, x, h3 ); }
			{ x = iload( base +  5 * W ); a5 = dot( a5, x, h0 ); a6 = dot( a6, x, h1 ); a7 = dot( a7, x, h2 ); }
			{ x = iload( base +  6 * W ); a6 = dot( a6, x, h0 ); a7 = dot( a7, x, h1 ); }
			{ x = iload( base +  7 * W ); a7 = dot( a7, x, h0 ); }
		}
	}
	V sc = splat( scale );
	storeu( y + 0 * W, madd( loadu( y + 0 * W ), sc, tofloat( a0 ) ) );
	storeu( y + 1 * W, madd( loadu( y + 1 * W ), sc, tofloat( a1 ) ) );
	storeu( y + 2 * W, madd( loadu( y + 2 * W ), sc, tofloat( a2 ) ) );
	storeu( y + 3 * W, madd( loadu( y + 3 * W ), sc, tofloat( a3 ) ) );
	storeu( y + 4 * W, madd( loadu( y + 4 * W ), sc, tofloat( a4 ) ) );
	storeu( y + 5 * W, madd( loadu( y + 5 * W ), sc, tofloat( a5 ) ) );
	storeu( y + 6 * W, madd( loadu( y + 6 * W ), sc, tofloat( a6 ) ) );
	storeu( y + 7 * W, madd( loadu( y + 7 * W ), sc, tofloat( a7 ) ) );
}

#endif

void convolve( const Taps & h, const Elem * z, int prefix, int nz, float * y, int count, float scale ) {
	scale *= h.inv;
	V sc = splat( scale );
	for( int i = 0; i < count; i += kGroup ) {
		// z is zero-padded, so the block kernel is always correct; at the edges it also multiplies
		// zeros, but it is ~2x faster per multiply-add than the exact per-vector loop below
		int work = 0;
		for( int v = i; v < i + kGroup && v < count; v += W ) {
			int j0 = v - nz + 1 > 0 ? v - nz + 1 : 0;
			int j1 = v + W + prefix < kTaps ? v + W + prefix : kTaps;
			work += j1 > j0 ? j1 - j0 : 0;
		}
		if( work * 5 >= kAcc * kTaps * 2 ) {
			block_kernel( h.pairs, z + i, y + i, scale );
			continue;
		}
		for( int v = i; v < i + kGroup && v < count; v += W ) { // edge: exact tap range per vector
			int j0 = v - nz + 1 > 0 ? v - nz + 1 : 0;
			int j1 = v + W + prefix < kTaps ? v + W + prefix : kTaps;
			VI a0 = izero(), a1 = izero();
			int t = j0 / 2, t1 = ( j1 + 1 ) / 2;
			for( ; t + 1 < t1; t += 2 ) {
				a0 = dot( a0, iload( z + v - 2 * t ), iset( h.pairs[ t ] ) );
				a1 = dot( a1, iload( z + v - 2 * t - 2 ), iset( h.pairs[ t + 1 ] ) );
			}
			if( t < t1 )
				a0 = dot( a0, iload( z + v - 2 * t ), iset( h.pairs[ t ] ) );
			storeu( y + v, madd( loadu( y + v ), sc, tofloat( iadd( a0, a1 ) ) ) );
		}
	}
}

#else // float

typedef float Elem;

// Float needs no input scaling; this only checks for nan/inf input, so that (as on x86) it can't
// poison the output or the source's state: such a call plays out the previous tails only.
float input_peak( const float *, const float * mono, size_t n ) {
	for( size_t i = 0; i < n; i++ )
		if( !( fabsf( mono[ i ] ) <= FLT_MAX ) )
			return INFINITY;
	return 1.0f;
}
float input_scale( float, float ) { return 1.0f; }

void fill_new( Elem * z, const float * src, int n, size_t done, size_t fade, float c, bool last ) {
	int i = 0;
	for( ; done + size_t( i ) < fade && i < n; i++ )
		z[ i ] = c * ( float( done + size_t( i ) ) / float( fade ) ) * src[ i ];
	for( ; i < n; i++ )
		z[ i ] = c * src[ i ];
	if( last )
		memset( z + n, 0, size_t( kOut - n ) * sizeof( Elem ) );
}

void fill_old( Elem * z, const float * src, int nf, size_t fade, float c ) {
	for( int i = 0; i < nf; i++ )
		z[ i ] = c * ( 1.0f - float( i ) / float( fade ) ) * src[ i ];
	memset( z + nf, 0, size_t( kOut - nf ) * sizeof( Elem ) );
}

void block_kernel( const float * h, const float * z, float * y ) {
	constexpr int kPerPhase = kTaps / W;
	static_assert( kAcc == 8 && kChunk == 4 && kPerPhase % kChunk == 0, "kernel is written for 8x4" );
	V a0 = loadu( y + 0 * W ), a1 = loadu( y + 1 * W ), a2 = loadu( y + 2 * W ), a3 = loadu( y + 3 * W );
	V a4 = loadu( y + 4 * W ), a5 = loadu( y + 5 * W ), a6 = loadu( y + 6 * W ), a7 = loadu( y + 7 * W ), x;
	for( int ph = 0; ph < W; ph++ ) {
		for( int c = 0; c < kPerPhase; c += kChunk ) {
			// tap ph + k*W for output vector a is at base + ( a - k ) * W
			V h0 = splat( h[ ph + c * W ] ), h1 = splat( h[ ph + ( c + 1 ) * W ] );
			V h2 = splat( h[ ph + ( c + 2 ) * W ] ), h3 = splat( h[ ph + ( c + 3 ) * W ] );
			const float * base = z - ph - c * W;
			{ x = loadu( base + -3 * W ); a0 = madd( a0, h3, x ); }
			{ x = loadu( base + -2 * W ); a0 = madd( a0, h2, x ); a1 = madd( a1, h3, x ); }
			{ x = loadu( base + -1 * W ); a0 = madd( a0, h1, x ); a1 = madd( a1, h2, x ); a2 = madd( a2, h3, x ); }
			{ x = loadu( base +  0 * W ); a0 = madd( a0, h0, x ); a1 = madd( a1, h1, x ); a2 = madd( a2, h2, x ); a3 = madd( a3, h3, x ); }
			{ x = loadu( base +  1 * W ); a1 = madd( a1, h0, x ); a2 = madd( a2, h1, x ); a3 = madd( a3, h2, x ); a4 = madd( a4, h3, x ); }
			{ x = loadu( base +  2 * W ); a2 = madd( a2, h0, x ); a3 = madd( a3, h1, x ); a4 = madd( a4, h2, x ); a5 = madd( a5, h3, x ); }
			{ x = loadu( base +  3 * W ); a3 = madd( a3, h0, x ); a4 = madd( a4, h1, x ); a5 = madd( a5, h2, x ); a6 = madd( a6, h3, x ); }
			{ x = loadu( base +  4 * W ); a4 = madd( a4, h0, x ); a5 = madd( a5, h1, x ); a6 = madd( a6, h2, x ); a7 = madd( a7, h3, x ); }
			{ x = loadu( base +  5 * W ); a5 = madd( a5, h0, x ); a6 = madd( a6, h1, x ); a7 = madd( a7, h2, x ); }
			{ x = loadu( base +  6 * W ); a6 = madd( a6, h0, x ); a7 = madd( a7, h1, x ); }
			{ x = loadu( base +  7 * W ); a7 = madd( a7, h0, x ); }
		}
	}
	storeu( y + 0 * W, a0 ); storeu( y + 1 * W, a1 ); storeu( y + 2 * W, a2 ); storeu( y + 3 * W, a3 );
	storeu( y + 4 * W, a4 ); storeu( y + 5 * W, a5 ); storeu( y + 6 * W, a6 ); storeu( y + 7 * W, a7 );
}

void edge_kernel( const float * h, const float * z, float * y, int j0, int j1 ) {
	V a0 = loadu( y + 0 * W ), a1 = loadu( y + 1 * W ), a2 = loadu( y + 2 * W ), a3 = loadu( y + 3 * W );
	V a4 = loadu( y + 4 * W ), a5 = loadu( y + 5 * W ), a6 = loadu( y + 6 * W ), a7 = loadu( y + 7 * W );
	for( int j = j0; j < j1; j++ ) {
		V hj = splat( h[ j ] );
		const float * q = z - j;
		a0 = madd( a0, hj, loadu( q + 0 * W ) ); a1 = madd( a1, hj, loadu( q + 1 * W ) );
		a2 = madd( a2, hj, loadu( q + 2 * W ) ); a3 = madd( a3, hj, loadu( q + 3 * W ) );
		a4 = madd( a4, hj, loadu( q + 4 * W ) ); a5 = madd( a5, hj, loadu( q + 5 * W ) );
		a6 = madd( a6, hj, loadu( q + 6 * W ) ); a7 = madd( a7, hj, loadu( q + 7 * W ) );
	}
	storeu( y + 0 * W, a0 ); storeu( y + 1 * W, a1 ); storeu( y + 2 * W, a2 ); storeu( y + 3 * W, a3 );
	storeu( y + 4 * W, a4 ); storeu( y + 5 * W, a5 ); storeu( y + 6 * W, a6 ); storeu( y + 7 * W, a7 );
}

void convolve( const Taps & h, const Elem * z, int prefix, int nz, float * y, int count, float ) {
	for( int i = 0; i < count; i += kGroup ) {
		int j0 = i - nz + 1 > 0 ? i - nz + 1 : 0;
		int j1 = i + kGroup + prefix < kTaps ? i + kGroup + prefix : kTaps;
		if( j0 == 0 && j1 == kTaps )
			block_kernel( h.h, z + i, y + i );
		else if( j0 < j1 )
			edge_kernel( h.h, z + i, y + i, j0, j1 );
	}
}

#endif

// ---------------------------------------------------------------------------------------------

// Renders one call. elevation/azimuth are the source direction in listener space.
void process( float elevation, float azimuth, nhSource * s, float gain, const float * mono,
		size_t num_frames, float * out, bool mix ) {

	// Crossfade from the previous filter/gain over (up to) 64 frames to avoid clicks
	bool changed = s->has_prev && ( elevation != s->elevation || azimuth != s->azimuth || gain != s->gain );
	float old_gain = s->gain;
	size_t fade = changed ? ( num_frames < 64 ? num_frames : 64 ) : 0;

	// Input scaling for the int16 path (1 for float): the loudest input this call maps to 32767
	float peak = input_peak( s->history, mono, num_frames );
	bool audible = peak > 0.0f && peak <= FLT_MAX; // silent, or inf/nan input: only tails play out
	float qn = audible && gain != 0.0f ? input_scale( gain, peak ) : 0.0f;
	float qo = audible && fade > 0 && old_gain != 0.0f ? input_scale( old_gain, peak ) : 0.0f;
	bool run_new = qn > 0.0f && qn <= FLT_MAX; // also rules out input too quiet (~1e-35) to scale
	bool run_old = qo > 0.0f && qo <= FLT_MAX;

	// The previous call's filter (cached in the source) is the one to fade out; only build a new
	// one if the direction moved
	Taps cur[ 2 ], old[ 2 ];
	int dcur[ 2 ], dold[ 2 ];
	for( int e = 0; e < 2 && run_old; e++ ) {
		old[ e ] = load_taps( s->taps[ e ], s->tap_inv[ e ] );
		dold[ e ] = s->delay[ e ];
	}
	if( !s->has_prev || elevation != s->elevation || azimuth != s->azimuth ) {
		Filter f;
		build_filter( elevation, azimuth, &f );
		for( int e = 0; e < 2; e++ ) {
			quantize_taps( f.taps[ e ], s->taps[ e ], &s->tap_inv[ e ] );
			s->delay[ e ] = uint8_t( f.delay[ e ] );
		}
	}
	for( int e = 0; e < 2 && run_new; e++ ) {
		cur[ e ] = load_taps( s->taps[ e ], s->tap_inv[ e ] );
		dcur[ e ] = s->delay[ e ];
	}
	s->elevation = elevation;
	s->azimuth = azimuth;
	s->gain = gain;
	s->has_prev = true;

	// Same semantics as OpenAL Soft / gghrtf: each input sample is weighted by the fading
	// gains and run through the filter that was current when it arrived, so the old filter's
	// tail rings out naturally. Done in gather form per block instead of scattering per sample.
	alignas( 64 ) float x[ kHistory + kBlock + W ];
	alignas( 64 ) Elem zn[ 2 ][ kPad + kOut ];
	alignas( 64 ) Elem zo[ 2 ][ kPad + kOut ];
	alignas( 64 ) float y[ 2 ][ kOut ];
	memcpy( x, s->history, sizeof( s->history ) );
	for( int e = 0; e < 2; e++ ) {
		memset( zn[ e ], 0, kPad * sizeof( Elem ) );
		memset( zo[ e ], 0, kPad * sizeof( Elem ) );
	}

	for( size_t done = 0; done < num_frames; ) {
		int n = int( num_frames - done < size_t( kBlock ) ? num_frames - done : size_t( kBlock ) );
		bool last = done + size_t( n ) == num_frames;
		int ny = n + ( last ? kTaps - 1 : 0 ); // the final block also produces the next call's tail
		int ny_round = ( ny + kGroup - 1 ) / kGroup * kGroup;
		int nf = done < fade ? int( fade - done < size_t( n ) ? fade - done : size_t( n ) ) : 0;
		memcpy( x + kHistory, mono + done, size_t( n ) * sizeof( float ) );
		memset( x + kHistory + n, 0, W * sizeof( float ) ); // vector loops may read a little past n

		for( int e = 0; e < 2; e++ ) {
			int head = done == 0 ? kTaps - 1 : 0;
			if( head > 0 )
				memcpy( y[ e ], s->tail[ e ], sizeof( s->tail[ e ] ) );
			memset( y[ e ] + head, 0, size_t( ny_round - head ) * sizeof( float ) );

			if( run_new ) {
				Elem * z = zn[ e ] + kPad;
				fill_new( z, x + kHistory - dcur[ e ], n, done, fade, gain * qn, last );
				convolve( cur[ e ], z, done == 0 ? 0 : kTaps - 1, n, y[ e ], ny, 1.0f / qn );
				if( !last )
					memcpy( z - ( kTaps - 1 ), z + n - ( kTaps - 1 ), ( kTaps - 1 ) * sizeof( Elem ) ); // carry
			}

			if( nf > 0 && run_old ) { // only ever in the first block, as kBlock >= 64
				Elem * z = zo[ e ] + kPad;
				fill_old( z, x + kHistory - dold[ e ], nf, fade, old_gain * qo );
				convolve( old[ e ], z, 0, nf, y[ e ], nf + kTaps - 1, 1.0f / qo );
			}
		}

		float * o = out + done * 2;
		for( int i = 0; i < n; i++ ) {
			if( mix ) { o[ 2 * i ] += y[ 0 ][ i ]; o[ 2 * i + 1 ] += y[ 1 ][ i ]; }
			else       { o[ 2 * i ] = y[ 0 ][ i ];  o[ 2 * i + 1 ] = y[ 1 ][ i ]; }
		}
		if( last ) {
			memcpy( s->tail[ 0 ], y[ 0 ] + n, sizeof( s->tail[ 0 ] ) );
			memcpy( s->tail[ 1 ], y[ 1 ] + n, sizeof( s->tail[ 1 ] ) );
		}

		memmove( x, x + n, sizeof( s->history ) );
		done += size_t( n );
	}

	memcpy( s->history, x, sizeof( s->history ) );
}

