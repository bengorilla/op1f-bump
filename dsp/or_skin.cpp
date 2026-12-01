// bump: the skin, a modal drum (grey knob).
//
// Up to eight resonators, one per mode of the struck object, rung by a mallet (half a sine) and, for a hard strike,
// a short burst of noise. The resonators run at half rate (44,100 Hz) and the output is interpolated back up:
// a mode above 7.35 kHz is left out, which also bounds the cost.
//
//   material (P3)  the modes' ratios, decays and levels, blended membrane -> bar -> bell -> plate. The ratios blend in
//                  log2, so the positions in between are objects that cannot exist: half membrane, half bar
//   stretch  (P7)  the modes' intervals from the fundamental, scaled in log pitch: x0.15 (all crowded into one
//                  beating tone) through x1 (the object as it is) to x2 (fanned out into wide, clangy chords)
//   strike         on no knob: the keys set it (rim, oddity harder; bell softer) and velocity adds up to a quarter.
//                  A soft centre mallet (a long pulse, low modes only) to a hard rim stick (a short pulse and a
//                  click, the higher modes up, a snare rattle above 40)
//   keys           a pitch and offsets to material, stretch and strike each (or_engine.cpp's table)
//
// Each mode's damping comes from its decay time without a division: q = 13.82 / (T60 f rate), worked in log2.
// Curves: the CURVES block in or_skin_begin, and the four objects below.

#include "or_engine.h"

enum { SKIN_ROOT_INC = 110 * OR_HZ_TO_INC };          // 110 Hz: the fundamental (a bell's prime; its hum is lower)
enum { SKIN_Q_LOG2_C = 1790835 };                     // log2(13.82 x 2^30 / (44100 x 0.002)), Q16 (see or_skin_begin)
enum { SKIN_LOG2_F_REF = 646662 };                    // log2(934), Q16: the f of ~200 Hz, which takes the strike at gain 1
enum { SKIN_NOISE_FRAMES = 88 };                      // 2 ms at half rate
enum { SKIN_GAIN = 26000 };                           // Q15, into the soft clip
enum { SKIN_PULSE_LONG = 488861, SKIN_PULSE_SHORT = 65536 };   // log2 of the mallet's length in half-rate frames, Q16: 176 (4 ms) and 2
enum { SKIN_OBJECTS = 4 };

// One object: for each mode its ratio to the fundamental (Q12 octaves), its decay against the object's own
// (decay index offset, OR_T_ units), and its level (Q15).
struct SkinObject { int ratio[OR_SKIN_MODES]; int decay[OR_SKIN_MODES]; int level[OR_SKIN_MODES]; int t60; };

static const SkinObject skin_objects[SKIN_OBJECTS] = {
    // membrane: the circular membrane's ratios (1, 1.59, 2.14, 2.30, 2.65, 2.92, 3.16, 3.50), higher modes dying fast
    {{0, 2751, 4485, 4912, 5766, 6328, 6792, 7405},
     {0, -2594, -4348, -5041, -6309, -7037, -7846, -8756},
     {32767, 28000, 24000, 22000, 19000, 17000, 15000, 13000}, OR_T_150MS},     // a dead thud at the far end
    // bar: a free bar's ratios (1, 2.76, 5.40, 8.93, 13.3, 18.6, 24.8, 31.9), bright and glassy
    {{0, 5991, 9970, 12940, 15311, 17286, 18976, 20456},
     {0, -3715, -6664, -8756, -11012, -12472, -13798, -15421},
     {32767, 30000, 26000, 23000, 20000, 17000, 14000, 12000}, OR_T_1S2},
    // bell: hum, prime, tierce, quint, nominal and above (0.5, 1, 1.18, 1.51, 2, 2.51, 2.66, 3.01); the hum lasts
    {{-4096, 0, 993, 2420, 4096, 5448, 5786, 6514},
     {3418, 0, -1623, -2594, -3715, -5041, -5808, -6664},
     {20000, 32767, 26000, 16500, 23000, 13000, 11500, 10000}, OR_T_4S},
    // plate: a thin metal sheet's crowded, inharmonic modes (1, 1.83, 2.94, 3.65, 4.98, 5.61, 7.13, 8.42), all ringing
    {{0, 3571, 6373, 7651, 9487, 10191, 11608, 12590},
     {0, -300, -600, -900, -1200, -1500, -1800, -2100},
     {32767, 30000, 28000, 27000, 26000, 25000, 24000, 23000}, OR_T_6S},
};

// What a strike gives each mode on top of the object's own levels (Q15): soft at the centre, hard at the rim.
static const int skin_soft[OR_SKIN_MODES] = {32767, 20000, 14000, 10000, 8000, 6500, 5500, 4500};
static const int skin_hard[OR_SKIN_MODES] = {24000, 32767, 32767, 32767, 32767, 32767, 32767, 32767};

void or_skin_begin(OrVoice* v, const int* values) {
    OrSkin* d = &v->u.skin;
    int m = or_param_q15(values[OR_P_MATERIAL]);
    int st = or_param_q15(values[OR_P_STRETCH]);
    int s = or_param_q15(v->aux);                                              // the strike: the key's, on no knob

    // ---- CURVES ----
    int strike = s + ((v->vel - 16384) >> 2);                                  // velocity: up to a quarter harder (or softer)
    if (strike < 0) strike = 0;
    if (strike > 32767) strike = 32767;
    int pulse_log2 = or_lerp(SKIN_PULSE_LONG >> 4, SKIN_PULSE_SHORT >> 4, strike) << 4;   // mallet length, log2 frames (Q16): 176 (4 ms) to 2 (0.05 ms)
    int noise = (or_sq15(strike) * 9000) >> 15;                                // the stick's click, Q15 of the pulse's base level
    int wires = strike > 13107 ? ((strike - 13107) * 43336) >> 15 : 0;          // the snare rattle: none below strike 40, then up to 26,000
    int blend = m * (SKIN_OBJECTS - 1);                                        // 0..98100 across the four objects
    int stretch = st < 16384 ? or_lerp(614, 4096, st * 2)                       // the modes' intervals, Q12: x0.15 (one beating tone)
                             : or_lerp(4096, 8192, (st - 16384) * 2);           // to x1 (the object) to x2 (fanned out)
    // ---- end CURVES ----

    int seg = blend >> 15;
    if (seg > SKIN_OBJECTS - 2) seg = SKIN_OBJECTS - 2;
    const SkinObject* a = &skin_objects[seg];
    const SkinObject* b = &skin_objects[seg + 1];
    int t = blend - (seg << 15);
    if (t > 32767) t = 32767;
    int t60_base = or_lerp(a->t60, b->t60, t);
    u32 root = or_exp2_mul((u32)SKIN_ROOT_INC, v->pitch);

    u32 n = 0;
    for (u32 i = 0; i < (u32)OR_SKIN_MODES; ++i) {
        int ratio = (or_lerp(a->ratio[i], b->ratio[i], t) * stretch) >> 12;   // |ratio| < 2^15, stretch < 2^14
        int t60 = t60_base + or_lerp(a->decay[i], b->decay[i], t);
        if (t60 < 0) t60 = 0;
        if (t60 > 65535) t60 = 65535;
        int level = or_lerp(a->level[i], b->level[i], t);
        level = (level * or_lerp(skin_soft[i], skin_hard[i], strike)) >> 15;
        int f = or_svf_f(or_exp2_mul(root, ratio), 1);
        if (f < 16) continue;                                                  // above the resonators' range (or absurdly low)
        int log2f = or_log2_q16((u32)f);
        // q = 13.82 / (T60 x f x 44100), Q15: in log2, C - log2(T60 / 2 ms) - log2(f in Q15), T60 / 2 ms = 2^(13 t60 / 65536)
        u32 q = or_exp2_q16(SKIN_Q_LOG2_C - 13 * t60 - log2f);
        if (q < 4u) q = 4u;
        if (q > 32767u) q = 32767u;                                           // or_mulq's range
        u32 qd = or_exp2_q16(SKIN_Q_LOG2_C - 13 * OR_T_120MS - log2f);         // damped by a hand: a 120 ms T60
        if (qd < q) qd = q;
        if (qd > 32767u) qd = 32767u;
        // What the mode takes in: its level, scaled by f_ref / f so that a mode's ring does not grow with its pitch.
        u32 gain = or_exp2_mul((u32)level >> 1, (SKIN_LOG2_F_REF - log2f) >> 4);  // halved for or_mulq's range; doubled at the output
        if (gain > 32767u) gain = 32767u;
        d->f[n] = f;
        d->q[n] = (int)q;
        d->qd[n] = (int)qd;
        d->gain[n] = (int)gain;
        d->mode[n].low = d->mode[n].band = 0;
        ++n;
    }
    d->modes = n;

    // The mallet: half a sine over 2^pulse_log2 frames; its peak falls as it lengthens (by length^0.75), so a
    // long soft pulse and a short hard one strike the fundamental about as loud.
    d->pulse_phase = 0;
    d->pulse_inc = or_exp2_q16((31 << 16) - pulse_log2);                       // 2^31 / length: half a cycle
    d->pulse_amp = (int)or_exp2_q16((18 << 16) + ((((SKIN_PULSE_LONG - pulse_log2) >> 2) * 3)));   // Q19: 0.5 at the longest
    d->noise_amp = (int)(((u32)d->pulse_amp >> 15) * (u32)noise);
    d->noise_left = noise ? (u32)SKIN_NOISE_FRAMES : 0u;
    d->noise_step = (((d->noise_amp >> 8) * 745) >> 8);                       // amp / 88
    // The rattle: high-passed noise heard directly (as a snare's wires), falling by 1/2^shift a half-rate frame: the
    // harder the strike, the longer it rattles (shift 6 to 9: T60 about 10 to 80 ms).
    d->wires = wires;
    d->wires_shift = 6 + ((strike * 3) >> 15);
    d->wires_lp = 0;
    d->last = 0;
    d->quiet = 0;
}

// A held skin let go: a hand on the head, every mode damped to a 120 ms T60 (or its own, if shorter).
void or_skin_release(OrVoice* v) {
    OrSkin* d = &v->u.skin;
    for (u32 i = 0; i < d->modes; ++i) d->q[i] = d->qd[i];
}

// Scratch for one render: the strike split as or_mulq splits its first operand (high part, low 15 bits), and the
// modes' sum. Static, not on the stack (a render has 1 KiB of it): voices render one after another, never at once.
enum { SKIN_HALF = OR_FRAMES >> 1 };
static short strike_hi[SKIN_HALF], strike_lo[SKIN_HALF];
static int skin_sum[SKIN_HALF], skin_in[SKIN_HALF];

// One resonator over the block: the first `struck` half-rate frames take the strike, the rest take nothing. The
// strike's share, or_mulq(x, g) from x's two parts, goes into skin_in first (and the frames after the strike are
// kept at 0 there), so that the resonator's own loop is one plain loop the Blackfin's compiler makes a hardware loop
// of, with few enough values live to stay in registers. Its own function for the same reason. The arithmetic is
// or_svf_band's, frame by frame.
static int skin_in_dirty;                                                      // skin_in may be non-zero below this
static __attribute__((noinline)) void skin_mode(OrSvf* m, const int f, const int q, const int g, int struck) {
    int* sum = skin_sum;
    int* in = skin_in;
    const short k = (short)g;
    for (int j = 0; j < struck; ++j)
        in[j] = (int)strike_hi[j] * (int)k + (((int)strike_lo[j] * (int)k) >> 15);
    for (int j = struck; j < skin_in_dirty; ++j) in[j] = 0;
    skin_in_dirty = struck;
    int low = m->low, band = m->band;
    for (int j = 0; j < (int)SKIN_HALF; ++j) {
        low += or_mulq(band, f);
        band += or_mulq(in[j] - low - or_mulq(band, q), f);
        sum[j] += band;
    }
    m->low = low;
    m->band = band;
}

// In three passes, for the Blackfin's sake: the strike and the rattle for the block first (into `buf`, which is free
// until the last pass), then each resonator over the whole block with its state in registers, adding into `sum`,
// then the output. The same arithmetic as one pass, frame by frame, and the same noise drawn in the same order:
// the same samples, with each mode's state loaded and stored once a block rather than once a frame.
int or_skin_render(OrVoice* v, int* buf) {
    OrSkin* d = &v->u.skin;
    enum { HALF = OR_FRAMES >> 1 };
    u32 n = d->modes;
    int struck = 0;                                                            // half-rate frames up to the strike's last
    for (u32 j = 0; j < (u32)HALF; ++j) {                                      // the strike (Q19) and the rattle (Q15)
        int x = 0;
        if (d->pulse_phase < 0x80000000u) {
            x = or_mulq(d->pulse_amp, or_sin(d->pulse_phase));
            d->pulse_phase += d->pulse_inc;
        }
        if (d->noise_left) {
            x += (d->noise_amp >> 15) * or_noise15(&v->noise);
            d->noise_amp -= d->noise_step;
            if (d->noise_amp < 0) d->noise_amp = 0;
            --d->noise_left;
        }
        int w = 0;
        if (d->wires) {
            int nz = or_noise15(&v->noise);
            d->wires_lp += (nz - d->wires_lp) >> 1;
            w = ((nz - d->wires_lp) * d->wires) >> 16;                         // |nz - lp| < 2^16, wires < 2^15
            d->wires -= (d->wires >> d->wires_shift) + 1;
            if (d->wires < 0) d->wires = 0;
        }
        strike_hi[j] = (short)(x >> 15);                                       // |x| < 2^30: the high part fits
        strike_lo[j] = (short)(x & 0x7fff);
        buf[2u * j + 1u] = w;
        if (x) struck = (int)j + 1;                                            // the strike ends by here: after it, nothing in
    }
    int* sum = skin_sum;
    for (u32 j = 0; j < (u32)HALF; ++j) sum[j] = 0;
    for (u32 i = 0; i < n; ++i) {                                              // each resonator, the block through
        skin_mode(&d->mode[i], d->f[i], d->q[i], d->gain[i], struck);
    }
    int peak = 0, last = d->last;
    for (u32 j = 0; j < (u32)HALF; ++j) {
        int y15 = ((sum[j] >> 4) * (SKIN_GAIN >> 3)) >> 11;                   // x2: the input gains were halved
        y15 = or_soft(y15 + buf[2u * j + 1u]);
        buf[2u * j] = (last + y15) >> 1;
        buf[2u * j + 1u] = y15;
        last = y15;
        int a = y15 < 0 ? -y15 : y15;
        if (a > peak) peak = a;
    }
    d->last = last;
    int striking = d->pulse_phase < 0x80000000u || d->noise_left || d->wires;
    d->quiet = peak < 3 ? d->quiet + 1 : 0;
    return striking || d->quiet < 4;
}
