// bump: the T1 page, gears. Drawn through an OrPainter, so that the same code runs on the unit (the base's
// op1f_paint_ helpers) and on a computer (tools/page_sim.cpp, a framebuffer of its own). Display thread only.

#ifndef OR_PAGE_H
#define OR_PAGE_H

typedef unsigned int u32;

// The drawing the page needs: a filled box, a text in the base's 5 x 7 font (answers its width), and a block of
// 16-bit pixels with a transparent key. `ctx` is handed back to each.
struct OrPainter {
    void (*box)(void* ctx, int x, int y, int w, int h, unsigned colour);
    int (*text)(void* ctx, int x, int y, const char* text, unsigned colour, int scale);
    void (*block)(void* ctx, int x, int y, int w, int h, const unsigned short* pixels, int stride, int key);
    void* ctx;
};

// What the page shows, read afresh each frame.
//   values  the eight values as heard (0..100): values 1-4 on the top row's gears, 5-8 on the bottom row's
//   shift   not 0 while shift is held: the bottom row is bright, the top dim (else the other way)
//   muted   bit d: drum d muted (its column dark)
//   hits    each drum's count of hits: a change jolts its gears
//   off     not 0 while the base has switched the engine off for its cost
struct OrPageState { int values[8]; u32 shift, muted; u32 hits[4]; u32 off; };

void or_page_paint(const OrPainter* p, const OrPageState* s);

#endif
