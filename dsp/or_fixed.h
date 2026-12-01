// bump: fixed-point helpers shared by every drum.
//
// Rules (they hold on the unit's audio thread, and the host build checks the first two):
//   - no floating point, no standard library;
//   - no 64-bit arithmetic and no division by a variable (the pack links no runtime);
//   - every product fits 32 bits: the comments give each operand's range.
// Signals are Q15 held in int (full scale +-32767, a little headroom before the final clamp).
// Envelopes are Q30 in u32 (1.0 = 2^30). Phases are u32, a whole cycle 2^32.

#ifndef OR_FIXED_H
#define OR_FIXED_H

#include "or_tables.h"

typedef unsigned int u32;

enum { OR_RATE = 88200, OR_FRAMES = 128, OR_FRAMES_SHIFT = 7 };
enum { OR_ONE = 1 << 30 };                  // an envelope's full level
enum { OR_SEMI_Q12 = 341 };                 // one semitone in Q12 octaves (4096 / 12 = 341.3)
enum { OR_HZ_TO_INC = 48696 };              // phase increment per Hz at 88,200 frames a second (2^32 / 88200)
enum { OR_RAD_TO_PHASE_Q15 = 20861 };       // phase units per radian, per Q15 unit of a modulator (2^32 / 2pi / 32768)

static inline int or_clamp15(int v) { return v > 32767 ? 32767 : v < -32767 ? -32767 : v; }

// a * k / 65536, for any a and k from 0 to 65536.
static inline u32 or_mul_u16(u32 a, u32 k) { return (a >> 16) * k + (((a & 0xffffu) * k) >> 16); }

// Linear blend from a to b by p, p a Q15 fraction 0..32767 (a, b within +-65535).
static inline int or_lerp(int a, int b, int p) { return a + (((b - a) * p) >> 15); }

// A parameter value 0..100 as a Q15 fraction 0..32700 (out-of-range values are clamped).
static inline int or_param_q15(int v) { v = v < 0 ? 0 : v > 100 ? 100 : v; return v * 327; }

// Q15 square: p * p, for p 0..32767.
static inline int or_sq15(int p) { return (p * p) >> 15; }

// sin(2 pi phase / 2^32), Q15, linearly interpolated from a 1024-point table.
static inline int or_sin(u32 phase) {
    u32 i = phase >> 22;
    int f = (int)((phase >> 7) & 0x7fffu);
    int a = or_sine[i], b = or_sine[i + 1u];
    return a + (((int)(short)(b - a) * (int)(short)f) >> 15);   // both fit 16 bits: one single-cycle multiply on the Blackfin
}

// base * 2^(x / 4096): x in Q12 octaves, about -16..+8 octaves. Saturates rather than wrapping.
static inline u32 or_exp2_mul(u32 base, int x) {
    int n = x >> 12;                        // floor, also for x < 0
    u32 f = (u32)x & 4095u;
    u32 i = f >> 4, t = f & 15u;
    u32 m = or_exp2_frac[i] + (((or_exp2_frac[i + 1u] - or_exp2_frac[i]) * t) >> 4);   // 2^frac - 1, Q16
    u32 r = base + or_mul_u16(base, m);
    if (r < base) r = 0xffffffffu;
    if (n >= 0) {
        if (n > 31 || r > (0xffffffffu >> n)) return 0xffffffffu;
        return r << n;
    }
    n = -n;
    return n > 31 ? 0u : r >> n;
}

// log2(x) in Q16 for x > 0 (0 for x == 0).
static inline int or_log2_q16(u32 x) {
    if (x == 0) return 0;
    int n = 31;
    u32 v = x;
    if (!(v & 0xffff0000u)) { n -= 16; v <<= 16; }
    if (!(v & 0xff000000u)) { n -= 8; v <<= 8; }
    if (!(v & 0xf0000000u)) { n -= 4; v <<= 4; }
    if (!(v & 0xc0000000u)) { n -= 2; v <<= 2; }
    if (!(v & 0x80000000u)) { n -= 1; v <<= 1; }
    u32 i = (v >> 23) & 255u;               // v has its top bit set: the next eight bits index the table
    u32 f = (v >> 7) & 0xffffu;
    u32 a = or_log2_frac[i], b = or_log2_frac[i + 1u];
    return (n << 16) + (int)(a + (((b - a) * f) >> 16));
}

// The per-block multiplier (Q16) for a decay index (see or_tables.h: OR_T_...), interpolated.
static inline u32 or_decay_k(int t) {
    if (t < 0) t = 0;
    if (t > 65535) t = 65535;
    u32 i = (u32)t >> 8, f = (u32)t & 255u;
    u32 a = or_decay_table[i], b = or_decay_table[i + 1u];
    return a + (((b - a) * f) >> 8);        // b >= a: longer times decay less per block
}

// A 32-bit linear congruential generator; the top bits are the useful ones.
static inline u32 or_rand(u32* s) { *s = *s * 1664525u + 1013904223u; return *s; }
static inline int or_noise15(u32* s) { return (int)(or_rand(s) >> 16) - 32768; }

// An exponential envelope, stepped once a block and interpolated linearly across it.
struct OrEnv { u32 level, k; };

static inline void or_env_start(OrEnv* e, u32 level, int t60) { e->level = level; e->k = or_decay_k(t60); }

// Advances the envelope by one block. Answers its level at the block's start (Q30) and sets *delta, the per-frame step.
// The step is rounded towards zero, so the ramp never passes below the block's end level (never below 0): a level
// that went negative would read as a huge unsigned value wherever it scales something (an FM index, a sweep).
static inline int or_env_block(OrEnv* e, int* delta) {
    u32 start = e->level;
    u32 end = or_mul_u16(start, e->k);       // k <= 65535: end <= start
    e->level = end;
    *delta = -(int)((start - end) >> OR_FRAMES_SHIFT);
    return (int)start;
}

// Soft clip: x (Q15, any level) to +-32767, a cubic that is flat at +-1.5 and linear near 0.
static inline int or_soft(int x) {
    int s = x < 0;
    u32 a = (u32)(s ? -x : x);
    if (a >= 49151u) return s ? -32767 : 32767;
    u32 a2 = (a * a) >> 15;                 // up to 73,726
    u32 a3 = (a2 * a) >> 15;                // up to 110,590
    int y = (int)a - (int)((a3 * 4855u) >> 15);   // x - (4/27) x^3
    if (y > 32767) y = 32767;
    return s ? -y : y;
}

// a * c / 32768 for |a| < 2^30 and c 0..32767: a 32 x 16 multiply split into two 16 x 16 products. Both halves
// are cast to short so that the Blackfin's compiler uses its single-cycle 16-bit multiplies, not the slow 32-bit one.
static inline int or_mulq(int a, int c) {
    short hi = (short)(a >> 15), lo = (short)(a & 0x7fff), k = (short)c;
    return (int)hi * (int)k + (((int)lo * (int)k) >> 15);
}

// 2^(x / 65536) for x (Q16) from about 0 to 31: the whole power of two read through the exp2 table.
static inline u32 or_exp2_q16(int x) { return or_exp2_mul(1u << 16, (x >> 4) - 16 * 4096); }

// A Chamberlin state-variable filter. States are Q19 (Q15 with 4 bits more, for low-level precision).
//   f  2 sin(pi fc / rate), Q15: accurate up to fc = rate / 6, where f is 1.0 (32767)
//   q  1 / Q, Q15 (0..65535)
struct OrSvf { int low, band; };

static inline int or_svf_band(OrSvf* s, int in, int f, int q) {
    s->low += or_mulq(s->band, f);
    int high = in - s->low - or_mulq(s->band, q);
    s->band += or_mulq(high, f);
    return s->band;
}

// The SVF's f for a phase increment at the full rate, the filter running at the full rate (`half` 0) or at half
// of it (`half` 1). Answers 0 above the accurate range (fc > rate / 6: 14.7 kHz at full rate, 7.35 kHz at half).
static inline int or_svf_f(u32 inc, int half) {
    u32 angle = half ? inc : inc >> 1;            // pi fc / rate as a phase
    if (angle > 0x15555555u) return 0;            // above 1/12 of a cycle
    int f = 2 * or_sin(angle);
    return f > 32767 ? 32767 : f;                // or_mulq's range (2 sin 30 degrees is exactly 32768)
}

#endif
