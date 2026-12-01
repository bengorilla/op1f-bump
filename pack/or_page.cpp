// bump: the T1 page, gears (see or_page.h).
//
// A column a drum, in knob order: its name, then for each row a big gear meshed with a small one, the rows joined by
// a chain. A gear's angle shows its value: 0..100 turns the big gear once round (its white hole is the marker), and
// the small gear, half its teeth, turns twice as fast the other way, as if the knob drove it. Values as heard: an LFO
// turns the gears too. The row the knobs move now is bright (shift: the bottom one), the other dim; a muted drum's
// column is dark; a hit gives its drum's gears a little kick that settles over a few frames. (The octave is not
// shown: the unit shows its own.)
//
// Each gear is drawn into a cache of its own, only when its angle or colour changed, from tables of each pixel's angle
// and radius (or_gear_tables.h, generated): integers only, no division. Each frame the caches are laid on the page.

#include "or_page.h"
#include "or_gear_tables.h"
#include "../dsp/or_fixed.h"

enum { DRUMS = 4, ROWS = 2, BIG_TEETH = 16, SMALL_TEETH = 8, TOOTH_DUTY = 29491 /* 45 % of a tooth's pitch */ };
enum { NAME_Y = 6, ROW_Y0 = 82, ROW_Y1 = 175, BIG_LEFT = 13, SMALL_DX = 35, SMALL_DY = -20, CHAIN_Y0 = 113, CHAIN_Y1 = 150,
       OFF_Y = 214, JOLT_FRAMES = 8, JOLT_TURN = 1638 /* 1/40 of a turn */ };
enum { K_FULL = 256, K_DIM = 82, K_MUTED = 46, K_BODY = 184, K_NAME_MUTED = 64 };   // brightness, in 256ths

static const unsigned char KNOB_RGB[DRUMS][3] = {{0x3c, 0x60, 0x87}, {0x8a, 0x65, 0x3c}, {0xa2, 0xa4, 0xa6}, {0xe5, 0x28, 0x17}};
static const char NAMES[DRUMS][6] = {"fm", "kick", "skin", "hat"};
static const int MIDDLES[DRUMS] = {60, 180, 300, 420};

// RGB565 of a knob colour (or white for drum -1) at brightness k (256ths); never 0, which is the blocks' clear key.
static unsigned short shade(int drum, int k) {
    u32 r = drum < 0 ? 255u : KNOB_RGB[drum][0], g = drum < 0 ? 255u : KNOB_RGB[drum][1], b = drum < 0 ? 255u : KNOB_RGB[drum][2];
    r = (r * (u32)k) >> 8; g = (g * (u32)k) >> 8; b = (b * (u32)k) >> 8;
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    unsigned short c = (unsigned short)(((r & 0xf8u) << 8) | ((g & 0xfcu) << 3) | (b >> 3));
    return c ? c : (unsigned short)0x0020;                  // a black shade would vanish: the darkest green-black
}

struct GearCache { u32 valid; u32 turn; int k; unsigned short px[GEAR_BIG * GEAR_BIG]; };
struct SmallCache { u32 valid; u32 turn; int k; unsigned short px[GEAR_SMALL * GEAR_SMALL]; };
static GearCache bigs[DRUMS][ROWS];
static SmallCache smalls[DRUMS][ROWS];
static unsigned char inside[GEAR_SMALL * GEAR_SMALL];      // the small gear's shape, for its outline
static struct { u32 seen[DRUMS]; int left[DRUMS]; u32 primed; } jolts;

static int abs_int(int v) { return v < 0 ? -v : v; }

// A disc of radius ~3.2 pixels at (x, y) in a cache `size` wide.
static void disc(unsigned short* px, int size, int x, int y, unsigned short c) {
    for (int oy = -3; oy <= 3; ++oy)
        for (int ox = -3; ox <= 3; ++ox) {
            if (ox * ox + oy * oy > 10) continue;
            int xx = x + ox, yy = y + oy;
            if (xx >= 0 && yy >= 0 && xx < size && yy < size) px[yy * size + xx] = c;
        }
}

static void draw_big(GearCache* g, int drum, u32 turn, int k) {
    unsigned short main = shade(drum, k), body = shade(drum, (k * K_BODY) >> 8);
    int cs = or_sin((turn << 16) + 0x40000000u), sn = or_sin(turn << 16);   // Q15
    for (int i = 0; i < GEAR_BIG * GEAR_BIG; ++i) {
        u32 r8 = gear_big_r8[i];
        unsigned short c = 0;
        u32 a = ((u32)gear_big_angle[i] - turn) & 0xffffu;
        u32 tooth = ((a * (u32)BIG_TEETH) & 0xffffu) < (u32)TOOTH_DUTY;
        if (r8 <= 204u || (r8 <= 248u && tooth)) {          // the body to 25.5 px, the teeth to 31
            c = r8 > 168u ? main : body;                     // the rim at 21 px, the darker disc inside it
            if (r8 <= 76u) c = main;                          // the hub, to 9.5 px
            int dx = (i & (GEAR_BIG - 1)) - GEAR_BIG / 2, dy = (i >> 6) - GEAR_BIG / 2;
            int ux = dx * cs + dy * sn, uy = dy * cs - dx * sn;   // the pixel in the gear's own frame, Q15
            if ((abs_int(ux) <= 52429 && abs_int(uy) <= 180224) || (abs_int(uy) <= 52429 && abs_int(ux) <= 180224)) c = 0;   // the cross
        }
        g->px[i] = c;
    }
    unsigned short marker = shade(-1, k);
    for (u32 h = 0; h < 5u; ++h) {                           // five holes at 15 px, the first white: the marker
        u32 at = ((turn - 16384u + h * 13107u) & 0xffffu) << 16;
        int x = GEAR_BIG / 2 + ((15 * or_sin(at + 0x40000000u) + 16384) >> 15);
        int y = GEAR_BIG / 2 + ((15 * or_sin(at) + 16384) >> 15);
        disc(g->px, GEAR_BIG, x, y, h == 0 ? marker : (unsigned short)0);
    }
    g->valid = 1;
    g->turn = turn;
    g->k = k;
}

static void draw_small(SmallCache* g, int drum, u32 turn, int k) {
    unsigned short main = shade(drum, k);
    for (int i = 0; i < GEAR_SMALL * GEAR_SMALL; ++i) {
        u32 r8 = gear_small_r8[i];
        u32 a = ((u32)gear_small_angle[i] - turn) & 0xffffu;
        u32 tooth = ((a * (u32)SMALL_TEETH) & 0xffffu) < (u32)TOOTH_DUTY;
        inside[i] = (unsigned char)(r8 <= 88u || (r8 <= 140u && tooth));   // the body to 11 px, the teeth to 17.5
    }
    int cs = or_sin((turn << 16) + 0x40000000u), sn = or_sin(turn << 16);
    for (int y = 0; y < GEAR_SMALL; ++y)
        for (int x = 0; x < GEAR_SMALL; ++x) {
            int i = y * GEAR_SMALL + x;
            unsigned short c = 0;
            if (inside[i]) {                                  // an outline: inside, with a 4-neighbour outside
                int edge = x == 0 || y == 0 || x == GEAR_SMALL - 1 || y == GEAR_SMALL - 1
                        || !inside[i - 1] || !inside[i + 1] || !inside[i - GEAR_SMALL] || !inside[i + GEAR_SMALL];
                if (edge) c = main;
            }
            int dx = x - GEAR_SMALL / 2, dy = y - GEAR_SMALL / 2;
            int ux = dx * cs + dy * sn, uy = dy * cs - dx * sn;
            if ((abs_int(ux) <= 147456 && abs_int(uy) <= 39322) || (abs_int(uy) <= 147456 && abs_int(ux) <= 39322)) c = main;   // the plus
            g->px[i] = c;
        }
    u32 at = ((turn - 16384u) & 0xffffu) << 16;              // the marker dot, 2 x 2 at 8.5 px
    int mx = GEAR_SMALL / 2 + ((17 * or_sin(at + 0x40000000u) + 32768) >> 16);
    int my = GEAR_SMALL / 2 + ((17 * or_sin(at) + 32768) >> 16);
    unsigned short marker = shade(-1, k);
    for (int oy = -1; oy < 1; ++oy)
        for (int ox = -1; ox < 1; ++ox) g->px[(my + oy) * GEAR_SMALL + mx + ox] = marker;
    g->valid = 1;
    g->turn = turn;
    g->k = k;
}

static void centred(const OrPainter* p, int middle, int y, const char* text, unsigned colour, int scale) {
    int n = 0;
    while (text[n]) ++n;
    p->text(p->ctx, middle - (((6 * n - 1) * scale) >> 1), y, text, colour, scale);
}

// The chain: two rails and three links between the rows, a dim grey.
static void chain(const OrPainter* p, int x, unsigned colour) {
    p->box(p->ctx, x - 4, CHAIN_Y0, 1, CHAIN_Y1 - CHAIN_Y0, colour);
    p->box(p->ctx, x + 4, CHAIN_Y0, 1, CHAIN_Y1 - CHAIN_Y0, colour);
    static const signed char RING[12][2] = {{-1, -2}, {0, -2}, {1, -2}, {2, -1}, {2, 0}, {2, 1}, {1, 2}, {0, 2}, {-1, 2}, {-2, 1}, {-2, 0}, {-2, -1}};
    for (int y = CHAIN_Y0 + 8; y < CHAIN_Y1 - 4; y += 10)
        for (int j = 0; j < 12; ++j) p->box(p->ctx, x + RING[j][0], y + RING[j][1], 1, 1, colour);
}

void or_page_paint(const OrPainter* p, const OrPageState* s) {
    for (int d = 0; d < DRUMS; ++d) {                       // a hit since the last frame: a jolt (none for the first look)
        if (jolts.primed && s->hits[d] != jolts.seen[d]) jolts.left[d] = JOLT_FRAMES;
        jolts.seen[d] = s->hits[d];
    }
    jolts.primed = 1;
    for (int d = 0; d < DRUMS; ++d) {
        int muted = (int)((s->muted >> d) & 1u);
        int middle = MIDDLES[d], cx = middle - BIG_LEFT;
        int jolt = jolts.left[d] > 0 ? (JOLT_TURN * jolts.left[d]) / JOLT_FRAMES : 0;   // a power of two: a shift
        if (jolts.left[d] > 0) --jolts.left[d];
        centred(p, middle, NAME_Y, NAMES[d], shade(d, muted ? K_NAME_MUTED : K_FULL), 3);
        chain(p, cx, muted ? 0x2104u : 0x528au);
        for (int row = 0; row < ROWS; ++row) {
            int active = (row == 1) == (s->shift != 0);
            int k = muted ? K_MUTED : active ? K_FULL : K_DIM;
            int v = s->values[d + 4 * row];
            v = v < 0 ? 0 : v > 100 ? 100 : v;
            u32 big = (u32)(-(v * 655) + jolt) & 0xffffu;    // 0..100 is one turn back (655 ~ 65,536 / 100)
            u32 small = (u32)(-2 * (int)big) & 0xffffu;      // meshed: the other way, twice as fast
            GearCache* g = &bigs[d][row];
            if (!g->valid || g->turn != big || g->k != k) draw_big(g, d, big, k);
            SmallCache* sg = &smalls[d][row];
            if (!sg->valid || sg->turn != small || sg->k != k) draw_small(sg, d, small, k);
            int cy = row ? ROW_Y1 : ROW_Y0;
            p->block(p->ctx, cx - GEAR_BIG / 2, cy - GEAR_BIG / 2, GEAR_BIG, GEAR_BIG, g->px, GEAR_BIG, 0);
            p->block(p->ctx, cx + SMALL_DX - GEAR_SMALL / 2, cy + SMALL_DY - GEAR_SMALL / 2, GEAR_SMALL, GEAR_SMALL, sg->px, GEAR_SMALL, 0);
        }
    }
    if (s->off) centred(p, 240, OFF_Y, "switched off", 0xe142u, 1);
}
