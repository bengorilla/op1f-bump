// bump: the kick (ochre knob).
//
// A sine whose frequency falls exponentially from a sweep's top to its resting pitch, a short burst of high-passed
// noise for the click, an exponential amplitude decay, and a soft clip.
//
//   punch (P2)  sweep depth up, sweep time down, click up
//   body  (P6)  decay longer and drive harder together; a little make-up gain down so loudness stays even
//   velocity    a deeper sweep, more click, a little more drive
//   keys        a pitch and offsets to punch and body each (or_engine.cpp's table)
//
// Curves: the CURVES block in or_kick_begin. Times are decay indices (OR_T_...), so blends are exponential in time.

#include "or_engine.h"

enum { KICK_ROOT_INC = 45 * OR_HZ_TO_INC };          // 45 Hz
enum { KICK_CLICK_FRAMES = 240 };                    // 2.7 ms
enum { KICK_END = OR_ONE >> 14 };                    // -84 dB: done
static const u32 KICK_TOP = 16000u * (u32)OR_HZ_TO_INC;   // the sweep's highest: 16 kHz

void or_kick_begin(OrVoice* v, const int* values) {
    OrKick* d = &v->u.kick;
    int p = or_param_q15(values[OR_P_PUNCH]);
    int b = or_param_q15(values[OR_P_BODY]);
    int vel = v->vel;

    // ---- CURVES ----
    int depth = 1229 + ((p * 24576) >> 15) + ((vel * 4096) >> 15);             // sweep depth, Q12 octaves: 0.3 to 6.3 (+1 vel)
    int sweep_t = or_lerp(OR_T_500MS, OR_T_8MS, p);                            // sweep T60: a 500 ms droop to an 8 ms snap
    sweep_t -= (vel * (OR_T_60MS - OR_T_40MS)) >> 15;                           // harder hits sweep a little faster
    int click = ((p * 24000) >> 15) + ((((vel * p) >> 15) * 8000) >> 15);      // click level, Q15: none to loud
    int amp_t = or_lerp(OR_T_60MS, OR_T_6S, b);                                // decay T60: a 60 ms tick to a 6 s boom
    int b2 = or_sq15(b);
    d->drive = 256 + ((b2 * 3840) >> 15) + ((((vel * b) >> 15) * 256) >> 15);  // drive, Q8: 1x to 16x (+1x vel): clean to wrecked
    d->makeup = 32767 - ((b * 6500) >> 15);                                     // 1.0 to 0.8: a clipped sine is loud
    // ---- end CURVES ----

    d->inc = or_exp2_mul((u32)KICK_ROOT_INC, v->pitch);
    if (d->inc > KICK_TOP) d->inc = KICK_TOP;
    u32 top = or_exp2_mul(d->inc, depth);
    if (top > KICK_TOP) top = KICK_TOP;                  // octaves up, the sweep stops at 16 kHz rather than aliasing
    d->sweep = top - d->inc;
    d->phase = (u32)p << 15;                         // up to a quarter cycle in: a harder start for more punch
    or_env_start(&d->pitch, OR_ONE, sweep_t);
    or_env_start(&d->amp, OR_ONE, amp_t);
    d->click_len = KICK_CLICK_FRAMES;
    d->click_left = click > 0 ? (u32)KICK_CLICK_FRAMES : 0u;
    d->click_amp = click;
    d->click_hp = 0;
}

// Held: the boom stops decaying (the amplitude's multiplier 1), blooming back to OR_HOLD_LEVEL, until let go.
void or_kick_hold(OrVoice* v) { v->stash[0] = v->u.kick.amp.k; v->u.kick.amp.k = 65536u; }
void or_kick_release(OrVoice* v) { v->u.kick.amp.k = v->stash[0]; }

int or_kick_render(OrVoice* v, int* buf) {
    OrKick* d = &v->u.kick;
    if (v->holding && d->amp.level < (u32)OR_HOLD_LEVEL)          // held: bloom back to the sustain level
        d->amp.level += ((u32)OR_HOLD_LEVEL - d->amp.level) >> OR_BLOOM_SHIFT;
    int dp, da;
    int pe = or_env_block(&d->pitch, &dp);
    int ae = or_env_block(&d->amp, &da);
    u32 sweep15 = d->sweep >> 15;                    // the sweep, scaled for a Q15 envelope
    u32 phase = d->phase;
    int drive = d->drive, makeup = d->makeup;
    for (u32 k = 0; k < (u32)OR_FRAMES; ++k) {
        pe += dp;
        ae += da;
        phase += d->inc + sweep15 * (u32)(pe >> 15);
        int s = (or_sin(phase) * (ae >> 15)) >> 15;
        if (d->click_left) {                         // the click: a one-pole high-pass of noise, fading linearly
            int n = or_noise15(&v->noise);
            d->click_hp += (n - d->click_hp) >> 2;
            int hp = n - d->click_hp;
            int ramp = (int)(d->click_left << 7);    // Q15-ish: falls from 30,720 to 128 over the click
            s += (((hp * d->click_amp) >> 15) * ramp) >> 15;
            --d->click_left;
        }
        int x = (s * drive) >> 8;                    // |s| < 2^16, drive < 2^13
        buf[k] = (or_soft(x) * makeup) >> 15;
    }
    d->phase = phase;
    return d->amp.level > (u32)KICK_END;
}
