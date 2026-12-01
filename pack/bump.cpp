// bump: the pack. A level-9 synth engine (shown with level 10's live values) around the portable DSP in
// ../dsp, which it calls unchanged. Names no address of the firmware and changes no place of it.
//
// What the owner meets: `bump` in the engine list (shift + T1 on a synth sound), a folder of two sounds in
// the sound list (after a reboot), and on T1 a page of gears (or_page.cpp): a column a drum in its knob colour, a big
// gear meshed with a small one for each of its two values, turning with them (knobs: ratio punch material tune;
// shift + knobs: bend body stretch metal). On the page a knob's click mutes its drum; the octave keys transpose.
//
// The voices' state is the pack's own static data (6 x OrVoice), as `fold` keeps its phases: the engine asks no
// working memory, so it cannot be refused any. Voices render one after another, never at once, so the shared bank
// needs no lock. `render` runs on the audio thread: no call into the base, no division, no float, no log.

#include "build_r6e_card.h"
#include "../dsp/or_engine.h"
#include "or_page.h"

extern "C" const Op1fCard op1f_card_bump OP1F_NAMED("op1f_card_bump");

enum { ASK = 0, FRAME_LEVEL_4 = 40, BLOCK_LEVEL_9 = 52, INPUT_LEVEL_2 = 36 };

static OrVoice voices[OR_VOICES];
static OrBank bank;

// The mutes, bit d for drum d: a knob's click (pressed and let go without turning) on the page toggles its drum.
// One word, written by the input function (key thread) and read by render (audio thread). Not saved: performance state.
enum { KNOB_CLICK_FIRST = 54, KNOB_CLICK_LAST = 57 };    // the four knobs' clicks, blue to red
static volatile u32 muted;

// The keyboard's octave, one count a synth slot (OrSlots, in the engine's portable code): the octave keys watched
// (they go on to the firmware as ever: OP1F_SEEN), in synth mode only, and counted into the slot the unit is on;
// each count kept with its slot's sound (the keeps ask, KEPT below), so that it comes back with the slot, a preset
// and the start, as the unit's own octave does. The engine reads a note 12 x octave lower for its key and plays the
// drum that many octaves up: the zones stay under the fingers and the octave keys transpose the kit.
static OrSlots slots;
static const char KEPT[] = "bump_octave";               // the member each slot's sound keeps its count in
static volatile u32 kept_told, kept_engine;               // bit n: synth slot n's values loaded, or its engine changed
static u32 kept_read;                                     // bit n: slot n's kept count has been read
static int written[OR_SLOTS];                             // the count last kept for each slot (KEPT_NONE: none)
static u32 written_set;                                   // written[] filled with KEPT_NONE (at the first frame)
static u32 kept_refused;                                  // op1f_value_set's refusals, other than not now
enum { KEPT_NONE = 99 };
// The base tells the start's kept values (OP1F_KEPT_START) only for slots that had some: a slot not told within
// KEEP_AFTER frames of the start had none, and may then be written. Until then nothing is written over a value that
// is still to be told.
enum { KEEP_AFTER = 120 };
static volatile u32 fresh_voice;                          // bit v: voice v was handed over (reset): OR_EV_FRESH next

// The key under the finger. A key of the keyboard going down in synth mode (or on a sequencer's screen after the
// synth) is noted by the input function, by its place on the keyboard (or_keyboard_key), and the synth note heard
// next, within a frame, is paired with it: the engine then plays that key's own drum, whatever the octave, and the
// note says the octave the slot is at. The input function may be on the audio thread: it only writes words.
static volatile int pressed_key = -1;
static volatile u32 pressed_tick;

// Each drum's cost on the log: the processor's cycle counter read around each render, the most a drum took in a
// block kept apart for the blocks a hit began in (its set-up as well) and the rest, logged by the frame function
// once a period while anything played. Words written by the audio thread, read and cleared by the frame function.
static inline u32 cycles_now() { u32 c; __asm__ volatile("%0 = CYCLES;" : "=d"(c)); return c; }
static volatile u32 cost_most[OR_DRUMS][2];               // [drum][1: a block a hit began in]
enum { COST_PERIOD = 256 };                               // frames between the lines
static u32 cost_frames;

extern "C" void bump_render(const Op1fVoiceBlock* now) OP1F_NAMED("bump_render");
extern "C" void bump_render(const Op1fVoiceBlock* now) {
    int* out = now->out;
    if (now->bytes < (u32)BLOCK_LEVEL_9 || now->voice >= (u32)OR_VOICES) {
        for (u32 k = 0; k < (u32)OR_FRAMES; ++k) out[k] = 0;
        return;
    }
    u32 events = now->events;
    u32 bit = 1u << now->voice;
    if (fresh_voice & bit) {                              // handed over: forget what it held, as OP1F_VOICE_FRESH says
        fresh_voice = fresh_voice & ~bit;
        events |= (u32)OR_EV_FRESH;
    }
    or_slots_voice(&slots, now->slot, now->voice, events, bank.ticks);
    bank.muted = muted;
    bank.octave = or_slots_octave(&slots, now->slot);     // this voice's own slot's octave
    OrVoice* v = &voices[now->voice];
    u32 gen = v->gen;
    u32 t0 = cycles_now();
    or_render(v, &bank, now->voice, now->values, now->step, now->velocity, events, out);
    u32 spent = cycles_now() - t0;
    if (v->drum < (u32)OR_DRUMS) {
        u32 began = v->gen != gen && v->gen != 0u;
        if (spent > cost_most[v->drum][began]) cost_most[v->drum][began] = spent;
    }
}

// The base hands the voices to this engine (a slot of it switched to, a sound loaded, the engine picked, the
// start), naming the slot: the unit is on it. With `reset` there, the base says no OP1F_VOICE_FRESH itself.
extern "C" void bump_reset(unsigned slot, unsigned voice, void* state) OP1F_NAMED("bump_reset");
extern "C" void bump_reset(unsigned slot, unsigned voice, void* state) {
    (void)state;
    or_slots_entered(&slots, slot);
    if (voice < (u32)OR_VOICES) fresh_voice = fresh_voice | (1u << voice);
}

// The keeps ask's notice (display thread, before the frame functions): noted, and read in the frame function.
extern "C" void bump_changed(unsigned where, unsigned which, unsigned how) OP1F_NAMED("bump_changed");
extern "C" void bump_changed(unsigned where, unsigned which, unsigned how) {
    if (where != (u32)OP1F_KEEP_SYNTH || which >= (u32)OR_SLOTS) return;
    if (how == (u32)OP1F_KEPT_LOADED || how == (u32)OP1F_KEPT_START || how == (u32)OP1F_KEPT_DROPPED) kept_told = kept_told | (1u << which);
    else if (how == (u32)OP1F_KEPT_ENGINE) kept_engine = kept_engine | (1u << which);
}

// ---------------------------------------------------------------- the page

static volatile u32 shown_where, shown_how;
static struct { u32 stood, refusal_said, shift; } page;

// ---------------------------------------------------------------- the knobs, quicker
//
// The base maps a knob's whole travel onto a value's 0..100, which takes many turns. On this pack's page the
// input function takes the knobs' turns itself (the firmware never sees them) and counts them; the frame function
// moves the value KNOB_STEP units a detent with op1f_param_set, as a knob would: saved with the sound, under the
// LFOs. Off the page the knobs work as the base maps them. Each knob's count has one writer (the input
// function, on the key thread) and one reader (the frame function), so no word is shared both ways.
enum { KNOB_STEP = 6 };                                   // value units per detent: 0..100 in about 17 detents

static volatile int turned[OR_VALUES];                    // the turns taken, in 1024ths of a detent (input function only)
static int applied[OR_VALUES];                            // the turns already applied (frame function only)

extern "C" int bump_input(const Op1fInput* event) OP1F_NAMED("bump_input");
extern "C" int bump_input(const Op1fInput* event) {
    if (event->bytes < (u32)INPUT_LEVEL_2) return 0;
    if (event->key == (u32)OR_KEY_OCTAVE_UP || event->key == (u32)OR_KEY_OCTAVE_DOWN) {
        or_slots_key(&slots, event->what, event->key, event->mode);
        return OP1F_SEEN;                                 // seen, and on to the firmware, as ever, in every mode
    }
    if (event->mode == 0u || event->mode == 1u) slots.instrument = event->mode;
    if ((event->what == (u32)OP1F_DOWN || event->what == (u32)OP1F_DOWN_SHIFT)
        && (event->mode == 0u || (event->mode == 7u && slots.instrument == 0u))) {
        int key = or_keyboard_key(event->key);
        if (key >= 0) {
            pressed_tick = bank.ticks;
            pressed_key = key;
        }
    }
    if (!event->mine) return 0;
    if (event->what == (u32)OP1F_DOWN && event->key >= (u32)KNOB_CLICK_FIRST && event->key <= (u32)KNOB_CLICK_LAST) {
        muted = muted ^ (1u << (event->key - (u32)KNOB_CLICK_FIRST));   // knob order is drum order: blue fm .. red hat
        return 1;
    }
    if (event->what != (u32)OP1F_TURN || event->key > 3u) return 0;
    u32 index = event->key + (event->shift ? 4u : 0u);    // shift: values 5 to 8
    turned[index] += event->turn;
    return 1;
}

static void apply_turns(u32 where) {
    for (u32 i = 0; i < (u32)OR_VALUES; ++i) {
        int delta = turned[i] - applied[i];
        int detents = delta >> 10;                        // whole detents (floor, both ways); the rest waits
        if (detents == 0) continue;
        if (delta < 0 && (delta & 1023)) detents += 1;    // towards zero, so a part-detent back is not a whole one
        if (detents == 0) continue;
        applied[i] += detents * 1024;
        int value = 0;
        if (op1f_param_get(&op1f_card_bump, ASK, where, i, &value) != 0) continue;
        op1f_param_set(&op1f_card_bump, ASK, where, i, value + detents * KNOB_STEP);   // the base holds it to 0..100
    }
}

// The notes heard (the card's second ask, level 5's notes): every note the synth is asked to play, with its own
// number, whatever its pitch will glide from. Handed to the engine (or_heard), which takes them for its hits' keys.
// On whatever thread brings the note: it writes one entry and returns.
extern "C" void bump_note(const Op1fNote* event) OP1F_NAMED("bump_note");
extern "C" void bump_note(const Op1fNote* event) {
    if (event->bytes < 24u || event->what != (u32)OP1F_NOTE_BEGINS || event->host != 0u || event->note > 127u) return;
    int key = pressed_key;
    if (key >= 0) {
        pressed_key = -1;
        if (bank.ticks - pressed_tick > 1u) key = -1;     // a press long gone: not this note's
    }
    int octave = 0;
    if (key >= 0 && !or_key_octave((int)event->note, key, &octave)) key = -1;   // another note (an arpeggio's): not the key's
    or_heard(&bank, (int)event->note, key);
    or_slots_heard(&slots, bank.ticks);
    u32 slot = slots.current;
    if (key >= 0 && slot < (u32)OR_SLOTS) slots.octave[slot] = octave;   // the slot's octave, as the note says it
}

extern "C" void bump_shown(unsigned where, unsigned how) OP1F_NAMED("bump_shown");
extern "C" void bump_shown(unsigned where, unsigned how) {
    shown_where = where;
    shown_how = how;
    if (how & (u32)OP1F_SHOWN_UP) or_slots_entered(&slots, where);   // the page is this slot's: the unit is on it
}

// The page's drawing, through the base's paint helpers on this frame's canvas (or_page.cpp draws the gears).
static void paint_box(void* canvas, int x, int y, int w, int h, unsigned colour) { op1f_paint_box(canvas, x, y, w, h, colour); }
static int paint_text(void* canvas, int x, int y, const char* text, unsigned colour, int scale) {
    return op1f_paint_text(canvas, x, y, text, colour, scale);
}
static void paint_block(void* canvas, int x, int y, int w, int h, const unsigned short* pixels, int stride, int key) {
    op1f_paint_block(canvas, x, y, w, h, pixels, stride, key);
}

static void paint(void* canvas, u32 where, u32 how) {
    OrPainter painter = {paint_box, paint_text, paint_block, canvas};
    OrPageState state;
    for (u32 i = 0; i < (u32)OR_VALUES; ++i) {           // as heard: an LFO turns the gears too
        int value = 0;
        if (op1f_param_heard(&op1f_card_bump, ASK, where, i, &value) != 0) value = 0;
        state.values[i] = value;
    }
    state.shift = page.shift;
    state.muted = muted;
    for (u32 d = 0; d < (u32)OR_DRUMS; ++d) state.hits[d] = bank.hits[d];   // single words, written by the audio thread
    state.off = how & (u32)OP1F_SHOWN_OFF;
    or_page_paint(&painter, &state);
}

// The counts kept with the sounds. A slot's values loaded (a preset, the start, or let go): its count is the one
// its sound kept, or 0 for a sound that kept none (the engine's own sounds are at octave 0, and so is a new one).
// The slot's engine changed: its kept count if it has one, else the count stands. Then every slot that rides this
// engine keeps its count when it changes, written into its sound at the unit's next save.
static void keep_octaves() {
    for (u32 n = 0; n < (u32)OR_SLOTS; ++n) {
        u32 bit = 1u << n;
        u32 loaded = kept_told & bit, engine = kept_engine & bit;
        if (!loaded && !engine) continue;
        char text[16];
        int got = op1f_value_get(&op1f_card_bump, OP1F_KEEP_SYNTH, n, KEPT, text, sizeof text);
        if (got == OP1F_NOT_NOW) continue;                // asked again at the next frame
        kept_told = kept_told & ~bit;
        kept_engine = kept_engine & ~bit;
        int o = 0;
        if (got >= 0 && or_octave_parse(text, &o)) slots.octave[n] = o;
        else if (loaded) slots.octave[n] = 0;
        written[n] = got >= 0 ? slots.octave[n] : KEPT_NONE;
        kept_read = kept_read | bit;
    }
    u32 riding = op1f_riding(&op1f_card_bump, ASK);
    for (u32 n = 0; n < (u32)OR_SLOTS; ++n) {
        int o = slots.octave[n];
        if (!((riding >> n) & 1u) || o == written[n]) continue;
        if (!((kept_read >> n) & 1u) && bank.ticks < (u32)KEEP_AFTER) continue;   // its kept count not read yet
        char text[4];
        or_octave_text(o, text);
        int answer = op1f_value_set(&op1f_card_bump, OP1F_KEEP_SYNTH, n, KEPT, text);
        if (answer == 0) written[n] = o;
        else if (answer != OP1F_NOT_NOW) {
            if (!kept_refused++) op1f_log(2, "../src/main/bump.cpp", 1, "bump: the base did not keep the octave with the sound; it is counted, not kept");
            written[n] = o;                               // not asked again until it changes
        }
    }
}

extern "C" void bump_frame(const Op1fFrame* now) OP1F_NAMED("bump_frame");
extern "C" void bump_frame(const Op1fFrame* now) {
    bank.ticks = bank.ticks + 1u;                         // the heard notes' clock: a frame (see OrBank)
    if (++cost_frames >= (u32)COST_PERIOD) {
        cost_frames = 0;
        u32 c[OR_DRUMS][2], any = 0;
        for (u32 d = 0; d < (u32)OR_DRUMS; ++d)
            for (u32 b = 0; b < 2u; ++b) { c[d][b] = cost_most[d][b]; cost_most[d][b] = 0; any |= c[d][b]; }
        if (any)
            op1f_log(3, "../src/main/bump.cpp", 1, "bump: cycles at most a block, playing (and in a hit's first block): fm %u (%u), kick %u (%u), skin %u (%u), hat %u (%u)",
                     c[0][0], c[0][1], c[1][0], c[1][1], c[2][0], c[2][1], c[3][0], c[3][1]);
    }
    if (now->mode == 0u || now->mode == 1u) slots.instrument = now->mode;   // for the octave keys on a sequencer's screen
    or_slots_frame(&slots, bank.ticks);
    if (!written_set) {
        written_set = 1;
        for (u32 n = 0; n < (u32)OR_SLOTS; ++n) written[n] = KEPT_NONE;
    }
    if (now->bytes < (u32)FRAME_LEVEL_4) return;
    keep_octaves();
    if (!page.stood) {                                    // the base's blank page, to paint on
        if (op1f_page_stand_in(&op1f_card_bump, ASK, 0)) page.stood = 1;
        else if (!page.refusal_said) {
            page.refusal_said = 1;
            op1f_log(2, "../src/main/bump.cpp", 1, "bump: the base did not take its page; T1 shows the base's blank page with its name");
        }
    }
    u32 how = shown_how, where = shown_where;
    page.shift = now->shift;
    if (how & (u32)OP1F_SHOWN_UP) apply_turns(where);
    if (now->page == &op1f_card_bump && now->canvas != 0 && (how & (u32)OP1F_SHOWN_UP)) paint(now->canvas, where, how);
}
