// bump: the hat (orange knob).
//
// Six square oscillators at inharmonic frequencies and a noise source, mixed by `metal`, through two resonant
// band-passes in parallel and a high-pass, under an exponential decay.
//
//   tune  (P4)  -2 to +2 octaves: the oscillators and the filters move together (the filters stop at 14 kHz)
//   decay       on no knob: the keys set it, from tight to crash
//   metal (P8)  noise -> ringing squares, the band-passes' resonance rising with it
//   velocity    the band-passes higher (brighter)
//   keys        a pitch and offsets to metal and decay each: tight, closed, open, ride, ting, crash (or_engine.cpp)
// Any new hat note takes the hat over, so a closed hat chokes a ringing open one (or_engine.cpp).
//
// Curves: the CURVES block in or_hat_begin, and the oscillator row below.

#include "or_engine.h"

enum { HAT_HP_A = 8125 };                         // the final high-pass's one-pole coefficient: ~4 kHz at tune 50
enum { HAT_END = OR_ONE >> 14 };                  // -84 dB: done
enum { HAT_SHIFT = 5 };
static const u32 HAT_F_MOST = 14000u * (u32)OR_HZ_TO_INC;   // the filters' highest: inside the full-rate SVF's range (14.7 kHz)
enum { HAT_MAKEUP_NOISE = 5800, HAT_MAKEUP_OCTAVES = 11223 };   // Q12 output gain at metal 0, and its rise to metal 100 (Q12
                                                                 // octaves: 2.74, +16.5 dB, measured: squares in narrow bands are quiet)                           // Q19 filter output to Q15, less 1 bit for the band-passes' gain

// The oscillators, Hz, as phase increments: an inharmonic row in the classic metal-hat range.
static const u32 hat_incs[OR_HAT_OSCS] = {
    205 * OR_HZ_TO_INC, 304 * OR_HZ_TO_INC, 370 * OR_HZ_TO_INC,
    523 * OR_HZ_TO_INC, 540 * OR_HZ_TO_INC, 800 * OR_HZ_TO_INC,
};

void or_hat_begin(OrVoice* v, const int* values) {
    OrHat* d = &v->u.hat;
    int tn = or_param_q15(values[OR_P_TUNE]);
    int dk = or_param_q15(v->aux);                                             // the decay: the key's, on no knob
    int mt = or_param_q15(values[OR_P_METAL]);
    int vel = v->vel;

    // ---- CURVES ----
    int amp_t = or_lerp(OR_T_10MS, OR_T_5S, dk);                               // a 10 ms tick to a 5 s wash
    d->metal = mt;                                                              // squares' share: none (pure noise) to all
    d->makeup = (int)or_exp2_mul((u32)HAT_MAKEUP_NOISE, (mt * HAT_MAKEUP_OCTAVES) >> 15);   // Q12: evens out the level
    int q = or_lerp(32767, 1300, mt);                                           // 1/Q: 1.0 (broad hiss) to 0.04 (ringing)
    int lift = (vel * 4096) >> 15;                                              // velocity: up to +1 octave of filter, Q12
    int darker = (mt * 6144) >> 15;                                             // metal pulls the filters down 1.5 octaves
    int tune = ((tn * 16384) >> 15) - 8192;                                     // tune: -2 to +2 octaves, oscillators and filters together
    u32 f1_inc = or_exp2_mul(7000u * (u32)OR_HZ_TO_INC, lift - 2048 - darker + tune);  // 4.9-9.9 kHz, down to 1.7 kHz at full metal
    u32 f2_inc = or_exp2_mul(10500u * (u32)OR_HZ_TO_INC, (lift >> 1) - 1024 - ((darker * 21845) >> 15) + tune);  // 7.4-10.5 kHz, down an octave
    int spread = (mt * 2048) >> 15;                                             // and spreads the oscillators: up to +0.5 oct each step
    // ---- end CURVES ----

    int pitch = v->pitch + tune;
    for (u32 i = 0; i < (u32)OR_HAT_OSCS; ++i) {
        d->inc[i] = or_exp2_mul(hat_incs[i], pitch + (((int)i * spread * 6554) >> 15));   // i x spread / 5
        d->phase[i] = (u32)i * 0x2aaaaaabu + (v->noise & 0x0fffffffu);          // spread starts, not all in step
    }
    if (f1_inc > HAT_F_MOST) f1_inc = HAT_F_MOST;                               // tuned up, the filters stop at 14 kHz
    if (f2_inc > HAT_F_MOST) f2_inc = HAT_F_MOST;
    d->f1 = or_svf_f(f1_inc, 0);
    d->f2 = or_svf_f(f2_inc, 0);
    d->q = q;
    d->bp1.low = d->bp1.band = d->bp2.low = d->bp2.band = 0;
    d->hp_lp = 0;
    if (tune < 0) d->makeup = (int)or_exp2_mul((u32)d->makeup, ((-tune) * 1638) >> 12);   // tuned down: up to +4.8 dB, measured
    u32 hp = or_exp2_mul((u32)HAT_HP_A, tune);                                 // the high-pass follows the tune: 1 kHz to 16 kHz
    d->hp_a = hp > 26000u ? 26000 : (int)hp;
    if (amp_t > 65535) amp_t = 65535;
    or_env_start(&d->amp, OR_ONE, amp_t);
}

// Held: rings on, not decaying; let go: closes, like a pedal (a 60 ms T60 from wherever it is).
void or_hat_hold(OrVoice* v) { v->stash[0] = v->u.hat.amp.k; v->u.hat.amp.k = 65536u; }
void or_hat_release(OrVoice* v) { v->u.hat.amp.k = or_decay_k(OR_T_60MS); }

// The loop keeps every state in locals and sums the six squares without a branch, so that the Blackfin's compiler
// holds them in registers rather than loading and storing the voice's fields every frame: the same arithmetic, the
// same samples, in about half the cycles. A square is +4096 for a phase's top bit clear and -4096 for it set, so the
// six together are 6 x 4096 - 8192 x (how many have it set).
int or_hat_render(OrVoice* v, int* buf) {
    OrHat* d = &v->u.hat;
    int da;
    int ae = or_env_block(&d->amp, &da);
    const int metal = d->metal, air = 32767 - metal;
    const int f1 = d->f1, f2 = d->f2, q = d->q, hp_a = d->hp_a, gain = d->makeup >> 2;
    u32 p0 = d->phase[0], p1 = d->phase[1], p2 = d->phase[2], p3 = d->phase[3], p4 = d->phase[4], p5 = d->phase[5];
    const u32 i0 = d->inc[0], i1 = d->inc[1], i2 = d->inc[2], i3 = d->inc[3], i4 = d->inc[4], i5 = d->inc[5];
    int l1 = d->bp1.low, b1 = d->bp1.band, l2 = d->bp2.low, b2 = d->bp2.band, hp_lp = d->hp_lp;
    u32 noise = v->noise;
    for (u32 k = 0; k < (u32)OR_FRAMES; ++k) {
        ae += da;
        p0 += i0; p1 += i1; p2 += i2; p3 += i3; p4 += i4; p5 += i5;
        u32 set = (p0 >> 31) + (p1 >> 31) + (p2 >> 31) + (p3 >> 31) + (p4 >> 31) + (p5 >> 31);
        int sq = 6 * 4096 - (int)(set << 13);                                  // six squares: +-4096 each
        noise = noise * 1664525u + 1013904223u;                                 // or_noise15, in a register
        int n = (int)(noise >> 16) - 32768;
        int x = ((sq * metal) >> 15) + ((n * air) >> 15);                       // Q15
        x *= 16;                                                                // Q19 for the filters
        l1 += or_mulq(b1, f1);                                                  // or_svf_band, twice
        b1 += or_mulq(x - l1 - or_mulq(b1, q), f1);
        l2 += or_mulq(b2, f2);
        b2 += or_mulq(x - l2 - or_mulq(b2, q), f2);
        int y = b1 + (b2 >> 1);
        hp_lp += or_mulq(y - hp_lp, hp_a);
        y = or_clamp15((y - hp_lp) >> (HAT_SHIFT + 1)) * 2;                     // Q15, with the resonances' gain taken out
        y = (y * gain) >> 10;                                                   // |y| < 2^16, makeup < 2^17: product < 2^31
        int e = ae >> 15;                                                       // 0..32768: held to or_mulq's 32767
        buf[k] = or_soft(or_mulq(y, e > 32767 ? 32767 : e));
    }
    d->phase[0] = p0; d->phase[1] = p1; d->phase[2] = p2; d->phase[3] = p3; d->phase[4] = p4; d->phase[5] = p5;
    d->bp1.low = l1; d->bp1.band = b1; d->bp2.low = l2; d->bp2.band = b2; d->hp_lp = hp_lp;
    v->noise = noise;
    return d->amp.level > (u32)HAT_END;
}
