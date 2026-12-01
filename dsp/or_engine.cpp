// bump: the voice dispatcher, the keyboard's 24 keys and the one-voice-per-drum rule.

#include "or_engine.h"

enum { OR_LOG2_A4_STEP_Q16 = 1595990 };    // log2(21,426,141) in Q16: the step of A4 (440 Hz)
enum { OR_FADE_STEP = 124 };               // the choke's fade: 32767 to 0 in 264 frames (3 ms)

// Each drum's output level, Q15, by drum (OR_FM, OR_KICK, OR_SKIN, OR_HAT): about -6 dBFS peaks per voice, so
// that overlapping voices (a choke's fade, two drums at once) keep clear of the clamp. Balance the kit here.
static const int drum_level[OR_DRUMS] = {16384, 18000, 16384, 16384};

// The two values each drum reads, by drum: what a key's `a` and `b` offsets move.
static const u32 drum_values[OR_DRUMS][2] = {
    {OR_P_RATIO, OR_P_BEND}, {OR_P_PUNCH, OR_P_BODY}, {OR_P_MATERIAL, OR_P_STRETCH}, {OR_P_TUNE, OR_P_METAL},
};

// Each drum's third value, on no knob, which only the keys move (`c`), from this centre (0..100): the skin's strike
// (mallet to stick; velocity adds or takes up to a quarter) and the hat's decay (closed to open). Unused for the
// FM and the kick.
static const int drum_centre[OR_DRUMS] = {0, 0, 45, 40};

// The keyboard, F to E, two octaves, at octave 0. The white keys F G A | B C D | E F G | A B C are the four drums in
// knob order; each black key and the top keys belong to the drum of the nearest white key on their left. Every key
// is a variation of its drum: a pitch (semitones from the drum's root), offsets to the drum's two knob values (a, b)
// and to its third value (c). An offset is a share of the room left in its direction, -100..100 (percent): -75 takes
// a value three quarters of the way to 0, +50 half way to 100. So every key follows its knob over the whole travel,
// never stuck at an end. The home keys are the knobs' own sound. Keys of one drum choke each other (one voice per
// drum): a closed hat cuts the crash.
struct OrKey { unsigned char drum; signed char semis, a, b, c; char name[12]; };

static const OrKey keys[OR_KEYS] = {
    //  drum     semis   a     b     c    name           a/b/c: fm ratio/bend/-, kick punch/body/-,
    //                                                          skin material/stretch/strike, hat tune/metal/decay
    {OR_FM,      0,    0,    0,    0,  "fm"},          //  0 F   home: the knobs' FM drum
    {OR_FM,      7,   25,  -20,    0,  "cowbell"},     //  1 F#  higher, clangier, shorter
    {OR_FM,      3,    0,   25,    0,  "dive tom"},    //  2 G   deeper index and a long pitch dive
    {OR_FM,     -5,  -30,   40,    0,  "boing"},       //  3 G#  low, near-harmonic, bent hard
    {OR_FM,     12,   40,   10,    0,  "chime"},       //  4 A   an octave up, bell ratios
    {OR_FM,     19,   60,  -40,    0,  "blip"},        //  5 A#  tiny metallic tick, high
    {OR_KICK,    0,    0,    0,    0,  "kick"},        //  6 B   home
    {OR_KICK,    5,  -20,  -15,    0,  "tight kick"},  //  7 C   higher, shorter
    {OR_KICK,   -3,   40,   40,    0,  "boom"},        //  8 C#  deep sweep, long, driven
    {OR_KICK,   10,  -40,  -30,    0,  "thud"},        //  9 D   soft, short, a low tom
    {OR_KICK,   24,   50,  -45,    0,  "zap"},         // 10 D#  two octaves up, all sweep: a laser blip
    {OR_SKIN,    0,    0,    0,    0,  "skin"},        // 11 E   home
    {OR_SKIN,    5,    0,    0,   70,  "rim"},         // 12 F   the same skin, struck hard at the rim (and rattling)
    {OR_SKIN,    7,   45,   20,    0,  "block"},       // 13 F#  towards the bar, a little spread: wood and glass
    {OR_SKIN,   -5,   80,  -10,  -20,  "bell"},        // 14 G   the bell's modes, low, a softer mallet
    {OR_SKIN,   12,   25,   60,   50,  "oddity"},      // 15 G#  halfway membrane to bar, fanned out: no such object
    {OR_HAT,     0,    0,    0,  -75,  "tight hat"},   // 16 A   a quarter of the centre's decay
    {OR_HAT,     2,    0,   20,  -45,  "closed hat"},  // 17 A#  closed, a little more metal
    {OR_HAT,     0,    0,    0,    0,  "hat"},         // 18 B   home
    {OR_HAT,    -2,    0,  -10,   35,  "half open"},   // 19 C
    {OR_HAT,     0,    0,    0,   60,  "open hat"},    // 20 C#
    {OR_HAT,    -7,    0,   45,   75,  "ride"},        // 21 D   long and ringing, lower
    {OR_HAT,     7,    0,   70,  -50,  "ting"},        // 22 D#  short, almost all metal
    {OR_HAT,   -12,    0,  -45,   85,  "crash"},       // 23 E   an octave down, nearly all the way open, mostly noise
};

int or_note_from_step(u32 step) {
    if (step == 0) return -1;
    int semis_q16 = (or_log2_q16(step) - OR_LOG2_A4_STEP_Q16) * 12;   // within +-1.3e7 for any step
    return 69 + ((semis_q16 + 32768) >> 16);
}

void or_zone(int note, u32* drum, int* key) {
    int pos = note - (int)OR_ZONE_BASE_NOTE;
    while (pos < 0) pos += OR_KEYS;                 // a few rounds at most: notes are 0..127
    while (pos >= OR_KEYS) pos -= OR_KEYS;
    *drum = keys[pos].drum;
    *key = pos;
}

void or_slots_entered(OrSlots* s, u32 slot) {
    if (slot < (u32)OR_SLOTS) s->current = slot;
}

void or_slots_voice(OrSlots* s, u32 slot, u32 voice, u32 events, u32 tick) {
    if (slot >= (u32)OR_SLOTS || voice >= 32u) return;
    if (events & (u32)OR_EV_FRESH) s->held = s->held & ~(1u << voice);
    if (events & (u32)OR_EV_BEGINS) {
        s->held = s->held | (1u << voice);
        s->begun = tick;
        s->current = slot;
    }
    if (events & (u32)OR_EV_ENDS) s->held = s->held & ~(1u << voice);
}

void or_slots_heard(OrSlots* s, u32 tick) {
    s->heard = tick;
    s->waiting = 1u;
}

void or_slots_frame(OrSlots* s, u32 tick) {
    if (!s->waiting) return;
    u32 heard = s->heard;
    if ((int)(tick - heard) < (int)OR_SLOT_WAIT) return;
    s->waiting = 0u;
    // A note begun here from a frame before the note was heard on counts as its own (a begin may come either side).
    int begun_since = (int)(s->begun - heard) >= -1;
    if (!begun_since && s->held == 0u) s->current = (u32)OR_SLOT_NONE;
}

void or_slots_key(OrSlots* s, u32 what, u32 key, u32 mode) {
    u32 slot = s->current;
    int before = slot < (u32)OR_SLOTS ? s->octave[slot] : 0;
    int after = or_octave_key(before, what, key, mode, &s->instrument);   // keeps the instrument mode in every case
    if (slot < (u32)OR_SLOTS) s->octave[slot] = after;
}

int or_slots_octave(const OrSlots* s, u32 slot) {
    return slot < (u32)OR_SLOTS ? s->octave[slot] : 0;
}

int or_octave_parse(const char* text, int* octave) {
    u32 i = 0;
    while (text[i] == ' ') ++i;
    int negative = text[i] == '-';
    if (negative) ++i;
    if (text[i] < '0' || text[i] > '4') return 0;
    int n = text[i] - '0';
    ++i;
    while (text[i] == ' ') ++i;
    if (text[i] != 0) return 0;
    *octave = negative ? -n : n;
    return 1;
}

void or_octave_text(int octave, char* text) {
    octave = octave < -4 ? -4 : octave > 4 ? 4 : octave;
    u32 i = 0;
    if (octave < 0) { text[i++] = '-'; octave = -octave; }
    text[i++] = (char)('0' + octave);
    text[i] = 0;
}

int or_octave_key(int octave, u32 what, u32 key, u32 mode, u32* instrument) {
    if (mode == 0u || mode == 1u) *instrument = mode;
    int synth = mode == 0u || (mode == 7u && *instrument == 0u);
    if (what != 1u || !synth || (key != (u32)OR_KEY_OCTAVE_UP && key != (u32)OR_KEY_OCTAVE_DOWN)) return octave;
    int o = octave + (key == (u32)OR_KEY_OCTAVE_UP ? 1 : -1);
    return o > OR_OCTAVE_MOST ? OR_OCTAVE_MOST : o < -OR_OCTAVE_MOST ? -OR_OCTAVE_MOST : o;
}

const char* or_key_name(int key) { return key >= 0 && key < OR_KEYS ? keys[key].name : ""; }
int or_key_semis(int key) { return key >= 0 && key < OR_KEYS ? keys[key].semis : 0; }

// A value (0..100) moved by a key's offset: a share (percent, -100..100) of the room towards 0 or 100.
static int offset100(int v, int a) {
    v = v < 0 ? 0 : v > 100 ? 100 : v;
    int room = a > 0 ? 100 - v : v;
    return v + ((a * room * 655) >> 16);            // a x room / 100 (655 / 65536), |a x room| <= 10,000
}

static void clear_voice(OrVoice* v, u32 voice) {
    u32* w = (u32*)v;
    for (u32 i = 0; i < (u32)(sizeof(OrVoice) / 4u); ++i) w[i] = 0;
    v->noise = 0x9e3779b9u + voice * 0x3c6ef372u;
}

static void silence(int* out) {
    for (u32 k = 0; k < (u32)OR_FRAMES; ++k) out[k] = 0;
}

// Starts the hit of `note` on this voice: the drum, the key's variation, and the drum's own set-up.
static void begin(OrVoice* v, OrBank* bank, const int* values, int note, int vel, int pressed) {
    {
        u32 drum;
        int key;
        int octave = bank->octave < -4 ? -4 : bank->octave > 4 ? 4 : bank->octave;
        int played = 0;
        if (pressed >= 0 && or_key_octave(note, pressed, &played)) {   // the key pressed: its own zone, the note's octave
            key = pressed;
            drum = keys[key].drum;
            octave = played;
        } else {
            or_zone(note - 12 * octave, &drum, &key);   // the key under the finger, read with the octave counted
        }
        bank->counter += 1u;
        bank->owner[drum] = bank->counter;
        bank->last_note = note;
        bank->last_key = key;
        bank->last_drum = (int)drum;
        v->gen = bank->counter;
        v->drum = drum;
        v->key = key;
        v->note = note;
        v->vel = vel;
        v->pitch = keys[key].semis * OR_SEMI_Q12 + octave * 4096;   // the octave transposes the drum
        v->fade = 32767;
        v->sounding = 1;
        if ((bank->muted >> drum) & 1u) {           // muted: the hit takes the drum (a ringing one fades) but is not played
            v->sounding = 0;
            return;
        }
        bank->hits[drum] += 1u;
        int at[OR_VALUES];                          // the values as this key plays them
        for (u32 i = 0; i < (u32)OR_VALUES; ++i) at[i] = values[i];
        at[drum_values[drum][0]] = offset100(at[drum_values[drum][0]], keys[key].a);
        at[drum_values[drum][1]] = offset100(at[drum_values[drum][1]], keys[key].b);
        v->aux = offset100(drum_centre[drum], keys[key].c);   // the third value, which no knob moves
        if (drum == OR_KICK) or_kick_begin(v, at);
        else if (drum == OR_FM) or_fm_begin(v, at);
        else if (drum == OR_SKIN) or_skin_begin(v, at);
        else or_hat_begin(v, at);
    }
}

// The firmware's key numbers of the 24 keys, bottom F to top E (from the unit's log: each key going down, then its note).
static const unsigned char keyboard_keys[OR_KEYS] = {
    39, 13, 40, 14, 41, 15, 42, 28, 32, 29, 22, 30,   // F F# G G# A A# B C C# D D# E
    31, 23, 48, 24, 49, 25, 50, 51, 26, 52, 27, 53,   // F F# G G# A A# B C C# D D# E
};

int or_keyboard_key(u32 firmware_key) {
    for (int i = 0; i < OR_KEYS; ++i)
        if (keyboard_keys[i] == firmware_key) return i;
    return -1;
}

int or_key_octave(int note, int key, int* octave) {
    if (key < 0 || key >= OR_KEYS) return 0;
    int d = note - (int)OR_ZONE_BASE_NOTE - key;     // 12 x octave, if the note is the key's
    for (int o = -OR_OCTAVE_MOST; o <= OR_OCTAVE_MOST; ++o)
        if (d == 12 * o) { *octave = o; return 1; }
    return 0;
}

void or_heard(OrBank* bank, int note, int key) {
    u32 i = bank->heard_next & (u32)(OR_HEARD_MOST - 1);
    bank->heard_next = i + 1u;
    OrHeard* h = &bank->heard[i];
    h->fresh = 0;                                   // not to be taken while half written
    h->note = note;
    h->key = key;
    h->stamp = bank->ticks;
    h->fresh = 1;
    bank->hearing = 1;
}

// A heard note for a voice whose note began `waited` blocks ago, reading `note` from its pitch; -1 for none yet. Its
// key pressed, or -1, in *key.
static int take_heard(OrBank* bank, int note, u32 waited, int* key) {
    int count = 0, match = -1, oldest = -1;
    u32 oldest_age = 0;
    for (int i = 0; i < OR_HEARD_MOST; ++i) {
        OrHeard* h = &bank->heard[i];
        if (!h->fresh) continue;
        u32 age = bank->ticks - h->stamp;
        if (age > (u32)OR_HEARD_AGE) { h->fresh = 0; continue; }   // never taken: let go
        ++count;
        if (h->note == note && waited > 0) match = i;   // the note-on block's pitch can be the old note's: not trusted
        if (oldest < 0 || age > oldest_age) { oldest = i; oldest_age = age; }
    }
    int pick = count == 1 ? oldest : match >= 0 ? match : (count > 1 && waited >= (u32)OR_HEARD_WAIT) ? oldest : -1;
    if (pick < 0) return -1;
    bank->heard[pick].fresh = 0;
    *key = bank->heard[pick].key;
    return bank->heard[pick].note;
}

void or_render(OrVoice* v, OrBank* bank, u32 voice, const int* values, u32 step, int velocity, u32 events, int* out) {
    if (events & (u32)OR_EV_FRESH) clear_voice(v, voice);
    int note = or_note_from_step(step);
    if (events & (u32)OR_EV_BEGINS) {               // a new note on this voice: wait for its pitch to settle
        int vel = velocity >> 16;                   // 0..32512
        if (vel < 1024) vel = 1024;
        if (vel > 32767) vel = 32767;
        v->gen = 0;                                 // what this voice still plays fades out (no hit is 0) while we wait
        v->waiting = 1;
        v->first_note = note;
        v->wait_note = -1000;                       // the note-on block's own pitch is never trusted: two reads after it must agree
        v->wait_vel = vel;
        v->gate = 1;                                // the new note's key is down; its hold is counted from the hit
        v->held = 0;
        v->holding = 0;
    }
    if (v->waiting && bank->hearing) {              // the notes heard say the key (see or_heard)
        int pressed = -1;
        int heard = take_heard(bank, note, v->waiting - 1u, &pressed);
        if (heard >= 0) {
            if (heard != note) bank->late += 1u;
            v->waiting = 0;
            begin(v, bank, values, heard, v->wait_vel, pressed);
        } else if (v->waiting >= (u32)OR_HEARD_WAIT + 2u) {   // nothing heard for it (a note that came another way): its pitch
            v->waiting = 0;
            begin(v, bank, values, note, v->wait_vel, -1);
        } else {
            v->waiting += 1u;
        }
    } else if (v->waiting && !(events & (u32)OR_EV_BEGINS)) {
        if (note == v->wait_note || v->waiting >= (u32)OR_SETTLE_MOST) {
            if (note != v->first_note) bank->late += 1u;
            v->waiting = 0;
            begin(v, bank, values, note, v->wait_vel, -1);
        } else {
            v->wait_note = note;
            v->waiting += 1u;
        }
    }
    if (events & (u32)OR_EV_ENDS) {                 // the key came up: a held drum does its let-go
        if (v->holding && v->sounding && !v->waiting) {
            if (v->drum == OR_KICK) or_kick_release(v);
            else if (v->drum == OR_FM) or_fm_release(v);
            else if (v->drum == OR_SKIN) or_skin_release(v);
            else or_hat_release(v);
        }
        v->gate = 0;
        v->holding = 0;
    }
    if (!v->sounding) { silence(out); return; }
    if (v->gate && !v->holding && !v->waiting && ++v->held >= (u32)OR_HOLD_BLOCKS) {   // held long enough: held mode
        v->holding = 1;
        if (v->drum == OR_KICK) or_kick_hold(v);
        else if (v->drum == OR_FM) or_fm_hold(v);
        else if (v->drum == OR_HAT) or_hat_hold(v);    // the skin rings on as it is
    }

    // The drum writes Q15 samples into out; the words are made Q1.31 below.
    int alive;
    if (v->drum == OR_KICK) alive = or_kick_render(v, out);
    else if (v->drum == OR_FM) alive = or_fm_render(v, out);
    else if (v->drum == OR_SKIN) alive = or_skin_render(v, out);
    else alive = or_hat_render(v, out);
    if (!alive) v->sounding = 0;

    int level = drum_level[v->drum];
    if (bank->owner[v->drum] != v->gen || ((bank->muted >> v->drum) & 1u)) {   // taken by another hit, or muted: fade out, stop
        int f = v->fade;
        for (u32 k = 0; k < (u32)OR_FRAMES; ++k) {
            f = f > OR_FADE_STEP ? f - OR_FADE_STEP : 0;
            int s = (or_clamp15(out[k]) * level) >> 15;
            out[k] = (int)((u32)((s * f) >> 15) << 16);
        }
        v->fade = f;
        if (f == 0) v->sounding = 0;
        return;
    }
    for (u32 k = 0; k < (u32)OR_FRAMES; ++k) out[k] = (int)((u32)((or_clamp15(out[k]) * level) >> 15) << 16);
}
