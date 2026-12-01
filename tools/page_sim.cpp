// bump: runs the pack's page code (pack/or_page.cpp, as built into the pack) on a computer, with a
// framebuffer standing in for the base's paint helpers, through a scripted sequence of states. Writes the frames as
// raw RGB565 (480 x 224 each) for tools/page_gif.py to turn into a GIF and a PNG.
//
//   build/page_sim build/page_frames.bin     (make page)

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../pack/or_page.h"
#include "../build/font5x7.h"

enum { W = 480, H = 224 };
static unsigned short fb[W * H];

static void put(int x, int y, unsigned c) { if (x >= 0 && y >= 0 && x < W && y < H) fb[y * W + x] = (unsigned short)c; }

static void box(void*, int x, int y, int w, int h, unsigned c) {
    for (int yy = y; yy < y + h; ++yy)
        for (int xx = x; xx < x + w; ++xx) put(xx, yy, c);
}

static int text(void*, int x, int y, const char* s, unsigned c, int scale) {   // as the base's op1f_paint_text
    int n = 0;
    for (; s[n]; ++n) {
        int code = (unsigned char)s[n];
        const unsigned char* rows = font5x7[(code >= 0x20 && code <= 0x7e ? code : '?') - 0x20];
        for (int r = 0; r < 7; ++r)
            for (int b = 0; b < 5; ++b)
                if (rows[r] & (0x10 >> b)) box(0, x + (n * 6 + b) * scale, y + r * scale, scale, scale, c);
    }
    return (6 * n - 1) * scale;
}

static void block(void*, int x, int y, int w, int h, const unsigned short* px, int stride, int key) {
    for (int yy = 0; yy < h; ++yy)
        for (int xx = 0; xx < w; ++xx) {
            unsigned short c = px[yy * stride + xx];
            if (key < 0 || c != (unsigned short)key) put(x + xx, y + yy, c);
        }
}

struct Step { const char* caption; int frames; };

int main(int argc, char** argv) {
    const char* out = argc > 1 ? argv[1] : "build/page_frames.bin";
    FILE* f = fopen(out, "wb");
    if (!f) { perror(out); return 1; }
    FILE* caps = fopen((std::string(out) + ".txt").c_str(), "w");
    OrPainter p = {box, text, block, 0};
    OrPageState s;
    memset(&s, 0, sizeof s);
    int v0[8] = {35, 55, 25, 50, 40, 45, 50, 45};
    memcpy(s.values, v0, sizeof v0);
    int n = 0;
    auto frame = [&](const char* caption) {
        memset(fb, 0, sizeof fb);
        or_page_paint(&p, &s);
        fwrite(fb, 2, W * H, f);
        fprintf(caps, "%s\n", caption);
        ++n;
    };
    for (int i = 0; i < 4; ++i) frame("at rest: the knobs' row bright, the shift row dim");
    for (int i = 0; i < 16; ++i) { s.values[0] = 35 + i * 40 / 15; frame("blue knob up: the small gear turns, the big one turns back, slower"); }
    s.shift = 1;
    for (int i = 0; i < 3; ++i) frame("shift held: the bottom row is the one the knobs move");
    for (int i = 0; i < 14; ++i) { s.values[5] = 45 - i * 35 / 13; frame("shift + ochre knob down: the kick's body gears turn"); }
    s.shift = 0;
    for (int i = 0; i < 2; ++i) frame("shift let go");
    for (int beat = 0; beat < 8; ++beat) {                       // a beat: kick, hat, skin, hat; the FM now and then
        int d = (beat % 4 == 0) ? 1 : (beat % 4 == 2) ? 2 : 3;
        s.hits[d] += 1;
        if (beat == 5) s.hits[0] += 1;
        for (int i = 0; i < 3; ++i) frame("hits: each drum's gears jolt as it plays");
    }
    s.muted = 1u << 2;
    for (int i = 0; i < 6; ++i) frame("grey knob clicked: the skin muted, its column dark");
    s.muted = 0;
    fclose(f);
    fclose(caps);
    printf("wrote %d frames to %s\n", n, out);
    return 0;
}
