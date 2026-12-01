// bump: the FM drum (blue knob).
//
// Two sine operators: a modulator with self-feedback phase-modulating a carrier. A pitch envelope sweeps both down
// to rest; the modulation index and the amplitude decay exponentially, each at its own rate.
//
//   ratio (P1)  the modulator : carrier ratio, through a row of mostly inharmonic ratios (in-between positions
//               are inharmonic too); the feedback rises towards the top of the range for more grit
//   bend  (P5)  the index's depth and its decay time, the pitch envelope's depth and time, and (less) the decay
//   velocity    a brighter attack: more index
//   keys        a pitch and offsets to ratio and bend each (or_engine.cpp's table)
//
// Curves: the CURVES block in or_fm_begin, and the ratio row below.

#include "or_engine.h"

enum { FM_ROOT_INC = 110 * OR_HZ_TO_INC };           // 110 Hz
enum { FM_END = OR_ONE >> 14 };                      // -84 dB: done
static const u32 FM_TOP = 20000u * (u32)OR_HZ_TO_INC;         // the oscillators' highest: 20 kHz
static const u32 FM_BANDWIDTH = 40000u * (u32)OR_HZ_TO_INC;   // 40 kHz as a phase increment (Nyquist is 44.1 kHz)

// Modulator : carrier ratios, Q12, swept by `ratio`. 1, 2 are the only plain ones; the rest are clangs.
static const int fm_ratios[] = {
    1024,   // 0.25: a growl under the note
    2048,   // 0.5
    2896,   // 0.707
    4096,   // 1.0
    4792,   // 1.17
    5793,   // 1.414
    6627,   // 1.618
    8192,   // 2.0
    9871,   // 2.41
    11305,  // 2.76
    12868,  // 3.1416
    15278,  // 3.73
    18309,  // 4.47
    21258,  // 5.19
    25887,  // 6.32
    30269,  // 7.39
    38584,  // 9.42
    46326,  // 11.31
    56238,  // 13.73: a glassy, distant shriek
};
enum { FM_RATIOS = sizeof(fm_ratios) / sizeof(fm_ratios[0]) };

static int ratio_at(int r) {                         // r: Q15 position 0..32767 along the row
    int pos = r * (FM_RATIOS - 1);                   // Q15 index
    int i = pos >> 15, f = pos & 32767;
    if (i >= FM_RATIOS - 1) return fm_ratios[FM_RATIOS - 1];
    return fm_ratios[i] + (((fm_ratios[i + 1] - fm_ratios[i]) * f) >> 15);
}

void or_fm_begin(OrVoice* v, const int* values) {
    OrFm* d = &v->u.fm;
    int r = or_param_q15(values[OR_P_RATIO]);
    int b = or_param_q15(values[OR_P_BEND]);
    int vel = v->vel;
    int b2 = or_sq15(b);

    // ---- CURVES ----
    int ratio = ratio_at(r);                                                    // Q12
    int fb_rad_q12 = (or_sq15(r) * 10650) >> 15;                               // feedback 0 to 2.6 rad: into noise at the top
    int index_rad_q12 = 410 + ((b * 56934) >> 15)                              // index 0.1 (a sine) to 14 rad
                      + ((((vel * (9830 + b)) >> 15) * 16384) >> 15);          // + up to 4 rad (vel, more with bend)
    int index_t = or_lerp(OR_T_10MS, OR_T_4S, b);                              // index T60: 10 ms to 4 s
    int amp_t = or_lerp(OR_T_80MS, OR_T_4S, b);                                // decay T60: 80 ms to 4 s
    int pitch_depth = (b2 * 12288) >> 15;                                      // pitch dive 0 to 3 octaves, Q12
    int pitch_t = or_lerp(OR_T_20MS, OR_T_1S, b);                              // pitch T60: 20 ms to 1 s
    // ---- end CURVES ----

    d->car_inc = or_exp2_mul((u32)FM_ROOT_INC, v->pitch);
    if (d->car_inc > FM_TOP) d->car_inc = FM_TOP;
    // The modulator, carrier x ratio, held to FM_TOP (octaves up, the oscillators stop at 20 kHz rather than
    // aliasing). Checked first in 16ths, which cannot overflow (car_inc >> 16 < 2^14, ratio < 2^16), then made whole.
    if ((d->car_inc >> 16) * (u32)ratio > (FM_TOP >> 4)) d->mod_inc = FM_TOP;
    else d->mod_inc = (d->car_inc >> 12) * (u32)ratio;
    u32 car_top = or_exp2_mul(d->car_inc, pitch_depth), mod_top = or_exp2_mul(d->mod_inc, pitch_depth);
    d->car_sweep = (car_top > FM_TOP ? FM_TOP : car_top) - d->car_inc;
    d->mod_sweep = (mod_top > FM_TOP ? FM_TOP : mod_top) - d->mod_inc;

    // Keep the peak bandwidth (Carson: carrier + (index + 1) x modulator, at the pitch envelope's top) under
    // FM_BANDWIDTH, so the loudest sidebands do not fold back past Nyquist. Feedback gives the modulator harmonics
    // of its own, so it counts as a wider modulator: x (1 + feedback in radians). Lowers the index only where needed.
    // All in 64ths of a phase increment, so nothing overflows: the modulator's peak is < 2^31 (13.7 x 330 Hz x 8).
    u32 car_peak = d->car_inc + d->car_sweep;
    u32 mod12 = (d->mod_inc + d->mod_sweep) >> 12;                                      // < 2^20
    u32 wide = mod12 + (((mod12 >> 4) * (u32)fb_rad_q12) >> 8);                         // x (1 + feedback), < 2^22
    wide >>= 2;                                                                         // the modulator / 2^14, < 2^20
    for (int guard = 0; guard < 60 && index_rad_q12 > 0; ++guard) {
        u32 deviation = wide * (u32)((index_rad_q12 + 4096) >> 4);       // modulator x (index + 1) / 64, < 2^31
        if ((car_peak >> 6) + deviation <= FM_BANDWIDTH >> 6) break;
        index_rad_q12 -= (index_rad_q12 >> 3) + 1;
    }
    d->fb = (fb_rad_q12 * OR_RAD_TO_PHASE_Q15) >> 12;
    d->index = (int)(((u32)index_rad_q12 >> 4) * (u32)OR_RAD_TO_PHASE_Q15) >> 8;
    d->car_phase = 0;
    d->mod_phase = 0;
    d->m1 = d->m2 = 0;
    or_env_start(&d->pitch, OR_ONE, pitch_t);
    or_env_start(&d->idx, OR_ONE, index_t);
    or_env_start(&d->amp, OR_ONE, amp_t);
}

// Held: the tone and its index stop decaying and bloom back up (or_fm_render), a drone, until the key is let go.
void or_fm_hold(OrVoice* v) {
    v->stash[0] = v->u.fm.amp.k;
    v->stash[1] = v->u.fm.idx.k;
    v->u.fm.amp.k = v->u.fm.idx.k = 65536u;
}
void or_fm_release(OrVoice* v) { v->u.fm.amp.k = v->stash[0]; v->u.fm.idx.k = v->stash[1]; }

int or_fm_render(OrVoice* v, int* buf) {
    OrFm* d = &v->u.fm;
    if (v->holding) {                                             // held: the tone and its index bloom back up
        if (d->amp.level < (u32)OR_HOLD_LEVEL) d->amp.level += ((u32)OR_HOLD_LEVEL - d->amp.level) >> OR_BLOOM_SHIFT;
        if (d->idx.level < (u32)OR_ONE >> 1) d->idx.level += (((u32)OR_ONE >> 1) - d->idx.level) >> OR_BLOOM_SHIFT;
    }
    int dp, di, da;
    int pe = or_env_block(&d->pitch, &dp);
    int ie = or_env_block(&d->idx, &di);
    int ae = or_env_block(&d->amp, &da);
    u32 cs15 = d->car_sweep >> 15, ms15 = d->mod_sweep >> 15;
    u32 index8 = (u32)d->index >> 3;                 // < 2^16, so index8 * (ie >> 15) fits 32 unsigned bits
    u32 cph = d->car_phase, mph = d->mod_phase;
    int m1 = d->m1, m2 = d->m2, fb = d->fb;
    for (u32 k = 0; k < (u32)OR_FRAMES; ++k) {
        pe += dp;
        ie += di;
        ae += da;
        u32 p15 = (u32)(pe >> 15);
        mph += d->mod_inc + ms15 * p15;
        int m = or_sin(mph + (u32)(((m1 + m2) >> 1) * fb));
        m2 = m1;
        m1 = m;
        u32 index_now = (index8 * (u32)(ie >> 15)) >> 12;   // index * envelope, phase units per Q15
        cph += d->car_inc + cs15 * p15;
        int c = or_sin(cph + (u32)m * index_now);
        buf[k] = (c * (ae >> 15)) >> 15;
    }
    d->car_phase = cph;
    d->mod_phase = mph;
    d->m1 = m1;
    d->m2 = m2;
    return d->amp.level > (u32)FM_END;
}
