// bump: a host harness that plays the engine the way the unit does and writes WAV files.
//
// It stands in for the firmware: six voices, a new note taking the voice that has been sounding longest, notes
// beginning on block boundaries, events as the base hands them, and (unless --no-velgain) the firmware's velocity
// gain approximated as linear. It applies no ADSR: the drums' own envelopes are what you hear.
// Output: mono 16-bit WAV at 88,200 Hz, the unit's rate.
//
//   or_harness hits  OUT.wav DRUM [name=value ...]                 each of the drum's keys at vel 100, then vel 30..127 on its home key
//   or_harness sweep OUT.wav DRUM PARAM [steps=N] [name=value ...] one hit per step of PARAM from 0 to 100
//   or_harness roll  OUT.wav DRUM [name=value ...]                 a fast roll with rising velocity (choke test)
//   or_harness kit   OUT.wav [name=value ...]                      a two-bar beat on all four drums, using the key variations
//   or_harness keyboard OUT.wav [name=value ...]                   all 24 keys in turn, slowly, then a fast run up
//   or_harness holds OUT.wav [name=value ...]                      taps against 1.5 s holds, a drum at a time
//   or_harness all   DIR                                           the standard set: every drum, and the kit
//
// DRUM: fm kick skin hat. Names: ratio punch material decay bend body strike metal, gap (ms between hits),
// key (0..5), vel (1..127).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../dsp/or_engine.h"

static const char* PARAM_NAMES[OR_VALUES] = {"ratio", "punch", "material", "tune", "bend", "body", "stretch", "metal"};
static const int PARAM_START[OR_VALUES] = {35, 55, 25, 50, 40, 45, 50, 45};
static const char* DRUM_NAMES[OR_DRUMS] = {"fm", "kick", "skin", "hat"};

// As the unit seems to: a note's first block carries the voice's previous pitch (stale=0 to turn it off).
static bool g_stale = true;
// A glide, as a sound with portamento (or mono/legato) makes: a voice's pitch slides from its previous note to the
// new one over this many blocks (glide=N; 0: none). The harness counts the hits that end up on the wrong key.
static int g_glide = 0;
// The notes heard, as the pack's notes ask hands them to the engine (notes=0: as an older base, none).
static bool g_notes = true;
static long g_struck[OR_KEYS], g_begun[OR_KEYS];   // keys struck and keys the voices began, over a render
static unsigned step_of_d(double note) { return (unsigned)llround(21426141.0 * pow(2.0, (note - 69) / 12.0)); }

struct Settings {
    int values[OR_VALUES];
    int gap_ms = 0;          // 0: the drum's default
    int hold_ms = 100;       // how long each key is held: a tap
    int key = -1;            // -1: the drum's home key
    int vel = 100;
    bool velgain = true;
};

struct Hit {
    long frame;              // when it begins (rounded down to a block)
    int note, vel;
    int values[OR_VALUES];
    long length;             // frames the key is held
};

static int find_param(const char* name) {
    for (int i = 0; i < OR_VALUES; ++i) if (!strcmp(name, PARAM_NAMES[i])) return i;
    return -1;
}

static int find_drum(const char* name) {
    for (int i = 0; i < OR_DRUMS; ++i) if (!strcmp(name, DRUM_NAMES[i])) return i;
    return -1;
}

// The keyboard positions (0..23, F to E) a drum plays, left to right: its first is its "home" key.
static std::vector<int> positions_of(int drum) {
    std::vector<int> out;
    for (int p = 0; p < OR_KEYS; ++p) {
        u32 d; int k;
        or_zone(OR_ZONE_BASE_NOTE + p, &d, &k);
        if ((int)d == drum) out.push_back(p);
    }
    return out;
}

// The note of a drum's nth key (0 = home), held to the keys it has.
// Each drum's home key (its knobs' own sound), as an index into its keys: the first, but the hat's third.
static int home_of(int drum) { return drum == OR_HAT ? 2 : 0; }

static int note_of(int drum, int key) {
    std::vector<int> p = positions_of(drum);
    if (key < 0) key = home_of(drum);
    key = key >= (int)p.size() ? (int)p.size() - 1 : key;
    return OR_ZONE_BASE_NOTE + p[key];
}

static unsigned step_of(int note) { return (unsigned)llround(21426141.0 * pow(2.0, (note - 69) / 12.0)); }

static void parse_settings(Settings* s, int argc, char** argv, int from) {
    for (int i = from; i < argc; ++i) {
        const char* eq = strchr(argv[i], '=');
        if (!eq) { fprintf(stderr, "expected name=value: %s\n", argv[i]); exit(2); }
        std::string name(argv[i], eq - argv[i]);
        int value = atoi(eq + 1);
        int p = find_param(name.c_str());
        if (p >= 0) s->values[p] = value;
        else if (name == "gap") s->gap_ms = value;
        else if (name == "hold") s->hold_ms = value;
        else if (name == "key") s->key = value;
        else if (name == "vel") s->vel = value;
        else if (name == "velgain") s->velgain = value != 0;
        else if (name == "stale") g_stale = value != 0;
        else if (name == "glide") g_glide = value;
        else if (name == "notes") g_notes = value != 0;
        else { fprintf(stderr, "unknown setting: %s\n", name.c_str()); exit(2); }
    }
}

static void write_wav(const char* path, const std::vector<short>& pcm) {
    FILE* f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    unsigned data = (unsigned)pcm.size() * 2u, rate = OR_RATE, byte_rate = rate * 2u;
    auto u32le = [&](unsigned v) { unsigned char b[4] = {(unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24)}; fwrite(b, 1, 4, f); };
    auto u16le = [&](unsigned v) { unsigned char b[2] = {(unsigned char)v, (unsigned char)(v >> 8)}; fwrite(b, 1, 2, f); };
    fwrite("RIFF", 1, 4, f); u32le(36u + data); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); u32le(16); u16le(1); u16le(1); u32le(rate); u32le(byte_rate); u16le(2); u16le(16);
    fwrite("data", 1, 4, f); u32le(data);
    fwrite(pcm.data(), 2, pcm.size(), f);
    fclose(f);
}

// Plays hits through six voices and returns the mix (Q15, clamped), with a per-hit peak report.
static std::vector<short> play(const std::vector<Hit>& hits, bool velgain, const char* label) {
    long end = 0;
    for (const Hit& h : hits) end = std::max(end, h.frame + h.length);
    end += OR_RATE * 3;                                         // room for tails
    long blocks = (end + OR_FRAMES - 1) / OR_FRAMES;

    OrVoice voices[OR_VOICES];
    OrBank bank;
    memset(voices, 0, sizeof voices);
    memset(&bank, 0, sizeof bank);
    struct Slot { int hit = -1; long started = -1; bool fresh = true; unsigned pending = 0; bool held = false; long release_at = 0; int prev_note = -1; bool first = false; int age = 0; bool checked = false; };
    Slot slot[OR_VOICES];
    std::vector<long> mix(blocks * OR_FRAMES, 0);
    std::vector<int> peak(hits.size(), 0);
    int out[OR_FRAMES];
    size_t next = 0;
    long clipped = 0;

    for (long b = 0; b < blocks; ++b) {
        long frame0 = b * OR_FRAMES;
        if (b % 11 == 0) bank.ticks += 1u;                  // a display frame, about 60 a second
        while (next < hits.size() && hits[next].frame < frame0 + OR_FRAMES) {   // note-on: the oldest voice
            int pick = 0;
            for (int i = 1; i < OR_VOICES; ++i) if (slot[i].started < slot[pick].started) pick = i;
            if (slot[pick].hit >= 0) slot[pick].prev_note = hits[slot[pick].hit].note;
            slot[pick].first = true;
            slot[pick].age = 0;
            slot[pick].checked = false;
            slot[pick].hit = (int)next;
            if (g_notes) or_heard(&bank, hits[next].note);      // heard before the instrument plays it
            slot[pick].started = frame0;
            slot[pick].pending |= OR_EV_BEGINS;
            slot[pick].held = true;
            slot[pick].release_at = hits[next].frame + hits[next].length;
            ++next;
        }
        for (int i = 0; i < OR_VOICES; ++i) {
            Slot& s = slot[i];
            if (s.hit < 0) continue;
            const Hit& h = hits[s.hit];
            unsigned events = s.pending;
            if (s.fresh) { events |= OR_EV_FRESH; s.fresh = false; }
            if (s.held && frame0 >= s.release_at) { events |= OR_EV_ENDS; s.held = false; }
            s.pending = 0;
            int velocity = h.vel << 24;
            double heard = h.note;                               // the pitch the unit hands this block
            if (s.prev_note >= 0 && g_glide > 0 && s.age < g_glide)
                heard = s.prev_note + (h.note - s.prev_note) * (double)s.age / g_glide;
            else if (g_stale && s.first && s.prev_note >= 0) heard = s.prev_note;
            s.first = false;
            ++s.age;
            bool was_waiting = voices[i].waiting || (events & OR_EV_BEGINS);
            or_render(&voices[i], &bank, (unsigned)i, h.values, step_of_d(heard), velocity, events, out);
            if (was_waiting && !voices[i].waiting && !s.checked) {   // the hit began: count its key
                ++g_struck[((h.note - OR_ZONE_BASE_NOTE) % OR_KEYS + OR_KEYS) % OR_KEYS];
                ++g_begun[voices[i].key];
                s.checked = true;
            }
            long gain = velgain ? h.vel : 127;
            for (int k = 0; k < OR_FRAMES; ++k) {
                int q15 = out[k] >> 16;
                int a = abs(q15);
                if (a > peak[s.hit]) peak[s.hit] = a;
                mix[frame0 + k] += (q15 * gain) / 127;
            }
        }
    }

    std::vector<short> pcm(mix.size());
    for (size_t i = 0; i < mix.size(); ++i) {
        long v = mix[i];
        if (v > 32767) { v = 32767; ++clipped; }
        if (v < -32767) { v = -32767; ++clipped; }
        pcm[i] = (short)v;
    }
    // Trim trailing silence (keep 50 ms).
    size_t last = pcm.size();
    while (last > 0 && abs(pcm[last - 1]) < 2) --last;
    pcm.resize(std::min(pcm.size(), last + OR_RATE / 20));

    printf("%s: %zu hits, %.2f s", label, hits.size(), pcm.size() / (double)OR_RATE);
    long wrong = 0, total = 0;                               // keys played that were not struck (voices may swap notes)
    for (int k = 0; k < OR_KEYS; ++k) { wrong += std::max(0L, g_begun[k] - g_struck[k]); total += g_struck[k]; g_struck[k] = g_begun[k] = 0; }
    if (wrong) printf(", %ld of %ld hits on keys not struck", wrong, total);
    if (clipped) printf(", %ld frames clipped in the mix", clipped);
    printf("\n  peaks dBFS:");
    for (size_t i = 0; i < hits.size(); ++i) printf(" %.1f", peak[i] ? 20 * log10(peak[i] / 32767.0) : -99.0);
    printf("\n");
    return pcm;
}

static int default_gap_ms(int drum) {
    switch (drum) {
        case OR_KICK: return 900;
        case OR_FM: return 1200;
        case OR_SKIN: return 900;
        default: return 500;
    }
}

static Hit make_hit(const Settings& s, int drum, int key, int vel, long frame) {
    Hit h;
    h.frame = frame;
    h.note = note_of(drum, key);
    h.vel = vel;
    memcpy(h.values, s.values, sizeof h.values);
    h.length = (long)s.hold_ms * OR_RATE / 1000;
    return h;
}

static void cmd_hits(const char* out, int drum, const Settings& s) {
    std::vector<Hit> hits;
    long gap = (long)(s.gap_ms ? s.gap_ms : default_gap_ms(drum)) * OR_RATE / 1000, t = 0;
    for (int key = 0; key < (int)positions_of(drum).size(); ++key, t += gap) hits.push_back(make_hit(s, drum, key, s.vel, t));
    for (int vel : {30, 60, 90, 127}) { hits.push_back(make_hit(s, drum, s.key, vel, t)); t += gap; }
    write_wav(out, play(hits, s.velgain, out));
}

static void cmd_sweep(const char* out, int drum, int param, int steps, const Settings& s) {
    std::vector<Hit> hits;
    long gap = (long)(s.gap_ms ? s.gap_ms : default_gap_ms(drum)) * OR_RATE / 1000, t = 0;
    printf("%s at:", PARAM_NAMES[param]);
    for (int i = 0; i < steps; ++i, t += gap) {
        Settings at = s;
        at.values[param] = steps > 1 ? i * 100 / (steps - 1) : 50;
        printf(" %d", at.values[param]);
        hits.push_back(make_hit(at, drum, s.key, s.vel, t));
    }
    printf("\n");
    write_wav(out, play(hits, s.velgain, out));
}

static void cmd_roll(const char* out, int drum, const Settings& s) {
    std::vector<Hit> hits;
    long gap = (long)(s.gap_ms ? s.gap_ms : 70) * OR_RATE / 1000, t = 0;
    for (int i = 0; i < 24; ++i, t += gap) hits.push_back(make_hit(s, drum, s.key, 20 + i * 107 / 23, t));
    write_wav(out, play(hits, s.velgain, out));
}

// A two-bar beat on all four drums at 120 bpm, sixteenth notes: for hearing the kit's balance.
static void cmd_kit(const char* out, const Settings& s) {
    // Each digit is which of the drum's keys plays (0 = home; see or_engine.cpp's table), '.' is a rest.
    //   fm   0 fm 1 cowbell 2 dive tom 3 boing 4 chime 5 blip     kick 0 kick 1 tight 2 boom 3 thud 4 zap
    //   skin 0 skin 1 rim 2 block 3 bell 4 oddity                hat  0 tight 1 closed 2 hat 3 half 4 open 5 ride 6 ting 7 crash
    //                         1...2...3...4...1...2...3...4...
    static const char* rows[OR_DRUMS] = {
        "......1.......5.....3.....1.2.42",   // fm
        "0.....0...2.....0.....0...0...4.",   // kick
        "....0.....1.0.......0..2....1.10",   // skin
        "7.0.1.041.0.6.0.0.0.1.0.4.0.3.1.",   // hat
    };
    std::vector<Hit> hits;
    long sixteenth = OR_RATE * 60 / 120 / 4;
    for (int bar = 0; bar < 2; ++bar)
        for (int i = 0; i < 32; ++i)
            for (int d = 0; d < OR_DRUMS; ++d) {
                char c = rows[d][i];
                if (c == '.') continue;
                int vel = (i % 4 == 0) ? 110 : 80 + (i * 7) % 30;
                if (bar == 0 && i == 0 && d == OR_HAT) c = '1';      // the crash only opens the second bar
                hits.push_back(make_hit(s, d, c - '0', vel, (bar * 32 + i) * sixteenth));
            }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.frame < b.frame; });
    write_wav(out, play(hits, s.velgain, out));
}

// Every key of the keyboard in turn, F to E, white and black: a slow walk (gap ms apart, 450 by default) so that
// each sound is heard, a pause, then a fast run up (110 ms apart). Prints which key is which.
static void cmd_keyboard(const char* out, const Settings& s) {
    static const char* NOTE_NAMES[12] = {"F", "F#", "G", "G#", "A", "A#", "B", "C", "C#", "D", "D#", "E"};
    std::vector<Hit> hits;
    long gap = (long)(s.gap_ms ? s.gap_ms : 450) * OR_RATE / 1000, t = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (int p = 0; p < OR_KEYS; ++p) {
            u32 drum; int key;
            or_zone(OR_ZONE_BASE_NOTE + p, &drum, &key);
            Hit h = make_hit(s, (int)drum, 0, s.vel, t);
            h.note = OR_ZONE_BASE_NOTE + p;
            hits.push_back(h);
            if (pass == 0)
                printf("  %5.2f s  %-2s %-5s %-4s %s\n", t / (double)OR_RATE, NOTE_NAMES[p % 12],
                       strlen(NOTE_NAMES[p % 12]) > 1 ? "black" : "white", DRUM_NAMES[drum], or_key_name(key));
            t += pass == 0 ? gap : OR_RATE * 110 / 1000;
        }
        if (pass == 0) { t += OR_RATE * 3 / 2; printf("  %5.2f s  then the fast run up\n", t / (double)OR_RATE); }
    }
    write_wav(out, play(hits, s.velgain, out));
}

// Taps against holds, drum by drum: a tap, then the same key held for 1.5 s and let go. The kick and FM sustain while
// held, the hat rings on and chokes when let go, the skin (on its bell key) is damped when let go.
static void cmd_holds(const char* out, const Settings& s) {
    struct { int drum, key; } plays[] = {{OR_KICK, 0}, {OR_FM, 2}, {OR_HAT, 4}, {OR_SKIN, 3}};   // kick, dive tom, open hat, bell
    std::vector<Hit> hits;
    long t = 0;
    for (auto& p : plays) {
        Settings tap = s, held = s;
        tap.hold_ms = 100;
        held.hold_ms = 1500;
        hits.push_back(make_hit(tap, p.drum, p.key, s.vel, t));
        t += OR_RATE * 2;
        hits.push_back(make_hit(held, p.drum, p.key, s.vel, t));
        printf("  %5.2f s  %s %s: a tap, then at %.2f s held for 1.5 s\n", (t - OR_RATE * 2) / (double)OR_RATE,
               DRUM_NAMES[p.drum], or_key_name(positions_of(p.drum)[p.key]), t / (double)OR_RATE);
        t += OR_RATE * 3;
    }
    write_wav(out, play(hits, s.velgain, out));
}

static void cmd_all(const std::string& dir, const Settings& base) {
    struct { int drum; int params[2]; } done[] = {{OR_KICK, {OR_P_PUNCH, OR_P_BODY}}, {OR_FM, {OR_P_RATIO, OR_P_BEND}},
                                                  {OR_SKIN, {OR_P_MATERIAL, OR_P_STRETCH}}, {OR_HAT, {OR_P_TUNE, OR_P_METAL}}};
    for (auto& d : done) {
        std::string name = DRUM_NAMES[d.drum];
        cmd_hits((dir + "/" + name + "_hits.wav").c_str(), d.drum, base);
        for (int p : d.params) cmd_sweep((dir + "/" + name + "_sweep_" + PARAM_NAMES[p] + ".wav").c_str(), d.drum, p, 11, base);
        cmd_roll((dir + "/" + name + "_roll.wav").c_str(), d.drum, base);
    }
    cmd_kit((dir + "/kit.wav").c_str(), base);
    cmd_keyboard((dir + "/keyboard.wav").c_str(), base);
    cmd_holds((dir + "/holds.wav").c_str(), base);
}

// The resting pitch of one voice, by the time between rising zero crossings in the 100 ms from `from_ms` on.
static double rest_hz(int drum, int key, const int* values, int from_ms) {
    OrVoice v;
    OrBank bank;
    memset(&v, 0, sizeof v);
    memset(&bank, 0, sizeof bank);
    int out[OR_FRAMES];
    std::vector<int> x;
    unsigned events = OR_EV_FRESH | OR_EV_BEGINS;
    for (int b = 0; b < (from_ms + 110) * OR_RATE / 1000 / OR_FRAMES; ++b) {
        or_render(&v, &bank, 0, values, step_of(note_of(drum, key)), 100 << 24, events, out);
        events = 0;
        for (int k = 0; k < OR_FRAMES; ++k) x.push_back(out[k] >> 16);
    }
    std::vector<double> ups;
    for (size_t i = (size_t)from_ms * OR_RATE / 1000; i + 1 < x.size() && i < (size_t)(from_ms + 100) * OR_RATE / 1000; ++i)
        if (x[i] < 0 && x[i + 1] >= 0) ups.push_back(i + (double)-x[i] / (x[i + 1] - x[i]));
    if (ups.size() < 3) return 0;
    return (ups.size() - 1) * (double)OR_RATE / (ups.back() - ups.front());
}

static int cmd_selftest() {
    int failures = 0;
    auto fail = [&](const char* what) { ++failures; printf("FAIL %s\n", what); };

    // Note detection: every MIDI note, in tune and bent by up to 40 cents either way.
    for (int n = 0; n < 128; ++n)
        for (int cents : {-40, 0, 40}) {
            unsigned step = (unsigned)llround(21426141.0 * pow(2.0, (n - 69 + cents / 100.0) / 12.0));
            if (or_note_from_step(step) != n) { printf("  note %d %+d cents read as %d\n", n, cents, or_note_from_step(step)); fail("note detection"); }
        }
    // Zones: the 24 keys above the base note, and the same an octave pair up and down.
    for (int shift : {-24, 0, 24})
        for (int i = 0; i < 24; ++i) {
            u32 drum; int key;
            or_zone(OR_ZONE_BASE_NOTE + shift + i, &drum, &key);
            if (key != i) fail("zones");
        }
    // exp2: within 0.05 % over -6..+6 octaves from a phase increment of 2^24 (a few hundred Hz: the drums' range).
    double worst = 0;
    for (int x = -6 * 4096; x <= 6 * 4096; x += 37) {
        double want = 16777216.0 * pow(2.0, x / 4096.0), got = or_exp2_mul(16777216u, x);
        worst = std::max(worst, fabs(got / want - 1));
    }
    printf("exp2: worst error %.4f %%\n", worst * 100);
    if (worst > 0.0005) fail("exp2");
    // Envelopes: the ramp never passes below the block's end, for any level and time.
    unsigned seed = 1;
    for (int i = 0; i < 200000; ++i) {
        seed = seed * 1664525u + 1013904223u;
        OrEnv e;
        or_env_start(&e, seed >> 2, (int)(seed % 65536u));
        e.level = (seed >> 3) % (OR_ONE + 1u);
        int d, s = or_env_block(&e, &d);
        if ((long)s + 128L * d < (long)e.level || (long)s + 128L * d < 0) { fail("envelope ramp"); break; }
    }
    // Decay: the table's T60 against the time constant's own.
    for (int t : {(int)OR_T_10MS, (int)OR_T_100MS, (int)OR_T_1S, (int)OR_T_10S}) {
        double k = or_decay_k(t) / 65536.0;
        double t60 = -3.0 * OR_FRAMES / (OR_RATE * log10(k));
        printf("decay index %5d: T60 %.4f s\n", t, t60);
    }
    // Every kick and FM key's resting pitch, from the voice's own oscillator increment (exact): the drum's root
    // (kick 45 Hz, FM 110 Hz) moved by the key's semitones. Then one audio check each, on settings where the pitch
    // settles and the sound lasts (the knobs' extremes can make a key too short or too swept to measure by ear).
    int values[OR_VALUES];
    memcpy(values, PARAM_START, sizeof values);
    for (int drum : {(int)OR_KICK, (int)OR_FM}) {
        std::vector<int> p = positions_of(drum);
        for (int key = 0; key < (int)p.size(); ++key) {
            OrVoice v; OrBank bank;
            memset(&v, 0, sizeof v); memset(&bank, 0, sizeof bank);
            int out[OR_FRAMES];
            for (int b = 0; b < 3; ++b) or_render(&v, &bank, 0, values, step_of(note_of(drum, key)), 100 << 24, b ? 0 : OR_EV_FRESH | OR_EV_BEGINS, out);
            double want = (drum == OR_KICK ? 45 : 110) * pow(2.0, or_key_semis(p[key]) / 12.0);
            double got = (drum == OR_KICK ? v.u.kick.inc : v.u.fm.car_inc) * (double)OR_RATE / 4294967296.0;
            printf("%-4s %-11s %7.2f Hz (want %7.2f)\n", DRUM_NAMES[drum], or_key_name(p[key]), got, want);
            if (fabs(got / want - 1) > 0.002) fail("resting pitch");
        }
    }
    {
        int kv[OR_VALUES], fv[OR_VALUES];
        memcpy(kv, PARAM_START, sizeof kv);
        memcpy(fv, PARAM_START, sizeof fv);
        kv[OR_P_PUNCH] = 100; kv[OR_P_BODY] = 100;          // the sweep over in ms, the boom long
        fv[OR_P_BEND] = 0;                                  // the index gone in 10 ms: a clean carrier
        double kh = rest_hz(OR_KICK, 0, kv, 150), fh = rest_hz(OR_FM, 0, fv, 30);
        printf("heard: kick %.2f Hz (want 45), fm %.2f Hz (want 110)\n", kh, fh);
        if (fabs(kh / 45 - 1) > 0.01 || fabs(fh / 110 - 1) > 0.01) fail("heard pitch");
    }
    // The skin's fundamental on its home key, a soft strike on the membrane: 110 Hz (the upper modes die first).
    int skin_values[OR_VALUES];
    memcpy(skin_values, PARAM_START, sizeof skin_values);
    skin_values[OR_P_MATERIAL] = 0;
    skin_values[OR_P_STRETCH] = 50;                  // the membrane as it is (the home key's strike is the centre's)
    {
        double got = rest_hz(OR_SKIN, 0, skin_values, 60);
        printf("skin home    %7.2f Hz (want  110.00)\n", got);
        if (fabs(got / 110 - 1) > 0.01) fail("skin pitch");
    }
    // A stale first block: the voice last played note A; the unit's first block of note B still carries A's pitch.
    // The engine must play B's drum, two blocks after the note (the note-on block is never trusted; then B read
    // twice). And a quick glide (one block between A and B): still B.
    for (int glide : {0, 1}) {
        for (int a = 0; a < OR_KEYS; a += 5)
            for (int b = 0; b < OR_KEYS; b += 3) {
                if (a == b) continue;
                OrVoice v; OrBank bank;
                memset(&v, 0, sizeof v); memset(&bank, 0, sizeof bank);
                int out[OR_FRAMES], vals[OR_VALUES];
                memcpy(vals, PARAM_START, sizeof vals);
                or_render(&v, &bank, 0, vals, step_of(OR_ZONE_BASE_NOTE + a), 100 << 24, OR_EV_FRESH | OR_EV_BEGINS, out);
                for (int k = 0; k < 4; ++k) or_render(&v, &bank, 0, vals, step_of(OR_ZONE_BASE_NOTE + a), 100 << 24, 0, out);
                int blocks = 0;
                for (; blocks < 10 && (blocks == 0 || v.waiting); ++blocks) {
                    double n = blocks == 0 ? a : blocks <= glide ? a + (b - a) * blocks / (double)(glide + 1) : b;
                    unsigned st = (unsigned)llround(21426141.0 * pow(2.0, (OR_ZONE_BASE_NOTE + n - 69) / 12.0));
                    or_render(&v, &bank, 0, vals, st, 100 << 24, blocks == 0 ? OR_EV_BEGINS : 0, out);
                }
                if (v.key != b || v.waiting) { printf("  glide %d: %s -> %s played %s\n", glide, or_key_name(a), or_key_name(b), or_key_name(v.key)); fail("settling"); }
                if (glide == 0 && blocks != 3) { printf("  began at block %d, want 3\n", blocks); fail("settling latency"); }
            }
    }
    // Mutes: a hit on a muted drum stays silent and does not touch the others; muting a ringing drum silences it
    // within the 3 ms fade (and the block it falls in); unmuting lets the next hit play.
    for (int drum = 0; drum < OR_DRUMS; ++drum) {
        int vals[OR_VALUES];
        memcpy(vals, PARAM_START, sizeof vals);
        vals[OR_P_BODY] = 100; vals[OR_P_BEND] = 100; vals[OR_P_MATERIAL] = 100;   // long rings
        auto peak_of = [&](OrVoice* v, OrBank* bank, int blocks, unsigned first_events) {
            int out[OR_FRAMES], p = 0;
            for (int b = 0; b < blocks; ++b) {
                or_render(v, bank, 0, vals, step_of(note_of(drum, -1)), 100 << 24, b ? 0 : first_events, out);
                for (int k = 0; k < OR_FRAMES; ++k) p = std::max(p, abs(out[k] >> 16));
            }
            return p;
        };
        OrVoice v; OrBank bank;
        memset(&v, 0, sizeof v); memset(&bank, 0, sizeof bank);
        bank.muted = 1u << drum;
        if (peak_of(&v, &bank, 40, OR_EV_FRESH | OR_EV_BEGINS) != 0) fail("muted hit sounds");
        bank.muted = 0xfu & ~(1u << drum);                  // every other drum muted: this one plays
        if (peak_of(&v, &bank, 40, OR_EV_BEGINS) == 0) fail("unmuted hit silent");
        bank.muted = 1u << drum;                            // mute it while it rings
        peak_of(&v, &bank, 3, 0);                           // 3 blocks (4.4 ms): the fade is over
        if (peak_of(&v, &bank, 5, 0) != 0) fail("mute does not silence a ringing drum");
    }
    // The octave: with the keyboard shifted by o octaves, the note under a key is 12 x o higher. Each key must still
    // play its own drum and variation, transposed by o octaves.
    for (int o : {-2, -1, 1, 2})
        for (int pos = 0; pos < OR_KEYS; ++pos) {
            OrVoice v; OrBank bank;
            memset(&v, 0, sizeof v); memset(&bank, 0, sizeof bank);
            bank.octave = o;
            int out[OR_FRAMES], vals[OR_VALUES];
            memcpy(vals, PARAM_START, sizeof vals);
            for (int b = 0; b < 3; ++b) or_render(&v, &bank, 0, vals, step_of(OR_ZONE_BASE_NOTE + pos + 12 * o), 100 << 24, b ? 0 : OR_EV_FRESH | OR_EV_BEGINS, out);
            if (v.key != pos || v.pitch != or_key_semis(pos) * OR_SEMI_Q12 + o * 4096) {
                printf("  octave %+d, key %d: played key %d, pitch %d\n", o, pos, v.key, v.pitch);
                fail("octave");
            }
        }
    // Held mode. One voice, its key let go after `gate_ms`; the peak of its output in [from_ms, to_ms).
    auto held_peak = [&](int drum, int key, int gate_ms, int from_ms, int to_ms, const int* vals) {
        OrVoice v; OrBank bank;
        memset(&v, 0, sizeof v); memset(&bank, 0, sizeof bank);
        int out[OR_FRAMES], peak = 0;
        long gate_block = (long)gate_ms * OR_RATE / 1000 / OR_FRAMES;
        for (long b = 0; b < (long)to_ms * OR_RATE / 1000 / OR_FRAMES; ++b) {
            unsigned ev = b == 0 ? OR_EV_FRESH | OR_EV_BEGINS : b == gate_block ? OR_EV_ENDS : 0;
            or_render(&v, &bank, 0, vals, step_of(note_of(drum, key)), 100 << 24, ev, out);
            if (b * OR_FRAMES >= (long)from_ms * OR_RATE / 1000)
                for (int k = 0; k < OR_FRAMES; ++k) peak = std::max(peak, abs(out[k] >> 16));
        }
        return peak;
    };
    {
        int vals[OR_VALUES];
        memcpy(vals, PARAM_START, sizeof vals);
        // A tap is a tap: let go at 100 ms or at 240 ms (both under the hold), every drum and key sounds the same.
        for (int drum = 0; drum < OR_DRUMS; ++drum)
            for (int key = 0; key < (int)positions_of(drum).size(); ++key) {
                OrVoice a, b2; OrBank ba, bb;
                memset(&a, 0, sizeof a); memset(&b2, 0, sizeof b2); memset(&ba, 0, sizeof ba); memset(&bb, 0, sizeof bb);
                int oa[OR_FRAMES], ob[OR_FRAMES];
                bool same = true;
                for (long b = 0; b < 2 * OR_RATE / OR_FRAMES && same; ++b) {
                    unsigned ev = b == 0 ? OR_EV_FRESH | OR_EV_BEGINS : 0;
                    unsigned ea = ev | (b == 100L * OR_RATE / 1000 / OR_FRAMES ? OR_EV_ENDS : 0);
                    unsigned eb = ev | (b == 240L * OR_RATE / 1000 / OR_FRAMES ? OR_EV_ENDS : 0);
                    or_render(&a, &ba, 0, vals, step_of(note_of(drum, key)), 100 << 24, ea, oa);
                    or_render(&b2, &bb, 0, vals, step_of(note_of(drum, key)), 100 << 24, eb, ob);
                    same = !memcmp(oa, ob, sizeof oa);
                }
                if (!same) { printf("  %s %s: a 240 ms tap differs from a 100 ms one\n", DRUM_NAMES[drum], or_key_name(positions_of(drum)[key])); fail("tap"); }
            }
        // Held kick and FM: at 1.4 s, still held, far louder than the same key tapped.
        for (int drum : {(int)OR_KICK, (int)OR_FM}) {
            int tapped = held_peak(drum, -1, 100, 1300, 1400, vals), held = held_peak(drum, -1, 2000, 1300, 1400, vals);
            printf("held %-4s at 1.3 s: %5.1f dB, tapped %5.1f dB\n", DRUM_NAMES[drum],
                   20 * log10(std::max(held, 1) / 32767.0), 20 * log10(std::max(tapped, 1) / 32767.0));
            if (held < 4 * std::max(tapped, 1)) fail("held sustain");
        }
        // Held open hat let go at 1 s: 150 ms later, down by 40 dB on the moment before; still ringing if not let go.
        {
            int before = held_peak(OR_HAT, 4, 1000, 950, 1000, vals), after = held_peak(OR_HAT, 4, 1000, 1150, 1250, vals);
            int kept = held_peak(OR_HAT, 4, 3000, 1150, 1250, vals);
            printf("held hat let go: %5.1f dB before, %5.1f dB 150 ms after (held on: %5.1f dB)\n",
                   20 * log10(std::max(before, 1) / 32767.0), 20 * log10(std::max(after, 1) / 32767.0), 20 * log10(std::max(kept, 1) / 32767.0));
            if (after * 100 > before || kept * 10 < before) fail("hat choke");
        }
        // Held skin bell let go at 1 s: 400 ms later, 30 dB below the moment before, and below the bell not let go.
        {
            int before = held_peak(OR_SKIN, 3, 1000, 950, 1000, vals), after = held_peak(OR_SKIN, 3, 1000, 1400, 1500, vals);
            int kept = held_peak(OR_SKIN, 3, 3000, 1400, 1500, vals);
            printf("held skin let go: %5.1f dB before, %5.1f dB 400 ms after (held on: %5.1f dB)\n",
                   20 * log10(std::max(before, 1) / 32767.0), 20 * log10(std::max(after, 1) / 32767.0), 20 * log10(std::max(kept, 1) / 32767.0));
            if (after * 31 > before || after * 4 > kept) fail("skin damp");
        }
    }
    // Heard notes (the pack's notes ask). A voice's pitch glides over `glide` blocks from note `from` to `to`; the
    // voice must take the heard note's key, with no wait when one note is waiting.
    auto glide_step = [&](int from, int to, int glide, int block) {
        double n = glide > 0 && block < glide ? from + (to - from) * (double)block / glide : to;
        return (unsigned)llround(21426141.0 * pow(2.0, (OR_ZONE_BASE_NOTE + n - 69) / 12.0));
    };
    {
        int vals[OR_VALUES], out[OR_FRAMES];
        memcpy(vals, PARAM_START, sizeof vals);
        // Single notes under a 20-block glide: the right key, begun on the note-on block.
        for (int a = 0; a < OR_KEYS; a += 3)
            for (int b = 0; b < OR_KEYS; b += 2) {
                OrVoice v; OrBank bank;
                memset(&v, 0, sizeof v); memset(&bank, 0, sizeof bank);
                bank.ticks = 100;
                or_heard(&bank, OR_ZONE_BASE_NOTE + a);
                or_render(&v, &bank, 0, vals, glide_step(a, a, 0, 0), 100 << 24, OR_EV_FRESH | OR_EV_BEGINS, out);
                for (int k = 0; k < 4; ++k) or_render(&v, &bank, 0, vals, glide_step(a, a, 0, 0), 100 << 24, 0, out);
                or_heard(&bank, OR_ZONE_BASE_NOTE + b);
                or_render(&v, &bank, 0, vals, glide_step(a, b, 20, 0), 100 << 24, OR_EV_BEGINS, out);
                if (v.waiting || v.key != b) { printf("  heard %s -> %s under a glide: key %s, waiting %u\n", or_key_name(a), or_key_name(b), or_key_name(v.key), v.waiting); fail("heard note"); }
            }
        // Chords under a glide: three voices begin in one block on three heard notes; the keys played are the notes.
        unsigned seed = 7;
        for (int run = 0; run < 300; ++run) {
            OrVoice v[3]; OrBank bank;
            memset(v, 0, sizeof v); memset(&bank, 0, sizeof bank);
            bank.ticks = 100;
            int from[3], to[3];
            for (int i = 0; i < 3; ++i) {
                seed = seed * 1664525u + 1013904223u; from[i] = (int)((seed >> 8) % 24u);
                seed = seed * 1664525u + 1013904223u; to[i] = (int)((seed >> 8) % 24u);
                or_heard(&bank, OR_ZONE_BASE_NOTE + from[i]);
                or_render(&v[i], &bank, (unsigned)i, vals, glide_step(from[i], from[i], 0, 0), 100 << 24, OR_EV_FRESH | OR_EV_BEGINS, out);
            }
            for (int i = 0; i < 3; ++i) or_heard(&bank, OR_ZONE_BASE_NOTE + to[i]);
            for (int blk = 0; blk < 30; ++blk)
                for (int i = 0; i < 3; ++i)
                    or_render(&v[i], &bank, (unsigned)i, vals, glide_step(from[i], to[i], 10, blk), 100 << 24, blk ? 0 : OR_EV_BEGINS, out);
            std::vector<int> want(to, to + 3), got;
            for (int i = 0; i < 3; ++i) got.push_back(v[i].key);
            std::sort(want.begin(), want.end());
            std::sort(got.begin(), got.end());
            if (want != got) { printf("  chord %d %d %d played %d %d %d\n", want[0], want[1], want[2], got[0], got[1], got[2]); fail("heard chord"); break; }
        }
        // A note heard but never played (the unit let it go) does not take the next hit's key.
        {
            OrVoice v; OrBank bank;
            memset(&v, 0, sizeof v); memset(&bank, 0, sizeof bank);
            bank.ticks = 100;
            or_heard(&bank, OR_ZONE_BASE_NOTE + 3);             // heard, never begun
            or_heard(&bank, OR_ZONE_BASE_NOTE + 17);
            or_render(&v, &bank, 0, vals, glide_step(17, 17, 0, 0), 100 << 24, OR_EV_FRESH | OR_EV_BEGINS, out);
            for (int k = 0; k < 3; ++k) or_render(&v, &bank, 0, vals, glide_step(17, 17, 0, 0), 100 << 24, 0, out);
            if (v.key != 17) { printf("  an unplayed note took the hit: key %d\n", v.key); fail("unplayed note"); }
        }
        // Notes heard long ago (another sound playing meanwhile, frames going by) are let go, not taken.
        {
            OrVoice v; OrBank bank;
            memset(&v, 0, sizeof v); memset(&bank, 0, sizeof bank);
            bank.ticks = 100;
            or_heard(&bank, OR_ZONE_BASE_NOTE + 5);
            bank.ticks += 30;                                   // half a second of frames
            or_render(&v, &bank, 0, vals, glide_step(11, 11, 0, 0), 100 << 24, OR_EV_FRESH | OR_EV_BEGINS, out);
            for (int k = 0; k < 20; ++k) or_render(&v, &bank, 0, vals, glide_step(11, 11, 0, 0), 100 << 24, 0, out);
            if (v.key != 11) { printf("  an old heard note took the hit: key %d\n", v.key); fail("old heard note"); }
        }
    }
    // The octave keys: counted in synth mode, and on a sequencer's screen after the synth; never in drum, tape or
    // mixer mode (in tape mode the same keys are the tape's arrows); only a key going down; held to -4..4.
    {
        u32 inst = 0;
        int o = 0;
        o = or_octave_key(o, 1, OR_KEY_OCTAVE_UP, 0, &inst);   if (o != 1) fail("octave: synth up");
        o = or_octave_key(o, 1, OR_KEY_OCTAVE_DOWN, 0, &inst); if (o != 0) fail("octave: synth down");
        for (u32 mode : {1u, 2u, 3u}) {
            int before = o;
            o = or_octave_key(o, 1, OR_KEY_OCTAVE_UP, mode, &inst);
            o = or_octave_key(o, 1, OR_KEY_OCTAVE_UP, mode, &inst);
            if (o != before) { printf("  octave moved in mode %u\n", mode); fail("octave: other mode"); }
        }
        // inst is now the drum's (mode 1 seen): a sequencer's screen does not count; after the synth, it does.
        if (or_octave_key(o, 1, OR_KEY_OCTAVE_UP, 7, &inst) != o) fail("octave: drum sequencer");
        or_octave_key(o, 3, 0, 0, &inst);                       // back on the synth (any event in mode 0)
        if (or_octave_key(o, 1, OR_KEY_OCTAVE_UP, 7, &inst) != o + 1) fail("octave: synth sequencer");
        if (or_octave_key(o, 3, OR_KEY_OCTAVE_UP, 0, &inst) != o) fail("octave: key up counted");
        if (or_octave_key(o, 2, OR_KEY_OCTAVE_UP, 0, &inst) != o) fail("octave: shift counted");
        if (or_octave_key(o, 1, 40, 0, &inst) != o) fail("octave: another key counted");
        int up = 0;
        for (int i = 0; i < 9; ++i) up = or_octave_key(up, 1, OR_KEY_OCTAVE_UP, 0, &inst);
        if (up != 4) fail("octave: range");
    }
    // The octave a slot: counted into the slot the unit is on, kept apart for each slot, and not counted while the
    // unit is on another engine's slot (else presses there would put this engine's zones an octave out on coming back).
    {
        const u32 UP = OR_KEY_OCTAVE_UP, DOWN = OR_KEY_OCTAVE_DOWN;
        OrSlots s = {};
        u32 t = 1000;
        auto frames = [&](int n) { for (int i = 0; i < n; ++i) or_slots_frame(&s, ++t); };
        or_slots_entered(&s, 0);                                  // reset: the voices handed over on slot 0
        or_slots_key(&s, 1, UP, 0);
        if (or_slots_octave(&s, 0) != 1) fail("slots: up on slot 0");
        // Slot 1 runs another engine: a note heard there begins no voice here; then octave presses are not ours.
        or_slots_heard(&s, t);
        frames(OR_SLOT_WAIT + 1);
        if (s.current != (u32)OR_SLOT_NONE) fail("slots: another engine's slot not seen");
        or_slots_key(&s, 1, UP, 0);
        or_slots_key(&s, 1, UP, 0);
        or_slots_entered(&s, 0);                                  // back on slot 0 (the base's reset)
        if (or_slots_octave(&s, 0) != 1) { printf("  slot 0 at %d after presses on another engine's slot\n", or_slots_octave(&s, 0)); fail("slots: counted on another slot"); }
        // Two slots of this engine, each its own count.
        or_slots_entered(&s, 3);
        or_slots_key(&s, 1, DOWN, 0);
        or_slots_entered(&s, 0);
        if (or_slots_octave(&s, 0) != 1 || or_slots_octave(&s, 3) != -1) fail("slots: two slots' counts");
        // A note begun here, before or after it was heard, keeps the slot; and a key of ours held (legato) too.
        or_slots_heard(&s, t);
        or_slots_voice(&s, 0, 2, OR_EV_BEGINS, t);
        frames(OR_SLOT_WAIT + 1);
        if (s.current != 0u) fail("slots: a note begun here lost the slot");
        or_slots_voice(&s, 0, 2, OR_EV_BEGINS, t);
        or_slots_heard(&s, t + 1);
        frames(OR_SLOT_WAIT + 1);
        if (s.current != 0u) fail("slots: a begin a frame before the note lost the slot");
        or_slots_heard(&s, t);                                    // legato: heard, no new begin, voice 2 still held
        frames(OR_SLOT_WAIT + 1);
        if (s.current != 0u) fail("slots: a held key's slot lost");
        or_slots_voice(&s, 0, 2, OR_EV_ENDS, t);
        // A begin on a slot says the unit is on it, as reset does.
        or_slots_voice(&s, 5, 1, OR_EV_BEGINS, t);
        if (s.current != 5u) fail("slots: a begin's slot");
        or_slots_voice(&s, 5, 1, OR_EV_ENDS, t);
        // Each slot held to -4..4; the extremes.
        for (int i = 0; i < 9; ++i) or_slots_key(&s, 1, UP, 0);
        if (or_slots_octave(&s, 5) != 4) fail("slots: top");
        for (int i = 0; i < 12; ++i) or_slots_key(&s, 1, DOWN, 0);
        if (or_slots_octave(&s, 5) != -4) fail("slots: bottom");
        // Tape mode's arrows count for no slot.
        or_slots_key(&s, 1, UP, 2);
        if (or_slots_octave(&s, 5) != -4) fail("slots: tape arrow counted");
        if (or_slots_octave(&s, 9) != 0) fail("slots: no such slot");
        // The kept text, both ways; anything else is refused.
        for (int o = -4; o <= 4; ++o) {
            char text[4];
            int back = 99;
            or_octave_text(o, text);
            if (!or_octave_parse(text, &back) || back != o) { printf("  %d kept as '%s', read %d\n", o, text, back); fail("slots: kept text"); }
        }
        int dummy = 0;
        for (const char* bad : {"", "5", "-5", "1.0", "x", "--1", "1 2", "null", "\"1\""})
            if (or_octave_parse(bad, &dummy)) { printf("  '%s' read as a count\n", bad); fail("slots: bad text read"); }
        // The zones by a slot's count: a voice on slot 0 at +1 plays the bottom F an octave up and still the FM.
        OrSlots z = {};
        or_slots_entered(&z, 0);
        or_slots_key(&z, 1, UP, 0);
        OrVoice v;
        OrBank bank = {};
        int vals[OR_VALUES] = {50, 50, 50, 50, 50, 50, 50, 50};
        int out[OR_FRAMES];
        bank.octave = or_slots_octave(&z, 0);
        for (int b = 0; b < 3; ++b) or_render(&v, &bank, 0, vals, step_of(OR_ZONE_BASE_NOTE + 12), 100 << 24, b ? 0 : OR_EV_FRESH | OR_EV_BEGINS, out);
        if (v.key != 0 || v.drum != (u32)OR_FM) { printf("  bottom F at +1 played key %d\n", v.key); fail("slots: zone at +1"); }
        bank.octave = or_slots_octave(&z, 4);                     // another slot, at 0: the same note is the skin's F
        for (int b = 0; b < 3; ++b) or_render(&v, &bank, 0, vals, step_of(OR_ZONE_BASE_NOTE + 12), 100 << 24, b ? 0 : OR_EV_FRESH | OR_EV_BEGINS, out);
        if (v.key != 12) { printf("  F at slot 4's octave 0 played key %d\n", v.key); fail("slots: zone at 0"); }
    }
    // The key pressed: a heard note that carries its key plays that key's drum at the note's octave, whatever the
    // octave counted (the unit at +1 with the count at 0: the bottom F is the FM, an octave up, not the skin).
    {
        int seen[OR_KEYS] = {};
        for (u32 k = 0; k < 64u; ++k) {
            int key = or_keyboard_key(k);
            if (key >= 0) seen[key] += 1;
        }
        for (int i = 0; i < OR_KEYS; ++i) if (seen[i] != 1) { printf("  key %d has %d numbers\n", i, seen[i]); fail("keys: the map"); }
        if (or_keyboard_key(36) >= 0 || or_keyboard_key(37) >= 0 || or_keyboard_key(38) >= 0) fail("keys: octave or shift mapped");
        if (or_keyboard_key(39) != 0 || or_keyboard_key(53) != 23 || or_keyboard_key(31) != 12) fail("keys: as the log has them");
        int o = 99;
        if (!or_key_octave(OR_ZONE_BASE_NOTE + 12, 0, &o) || o != 1) fail("keys: octave +1");
        if (!or_key_octave(OR_ZONE_BASE_NOTE + 23 - 48, 23, &o) || o != -4) fail("keys: octave -4");
        if (or_key_octave(OR_ZONE_BASE_NOTE + 5, 0, &o)) fail("keys: a note not the key's");
        if (or_key_octave(OR_ZONE_BASE_NOTE + 60, 0, &o)) fail("keys: beyond +4");
        int vals[OR_VALUES] = {50, 50, 50, 50, 50, 50, 50, 50};
        int out[OR_FRAMES];
        for (int unit = -4; unit <= 4; ++unit) {
            for (int count = -1; count <= 1; ++count) {               // the count out by an octave either way, or right
                for (int key = 0; key < OR_KEYS; ++key) {
                    OrVoice v;
                    OrBank bank = {};
                    bank.octave = unit + count;
                    int note = OR_ZONE_BASE_NOTE + key + 12 * unit;
                    or_heard(&bank, note, key);
                    for (int b = 0; b < 3; ++b) or_render(&v, &bank, 0, vals, step_of(note), 100 << 24, b ? 0 : OR_EV_FRESH | OR_EV_BEGINS, out);
                    if (v.key != key || v.pitch != or_key_semis(key) * OR_SEMI_Q12 + unit * 4096) {
                        printf("  key %d at unit octave %d, count %d: played key %d\n", key, unit, unit + count, v.key);
                        fail("keys: pressed key's zone");
                    }
                }
            }
        }
        // A note heard without a key (MIDI, a sequencer) is read with the count, as before.
        OrVoice v;
        OrBank bank = {};
        bank.octave = 1;
        or_heard(&bank, OR_ZONE_BASE_NOTE + 12 + 6);
        for (int b = 0; b < 3; ++b) or_render(&v, &bank, 0, vals, step_of(OR_ZONE_BASE_NOTE + 18), 100 << 24, b ? 0 : OR_EV_FRESH | OR_EV_BEGINS, out);
        if (v.key != 6) { printf("  an unkeyed note at count 1 played key %d\n", v.key); fail("keys: unkeyed note"); }
    }
    // Fuzz: random values, keys and velocities on all four drums. (The FM and the hat are left out of the jump check:
    // the FM's feedback at the top of `ratio` is noise on purpose, and the hat tuned up puts square edges through
    // filters at 14 kHz; both are full level up to Nyquist. UBSan still covers them for overflow.) At the drums' output levels (about half scale) a
    // jump of more than 32,000 in one frame takes content above ~36 kHz at full level: past the FM's bandwidth cap,
    // so an overflow or a wrap rather than a sound. Run it under `make sanitize` too, which stops on any signed
    // overflow or other undefined behaviour.
    for (int run = 0; run < 4000; ++run) {
        seed = seed * 1664525u + 1013904223u;
        int vals[OR_VALUES];
        for (int i = 0; i < OR_VALUES; ++i) { seed = seed * 1664525u + 1013904223u; vals[i] = (int)((seed >> 8) % 101u); }
        int drum = (int)((seed >> 20) & 3u), key = (int)((seed >> 4) % 8u), vel = 1 + (int)((seed >> 12) % 127u);
        OrVoice v; OrBank bank;
        memset(&v, 0, sizeof v); memset(&bank, 0, sizeof bank);
        bank.octave = (int)((seed >> 24) % 9u) - 4;          // any octave the keys allow: the extremes' pitches too (UBSan;
                                                             // the jump check at octave 0 only: a driven kick octaves up is a square)
        int out[OR_FRAMES], prev = 0, onset = -1;   // onset: the first sounding frame
        unsigned events = OR_EV_FRESH | OR_EV_BEGINS;
        for (int b = 0; b < 3 * OR_RATE / OR_FRAMES; ++b) {
            or_render(&v, &bank, 0, vals, step_of(note_of(drum, key) + 12 * bank.octave), vel << 24, events, out);
            events = 0;
            for (int k = 0; k < OR_FRAMES; ++k) {
                int s = out[k] >> 16;
                if (s && onset < 0) onset = b * OR_FRAMES + k;
                if (bank.octave == 0 && drum != OR_FM && drum != OR_HAT && onset >= 0 && b * OR_FRAMES + k > onset + 3 * OR_RATE / 1000 && abs(s - prev) > 32000) {
                    printf("  %s key %d vel %d jumps %d -> %d at frame %d\n", DRUM_NAMES[drum], key, vel, prev, s, b * OR_FRAMES + k);
                    fail("fuzz");
                    b = 1 << 30;
                    break;
                }
                prev = s;
            }
        }
    }
    printf(failures ? "selftest: %d failure(s)\n" : "selftest: all passed\n", failures);
    return failures ? 1 : 0;
}

static void usage() {
    fprintf(stderr,
            "usage: or_harness hits OUT.wav DRUM [name=value ...]\n"
            "       or_harness sweep OUT.wav DRUM PARAM [steps=N] [name=value ...]\n"
            "       or_harness roll OUT.wav DRUM [name=value ...]\n"
            "       or_harness kit OUT.wav [name=value ...]\n"
            "       or_harness keyboard OUT.wav [name=value ...]\n"
            "       or_harness holds OUT.wav [name=value ...]\n"
            "       or_harness all DIR [name=value ...]\n"
            "DRUM: fm kick skin hat; PARAM/names: ratio punch material decay bend body strike metal; also gap key vel velgain\n");
    exit(2);
}

int main(int argc, char** argv) {
    if (argc == 2 && !strcmp(argv[1], "selftest")) return cmd_selftest();
    if (argc < 3) usage();
    Settings s;
    memcpy(s.values, PARAM_START, sizeof s.values);
    std::string cmd = argv[1];
    if (cmd == "holds") { parse_settings(&s, argc, argv, 3); cmd_holds(argv[2], s); return 0; }
    if (cmd == "keyboard") { parse_settings(&s, argc, argv, 3); cmd_keyboard(argv[2], s); return 0; }
    if (cmd == "kit") { parse_settings(&s, argc, argv, 3); cmd_kit(argv[2], s); return 0; }
    if (cmd == "all") { parse_settings(&s, argc, argv, 3); cmd_all(argv[2], s); return 0; }
    if (argc < 4) usage();
    int drum = find_drum(argv[3]);
    if (drum < 0) { fprintf(stderr, "unknown drum: %s\n", argv[3]); return 2; }
    if (cmd == "hits") { parse_settings(&s, argc, argv, 4); cmd_hits(argv[2], drum, s); return 0; }
    if (cmd == "roll") { parse_settings(&s, argc, argv, 4); cmd_roll(argv[2], drum, s); return 0; }
    if (cmd == "sweep") {
        if (argc < 5) usage();
        int param = find_param(argv[4]);
        if (param < 0) { fprintf(stderr, "unknown param: %s\n", argv[4]); return 2; }
        int steps = 11;
        std::vector<char*> rest;
        for (int i = 5; i < argc; ++i) {
            if (!strncmp(argv[i], "steps=", 6)) steps = atoi(argv[i] + 6);
            else rest.push_back(argv[i]);
        }
        rest.insert(rest.begin(), argv, argv + 1);
        parse_settings(&s, (int)rest.size(), rest.data(), 1);
        cmd_sweep(argv[2], drum, param, steps < 1 ? 1 : steps, s);
        return 0;
    }
    usage();
}
