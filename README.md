
# bump

A drum synth for the OP-1 Field in 4 zones: FM, kick, skin, hat. There are 5-8 variants of each, spread across the keyboard. I like this approach: it means I can button mash with keys or arpeggiator and often get fun results. Edit the models with the knobs; shift to access the bottom row; press the knob to mute. 

I really, really love it with arpeggiator. Shorter and longer gate times there are interesting. 

A key held for more than a quarter of a second changes what the drum does when you let go. A quicker tap just plays a normal trig.

If you mess with the synth amplitude envelope (T2) you can change release, and also get briefer decays. If you want very aggressive drum group muting, try mono mode for the synth setting, in shift+T2.

I really liked dbox on the OP-1 Field, but it frustrated me that I couldn't really edit the sounds live while it was being sequenced: you're only ever editing the most recently played drum, and that's obviously changing all the time. I find the UI approach in bump works well for live editing: but this was built for me!

Made for [open-field](https://github.com/LaP0573/open-field). Every sound is synthesised as you play: there are no samples. It was made with Claude (see [Made with Claude](#made-with-claude)).
![bump's page: a pair of gears for each drum](thumbs/bump.png)

| Knob | Drum | Knob | Shift + knob |
| --- | --- | --- | --- |
| blue | **FM**: two sine operators with feedback and a pitch dive | `ratio` | `bend` |
| ochre | **kick**: a swept sine with a click and drive | `punch` | `body` |
| grey | **skin**: up to eight resonant modes, struck | `material` | `stretch` |
| orange | **hat**: six square oscillators and noise through resonant filters | `tune` | `metal` |

## Playing

### The keyboard

The 24 keys are four zones, laid out by the white keys: **F G A** are the FM, **B C D** the kick, **E F G** the skin and **A B C** the hat. Each black key, and each key above the last C, belongs to the drum of the nearest white key on its left. The zones are fixed to the keys, whatever the octave.

![The keyboard's four zones: FM, kick, skin and hat, from the left](thumbs/keyboard.svg)

Every key is a different sound:

| Key | Sound | | Key | Sound |
| --- | --- | --- | --- | --- |
| F | **fm** | | F | rim |
| F# | cowbell | | F# | block |
| G | dive tom | | G | bell |
| G# | boing | | G# | oddity |
| A | chime | | A | tight hat |
| A# | blip | | A# | closed hat |
| B | **kick** | | B | **hat** |
| C | tight kick | | C | half open |
| C# | boom | | C# | open hat |
| D | thud | | D | ride |
| D# | zap | | D# | ting |
| E | **skin** | | E | crash |

The keys in bold sound exactly as the knobs are set. The other keys each move the drum's values part of the way towards one end, so turning a knob changes every key of that drum together. Velocity changes the tone as well as the level.

Each drum plays one sound at a time: a new hit on a drum cuts off the one before it within a few milliseconds, so a closed hat chokes a ringing open hat or crash. The four drums play independently of each other.

### The knobs

| Value | From 0 to 100 |
| --- | --- |
| FM `ratio` | a low growl (modulator at 0.25) up to a glassy shriek (13.7), feedback rising into noise at the top |
| FM `bend` | a short pure tone up to a four-second clang that dives three octaves |
| kick `punch` | a slow, shallow droop up to a hard 8 ms snap with a loud click |
| kick `body` | a clean 60 ms tick up to a six-second boom driven into distortion |
| skin `material` | a dead membrane, through a bar and a bell, to a ringing metal plate |
| skin `stretch` | the modes crowded into one beating tone, through the object as it is (at 50), to modes fanned out into wide chords |
| hat `tune` | two octaves down to two octaves up (neutral at 50) |
| hat `metal` | pure hiss up to a dark, ringing gong |

On the engine's page (T1), each knob detent moves its value by 6 units, so 0 to 100 takes about 17 detents. LFOs work on all eight values.

### Mutes

On the page, press a knob in and let it go without turning it to mute or unmute that knob's drum. A muted drum fades out within a few milliseconds and ignores new hits, and its column goes dark. Mutes are not saved with the sound.

### Holding a key

| Drum | While held | When let go |
| --- | --- | --- |
| kick | the boom sustains (it swells back up if it had already faded) | it decays again |
| FM | its tone and edge sustain: a drone | it decays again |
| hat | it keeps ringing | it chokes, like a hi-hat pedal |
| skin | it rings | it is damped, like a hand on the head |

This works from the keyboard and from sequencers that keep note lengths.

### Octaves

The octave keys transpose the kit, from −4 to +4: each drum stays on the same keys and plays an octave higher or lower.

The zones belong to the keys themselves. bump sees which key you press and hears the note it plays, so every key plays its own drum at whatever octave the unit is at: after switching slots with 1–8, loading a preset, or switching off and on.

Notes that don't come from the keys (MIDI, the sequencers, the arpeggiator) carry no key, so bump reads them by the octave the keyboard last played at, which it keeps for each synth slot with the slot's sound, and moves with the octave keys (in synth mode only; in tape mode they are the tape's arrows). If a sequence or MIDI ever plays an octave out, play any key once and it's right again.


## How it works

- Each voice renders 128 frames at 88.2 kHz in fixed point. Sine, exponential, logarithm and decay tables stand in for floating point, which the unit's processor doesn't have.
- The engine isn't told which key started a note, only its pitch, and a glide can slide that pitch from the voice's previous note. So the pack also listens to every note the synth is asked to play (an open-field notes ask) and takes the key from that.
- Nor is it told the octave, which is already in the note. So the pack also watches the keyboard: each key going down is paired with the note heard just after it, and the engine plays that key's drum, the octave being the note's distance from the key. Notes with no key (MIDI, sequencers) are read with the octave the keyboard last played at, kept for each synth slot in the slot's sound (an open-field keeps ask, member `bump_octave`) and moved by the octave keys.
- The skin's resonators run at half rate, eight at most; their damping comes from each mode's decay time without any division.
- The page draws its gears from precomputed per-pixel angle and radius tables, and redraws a gear only when it moves.

## Licence

MIT: see [LICENSE](LICENSE).

## Made with Claude

bump was made with [Claude](https://claude.com), Anthropic's AI model, working in Claude Code. Claude wrote the DSP, the pack, the page, the tests, the tools and this README; bengorilla designed it, played it on the unit and directed every change. The commits say so too.

## Credits

Built on [open-field](https://github.com/LaP0573/open-field) (MIT), whose base pack provides the engine slot, the page, the parameter helpers and the notes heard, and on the open-xy toolchain. The OP-1 Field line drawing in the keyboard diagram is open-field's own. The OP-1 Field is made by Teenage Engineering; this project is not affiliated with them.
