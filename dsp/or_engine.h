// bump: a four-drum voice engine in portable fixed-point C++.
//
// This is the whole DSP. It knows nothing of the unit: the pack hands it what the base hands `render`
// (values, step, velocity, events, a voice's memory) and copies nothing else in. The host harness does the same.
//
// The keyboard: 24 keys, read from the note's pitch (`step`) at note-on, since `render` is handed no note number.
// The white keys F G A | B C D | E F G | A B C are the four drums; each black key and the top keys belong to the
// drum on their left. Every key is a variation of its drum: a pitch and offsets to its two values (or_engine.cpp).
// One sounding voice per drum: a new hit on a drum takes it over, and an older voice still playing that drum
// fades out within a few milliseconds (so a new hat note chokes a ringing open hat).

#ifndef OR_ENGINE_H
#define OR_ENGINE_H

#include "or_fixed.h"

enum { OR_VALUES = 8, OR_DRUMS = 4, OR_VOICES = 6, OR_KEYS = 24 };

// The eight values: 1-4 on the knobs, 5-8 on the knobs with shift. Each is 0..100.
enum { OR_P_RATIO = 0, OR_P_PUNCH = 1, OR_P_MATERIAL = 2, OR_P_TUNE = 3,
       OR_P_BEND = 4, OR_P_BODY = 5, OR_P_STRETCH = 6, OR_P_METAL = 7 };

// The drums, in knob order: blue, ochre, grey, orange.
enum { OR_FM = 0, OR_KICK = 1, OR_SKIN = 2, OR_HAT = 3 };

// The same bits as OP1F_VOICE_BEGINS, _ENDS, _FRESH.
enum { OR_EV_BEGINS = 1, OR_EV_ENDS = 2, OR_EV_FRESH = 4 };

// The MIDI note of the lowest key of the keyboard at octave 0 (F3). The zones repeat every 24 semitones.
// To be confirmed on the unit: the page can show the note the engine detects.
enum { OR_ZONE_BASE_NOTE = 53 };

// ---- per-drum voice state ----

struct OrKick {
    u32 phase, inc, sweep;          // the sine, its resting increment, the extra increment at the sweep's top
    OrEnv pitch, amp;
    u32 click_left, click_len;      // frames of click still to play, and its length
    int click_amp;                  // Q15
    int click_hp;                   // the click's high-pass state
    int drive;                      // Q8 gain into the soft clip
    int makeup;                     // Q15 gain after it
};

struct OrFm {
    u32 car_phase, mod_phase;
    u32 car_inc, mod_inc;           // resting increments
    u32 car_sweep, mod_sweep;       // extra increments at the pitch envelope's top
    int fb;                         // feedback, phase units per Q15 of the modulator
    int index;                      // the modulation index at its peak, phase units per Q15 of the modulator
    int m1, m2;                     // the modulator's last two outputs (feedback averages them)
    OrEnv pitch, idx, amp;
};

enum { OR_SKIN_MODES = 8, OR_HAT_OSCS = 6 };

struct OrSkin {
    OrSvf mode[OR_SKIN_MODES];      // the resonators, run at half rate
    int f[OR_SKIN_MODES];           // each one's frequency coefficient, Q15
    int q[OR_SKIN_MODES];           // each one's damping (1/Q), Q15
    int gain[OR_SKIN_MODES];        // what of the strike each takes in, Q16 halved (0..32767)
    int qd[OR_SKIN_MODES];          // each one's damping once a held key is let go (a hand on the head)
    u32 modes;                      // how many sound (the rest lie above the resonators' range)
    u32 pulse_phase, pulse_inc;     // the mallet: half a sine, over when the phase passes half a cycle
    int pulse_amp;                  // its peak, Q19
    u32 noise_left;                 // frames (at half rate) of the stick's noise still to come
    int noise_amp, noise_step;      // its level, Q19, and how much it falls each frame
    int wires, wires_shift, wires_lp;   // the snare rattle: its level (Q15), its fall, its high-pass state
    int last;                       // the previous half-rate output, for interpolation
    int quiet;                      // blocks in a row below the floor
};

struct OrHat {
    u32 phase[OR_HAT_OSCS], inc[OR_HAT_OSCS];
    OrSvf bp1, bp2;
    int f1, f2, q;                  // the two band-passes' coefficients, Q15
    int metal;                      // Q15: the squares' share against the noise
    int makeup;                     // Q12: output gain, rising with metal (to about 9.5x)
    int hp_lp, hp_a;                // the final high-pass's low-pass state and its coefficient (Q15)
    OrEnv amp;
};

struct OrVoice {
    u32 sounding;                   // a hit is playing (0: render silence)
    u32 drum;                       // OR_FM ... OR_HAT
    u32 gen;                        // which hit this is; the bank's owner of the drum while it holds the drum
    int fade;                       // Q15: 32767, falling once another hit takes the drum
    int vel;                        // Q15 velocity of the hit
    int key;                        // 0..23 on the keyboard (or_engine.cpp's table)
    int pitch;                      // the key's pitch against the drum's root, Q12 octaves
    int aux;                        // the drum's third value as the key sets it (0..100): skin strike, hat decay
    int note;                       // the MIDI note detected at the hit
    u32 waiting;                    // a note began and its pitch is still settling: blocks waited so far + 1
    int first_note;                 // the note read at the first block of the hit
    int wait_note;                  // the note read at the latest block while waiting
    int wait_vel;                   // the hit's velocity, kept while waiting
    u32 noise;                      // this voice's noise state
    u32 gate;                       // the key is down (OR_EV_ENDS clears it)
    u32 held;                       // blocks the key has been down since the hit began
    u32 holding;                    // held past OR_HOLD_BLOCKS: the drum is in its held mode until the key comes up
    u32 stash[2];                   // what a drum keeps to undo its held mode (envelope multipliers)
    union { OrKick kick; OrFm fm; OrSkin skin; OrHat hat; } u;
};

// A note the unit was asked to play, as the pack hears it (its notes ask), waiting for a voice to take it.
//   fresh  1 once written whole and not yet taken (written last by the hearer, cleared by the voice that takes it)
//   stamp  the bank's `ticks` when heard: older than OR_HEARD_AGE ticks, it is let go
struct OrHeard { int note; int key; u32 stamp; volatile u32 fresh; };   // key: the keyboard key pressed for it, or -1
enum { OR_HEARD_MOST = 8, OR_HEARD_AGE = 4, OR_HEARD_WAIT = 12 };

// State every voice shares (pack static data). Voices render one after another, never at once.
struct OrBank {
    u32 counter;                    // counts hits
    u32 owner[OR_DRUMS];            // the hit that holds each drum
    int last_note, last_key, last_drum;   // the latest hit, for the page
    u32 late;                       // hits whose first block's pitch was another note's (a diagnostic, for the page)
    u32 hits[OR_DRUMS];             // each drum's count of hits that sounded (not muted), for the page's jolts
    volatile u32 ticks;             // advanced by the caller once a display frame, whether or not the engine plays:
                                    // the heard notes' age (render alone would not age them while another sound plays)
    OrHeard heard[OR_HEARD_MOST];   // the notes heard, waiting for voices (or_heard)
    u32 heard_next;                 // where the next heard note is written
    u32 hearing;                    // a note has been heard: the notes, not the pitch, say which key a hit is
    u32 muted;                      // bit d: drum d is muted. Set by the caller before each render (a single word)
    int octave;                     // the keyboard's octave (-4..4), as the caller follows the octave keys: a note is
                                    // read 12 x octave lower for its key, and its drum plays that many octaves up
};

// A note heard (from the pack's notes ask: keyboard, sequencers, MIDI), before the unit plays it. Called on whatever
// thread brings the note; it only writes one entry. A voice whose note begins takes a heard note for its key, so
// the key does not depend on the voice's pitch, which a glide (portamento, mono, legato) slides from the voice's
// previous note: with one note waiting it begins at once; with several (a chord), the one its pitch reads, else
// after OR_HEARD_WAIT blocks the oldest. Which voice plays which of several notes does not matter: each voice makes
// its own pitch from its key. With no note heard (an older base), the pitch is read as below.
void or_heard(OrBank* bank, int note, int key = -1);

// The keyboard's keys as the firmware numbers them in a pack's input function (13 to 53, with shift, the octave keys
// and others among them), read from the unit's log: the key under the finger, 0 (the bottom F) to 23 (the top E), or
// -1 for a key that is not one of the 24. A heard note that came from a key pressed (the pack pairs the key going
// down with the note heard just after it) carries that key: the hit is the key's own, its zone fixed to the key
// whatever the octave, and the octave is the note's distance from the key (note = 53 + key + 12 x octave). Notes that
// came another way (MIDI, a sequencer, the arpeggiator) carry none, and are read with the bank's octave as before.
int or_keyboard_key(u32 firmware_key);

// The octave a note heard for a key was played at: 1 and the octave (-4..4) when note = 53 + key + 12 x octave, else 0.
int or_key_octave(int note, int key, int* octave);

// Without heard notes, a hit's drum is chosen once its pitch has settled: the unit's first block of a note can still carry the voice's
// previous pitch (its glide starts there). That block's pitch is never trusted: the hit begins once two blocks
// after it read the same note, or OR_SETTLE_MOST blocks have passed. 2.9 ms of latency, 8.7 ms at most. Meanwhile
// whatever the voice played before fades out (3 ms).
enum { OR_SETTLE_MOST = 6 };

// A key held past OR_HOLD_BLOCKS (a quarter of a second) puts its drum in a held mode, and lifting it then does
// something of the drum's own: the kick and the FM stop decaying while held (a boom, a drone) and decay again when
// let go; the hat rings on while held and chokes when let go; the skin rings and is damped when let go. A shorter
// tap plays out in full: its release does nothing.
enum { OR_HOLD_BLOCKS = 172 };

// While held, the kick and the FM bloom back to at least this level (-10 dB), an eighth of the gap a block (~100 ms
// to reach it), so that a held drum is a boom or a drone, not the whisper it had decayed to by the time it was held.
enum { OR_HOLD_LEVEL = 322122547 /* 0.3 of OR_ONE */, OR_BLOOM_SHIFT = 5 };

// Renders one block (OR_FRAMES frames) of one voice into out, as Q1.31 words.
//   values   the eight values (0..100), as the base hands them for this block
//   step     the pitch increment for the note (2^32 a cycle per frame at 88,200 Hz)
//   velocity 0..0x7f000000
//   events   OR_EV_... since the voice's last block
void or_render(OrVoice* v, OrBank* bank, u32 voice, const int* values, u32 step, int velocity, u32 events, int* out);

// The MIDI note nearest a pitch increment (-1 for 0).
int or_note_from_step(u32 step);

// The drum and the key (0..23: F to E at octave 0, repeating every 24 notes) for a MIDI note.
void or_zone(int note, u32* drum, int* key);

// The octave keys, followed (the pack's input function watches them and lets them through: open-field gives a synth
// engine no octave of its own). The same two keys are the tape's arrows in tape mode, so they count only in synth
// mode (0), or on a sequencer's screen (7) when the instrument last seen was the synth; never in drum (1), tape (2)
// or mixer (3). `instrument` keeps the last instrument mode seen (0 or 1) between calls. Answers the octave after
// the event (-4..4): a key going down (`what` 1) moves it, anything else leaves it.
enum { OR_KEY_OCTAVE_DOWN = 36, OR_KEY_OCTAVE_UP = 37, OR_OCTAVE_MOST = 4 };
int or_octave_key(int octave, u32 what, u32 key, u32 mode, u32* instrument);

// The octave, one for each of the synth's eight slots. The unit keeps an octave per slot, in the slot's sound: the
// preset keys 1 to 8 switch slot and with it the octave, and so does loading a sound and the start. No engine is
// told it, so the pack counts the octave keys itself (or_octave_key) into the count of the slot the unit is on, and
// keeps each slot's count with its sound (the pack's keeps ask, member "bump_octave"), so that the count comes back
// with the slot, the preset and the start just as the unit's own octave does.
//
// Which slot the unit is on is not told either, only shown by what happens:
//   - the base's `reset` names the slot when the voices are handed to this engine: a slot of this engine switched to,
//     a sound loaded, the engine picked, the start (or_slots_entered);
//   - a voice's note begins only on the slot the unit is on (or_slots_voice);
//   - the engine's page names its slot when it comes up (or_slots_entered).
// A note heard on the synth that begins no voice here within OR_SLOT_WAIT frames, while no key of this engine's is
// held, was played by another engine: the unit is on a slot of another engine, and the octave keys count for no slot
// of this one until one of the above says otherwise (or_slots_frame). Without that, presses made on another engine's
// slot would be counted in this one's, and its zones would be an octave out on coming back.
enum { OR_SLOTS = 8, OR_SLOT_NONE = 8, OR_SLOT_WAIT = 4 };
struct OrSlots {
    volatile int octave[OR_SLOTS];  // each slot's count, -4..4
    volatile u32 current;           // the slot the unit is taken to be on, or OR_SLOT_NONE (another engine's)
    u32 instrument;                 // or_octave_key's last instrument mode
    volatile u32 held;              // bit v: voice v's key is down (written by render)
    volatile u32 begun;             // the frame tick of the latest note begun here (written by render)
    volatile u32 heard;             // the frame tick of the latest synth note heard
    volatile u32 waiting;           // a heard note not yet matched or let go (or_slots_frame)
};
void or_slots_entered(OrSlots* s, u32 slot);                       // reset, or the page shown: the unit is on `slot`
void or_slots_voice(OrSlots* s, u32 slot, u32 voice, u32 events, u32 tick);   // each render, with its events
void or_slots_heard(OrSlots* s, u32 tick);                          // a note of the synth heard
void or_slots_frame(OrSlots* s, u32 tick);                          // once a display frame
void or_slots_key(OrSlots* s, u32 what, u32 key, u32 mode);         // every input event (the octave keys counted)
int or_slots_octave(const OrSlots* s, u32 slot);                     // the slot's count, 0 for no such slot

// A kept count read back: the JSON text of a whole number, -4..4. Answers 1 and the number, or 0 for anything else.
int or_octave_parse(const char* text, int* octave);
// The JSON text of a count, -4..4: at least 3 bytes of room.
void or_octave_text(int octave, char* text);

// A key's name ("open hat", "rim"...), for the page; "" outside 0..23.
const char* or_key_name(int key);

// A key's pitch against its drum's root, in semitones.
int or_key_semis(int key);

// The drums (or_kick.cpp, or_fm.cpp, or_skin.cpp, or_hat.cpp). `begin` sets up a hit; `render` writes OR_FRAMES Q15 samples into buf
// and answers 0 once the hit has died away.
void or_kick_begin(OrVoice* v, const int* values);
int or_kick_render(OrVoice* v, int* buf);
void or_fm_begin(OrVoice* v, const int* values);
int or_fm_render(OrVoice* v, int* buf);
void or_skin_begin(OrVoice* v, const int* values);
int or_skin_render(OrVoice* v, int* buf);
void or_hat_begin(OrVoice* v, const int* values);
int or_hat_render(OrVoice* v, int* buf);

// Held mode (see OR_HOLD_BLOCKS): `hold` when the key has been down long enough, `release` when it then comes up.
void or_kick_hold(OrVoice* v);
void or_kick_release(OrVoice* v);
void or_fm_hold(OrVoice* v);
void or_fm_release(OrVoice* v);
void or_skin_release(OrVoice* v);
void or_hat_hold(OrVoice* v);
void or_hat_release(OrVoice* v);

#endif
