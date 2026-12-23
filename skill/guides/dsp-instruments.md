# DSP instruments and voice lifetime

An instrument derives from `Instrument`. The runtime gives each note to one
of its voices (stealing the oldest when all are busy, holding released
notes while the sustain pedal is down by default), and calls its voice hooks. The
script keeps each voice's sound in its own array, indexed the same way:

```cpp
#include <supple/script.h>

// A polyphonic synth: a saw per voice through a low-pass filter and an
// envelope, and an LFO for the patch's routes to move the filter with. With
// Glide above 0 it plays one note at a time, sliding.
struct Synth : Instrument {
    static constexpr Info info = {.name = "Synth", .id = "com.example.synth", .voices = 8};

    Param attack = milliseconds("Attack", 1, 2000, 5).help("How fast a note rises.");
    Param release =
        milliseconds("Release", 5, 5000, 300).help("How long a note fades once its key is up.");
    Param cutoff = frequency("Cutoff", 200, 16000, 3000)
                       .polyModulated()
                       .help("The low-pass filter's corner, which routes move for each voice.");
    Param rate = frequency("LFO Rate", 0.1, 20, 4).help("How fast the LFO swings.");
    Param voices = integer("Voices", 1, 8, 8).help("How many notes sound at once.");
    Param glide = milliseconds("Glide", 0, 1000, 0)
                      .help("The slide from note to note; above 0, one note at a time.");
    Param level = decibels("Level", -48, 0, -12).smoothed(20).help("The output level.");

    // A sine for each note, from its start: "lfo>cutoff" in the patch's
    // routes makes a wah of it, "velocity>cutoff" opens harder notes.
    Source lfo = voiceSource("LFO").help("A sine for each note, from its start.");

    struct Voice {
        Oscillator osc;
        Adsr env;
        Biquad filter;
        double phase = 0.0;  // the LFO's
        int tick = 0;        // frames until the filter follows its routes again
    };
    Array<Voice, 8> voice;

    void factoryPatches(Patches& p) {
        p.add("Wah").set(cutoff, 900).route("lfo>cutoff", 1.5).route("velocity>cutoff", 1);
    }

    void prepare() {
        for (Voice& v : voice) v.osc.setShape(Oscillator::Shape::Saw);
    }

    void update() {
        for (Voice& v : voice) v.env.set(attack, 200, 0.7, release);
        setVoiceMode(glide > 0 ? VoiceMode::Legato : VoiceMode::Poly);
        setGlide(glide);
        setVoiceLimit(voices.index());
    }

    // Voice v starts a note. retrigger is false when it glides on from the
    // note before (Legato): its envelope and LFO keep going.
    void startVoice(int v, bool retrigger) {
        if (!retrigger) return;
        voice[v].env.gate(true);
        voice[v].phase = 0.0;
        voice[v].tick = 0;
    }
    void releaseVoice(int v) { voice[v].env.gate(false); }
    void stopVoice(int v) { voice[v].env.kill(); }

    void process(Block& io) {
        for (int v = 0; v < voiceCount(); ++v) {
            if (!voicePlaying(v)) continue;
            Voice& s = voice[v];
            const double velocity = voiceVelocity(v);
            for (int i = 0; i < io.frames; ++i) {
                // Every 16 frames of the note: the LFO on, then the cutoff
                // with its routes from the sources as they are now.
                if (s.tick == 0) {
                    lfo.set(v, sin(twoPi * s.phase));
                    s.filter.lowpass(cutoff.forVoice(v), 0.707);
                    s.phase = fmod(s.phase + rate * 16 / sampleRate(), 1.0);
                }
                s.tick = (s.tick + 1) % 16;
                s.osc.setFrequency(voiceHz(v, i));
                const double tone = s.filter.process(s.osc.next());
                const double x = tone * s.env.next() * velocity * dbToGain(level.at(i));
                for (int c = 0; c < io.channels; ++c) io[c][i] += x;
            }
            if (!s.env.active()) voiceFinished(v);
        }
    }
};
```

| Hook | When |
|---|---|
| `void startVoice(int v)` | Voice `v` starts a note. Or `startVoice(int v, bool retrigger)`: `retrigger` is false in Legato mode for a note that glides on from the one sounding |
| `void releaseVoice(int v)` | Start the release at key-up, deferred under automatic sustain |
| `void stopVoice(int v)` | (optional) Silence it at once: stolen for a new note, or choked |
| `void pedalChange(int number, int value)` | (optional) Take over damper, sostenuto and soft pedal handling |

Without `pedalChange`, MIDI CC64 at 64 or above holds released notes
until pedal up. With the hook you receive each change of CC64, 66 and
67 on any channel as a number and a raw value from 0 to 127. The first
value of each is zero. CC121 returns them to zero. A key release reaches
`releaseVoice` at once, even under a pedal. Remember its position and
let the string ring or damp according to the pedal depth. For sostenuto
(CC66), catch only the keys down when the value first reaches 64.

`process()` receives `io` silent and adds every voice into it. Once a
voice's release has died away it calls `voiceFinished(v)`, which tells the
host that note is over: a voice never finished keeps its note open forever.

| Method | Gives |
|---|---|
| `voiceCount()` | Info's `.voices` (every voice there is; a limit plays fewer of them) |
| `voicePlaying(v)` | From `startVoice` until `voiceFinished` |
| `voiceKey(v)`, `voiceChannel(v)`, `voiceVelocity(v)` | The note: MIDI key, channel, velocity 0..1 |
| `voicePitch(v, i)`, `voiceHz(v, i)` | At frame `i`: semitones (key, glide and pitch bend), and Hz |
| `voiceVolume(v)`, `voicePan(v)` | The note's expressions as the host sends them: a gain 0..4 (1 until sent), 0..1 (0.5, the centre) |
| `voiceVibrato(v)`, `voiceExpression(v)`, `voiceBrightness(v)`, `voicePressure(v)` | 0..1, 0 until sent (MPE arrives as these; a tuning expression is in `voicePitch`) |
| `setVoiceMode(VoiceMode::Poly)` | Or `Mono` (the newest key held, returning to the last), `Legato` (Mono, gliding without restarting) |
| `setGlide(ms)`, `setBendRange(semitones)` | Portamento from the last note in every mode, including Poly, and the bend’s reach (2 semitones) |
| `setVoiceLimit(n)` | Poly mode plays at most `n` voices at once, 1 to `voiceCount()`: a Voices parameter. Lowering it stops the voices above it (through `stopVoice`) |

A drum machine or a kit names its keys, and hosts show the names in the piano roll:

```cpp
void noteNames(NoteNames& names) {
    names.add(kickKey.index(), "Kick");
    for (int p = 0; p < 16; ++p) names.add(first.index() + p, format("Pad %d", p + 1));
}
```

A key keeps the first name it is given. The hook runs beside the editor's, on the same terms: it
reads parameters and constant tables, may format text, and shares no other member with the audio
code. It runs again when a parameter has moved, and the host is told if a name has changed.
