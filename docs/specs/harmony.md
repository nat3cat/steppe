# Harmony

`libs/harmony` knows keys, scales, chords and how to spell a pitch, and answers "what holds at beat *t*". The notation,
the model, the engine and the interface share it, so a note has one name everywhere. It is MIT, links
`core-base` only, and knows nothing of projects or the engine.

The tables of scales and chord qualities are in `libs/harmony/src/harmony.cpp`, and for users in the
[notation reference](../../skill/generated/notation-reference.md). Why the song has a context at all:
[ADR-0095](../decisions/0095-song-context.md); why clips follow it: [ADR-0098](../decisions/0098-clip-context.md).

It allocates, so it stays off the audio path. `follow` alone does not, and the engine builds its tables from it.

## Names

- A pitch class is a letter and an accidental. `Eb` and `D#` are different values with one sound. Names that
  people type have at most one `#` or `b`; doubles come only from spelling a chord tone.
- Octaves are scientific, `C4` = 60, and go with the letter: `B#3` sounds as `C4`.
- Melodic minor is its rising form in both directions.
- A chord has a root, a quality and perhaps a bass. Aliases print as one spelling (`min` as `m`, `sus` as `sus4`, `M7` as
  `maj7`). `chordPitches` voices it in close position from the root, a bass one octave lower.
- A file keeps a scale or quality that this build does not know. Commands refuse it, and everything here treats it as
  absent.
- Two points of one kind on one beat are the caller's error; the later one counts.

## Spelling a pitch

`spell(pitch, place)` names a pitch by the key and chord that hold where it is heard. The first rule that applies:

1. **The chord's bass**, as written: over `E/Ab` the class is `Ab`, though the third of E is `G#`.
2. **A chord tone**, by its degree: the letter is the root's letter moved by the degree, the accidental whatever gives the
   pitch. The third of E is `G#` in any key. The sharp ninth takes the third's letter, as printed music has it: `G` over
   `E7#9`.
3. **A note of the key's scale**, by the scale: each degree takes the next letter. `F` stays `F` over `F#7` in C major.
4. **Any other note, with a chord**, by its step above the root: flat second, flat third, sharp fourth (flat fifth
   over a minor chord), flat sixth, flat and major seventh.
5. **Otherwise by the key's direction**: flats if its scale has more flats, sharps if more sharps, else the default table
   `C C# D Eb E F F# G Ab A Bb B`. Without a key, the default table.

A name that would need three accidentals goes to rule 5: that is the fifth of `B#aug` and the sevenths of `Cbdim7` and
`Fbdim7`. So does one whose octave would leave −1 to 9. Every name parses back to its pitch.

Pentatonic scales take the letters of their parent, and blues adds the flat fifth. A key whose own degrees need a
double accidental is not supported (`key.unsupported`): G-sharp major is not, G-sharp major pentatonic is.

**Who does not spell by place, on purpose:** labels of controllers name a key of a device, which has no place in the
song; `midi.notes` and `midi.edit` speak in MIDI numbers; the keyboard beside the piano roll marks octaves.

## Moving by degrees

`transposeDegrees` moves a note of the scale to another degree, octaves included. A note outside first goes to the scale
note below. `snapToPitchClasses` finds the nearest of a set of classes; a tie goes down. Neither leaves 0 to 127: they
return nothing instead.

## Following

`follow(pitch, from, to, mode)` gives the pitch that a note written over one key and chord sounds over another. It
never fails: what cannot be mapped is copied, and a result out of range is moved by octaves (`folded`). Playback, bake,
export and the live launcher all use it, so a clip sounds the same laid in the song or launched. Each note is mapped on
its own.

An interval between two tonics or roots is the nearest one, −5 to +6 semitones except that a tritone goes **down**, −6.

### In key mode

| `from` and `to` | the note |
|---|---|
| a key is missing | is copied |
| same scale | moves by the interval of the tonics |
| scales with as many degrees | keeps its degree, and its distance above it if it was between two. Tonic goes to tonic, also between relative keys |
| scales of different size | moves by the interval of the tonics, and the caller warns (`scaleShape`) |

Keeping degrees can merge notes: G and G# over A harmonic minor both become B in C major. No rule keeps both the degrees
and every distinction where a gap closes.

### In chord mode

Without a chord on either side a note follows the key. Otherwise its **class** is chosen first, then its octave.

- **A chord tone goes to the tone with the same role**: root, third, fifth, seventh, ninth, eleventh, thirteenth. A
  suspended second or fourth is the third, a sixth the seventh. When the new chord has none, a ninth, eleventh or
  thirteenth goes to the root, third or fifth, and anything else to the next role below that it has.
- **A bass that is not a chord tone** goes to the new bass, or root.
- **Any other note keeps its degree above the root**, when both keys are there, have as many degrees, and contain their
  chord's root. Otherwise it moves by the interval of the roots.

The octave is the one nearest to the note moved by the interval of the roots; a tie goes down. That one reference for
all notes keeps a figure together:

- Chord tones have one voicing for a pair of chords, whatever the keys.
- Lines can still cross where their targets do, and two notes can land on one pitch. Whoever stores the notes keeps one of
  them.
- A bass a tritone away goes down, and so does every note of its class.

`libs/harmony/tests/test_harmony.cpp` has the worked cases, and holds every spelling against its pitch for all roots,
qualities and keys.
