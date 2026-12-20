# Music code

[ADR-0121](../decisions/0121-music-code.md) sets the design. The
[language guide](../../skill/guides/music-code.md) describes the execution
model and units. The [reference](../../skill/guides/music-code-reference.md)
lists signatures and limits. [Complete examples](../../skill/guides/music-code-examples.md)
include scores, input bindings and portable instruments. The
[command reference](../../skill/generated/engine/music.md) is generated from
the registry. Both the editor and MCP use that registry. The Lua standard
functions a program sees (sorted `pairs`, `print`, `tostring`, `table`,
`string`, seeded `math.random`) and the hints for missing names and options
tables are specified in [music Lua](music-lua.md). Three extensions have
their own contracts: [music buffers](music-buffers.md) (computed arrays,
ADR-0150), [music capture](music-capture.md) (`buffer.render`, one note
rendered into buffers) and [music components](music-components.md) (small
C++ processors, ADR-0152).

[Music inlets](music-inlets.md) describe the control spelling shared by
[rack voices](music-rack-instrument.md) and ordinary instruments.
[Module exports](music-module-export.md) turn a checked processor into a
rack module. An export is a declaration. Only `music.module` installs it.

## From source to a performance

`music::compile` reads a UTF-8 program and a `Context`. The context supplies
the tempo and meter map, the project harmony at a requested beat, sample rate,
start, duration, seed and control values. All timeline coordinates use quarter
beats. In the score, zero is the first beat of the complete source. The
timeline rounds the two absolute ends of each interval to frames separately.
This keeps consecutive notes aligned through tempo ramps and at off-grid
starts. Notes written to the piano roll use 960 ticks per quarter beat.

Each compilation creates a fresh restricted Lua 5.4 state. It accepts text
only, has no command dispatcher, and closes before the compiled program is
returned. Score functions build a list of events. Signal functions construct an
acyclic graph. The compiler walks each root iteratively, shares equivalent
deterministic operations within a voice and keeps independent random sources
distinct. Reusing a noise handle within an expression reuses the same samples.
The resulting immutable `Program` owns the execution plan. `score()` gives
read-only access to its events, control declarations, named instruments,
work estimates and optional MIDI sequence or automation points.

`render` runs offline in native code. Each strike gets its own oscillator,
filter, envelope and random state. Noise streams depend on the seed, strike
and random node, so adding a deterministic partial leaves them alone. The
dry path includes note gain, pan, master gain and an end taper. A separate mix
uses the per-note send amount to feed the shared echo and room. Release and
effects are bounded by the specified length. There is no normalization.
`renderEvent` uses a zero-based event index and preserves the strike's random
stream and release while omitting the shared effects. A MIDI preview uses a
reference sound. Written MIDI plays through the destination track, or
through a rack's Notes module ([music for a rack](music-rack-destination.md)).

A named voice can be compiled separately by `music::instrument`. This emits
a standalone DSP script and a map from knob names to parameter keys. Only
the voice and the controls it actually reads participate in the script's
identity. The generator quotes names and emits expressions from the graph.
No score text executes on a device thread. A short note probes for invalid
samples before export. Playing a key can change articulation, polyphony and
the random stream relative to the original performance.

The renderer and the generated script share their per-sample code. The
band-limited edge of `saw` and `square`, the ADSR, the ringing mode of
`resonate`, the state-variable and one-pole filters, `drift`, `formant`
and `harmonics` are each written once, in `libs/music/src/*.inc`. The
renderer compiles that text as C++. The generator embeds the same text,
renaming the variables of the filter and drift statements for each node.
Each kernel keeps the spacing that generator 1 has always written, so
existing scripts and their IDs are unchanged, and a test pins them. Two
differences remain by design. The renderer knows the release frame and
ramps the ADSR release in frames; the script ramps in seconds since the
release. They agree to within rounding, and before the release both run
the same function. Noise and drift draw from different random generators
in the script and on the score: a played note follows the same shapes
with different random values.

`music::voiceSource` extracts the same voice as ordinary, editable `lua/1`.
The result declares `local voice = instrument(...)` with no scheduled notes.
Use `allowInstrumentOnly` to compile it alone, or append a phrase that
calls `play(voice, ...)`. It contains only the reachable signal operations,
labels, key maps and live knobs with their current settings as defaults.
The score has already made its decisions about tempo, harmony, controls and
MIDI parts. Neither the performance nor arbitrary source fragments enter
the program. Constants and table entries can reflect the performance.
A voice reading `sample` needs its audio supplied separately. Give `renderKey`
the same seed and sample rate to compare noise and drift. Preserve signal
construction order, sharing and signed zeros to reproduce the generated DSP
exactly. The live limit of 192 weighted nodes and the usual source limit of
64 KiB both apply. Expanding many dense key maps can exceed the latter.

### Where a computation runs

| Need | Use | Runs | Live instrument |
| --- | --- | --- | --- |
| An array computed once: an impulse response, an edited spectrum, a wavetable | `buffer` in score Lua, heard with `b:play(position)` ([contract](music-buffers.md)) | Natively, once, at compilation | No. `music.instrument`, `matchInstrument` and `voiceSource` refuse a played buffer with `music.buffer` |
| A small per-sample processor with its own state inside a voice | `component [[struct Name : Processor { ... };]]` ([contract](music-components.md)) | Every sample of every strike, from verified instructions | Yes. The Script Player export prints the same instructions |
| Spectral processing on a live signal: framed blocks, correlation, peak picking | A Script Player DSP script with a prepared `Fft` member ([guide](../../skill/guides/dsp-language.md#spectral-work-fft), ADR-0151) | In the plug-in's `process()`, after `prepare(size)` | It is itself the plug-in |

A component is a strict, straight-line subset of C++: `double` fields
with literal starting values, one `double process(...)` of 1 to 4 inputs,
`const double` locals, field assignments and one `return`. It has no
conditions, loops, arrays or other methods. The text is parsed and
checked without a C++ compiler and is never pasted into a generated
script. A processor that needs conditions, loops, arrays or more methods
belongs in a DSP script (`dsp.write`), not in a score. A DSP script is
itself a checked C++ subset, wider than a component but without pointers,
`new`, `std::`, templates or recursion
([types and statements](../../skill/guides/dsp-language.md#types-and-statements)).
The component's canonical text, with comments removed and
spacing normalised, is what an instrument file, a trace and the
instrument's identity carry. Two scores whose used components have equal
canonical text and otherwise equal voices make the same instrument.
Each strike starts from the declared field values.

### Phrases and the piano roll

`phrase(text [, first_bar])` reads the [piano roll's notation](notation.md)
at 960 PPQ. The text's bar 1 begins at `bar(first_bar)`, default 1. Use the
meter at that bar and subsequent project bars. Pickup notes lead into that
downbeat and must fit before it within the item. A phrase can extend beyond
the item while editing its data. Check the actual start and end of each
strike when scheduling it. The song supplies tempo throughout.

The result is a plain ordered list of tables, one per attack in MIDI order.
Each has `beat` and `duration` in item-relative quarter beats, `key` in
MIDI semitones, `velocity` in 1–127, `channel` in 1–16, `voice` from the
notation and a one-based `line` in the Lua source. For notation, `ring`
equals `duration` and `release_velocity` is zero. `bar` (one-based) and
`beat_in_bar` (quarter beats from zero) locate the original note relative
to the item's first bar, even for a pickup. They do not change when a
program retimes a note. For both `phrase()` and `part()`, express
`beat_in_bar` as whole ticks within the bar divided by 960. Lua tables
keyed by positions such as `1/3` then work across bars and meter changes.
For a pitched token located in a unique literal, also give its first
byte as `column`, from 1. Use the call site for unlocated text. As
with `line`, a program can change `column`. Both are hints.
The `lua-source` scanner skips comments and handles long delimiters, Lua
newlines and the optional initial newline. The same tokens identify the
library's section boundary and supply the editor's syntax colours.
A notation error gives `music.phrase` with the first diagnosis at the
top level and the original notation codes in details. Expansion limits
give `music.limit`. Use separate programs for raw MIDI lanes and events.

`note(notes [, settings])` and `play(signal, notes [, settings])` schedule
one such entry or a dense list by value. A hand-built entry needs `beat`,
`key` and `duration`. Default velocity is 96 and channel is 1. The optional
`at` shifts every beat by a signed amount, `transpose` adds semitones.
`voice` selects one named notation part. Refuse a name that matches no
notes. `step` respaces selected notes in list order from `at` (default 0)
and sets their duration. The `duration` option overrides both written and
step durations. Both values must be positive, at most 4096 quarter beats.
An explicit `velocity` overrides the written touch for all selected notes
(1–127 on MIDI, 0–1 on audio).
`note` accepts a channel override, rounds velocities and requires whole
resulting pitches. Audio allows fractional keys. Its options include
`gain`, `pan`, `send`, `offset`, `turn` and `word` as for a single strike. Performance
velocity is the written velocity divided by 127. It drives both the signal
named `velocity` and a multiplier on gain, as on the live keyboard.
Single positional `play` calls retain independent gain and velocity.

Visit at most 65,536 entries across scheduling calls, including voices
skipped by name. Limit empty-list calls to 256 since an emptied Lua table
can still contain many allocated slots.

### MIDI expression

[ADR-0127](../decisions/0127-controller-lanes.md) covers the controller
ownership rules. Write controllers with at least one `note()`. Times
are source beats, rounded to 960 PPQ, at or after tick zero and strictly
before the end of the sequence. The channel defaults to 1.

- `pedal(beat, duration [, {channel, depth}])` writes CC64 at depth
  64–127 (default 127) and then zero. A lift at the score's end moves
  left to the final playable tick. Both ticks must fit and be distinct.
  Spans can touch, in which case lift precedes press even if the
  calls were reversed. Refuse overlapping spans or a mixture of spans
  and explicit CC64 messages on one channel.
- `cc(name_or_number, beat, value [, settings])` writes a value in 0–127.
  `cc(name_or_number, points [, settings])` accepts a dense list of
  `{beat, value [, shape]}` in chronological order. Use controller
  numbers 0–127 or the names from [notation B.8](notation.md#b8-lanes-controllers-bend-pressure).
  `step` is the default. `lin`, `slow` and `fast` lead **into** their point.
  The common interpolator visits each interior 60-tick step and skips
  repeated intermediate values.
- `midi_control(entry_or_list [, settings])` accepts one or more
  `part_controls()` entries. Omitted channels default to 1. `number`
  is required on `cc` and `poly` and otherwise absent or zero.
  `settings` for this function and `cc` can specify a shift `at`
  in quarter beats and a replacement `channel` in 1–16.

The same canonical MIDI order applies as in the piano roll. Changes to
one controller at one tick retain their order, with identical neighbours
coalesced. Different numbers can be reordered at a tick. Use separate
ticks where order matters. With one channel and tick, refuse a parameter
selection followed by data entry, a registered parameter selection
followed by a non-registered one, or Reset All Controllers followed by
a lower-numbered control. Sorting would reverse the instruction. A
canonical `part_controls()` copy already has the stored order.
A program can schedule at most 4096 control messages,
including lifts and ramp points, before coalescing. Also bound the sum of
ramp spans in 60-tick steps to 262144. Invalid points, fields and
conflicts between spans fail at the call.

The reference voice follows sustain with the same rules as `part()`.
The event's `length` remains its finger duration. An extended gate
adds `ring` in quarter beats, includes that time in `end_frame`,
active-event queries and the reference render cost. A reference
preview reports `reference_controllers:["sustain"]`. Use `mix:true`
to hear the track's actual controller response.

Played from a rack's Plugin module with `per_voice`, a generated
instrument hears continuous pitch (CLAP tuning), pressure and per-voice
cables into its knobs from the patch: see
[music-rack-voices.md](music-rack-voices.md).

For MIDI, `music.check`, `music.preview` and `music.write` give the
total `midi_controls` and a `midi_lanes` list. Each lane gives its
`id`, `events` and `owner` (`code`, `played` or `cleared`). With
`edits:"keep"`, `code_changed` and `player_changed` compare each
candidate with the preceding program's lane. `code_events` and
`played_events` count the two versions even if one is empty. Without a
comparison both flags are false and the played count is zero. Include
a lane the new program drops in the comparison even if it now has
zero events. Return all lane IDs even for a dense poly-pressure
performance, so any lane can be returned to the score. `outline:true` on a check adds `midi_outline`, the first
1024 resulting controls in the form returned by `part_controls()`,
plus their lane id in `lane`. `music::controllerLane` and
`music::controlKindName` give the same identifiers to C++ callers.

### Keys, time and stereo placement

`by_key(table [, fallback])` freezes a table of finite numbers indexed
by MIDI key or pitch name. Choose the nearest MIDI key before fine tuning
or bend. Two spellings for the same key are an error. With a fallback,
all 128 keys exist. Without one, the voice is limited to the intersection
of all its maps. An empty intersection fails compilation. A strike on
a missing key gives `music.key`. Use `play` for a restricted voice.
`emit` assumes MIDI key 69 for a full keyboard. `music.check` lists
restricted voices in `instrument_keys`, with ascending integer keys.
`music.instrument` returns `mapped_keys` for a restricted voice.

`oneshot(seconds)` holds at unity and fades out over the last 2 ms.
Its length can be a fixed number or a direct `by_key` map. Every value
must be 0.002 to 30 seconds. A short tap still gets its full one-shot.
With several such envelopes, render the graph until the latest of
the key release plus its ADSR tail and the individual one-shot ends.
The score boundary takes precedence. The compiler counts that entire
interval in the work estimate. A held note can outlast a one-shot.

The optional arguments to `play` and `emit` accept either positional
values or one table with any of `gain`, `pan`, `velocity`, `send`,
`offset`, `turn` and `word`. The last three are available only by name. A number in `0..86400`
sets the `offset` signal for the strike, in seconds, with a default of
zero. A nonzero value requires a voice that reads it. Both `outline` and
`active` include the offset. A live voice reads zero. Copying nonzero
offsets into MIDI would lose the choice of slice and fails with
`music.offset`. The corresponding table for `note` accepts `velocity`
and `channel`. Unknown fields and mixtures of the two forms fail.

A `turn` table gives signed additions in the units of up to eight
different knobs. Match exact `knob` names connected to that voice.
Reject a score `control`, unused or unknown knob, or a non-finite or
non-numeric amount with `music.turn`. Apply the same additions to all
strikes of a list call. For each strike keep the sum of the knob value
and addition, clamped to the knob range, through the entire release.
Ignore a floating-point rounding error of up to four machine epsilons
relative to the largest operand or endpoint when reporting a clamp.
Overlapping strikes stay independent. Graph identity, keyboard settings
and portable voice source do not depend on the scheduled turns. With `copy_notes:true`, copy each sounding strike's nonzero turns
onto its piano-roll note. Use the generated instrument's parameter key,
the knob name and both limits. Limit the signed amount to one full
range in either direction. Preserve any travel past the knob's current
stop within that range, so turning the knob back can reveal it.
Unisons with different turns remain distinct. See
[playback](engine.md#note-turns-adr-0133).

**Instrument words (ADR-0139).** An optional `words` setting on
`instrument` maps up to 32 names to turn tables. Each entry is copied and
checked against that voice at declaration, including unused entries.
A turn error names the instrument and word. For a unique bare key in
an inline `words` table point to that field when possible. For a table
assembled separately use the line of `instrument`. An
empty turn table means the plain key. The same spelling can mean different
things to different instruments. A word is case-sensitive and occupies
1–32 UTF-8 bytes. Use ASCII letters or non-ASCII characters, with digits,
`_` and `-` also allowed after the first character.

In `phrase` only, put one `(word)` at the end of a note or chord token,
after modifiers, as in `E5:q.>(ah)`. Only the first note of a tie can
carry it. A rest cannot. Distinct words distinguish otherwise identical
unisons in declaration order. The returned entry has a mutable `word`
and a one-based byte `word_column` for diagnostics when marked. Resolve
the word on the selected voice when scheduling. A `word` setting on
a list supplies a default for unmarked entries. Check that name even if
every entry overrides it. A direct `play` or
`emit` accepts `word` too. An unknown word gives `music.word`. Reject
a selected word in `note()` with the same code. Its turns and any extra
`turn` must name disjoint knobs, up to eight in total (`music.turn`).
The piano roll receives the additions and keeps them when the performer
later redefines the word. To use a player's words on existing MIDI
notes, see [Turns on notes](session-model.md#turns-on-notes) and
[ADR-0141](../decisions/0141-words-in-the-roll.md). An explicit
`midi.words`, word trial on `midi.preview` or named `midi.edit` operation
reads the installed voice
in the same sandbox, checks the exact script and ID and verifies the
knobs against the chosen player's parameters. This needs neither the
patch nor the audio file. A sampler gets a silent frame for this check.
An altered definition or missing independent source gives
`music.instrument`. Reading `midi.notes` never runs the voice program.
For the sound of the resulting notes through the actual player, including
its recording, internal routes and the other layers on the track, use
[`midi.preview`](session-model.md#turns-on-notes). This is a private
render of a piano-roll selection, independent of the score audition.

`music.check` returns `instrument_words` for voices with words, keyed
by instrument then word. Each value has the same knob entries as an
event's `turn` below. A named attack carries its `word` in `outline`,
`active` and `solo`. With `key`, `music.preview` and `music.trace`
take an optional `word` and return that name and its `turn`.

With `event` instead of `key`, both commands can try a word on the actual
audio strike. Resolve this request after scheduling. Keep the original
voice, timing, gain, touch, pan, offset, noise seed and separate turns.
First remove the old word's turns, then apply the trial word under the
same overlap and eight-knob rules. An explicitly empty `word` plays the
strike without a word. Omitting it plays the score as written. The
`solo` response describes what you hear, including in a tap or bypass
comparison. This never edits the recipe. An unknown nonempty word or
a voice without the requested vocabulary gives `music.word`. A clash
with a separate turn gives `music.turn`. The empty word is valid even
on an instrument with no vocabulary.

**Checking a change ([ADR-0140](../decisions/0140-trying-a-word.md)).**
A known pitched phrase attack includes `column` in its event description.
With both `event` and `word`, `music.preview` also returns `word_edit`
unless using `tap`, `without` or `swap`. On success it contains a `patch`
array for this exact source and `events`, the ascending one-based numbers
of every affected attack. The one replacement keeps the original pitch,
duration and modifiers. It changes, appends or removes only the final
word. Use the whole token of the attack, including the entire chord or
the start of a tie. Copies can affect more than the first 1,024 events.

Recompile at most once with the same context and fresh limits after
releasing the audition's Lua state. Check all events against the trial,
including explicit turns and note order, and compare the instruments,
signal paths, effects and mix. Other changes are allowed only on strikes
of the same token and instrument that would play exactly as if tried
with this word too. Source columns after the token on its line must move
by its exact change in byte length. Keep every other location fixed.
If that cannot be shown, return only `word_edit.reason`
and keep the audition. Examples include generated notes, a default that
would surface after removal, a unison that would collapse and a word that
also changes the rhythm. Cancellation still stops the entire operation.
This checks only the current performance. Use a fresh audition after
changing the text, seed, controls, input, part or musical context.

The extracted voice keeps the dictionary, ordered by word then knob name.
A nonempty dictionary contributes a SHA-256 digest to the generated
script so two vocabularies cannot share one installed source file.

When there are turns, return `turns.events` and `turns.clamped`,
counting events with at least one turn and the subset with at least one
clamped value. Include a `turn` object keyed by name on affected events
in `outline`, `active` and `solo`. Each entry gives `base`, requested
`amount`, effective `value` and `clamped`. A traced knob has the same
entry in its own `turn` field.

`stereo(left, right)` joins two mono expressions. `channels(sound)`
returns the two components, repeating a mono signal on both sides.
Arithmetic, oscillators, sample positions, filters and signal functions
operate channel by channel. A mono operand shared on the two sides has
one state. `pan(sound, position)` applies constant-power gains
`sqrt(1-position)` and `sqrt(1+position)` to the two channels. The
position can be a mono signal and is clamped to −1 through 1. An event's
own pan applies a second balance after the instrument. Only placement
inside the instrument travels to Script Player.

An [inlet](music-inlets.md) declares a named signal control for a rack cable.
`inlet("Light", 0, 1, .45)` and `knob("Light", .45, 0, 1)` yield the same
voice, parameter and initial sound. Extracting the voice uses the knob spelling.

`instrument(name, signal [, settings])` sets how the voice responds to
the keyboard. `gain` ranges from 0 to 1 and defaults to 0.25. `voices`
is an integer from 1 to 64. A voice that reads `velocity` also accepts
`dynamics` and `articulation`. With `"both"` (default), strike velocity
multiplies gain and supplies the signal's velocity. With `"level"` it
only multiplies gain, leaving signal velocity at `articulation` (0 to 1,
default 1). With `"articulation"` it drives the signal at fixed gain.
These values travel with the extracted voice. Scheduled notes retain
their own gain and velocity. `music.check` returns `instrument_keyboard`
by name. Key previews, key traces and `music.instrument` return `keyboard`.

A voice reading the `pressure` signal sets `pressure:true` in its
keyboard description ([ADR-0148](../decisions/0148-finger-pressure.md)).
Scheduled audio strikes read zero. A dry test key can set a constant
`pressure` from 0 to 1, default 0, including the release. For these
voices the key result includes the number at top level. Refuse a
positive pressure for an instrument without the input. It is independent
of velocity, dynamics, turns and words. The generated instrument reads
`voicePressure(v)` at the start of each processing slice, including on
expression changes. The pressure follows the voice through export and
editing. MIDI polyphonic key pressure (`kind="poly"`) reaches all voices
already sounding on that port, channel and key. Controllers precede
note-ons at the same time. Channel pressure (`kind="pressure"`) remains
the separate `aftertouch` modulation source.

`renderKey` sounds a named voice in isolation. `music.preview` accepts
`key` (0 to 127) and optional `instrument`, `word`, `velocity` (0 to 1, default
1) and `hold` (0.01 to 8 seconds, default 0.35). The name is optional
when there is only one voice. This path works without events and without
Script Player. It uses the starting patch's key response and at least
2 ms of release. It
ignores the phrase, master, shared effects and item end. It has its own
frame and work limits. The response includes the chosen name and strike
settings, duration and peak. The audition has no score playhead. A key
cannot be combined with an event, mix or automation lane.

Before generating a script with a key map, probe the onset of each
playable key. The script reads constant tables once per processing block.
An unmapped key is silent. The host allocates a voice first, so a strike
can still steal a ringing note at maximum polyphony. Restricted keyboards
default to 16 voices, others to eight. Copies raise this for overlapping
notes as needed, up to 64. The live script limits each voice to ±4 on
each output to contain extreme signals while allowing peaks above unity.
The offline score reports peaks without limiting them.

### Keeping a moving rate continuous

`travel(rate)` integrates a number, mono signal or stereo pair from
note-on. A mono operand gives a mono result. For each channel, begin
with a double sum of zero. At frame `i` output `sum / sample_rate`,
then add `rate[i]` to the sum. This order makes `travel(1)` equal to
`t` and gives a pitch in Hz the phase of an unwrapped oscillator in
cycles. The first frame is zero at every strike, including a stolen
voice's new strike. Continue through release. Keep the position at
zero speed and retrace at negative speeds. Never wrap at one cycle
or at the end of a recording. The usual non-finite signal error applies.

One channel costs one ordinary node. Identical expressions may share a
sum within a strike. The score renderer and the keyboard script both
keep the sum across blocks. The portable program keeps `travel`.
The signal path shows the distance and its `rate` input. This is a
control stage. A sample reader or sinusoid driven by it can be audible.
See [ADR-0134](../decisions/0134-travel.md).

[`delay(signal, seconds [, feedback [, maxSeconds]])`](music-delay.md)
reads a fractional tap in a fresh per-note line. It returns the wet signal
only. The processor form takes the literal maximum before feedback.

`wrap(x)` returns the position within a unit cycle. It takes one
finite number, mono signal or stereo pair, like `abs`. Each channel
computes `x - floor(x)` in double precision. An integer maps to zero,
`-.25` to `.75`. If the subtraction rounds to one, use the largest
double below one to stay inside the interval. One ordinary node per
channel, no memory between frames. The player, portable voice and
signal path preserve the operation. There is no smoothing or limit on
the rate. The author supplies any crossfade at the loop boundary.
See [ADR-0143](../decisions/0143-wrap.md).

### A ringing body

`resonate(excitation, hz, ring_seconds [, strike])` returns one ringing
mode. All operands accept numbers, mono signals or stereo pairs. Broadcast
mono inputs as for arithmetic. A note starts with fresh state. Read
`strike` once at the first frame, defaulting to zero. Frequency, ring and
excitation can change at each frame. The note's existing gate, release,
one-shot and item edge determine the end of the sound.

Let `F` be the sample rate. Use double precision with the following rule
on each side. `z` has real and imaginary components.

```text
f = clamp(hz, 10, 0.49 * F) / F
g = clamp((0.49 - f) / 0.04, 0, 1)
r = exp(-ln(1000) / (clamp(ring_seconds, 0.005, 60) * F))
first frame    z = -i * strike * g
later frames   z = r * exp(i * 2π * f) * z
every frame    z = z + 2 * (1 - r) * g * excitation
output         real(z)
```

Snap components smaller than 1e-30 in absolute value to zero. New energy
fades out near Nyquist. Energy already in the mode keeps rotating. At
fixed settings below the fade, a strike gives a sine falling by 60 dB
over the specified seconds. A steady on-pitch sine with many cycles per
decay approaches its original amplitude. A single mode is bounded by the
larger of the strike magnitude and twice the peak drive. The bound holds
through changes of pitch and damping. Sums can exceed it.

Use the same recurrence in Script Player and on the score. Preserve the
fourth operand through stereo splitting, common expression sharing and
independent source extraction. [ADR-0131](../decisions/0131-ringing-modes.md)
describes the choice of one mode and two ways to excite it.

### A moving band of harmonics

`formant(hz, centre, width)` makes a pitched sound. All three operands
are in Hz and can be signals, including stereo pairs. For a sample rate
`F`, clamp the fundamental `f` to 10 Hz through `F/2`, the centre `c` to
at least zero and the width `w` to 1 Hz through `8*f`. Each note starts
with zero phase `p` in cycles.

```text
h = positive integers with |h*f - c| <= 4*w and h*f < 0.49*F
gain(h) = exp(-((h*f - c)/w)^2) * clamp((0.49*F - h*f) / (0.04*F), 0, 1)
output = sum(gain(h) * sin(2*pi*h*p))
p = (p + f/F) modulo 1
```

The phase advances even when no harmonic sounds. Equal pitches stay
in phase as the bands move independently. Each harmonic at the centre
has unit amplitude below the high-frequency taper. A broad band can
peak well above unity. The taper suppresses high partials before
Nyquist. Fast modulation can still introduce sidebands.

The renderer and Script Player share the same bounded calculation.
At most 65 consecutive harmonics fit in the band. Recurrences for the
sine and Gaussian weight avoid a sine and exponential for every partial.
The cost is 16 nodes per mono band. The graph stores it as one operation.

### Playing the harmonics of a cycle

[ADR-0146](../decisions/0146-play-a-cycle.md). `harmonics(hz, weights)`
takes a number, mono signal or stereo pair for frequency. Use a dense
list of 1 to 64 weights. Entry `h` supplies the coefficients of harmonic
`h`, starting at 1. A finite number stands for a sine coefficient.
A pair `{s, c}` supplies both sine and cosine coefficients. Neither
signals nor extra fields are accepted in the list or pairs. Copy the
values on the call. Equal sets can share an oscillator on the same
pitch. Keep up to 32 distinct sets per program.

On each side start at phase `p = 0` in turns for each note. For a
sample rate `F`, set `step = clamp(hz / F, -0.5, 0.5)`. Sum the terms

```text
(s[h] * sin(2π h p) + c[h] * cos(2π h p)) * clamp((0.49 - h * abs(step)) / 0.04, 0, 1)
```

then add `step` to `p` and keep the fractional part. Phase carries
through zero and reverse motion. Zero holds the current value.
There is no normalization. Pitch modulation or multiplication by
another signal can still produce frequencies above Nyquist.

`cycle(start, duration [, count, channel])` measures one period from
the bound recording. Start and duration are seconds rounded separately
to the nearest input frame, half up. Require a nonnegative start, a
positive duration up to one second and at least three frames entirely
within the excerpt. Channel has the same meaning as for `sample`.
For `N` frames, let `x[j]` be the chosen channel at offset `j` from
the first frame. The result is a dense list of pairs, in order from
`h=1` through `min(count, floor((N-1)/2))`. Count defaults to 32 and
must be an integer in 1 to 64.

```text
s[h] = (2/N) ∑ x[j] sin(2π h j/N)     j = 0 … N−1
c[h] = (2/N) ∑ x[j] cos(2π h j/N)
```

Omit DC and the unpaired bin at Nyquist. Use no window taper. Share
the 512-call window budget with `partials` and `pitches`. Bound the
sum of frames times returned pairs to 8 million across all `cycle`
calls. The score retains its input under the ordinary recording
rules. The extracted instrument retains the coefficients. Only a
voice that also calls `sample` needs the separate recording.

## Bounds and errors

| Resource | Bound per program |
| --- | --- |
| UTF-8 source | 1 to 65,536 bytes, no NUL |
| Lua | 8 MiB, strings of at most 4096 bytes, 2 million VM instructions including native work in [standard functions](music-lua.md#budgets) |
| Table scans | 4,194,304 total allocated slots visited by the bindings, including holes and deleted entries |
| Controls and named instruments | 64 controls, 32 instruments, names of 1 to 64 UTF-8 bytes |
| Signal graph | 32,768 constructed nodes in addition to built-in inputs, 1,024 per lowered voice, 131,072 across [distinct voice constructions](music-graph-reuse.md) |
| Playable voice | 192 weighted nodes and up to 64 simultaneous voices |
| Key maps | 32 calls, each covering at most 128 keys |
| Notation | 256 phrase calls sharing one [phrase budget](notation.md#part-c--compile-and-decompile) |
| Events | 16,384 |
| Duration and rate | Above 0 through 4096 beats at 8,000 through 384,000 Hz |
| Audio render | 1 to 12 million frames and at most 800 million node samples |
| Buffers | 128 MiB live (`kBufferBytes`), 600 million work units (`kBufferWork`), 64 played buffers (`kBufferPlays`); see [budgets](music-buffers.md#budgets) |
| Components | 4096 bytes of text, 1–4 inputs, 16 fields, 128 instructions, 32 levels of nesting; see [limits](music-components.md#limits) |

The string limit counts the bytes a script can see (`#s`), not Lua's own
bookkeeping. The allocator refuses to create any string object larger than
the vendored Lua 5.4 `sizelstring(4096)`: its `TString` header, measured
from this build's layout in `libs/music/src/lua_string.cpp`, plus 4096
bytes and the terminating NUL. Every string Lua creates is checked once,
including literals in the source, each concatenation result (`a..b..c`
builds one fresh string) and number conversions, so a 4096-byte literal,
including the canonical text of a 4096-byte component written by
`voiceSource`, compiles, and no string can grow past 4096 bytes one
instruction at a time. Exceeding it fails with `music.memory`, "a Lua
string would exceed 4096 bytes", and the hint "split long phrases by
section and keep each string at most 4096 bytes". Every string also counts
against the 8 MiB budget, whose exhaustion reports "music code exceeded
its 8 MiB Lua memory budget".

The cost of an event is its rendered frame count including release multiplied
by the weighted count of nodes in its lowered graph. `instrument_nodes`
and `voice_costs[].nodes` report the same weights after sharing common
expressions. Count each `formant` as 16, `harmonics` with `n` entries as
`2 + ceil(n/2)` and all other nodes as one. The construction and graph size limits count actual nodes. Inspection can report an
over-budget score. An isolated event must fit on its own. MIDI generation
does not depend on the cost of rendering the reference sound.

The table gives the Interactive profile. The next section lists the others.

### Execution profiles

`music::Context::profile` picks one row of limits (`music::budgetFor`,
constants in `<supple/music/music.h>`). A profile decides only whether a
score is accepted. It never changes a sample: the same source, context and
seed render bit for bit the same audio under every profile that accepts it.

| Limit | Interactive (default) | Background | Extended |
| --- | --- | --- | --- |
| Lua instructions | 2 million | 200 million | 200 million |
| Lua heap | 8 MiB | 256 MiB | 256 MiB |
| Render work (node samples) | 800 million | 16 billion | 64 billion |
| Buffer work units | 600 million | 12 billion | 12 billion |
| Live buffer memory | 128 MiB | 512 MiB | 512 MiB |
| Item length | 12,000,000 frames | 12,000,000 frames | 300 s, at most 57,600,000 frames |
| Whole-score render memory | not checked | 1280 MiB | 1280 MiB |
| Parallel note scratch | output size, at least 64 MiB | that, at most 256 MiB | that, at most 256 MiB |

Interactive is every limit as it was before profiles existed. It is the only
profile for synchronous calls, stage and word edits, `music.trace`,
`music.instrument`, `music.automate`, voice files, installed instruments and
live voices. A check's `renderable` and `render_budget` keep describing what
an interactive write can render.

A `music.write` job can also take `profile`. The take records it, and a later
write or `music.revise` of that take regenerates under it. A larger-profile
check reports `profile_renderable` for such a write. See
[music-profiles](music-profiles.md) (ADR-0154).

Background and Extended apply only to a `music.check`, `music.preview` or
`music.write` that sets `job: true` and `profile`, or to a write or revision of
a take saved under one. Without `job` the call fails with
`music.profile`, as do lane checks, lane previews and `mix` previews. A larger-profile
check also evaluates the score within Interactive limits to report
`renderable` accurately for an audio write. Its result echoes `profile`
(`background` or `extended`), and when `renderable` is false it adds
`refusal` (`code`, `message`, `hint`, and `line` when known): the error an
interactive write would return. That is the Interactive evaluation's own
error (`music.limit` for Lua, heap or buffer limits, `music.length` past
12,000,000 frames), or, for a score Interactive evaluates but cannot render,
`music.length` for its frames, `music.limit` naming the busiest voice and its
line for render work over 800 million node samples, or `music.empty` for a
score with no notes. An interactive check's reply has neither field; its own
errors and `node_samples` say why. Extended gives 300 s at 48 kHz (14,400,000 frames)
and at 192 kHz (57,600,000 frames); above 192 kHz the frame cap binds first,
150 s at 384 kHz. Its time cap is checked against the project rate when the
score is compiled (`music.length`, naming the 300 s cap).

These stay the same in every profile: input recordings and installed or
bundled samples (1 to 12,000,000 frames, `kMaxFrames`), a single buffer
(16,777,216 values), `buffer.render` (12,000,000 frames), a single-event
preview or key strike (`event`, `key`, `tap`, `without`: 12,000,000 frames and
800 million node samples), the live voice limits, the 4096-beat length, the
source size and the counts in the table above.

Whole-score render memory is the stereo float output, a separate stereo send
bus when echo or room reads one, the echo ring and, when the parallel renderer
may run, its note scratch. `music::renderMemory` returns this estimate; the
worst Extended score (57,600,000 frames with sends, an 8 s echo at 384 kHz and
full scratch) fits the 1280 MiB cap. Played buffers kept by the program are
counted against live buffer memory during evaluation, not again here.

Background and Extended work shares one process-wide pool of 2560 MiB
(`kProfilePoolBytes`). Each evaluation reserves 768 MiB for the Lua heap and
live buffers. When compilation finishes, the pool releases all but the bytes
of buffers retained for playback. Each such buffer holds its share until the
last copy drops it. A whole-score render also reserves its estimate until it
returns the audio. An audio write under these profiles keeps that share,
sized for the WAV encoding, until the take is published or the revision
commits ([music-profiles](music-profiles.md#publication-memory)). A request
that does not fit fails immediately with
`music.busy` (path `/profile`). Up to three evaluations can run concurrently
when nothing else holds a reservation. Interactive work never touches this
pool. The pool tracks reservations, independent of free system memory.

### Rendering threads

A whole-score render (`music::render`) with more than one event and at least
24 million node samples renders notes in parallel. Each helper claims the next
note in event order and renders it alone from its onset into private scratch,
holding exactly the floats the single-thread path would add. The calling
thread adds each note to the output, and to the send bus when there is one, in
event order, then applies echo, room and the end taper on one thread, so the
result is bit for bit the single-thread render whatever the thread count. It
also reports the first failure in event order and polls cancellation while
waiting.

Helpers are one per 12 million node samples of work, at most 8, at most the
number of events, and limited process-wide to the available cores minus two
across every concurrent render. With fewer than two free the render runs on one
thread. Rendered notes waiting for their turn hold at most the scratch bound
from the profile table. If one note exceeds it, the score renders serially.

Callers may pass a cancellation predicate. The VM hook checks it every
thousand instructions. Rendering checks it between blocks, and a long
score's notes may render on helper threads with the predicate polled only
on the calling thread ([music-parallel.md](music-parallel.md)). Errors use
`supple::Result` with a path, hint and source location when available.
The saved performance is authoritative across builds. Regenerating on a
different platform can give small differences in floating point results.

## Commands and ownership

`music.list` finds the scores in a song. `music.examples` returns `examples` for audio and MIDI and `gestures` for
mixer envelopes. `music.get` reads the active take or an `automation_item`
and compares the current material with its recorded output hash.
These are queries. `music.detach` is an undoable edit that removes the recipe
and keeps the performance. Details of the saved fields are in the
[session model](session-model.md#take-music-recipes-schema-225).

The actions below accept new source and a time span, or an item whose active
take carries a recipe. With an item, the full saved period and its origin
supply the span. The current tempo, meter and harmony at that origin drive
the new performance. Saved control values apply while the source is unchanged.
An explicit override wins. With `recall:true` the caller supplies the complete
set of overrides and incompatible names or values are ignored. This lets a
draft temporarily remove a control without forgetting its setting.
On write, an override in this set remains adjusted even if the new
default happens to agree with it. Without `recall:true`, explicitly
setting a control to its current default returns it to following the code.

| Action | Result |
| --- | --- |
| `music.check` | Timing, controls, instrument sizes, the 32 most expensive voice groups and the render budget. `outline:true` includes the first 1024 events in program order. `at` traces a beat in the visible item through its source mapping and returns a count and up to 64 active events. For audio and MIDI, `source_beat` locates the written phrase. The beat is −1 outside the source. For an existing audio take, follow the audible take's trim, warp, rate and loop through the actual media length, then use the recorded tempo map to recover that beat. Report `source_frame` and active events for the corresponding beat in the newly checked program. A change to harmony or code can change which events it contains. Both event IDs and source lines start at 1. |
| `music.trace` | Measure one dry event or key by source operation. See [Inside one note](#inside-one-note). |
| `music.preview` | Score alone, one dry `event`, an instrument `key` or the proposed change in the arrangement. By default a synchronous call returns an inline audio descriptor for MCP and a 48 kHz MP3 in `renders/auditions`. `preview:false` selects project-rate float WAV. `play:true` uses a prepared in-memory audition on the running device, optionally in a loop. A subsequent audition or Stop supersedes a pending one. |
| `music.write` | New item on a channel, new channel with an item, new active take on an existing item, or MIDI for a rack's Notes module (`rack`, see [music for a rack](music-rack-destination.md)). Each write is one undo step. Earlier takes, including hand edits, remain available. |
| `music.automate` | Draw a new item over an `env` or regenerate an `automation_item`. The lane and the points are described below. |
| `music.instrument` | Checked DSP source, a portable instrument file, a library installation, a new channel running Script Player, a plugin module in a rack ([rack instruments](music-rack-instrument.md)) or a revision of a track or rack instrument. `copy_notes:true` on a new channel copies just the notes of the named voice to independent MIDI. |
| `music.collect` | Check and gather the original generated instruments used by a project. |
| `music.bring` | Verify and install the instruments for all branches without changing the project. |

For a background action use `job:true` and follow its ID with `job.get`.
The worker compiles, renders and prepares the result against a snapshot.
A posted completion publishes on the model thread after open transactions
close. A background preview returns a file path or starts playback. Inline
audio is for synchronous file previews. The editor owns transient jobs for
checks and listens. Writes and installations use public jobs.

### Arguments

The six actions above take flat JSON members. Each action's schema lists
only the members that apply to it, built from shared groups: code
(`source`, `library`, `patch`, `input`, `part`, placement, `seed`,
`controls`, `job` and their guards), voice (`fx`, `voice_file`, not for
`music.automate`), MIDI edits (`edits`, `code_lanes`, `expect_midi_hash`
for check, preview and write), `item`, lanes (`env`, `automation_item`,
`cover` for check, preview and automate), tracks (`track`, `new_track`
for preview and write) and a strike (`event`, `key`, `instrument`, `word`,
`velocity`, `pressure`, `hold` for preview and trace). The schema's
description states that action's choices, and `describe` prints it
beside the argument rows. A member of another score action is refused
with a hint naming the actions that take it.

Before anything is read from the project, the arguments become one
validated request with each choice held as one value:

- code: `source` or `library` (with `library_hash`), or none to keep an
  item's or drawing's saved program. `patch` revises whichever applies.
- voice: `fx` (with `fx_hash`) or `voice_file` (with `voice_hash`).
  Explicit `source` replaces the voice's code and keeps its recording. A
  voice never combines with `library` or a lane.
- destination: `item`, `track`, `new_track`, `env` or `automation_item`.
  An item or drawing owns its start and length. Write needs one of the
  first three, or `rack` (with or without `new_track`); preview accepts
  `track` and `new_track` only with `mix`.
- strike: `event` or `key` with its touch. `word` goes with either.
- listening, preview only: at most one of `tap`, `without` and `swap`,
  each inside one dry strike.

Any other combination is refused before the project is read, with a
`music.*` code and the path of the member at fault. Explicit code on an
existing item, voice or drawing is a revision, not a second source.

### Finding scores in a song

`music.list` reads the arrangement, including every active generated
take and every generated automation item. It never runs a program or
opens a media file. A launcher clip, a track instrument and an inactive
take have no row. The optional filters combine.

- `track` selects that track's items and drawings on its own envelopes.
  A send or group envelope is addressed to the route or group directly.
- `kind` selects `audio`, `midi` or `automation`.
- `part` selects recipes that saved a copy of that MIDI item.
- `input` selects recipes that sampled the given audio item. Both
  origin filters still work if the item has since been removed.

The response gives `total`, `first` and `scores`, in order of visible
start beat then model id. `first` starts at 1. `limit` defaults to 32
and accepts 1–128. Pass `next`, when present, as the next `first`.
Each query reads a fresh view of the project.

Each row carries the fields of `music.get` except `recipe`, plus
`seed`, a `controls` object mapping every name to its written value,
the names of `adjusted` controls (different from the default or retained
at it), and any `input` range.
Track rows include `track_name`. A drawing gives its `target` id and
`param`, and a track target also gives `track`. For a part that can
still be captured, the row adds `part.current_hash` to the summary.
Compare that with the saved `part.hash` before asking for a refresh.

`source_hash` is the SHA-256 of the exact source bytes. A program with
a reusable prefix also gives `functions_hash`, the same digest over
the bytes returned by the library's functions-only selection. The
standalone `-- @example` line belongs to neither the prefix nor its
hash. Matching text helps find related instruments. Each performance
can still have its own settings, material and musical context. Use
`recipe_hash` as the guard when editing.

### Revising several scores together

`music.revise` applies one change to 1–32 explicitly chosen scores.
Pass `scores` in the order in which to review them. Every entry names
one `item` or `automation_item` and supplies `expect_hash` from its
`recipe_hash`. A MIDI item also needs `expect_midi_hash` from
`midi_hash`. Duplicate destinations and an empty change are errors.

Choose one or more of the following changes.

- `patch` makes the same literal replacements in every program, with
  the matching rules below. Each adjusted control must still fit.
  Changing the default of an adjusted control keeps its written value.
  Say the bridge is set to .8. When a patch takes the default from .4
  to .8, its recipe stores `retained:true` on that control. When a second
  patch takes the default to .6, the bridge stays at .8.
- `controls` sets the given values on every selected score. These
  values take precedence over recalled settings and new defaults.
- `refresh_part:true` rereads each score's saved MIDI item. Supply
  `expect_part_hash` from `part.current_hash` on **each** entry for
  this operation only. A missing part, a stale hash or selecting a
  source and a score that would read it in the same change is a row
  error. Finish edits to a performance before refreshing its answers.
  Without refresh a group may include both the MIDI score and its
  answers. Each answer keeps its saved copy. Its reported status is
  relative to the proposed source on a successful check and to the
  new active take after the write.

- `refresh_input:true` selects the current recording interval from
  each score's original audio item. Supply `expect_input_hash` from
  `input.current_hash` on **each** entry for this operation only.
  It can be combined with `refresh_part`. An unknown or unavailable
  origin, a stale interval or refreshing from a lead also being
  revised blocks the group. A score can sample its own earlier take.
  To feed the result back in, use `music.write` with `input` set to
  the same item explicitly. If the group changes both a lead and an
  answer without refreshing, the answer keeps its samples. Its
  `input.status` is `pending` during the check, with no `current_hash`.
  The check cannot predict the hash of an unrendered WAV. The write
  reports the status against the new lead.

Every score retains its output kind. MIDI always uses `edits:"keep"`,
including the usual lane and conflict rules. An unavailable original,
an ambiguous carry or an edited automation drawing blocks the change.
Use the individual score commands to resolve exceptions.

`dry_run` defaults to true. A check resolves the destinations in one
view of the project and compiles each eligible score. Read `ready` and
the returned `scores` in request order. Successful rows show `kind`,
the complete `before` and `after` control maps and the proposed audio
`frames` and `node_samples`, MIDI `notes` or automation `points`.
Rows can also show the recording, the part and the MIDI edit summary. A rejected row
carries `error`, with a path under the zero-based `/scores/N`, and any
`controls_dropped`. The top-level audio counters sum the checked audio.
An edit can stage at most 32,000,000 stereo frames in all. Each score
remains subject to its own limits. A check creates no takes, drawings
or audio files. It cannot predict a render or disk error.

Send the same request with `dry_run:false` to write. The command checks
again and stops at the first error. It renders before starting the
project transaction, checks the destinations and inputs again, and
publishes the new takes and drawings as one undo step. Every chosen
take gets a new version even if its audio is identical. `written` is
zero for a check and the row count for a successful write. A write
also returns the resulting project `version`. A client offering to
undo this edit should verify that it is still the head on the same
project and branch. Written rows include the new `recipe_hash`, take id where applicable and MIDI
hash for MIDI takes. `pending_answers` on a successful write counts active
scores and drawings still reading an earlier recording or performance of a
revised item. Count a reader once, even if both its inputs changed. Ignore
self-sampling. Use `music.list` with `input` or `part` to see those readers.
There is no automatic second update.

Use `job:true` for a cancellable background check or write. As with
a single write, publication runs on the model thread. Cancellation
before publication leaves the song alone. A failed transaction rolls
back the model and removes only the media files it created. Undo, redo
and branch replay use the recorded take and drawing edits in that one
step. They never run the score. Later changes remain independent.

### Revising part of the source

The six score actions and `music.revise` accept `patch`, an array of 1–32 replacements.
Each `old` string must be nonempty and match exactly once, including
whitespace. A `line` can limit where the match starts, and a `column`
with that line pins the first byte. Lines and byte columns start at 1.
Either CR or LF ends a line and the two together count once. A match
may span lines. Empty `new` deletes the match.

All addresses use one original version. Sort the matched intervals,
reject overlaps and apply them together. This lets two notes trade
pitches or one edit insert a line above another. Any failed search,
overlap or invalid result stops the call without a project change.
Report the first two locations of an ambiguous match. For
`music.check`, set `include_source:true` to return the resulting
`source`. Diagnostics belong to this complete result.

Patch the active recipe, the chosen library program or a supplied
`source`, following the usual source selection rules. When patching
a take or drawing, recall only adjusted settings that still fit
the new declarations. A successful patch lists each saved setting it
could no longer apply in `controls_dropped`, with `name` and `value`.
Omit the list when empty. Explicit controls take precedence. The
`recall:true` rule for a draft still applies. A write stores the
resulting text. Replay has no patch to resolve.

For a saved recipe `music.get`, check, trace and preview return
`recipe_hash`, the SHA-256 of the recipe's compact JSON including
the output hash. Supply it as `expect_hash` with the same item or
drawing to guard a subsequent action. This compares the original
recipe before applying any changes. Moving the item or changing
project tempo does not change the recipe. Library revisions have
their own `library_hash`.

### Keeping piano-roll edits

See [ADR-0125](../decisions/0125-keeping-a-performance.md). On a generated
MIDI item, `music.get` returns the current `midi_hash`, whether it differs
from the program's `output_hash` (`modified`), and whether a verifiable
original is available (`can_keep_edits`). Guard a revision with both
`expect_hash` for the recipe and `expect_midi_hash` for the performance.
A mismatch gives `music.stale`. On a background write, a changed MIDI
source invalidates the result even if the active take ID stayed the same.

On `music.check`, `music.preview` and `music.write` choose `edits:"keep"`
to carry the changes into the new performance. The default `"leave"` plays
the new program alone. Either choice writes a separate take. Keeping
requires an existing generated MIDI take, compatible sources at 960 PPQ
and new MIDI output. Otherwise it fails with `music.edits`. Lua cannot
read the comparison sequences.

1. Compare complete canonical notes from the saved original and the
   current performance, including note-off velocity. Changing any field
   counts as removing one note and adding another.
2. Match original notes to the new program before considering additions.
   Protect identical notes first. Next match the same key, channel and
   onset, then allow up to 120 ticks of movement. Each candidate must be
   unique in both directions and have no rival within twice the distance
   moved. If the order of the remaining attacks on a key differs, require
   an isolated match within 240 ticks on both sides. A moved deletion
   with an unclaimed rival within 240 ticks in either direction is a
   conflict. Check this neighbourhood across the played seam on loops.
3. Omit the new counterpart of each removed note. Keep the player's
   additions at their own times. A new, still unclaimed strike that
   matches an addition by the same rules and overlaps it is absorbed.
   The player's complete note wins.
4. For a removal without a match, refuse if an unclaimed new attack
   overlaps on that channel or lies within 240 ticks on that key and
   channel, including across a loop seam. Otherwise the removal is satisfied. A later revision can
   bring that note back. Also refuse a new same-key overlap with a
   played addition, including a moved or extended gate entering the
   player's note. Existing overlaps may stay.
5. Retain the played sequence's period and system-exclusive events.
   For each controller lane take the new program's entire lane if the
   player left it alone. Otherwise keep every played point at its
   original time, including an empty lane if the player cleared it.
   An optional nonempty `code_lanes` list restores specific lanes to
   the program while keeping all the other edits. Unknown or duplicate
   identifiers and using the list without `keep` give `music.edits`.
   Refuse a new code note or control outside the played period with
   `music.edits.conflict`. The session stays untouched.

Lane IDs group messages by channel and function. For channel 1 the
damper is `ch1:cc64`. Controllers 1–31 share an ID with their fine
controls 33–63. Two groups take precedence over that pairing.
`ch1:program` includes bank selection (0, 32) and program changes.
`ch1:parameters` includes 6, 38 and 96–101. The remaining kinds use
`ch1:bend`, `ch1:pressure` and, for poly pressure on key 60, `ch1:poly60`.

The program can still schedule up to 16,384 events. The edited sequence
and result may hold up to 32,768 notes, 65,536 controls and 16,384
system-exclusive messages totalling at most 4 MiB. The 4096-beat bound
also applies to the played period and note ends.

The `edits` result gives counts `removed`, `added`, `absorbed`,
`code_notes`, `controls` and `sysex`, the played `period` in quarter
beats and `unchanged` comparing the result to what plays now. The
recipe's `length` still bounds the program. Trace and wrap the cursor
using the played period. In an outline, active list or solo, a played
addition has `by_hand:true` and `line:0`. A MIDI event's `note_index`
is its zero-based position in the resulting `midi.notes` list. Identical
duplicates share the same index. The one-based `event` follows scheduling
order for a plain score and the final note order for `edits:"keep"`.
The reference sound plays the resulting notes and damper. Use `mix:true`
for the track, all controllers and item playback settings. A fully crossed-out phrase may be silent.

The new take records the pure program hash and, where needed, its
original sequence as [a MIDI base](session-model.md#take-music-recipes-schema-225).
The internal edit checks the previous performance's `basis_hash` and
any distinct `played_hash` before attaching it. Branch replay reads
the stored result and never evaluates the score or merges notes again.

### Inside one note

`music.trace` takes the same program, material and score context as a dry
preview. Supply exactly one one-based `event` or a test `key` with optional
`instrument`, `word`, `hold`, `pressure` and `velocity`. A MIDI event would trace the reference
voice, so it is refused. The event keeps its original phase, random
streams, unison index, offset, duration and release. A test key starts at
zero with live patch defaults. Both omit room and echo. No project change,
preview file or inline audio is produced by tracing. See
[ADR-0124](../decisions/0124-inside-a-note.md).

- The result identifies the `solo` event or test key. `peak` at the top level
  measures the complete dry note after the event gain, pan, master and end
  taper. `frames`, `seconds` and `sample_rate` describe its extent.
- `stages` run in construction order. Show sound sources, filters, envelopes,
  playable controls, sum inputs and output by default. `detail:true` includes
  the arithmetic between them. Use one-based `first` (default 1), `limit`
  (1–64, default 16), `total` and `next` for paging.
- Each row has an opaque `id`, `op`, `label`, source `line`, number of
  `uses`, `output` and `stereo` flags, and input IDs with names and values.
  The ID covers the source and wiring, so changing a knob can preserve
  it. Reuse only with the same strike and draft. An incompatible address
  returns `music.trace.stale`. Two separately written operations keep
  distinct IDs even when the optimized evaluator shares their results.
- With `connections:true` a row also has its one-based `step` in the
  complete path. Read another step with `detail:true`, `first` set to
  that step and the same strike. A step is a position for reading,
  never an address for editing or auditioning. Read the new `id` after
  a source change.
- In this view each input's `source` gives the upstream `step`, `op`,
  `label`, `line` and `knobs` in declaration order. The names cover
  knobs wired to this input, however far upstream. A knob behind a
  closed gate can be silent. A Lua `control` evaluated while constructing
  a voice leaves a number in the graph and has no wire. When there is
  a distinct `right` reading, follow `right_source` as well. The two
  can share a step and still depend on different knobs.
- `feeds` lists each downstream use, including uses outside this page,
  with its `id`, `step`, `op`, `label`, `line` and `input` name. Feeding
  two inlets on one operation counts twice. One stereo connection to
  one inlet counts once. `side` identifies a receiving channel fed by a
  separate step. On either end `channel` names a single channel taken
  from a stereo source. Both fields take `left` or `right`.
- Stage levels `peak`, `rms` and `mean` measure the raw signal before
  event scaling and taper. They include both channels. Request `seconds`
  from note-on for a reading at the first sample at or after that time,
  clamped at the last sample. Read `cursor` for the actual time. `value`
  is the left or mono sample, `right` the second sample when present.
  Input units follow the receiving operation. A resonator reports
  `excitation`, `frequency` in Hz, `ring` in seconds and the optional
  `strike`. The strike input has `at_start:true` and reports the value
  used at note-on even if the cursor has moved.
- `lines` maps the source line numbers on the current page to exact
  lines without line endings. Include each once, up to a total of 8192
  bytes. If a line does not fit, skip it and set `lines_omitted:true`.
- `bins` (0–128) requests up to one interval per sample. Entries are
  `[minimum, maximum, first]` triples on a shared axis. Extrema include
  both channels and the first value uses the left channel. Keep only
  these summaries and per-block working storage during measurement.
  Large pages can reach hundreds of KiB with 128 bins. Omit bins for
  text clients that only need the levels and cursor values.
- With bins, `window_seconds` limits their time span. Zero or omitted
  keeps the full strike. Round a positive duration up to at least one
  sample and at most the note's length. Centre the window at the cursor
  (the later middle sample for an even width) and slide the whole window
  inside the note at either edge. Return `window` with zero-based
  `first_frame` and `frames` when a positive span is requested. For
  frame offset `i` in that window the zero-based bin index is
  `floor(i * bins_returned / window.frames)`. Measure from note-on as
  usual. Stage levels, listening flags and addresses are unchanged.
- `sound` marks a path from a sound generator through audio inputs to
  the output. `listen` also requires measured movement above a threshold
  based on 20 Hz, finite levels and peak no higher than 1e6. A periodic
  oscillator below 20 Hz throughout the note cannot qualify on the
  strength of sharp edges alone. An envelope,
  cutoff or sample address is read as data. The per-strike frame and work
  budgets apply to construction sites before common expressions are shared.

Use `music.preview` with the same strike and one of these choices.

- `tap` takes the ID of a stage with `listen:true`. Monitor the raw
  output through this note's level, pan and end taper. Remove per-channel
  mean above 12% of RMS only if it persists into the final quarter of
  the strike (same sign and over 35% of the whole mean's magnitude).
  Apply a 2 ms entrance ramp on each corrected channel. Limit
  the peak to the dry note's peak clamped to 0.03125–0.5. Refuse a
  control-only or silent tap with `music.trace.control`.
- `without` takes the ID of a filter, driven resonator or `tanh`
  with `bypass:true`, or a
  `mute` address on one audio input to a sum or difference. Return the
  whole changed note, with a peak ceiling of 0.95. Keep every other use
  of a muted input, and process both sides of a stereo operation together.

These two monitors never raise the level. `listen_gain_db` and `dc_removed`
describe any treatment. The flags are absent on ordinary previews.

#### Try a different oscillator or filter

When a stage lists `alternatives`, send `swap:{stage,op}` to `music.preview`
with its ID and one of those operations. All three comparisons (`tap`,
`without`, `swap`) are dry, mutually exclusive and temporary. A swap
plays the full dry strike from the proposed code at its actual level.
The trial can include a temporary word. The returned edit changes only
the instrument.

- `sine`, `triangle`, `saw` and `square` share a frequency input. Two-input
  `lowpass` and `highpass` share a signal and cutoff. With an explicit Q,
  they can also exchange places with `bandpass`. A bandpass with implicit
  Q has no alternative. Both channels of a stereo call change together.
- `stage_edit.patch` is a single replacement in the exact text traced
  (after any incoming patch). `stage_edit.events` counts every scheduled
  note that depends on that call, including unnamed voices and notes
  beyond the outline limit. `stage_edit.instruments` names all dependent
  instruments, even unplayed ones. A test key itself adds no event.
- Steppe tries up to four direct calls with that name on the indicated
  line. It recompiles in the same context and checks every operation
  before sharing common expressions, all notes and the performance
  settings. If it cannot establish the single change, it refuses with
  `music.stage`. A loop that constructs multiple oscillators from one
  call needs an explicit code edit. See [ADR-0145](../decisions/0145-changing-a-stage.md).

#### Change the levels of individual harmonics

For each `harmonics` stage, `music.trace` returns `harmonics` in order
from the fundamental. Each entry gives `sine`, `cosine` and `level`.
Level is their Euclidean length before the high-frequency rolloff on
this key. An unrepresentable length is null. Reading these values also
works on tables that the score calculates. `weight_list` indicates that
the source line has a candidate literal list of this size. More than one
call can share a line. Only a successful trial establishes an edit.

To try new levels, use `swap:{stage,op:"harmonics",levels:[{harmonic,level}]}`.
Give one or more distinct existing harmonic numbers, starting at 1.
Levels are absolute linear amplitudes from 0 to 1000000. The trial
preserves each phase. Raising a silent harmonic starts a positive sine.
Omitted harmonics keep both weights. Repeating the existing levels,
repeating a number or giving levels for another operation fails with
`music.harmonics`.

The same dry preview, scope check and `stage_edit` apply. Only a list of
numbers or pairs written directly as the second argument can be edited.
The patch can span several lines. It keeps the text between weights,
including comments. A formula, variable, or loop that changes several
oscillators is refused with `music.stage`. The player can open the
exported instrument to edit its fixed weights independently of the score.
See [ADR-0147](../decisions/0147-draw-harmonics.md).

#### Read a component

A stage that runs a [component](music-components.md) has `op` set to
`component` and the `line` of the Lua call. Its `inputs` are named after
the `process()` parameters in order. Only these rows carry `component`:

```json
{"name": "OnePole", "inputs": ["in", "hz"], "states": 1,
 "instructions": 0, "cost": 0, "source": "struct OnePole : Processor {\n..."}
```

`name` is the struct name. `states` counts fields, `instructions` the
verified instructions and `cost` the stage's work; the zeros above stand
for positive integers. `source` is the canonical
text: comments are removed, so private notes in the program never leave
through a trace. A sounding component stage can be heard with `tap` like
any other stage. It offers no `alternatives` and no `bypass`. The editor's
reader is described in the [GUI spec](gui.md).

### In-mix preview

[ADR-0123](../decisions/0123-gesture-audition.md) covers the private
render. With `mix:true`, supply the same `track`, `new_track` or `item`
as for a write. A target lane implies a mix preview. A dry `event` cannot
be combined with a mix. The span is the visible item (including trims and
loops), or the new score interval. MIDI uses the channel's instrument.
A bare MIDI channel can be silent. The returned `reference_voice` is
false for every mix preview.

Generate a prospective take or gesture, apply it to an unpublished edit
transaction and render the resulting snapshot with a private plug-in pool.
Supply audio to the offline cache under the hash of its float WAV. The
source and its variants count against the ordinary memory budget. The render
includes routing, mute, solo, automation, track effects and master processing.
The snapshot uses stored plug-in state. It cannot capture live, unsaved
changes inside an opaque editor. The result includes render warnings if any.
Limit the audition to 12 million frames, conservatively allowing for the
slowest project playrate. An in-memory audition rechecks the project version
before it starts. A file preview is a render of the requested snapshot.
Neither mode edits project media, history or transport.

During a device preview, `audition.get` reports `score_beat` in the
original program. The display uses the audition’s timing, even if the
session changes. In the mix this includes start offsets, stretch markers,
item loops and the master playrate. Interpolate the song clock between
offline block boundaries for display. The audio itself uses the full
playrate curve. A dry event starts at its own score beat.

### Drawing mixer automation

The host binds one active, nonempty mixer envelope in read or trim mode.
Supported targets are channel, buss, master, VCA and route volume in dB
(−150 to +12) and available mixer pan, dual pan and width positions in
percent (−100 to +100). Locked tracks and frozen parameters cannot be written. A fader after a
frozen print remains available.
The Lua state receives `target_min`, `target_max`, `target_unit` and
`base(beat)`. Base returns the underlying envelope at that relative beat,
ignoring automation items. The lane's timebase places each point. The
segment uses the same shape and elapsed sample time as mixer playback.

`curve(beat, value [, shape [, tension]])` emits one native point, with
the shape leading to the next point. Beats increase strictly from zero
through `beats` inclusive. Shapes are `linear` (default), `square`,
`slow`, `fast_start`, `fast_end` and `bezier`. Only the last takes
nonzero tension, in −1 to +1. Limit a drawing to 1024 points. Refuse
values outside the lane's range, including after item scaling. A drawing
cannot also schedule audio or MIDI.

- `music.check` returns the points, their source lines and underlying
  values, the lane domain and any `blocked` reason. `outline:true` includes
  `lane.profile` at 257 evenly spaced positions over one source period.
  `at` reports the source beat, raw and scaled values and the underlying
  value at the requested visible beat.
- `music.automate` requires `cover:true` for a new drawing across a
  changing envelope, even when there are no interior knots. Preview is
  allowed before consent. No two items may overlap on admission. Removing
  the block exposes the original points again.
- Regeneration replaces the stored source points and recipe. Keep name,
  placement, span, looping, baseline and amplitude. Reject pooled items
  and changed points or source length. A hand edit leaves the program
  readable with `modified:true`. Detach removes the program alone.
- `music.automate` and `music.get` on an automation item return
  `recipe_hash`, the SHA-256 of the compact recipe JSON with a `sha256:`
  prefix. A caller may pass it as `expect_hash` when regenerating. Even
  different sources with the same output points are distinct revisions.
  A mismatch returns `music.stale` before compilation.
- A job checks the envelope and existing item again at publication. The
  internal `music.automation.commit` carries the native points and recipe.
  Replay verifies their hash, range, ownership and the current span's
  admission rules. A differing underlying ramp triggers a conflict. Never
  evaluate Lua, load the material or run a plug-in to replay a drawing.

### Publication and replay

Before adding a take, verify the same project, branch, folders, tempo and
song context, sample rate, destination and source take. Reject a changed
span or loop setting. A fader move or another part finishing on the same
branch does not invalidate a render. Keep a loop's original period. For a
trimmed audio source, translate the saved offset and marker positions from
seconds through the original tempo map to the new one. Preserve the item's
own placement and the item side of its stretch markers. Refuse a source
origin before beat zero.

A new score take gets independent copies of the active take's effects,
take and effect envelopes, automation items and modulation routes, as
for an ordinary take copy. In-mix preview uses the same operation in
private. Before copying a running take's effects, capture any readable
opaque plug-in state on the model thread. The new copy receives those
settings, even if the editor hasn't signalled a change yet. This includes
settings retained for a take that has yet to reload. If the effect
refuses to save its state, return `fx.state` and leave the take alone.
The same rule applies to a preview in the mix. Replay uses the recorded
state blobs. A new audio take can still use an earlier audio
take's timing.
Switching between audio and MIDI with take processing requires a new
item. A plug-in or envelope added, removed or reordered during a job
cannot redirect later edits. The commit records the object order and
plug-in identities and checks them again on branch replay. Compatible
settings follow the take. Earlier recorded edits without this field
keep the old behaviour and leave processing on the previous take.

Publish a complete stereo float WAV under a digest-derived name without
overwriting an existing file. MIDI travels in the edit itself. The internal
`music.commit` verifies the rendered material again. It never runs a score,
including during branch replay. An independently moved item receives the new
take on its current channel. An edit that detached the old recipe does not
prevent the new take from being applied. Concurrent edits to the same active
take use the ordinary merge conflict rules.

Installation is separate from the project edit. The library refuses to
overwrite an edited script. An installed script remains when adding its
track fails or the user undoes it. The channel, instrument and any copied
notes undo together. A copied phrase uses its overlap to raise the chosen
voice limit when necessary. The returned `keyboard` includes these changes.

Choose keyboard dynamics from the sounding events of this voice only.
If only articulation varies, give the keys fixed gain. If gain and
articulation both vary and are proportional, keep the original strike
velocities and use `both`. The output gain at full velocity, including
`master`, must fit in 0 to 1. This preserves a phrase's dynamics even
when its strongest strike was below full velocity. Otherwise scale the
velocities to the phrase's peak gain and hold articulation at its highest
value. Report compromises in dynamics, pan, fine tuning and polyphony.
Warn when quantising soft strikes to velocities 1–127 changes the
requested velocity by a factor above 10^(1/20) in either direction.
If canonicalisation merges identical notes, report the strike and
resulting note counts. The original take keeps the full mix.

## Portable instrument files

[ADR-0128](../decisions/0128-portable-instruments.md) defines the boundary.
`music.instrument` with `target:"file"` requires an absolute `path` ending
in `.instrument` (ASCII case insensitive). Choose `instrument` whenever several voices are present.
The file is created once, outside the project and its undo history. No
local script is installed. The result gives `path`, `bytes` and
`voice_hash`, a `sha256:` digest of the complete file. Use `job:true`
to move compilation, validation and encoding off the dispatcher.

The UTF-8 JSON document uses the canonical writer. It contains `schema`
(`supple.instrument/1.0`), `language` (`lua/1`), `instrument`, `source`
(the isolated program described above) and `seed`. `music.check` lists
voices reading a recording in `instrument_material`, omitted when empty.
Only those voices carry `material`, an object with `hash` (SHA-256 of
the WAV bytes), `frames`, `sample_rate`, `channels` and `wav_base64`.
Encode the complete bound interval in playback order as mono or stereo
float32 WAV. Require the canonical WAV header, dimensions and digest to
agree and every sample to be finite. The file must fit in 64 MiB including
base64. The recording limits of 12 million frames and 600 seconds both
apply. No external paths are accepted.

Read an absolute `voice_file` on `music.check`, `music.preview`,
`music.trace`, `music.write` or `music.instrument`. Combine with
`voice_hash` to refuse changed bytes with `music.stale`. Read one complete
revision for the operation. Reject a library name or an automation target
alongside it. Run the program in an isolated four-beat context at 48 kHz.
Require exactly one named voice, no scheduled events, extra controls or
report, and a recording exactly when the voice needs one. Re-extract the
voice before use. A difference in Lua formatting is acceptable if the
regenerated script is identical. A used component travels as its
canonical text in a quoted Lua string. Unused components, Lua comments
and notes in the component are not written.

`include_source:true` on a check returns this independent program. A
`patch` operates on the program. Explicit `source` replaces it. New
items and the file's own program use its seed unless overridden. When
supplying `source` for an existing item, retain the item's seed and the
usual saved values for unchanged code. The embedded recording replaces
the saved one when present. Explicit `input` takes precedence, including
`"none"`. A MIDI part is an independent choice.

An in-mix preview leases any embedded recording for the private render.
A write publishes it as ordinary digest-addressed project media in the
same edit as the take. Reuse a matching file. The internal commit can
carry the input media description for replay. Neither the recipe nor
project history needs the exchange file or any of the donor's objects.

### Open the voice on a track

Use `fx` in place of `voice_file` on the same five commands. This reads
a generated instance, including any controls the player turned after
installation. The isolated program includes these values as knob and
keyboard defaults. Voices with noise or drift keep the seed embedded in
their live script. Other voices use 1. The caller can supply a new seed.
The program can be auditioned, inspected, extended with a phrase, written
into a take or exported to a new instrument file. Reading the voice leaves
its track untouched.

Capture the current semantic patch on the model thread, using the running
instance where available. For each parameter with active automation, take
the stored base value regardless of the transport position. Report that
choice in `warnings`. A running plug-in can retain the last automated
level after a lane is disabled, removed or undone. Keep using the
project's value for that control until a new manual gesture on it or
replacement of the instance. A patch with internal modulation routes is refused.
Save a full plug-in preset to preserve them. Metadata such as the patch's
author and notes stays private. An untouched synth may use the defaults in its
installed voice with no patch in the project. Return `fx_hash`, a
`sha256:` digest of plug-in identity and captured patch. Passing an old
hash gives `music.stale`. Check the instance again before a project
edit, device audition, library installation or file creation, including
on background completion. Track gain, effects, routing, MIDI, envelopes
and modulation assignments are outside the voice.

If a knob is called Output gain, Voices, Key dynamics or Articulation,
qualify the matching built-in label with “(keyboard)” and a number if
needed. The musician's knob keeps its name. Patch keys stay distinct.

New track and library installations write the separate `voice.lua`
beside the generated script, with exclusive creation. Its header is
`-- supple.music-voice/1.0 seed=N` and one LF. The version identifies the
DSP generator. The remaining Lua fits in 64 KiB. A shared definition
may differ in spelling if it reproduces the same script. Installation
reports `editable` after the rebuild check. If the independent code
exceeds the source limit or cannot be saved, retain a playable
installation and warn. The source
belongs to the script. Instances with different settings or recordings
can share it. The script and source must still agree when the voice is
read. Rebuild the plug-in in isolation and require identical DSP and ID
before applying the captured parameters by semantic key.

The plug-in ID and script name are a digest of the exact generated script,
and `Instrument::generator` names the DSP generator version that wrote it
(ADR-0153). Generator 1 scripts have no version line; later versions put
`// Music voice generator N` after the include. Every check of an existing
script (rebuild, word lookup, an existing `voice.lua`, collection) uses
`matchInstrument` or `regenerateInstrument`, which regenerate with the
installed script's own version and still compare byte for byte. A version
that is unknown, newer or retired fails with `music.generator`; the text
is never trusted. New installations always use the current generator.
`Instrument::fingerprint` (`music-voice-1:` and 64 hex digits) names the
voice itself: its graph in evaluation order, knobs, keyboard, keys, words
and any baked seed. It survives extraction and is independent of the
generator, but never replaces the exact match.

For a sampler accept only the matching hash-named WAV in the local
script's folder. Require ordinary files and verify the digest, float
format, dimensions, duration and samples as on file import. An alias for
the same directory is acceptable. Refuse a relinked or missing sample.
The single-voice cache can reuse the decoded sound when the FX hash,
two sources, recording path, file size and modification time still agree.
A successful sampler export reports `includes_recording:true`. Reinstall from the score or a portable file
to recover a missing source. Project playback is independent of the
presence of `voice.lua`. See [ADR-0129](../decisions/0129-instrument-revisions.md).

A sampler installed in the local library returns `sample_input`.
Reading the instance with `music.check` returns the same string as
`input.selector`. A score can use that value as `input` without an
`fx` or `fx_hash`. This borrows just the recording. The selector is
`sample:<script digest>:<WAV digest>`, with 32 and 64 lowercase hex
digits. Look up that script directory and hash-named WAV under the
local script library. Reject links, missing files and mismatched content.
Neither the FX nor its original source item needs to remain in the song.
A written take has its own project copy, just as for an instrument file.
A drawing requires project media, so use the take's saved input there.

### Revise the instrument on its track

`music.instrument` with `target:"fx"` requires `fx` and `fx_hash`
from a recent `music.check`. The effect must be an editable generated
instrument on the main chain of an unfrozen track, or a rack plugin
module's whose home is not frozen; there cables into its parameters are
connections too and the result names `rack` and `module` in place of
`track` ([rack instruments](music-rack-instrument.md)). An item or
`copy_notes:true` is invalid. A patch changes the independent source
with the player's current knob and keyboard settings. A full `source`
supplies its own defaults. An explicit `input` replaces the recording.

Check the revised voice against the original, then check again against
the current session at publication. Each parameter used by an envelope,
modulation route, MIDI learn binding or matching piano-roll turn must
keep its key, display name and range, even with the connection disabled.
Check the track's takes and clips, including alternatives, except for
takes with their own music instrument. Check both directions of a
branch merge when a producer adds a turn while another revises the voice. The four built-in keyboard
controls have reserved keys. Their display labels can gain or lose a
qualifier when a user knob shares the name. For an incompatible change
return `music.connected` naming the connection and parameter. Warn about a
reduced keyboard. A missing sidecar or an unreadable or uneditable
replacement stops the edit.

Return `fx`, `track`, `plugin`, `previous_fx_hash`, `fx_hash`
and `changed`. The flag `standalone` identifies a draft the editor can
recover as an independent voice. A score with extra comments, helpers
or a test phrase stays in the draft. Keeping the same script and settings makes no history
step. Otherwise record `music.instrument.commit`, a single edit of the
plug-in reference and patch. Leave the chain, effects, MIDI, label, wet
level, bypass, pins and external assignments alone. Preserve private
preset metadata locally. Held voices may be cut. Undo restores the
previous sound. Both library installations remain available.

Branch replay checks the stored sound fingerprint and connections against
the current head. It can keep independent mixer changes. A concurrent
change to the sound, or a new connection to an incompatible key, conflicts.
This applies whichever branch revised the voice. Replaying the connection
compares its original parameter with the new instrument's description.
The recorded edit never installs code, loads a patch into a plug-in or
evaluates Lua. See [ADR-0130](../decisions/0130-revise-a-playing-voice.md).

## Taking a project to another studio

[ADR-0136](../decisions/0136-collect-instruments.md) and
[ADR-0137](../decisions/0137-recordings-in-another-studio.md) cover a saved
project with live, generated Script Player instruments. These two
actions default to `dry_run:true`. Use `job:true` for both checks and
writes when recordings or several instruments are involved.

- `music.collect` inspects every effect on each branch head. That includes
  takes, clips, muted parts and frozen channels. It excludes instruments
  found only in earlier history. It does not save the project or change
  a version.
- `music.bring` covers the same branch heads. Opening the project,
  switching branches and undoing edits never run either action.
  A player disabled by `plugin.override` is blocked with `plugin.disabled`
  on the receiving side. Check and install the available subset with
  `only`, or enable the player and check again. The override is checked
  again before writing. A disabled player can still be collected.
- Check `unsaved`. The working song can have changes since its last
  save. An autosave recovery counts as unsaved until the next manual save.
  Both operations report `scope:"branch_heads"` and `operation`
  (`collect` or `bring`). They report `other_plugins` across the song
  with plug-in ID (`plugin`), format, name and `disabled`. A populated
  catalogue also gives `listed` and fills `missing_plugins` with the
  IDs it could not resolve. With `catalogue_empty:true` availability
  is unknown. This check never starts a scan. A ready selection only
  says the requested generated instruments passed their file checks.
- Each row in `instruments` describes one generated plug-in and optional
  recording. It has a `key`, `name`, `plugin`, absolute `path` and
  `uses` with `fx` and `branch`. A recording adds `material_hash` and,
  when readable, `material_seconds`. A checked file has a `voice_hash`.
  A blocked row has an `error` with a hint. Status is `collect` or
  `collected` on the sending side, `install` or `installed`
  on the receiving side, `blocked` on failure or `unchecked` past a
  group limit.
- Check `ready`, `create`, `existing` and `bytes`. The last is the
  budget for the new files, including any shared components prepared for
  more than one recording. The limits per group are 128 rows and
  256 MiB of prepared output. To transfer a subset, check again with
  `only` set to a nonempty array of distinct keys. Use that same
  selection and `expect_hash` equal to its `plan_hash` with
  `dry_run:false`. The plan covers the destination, uses, material
  paths and checked rows. Ordinary changes to a fader can proceed.
  Changing the project, branch, players or relevant files during a job
  can make it stale.
- Collection rebuilds the installed defaults, seed and normalized voice
  and compares the generated script byte for byte. A knob turned on the
  channel stays in its patch. Files go under
  `<media_dir>/instruments/<script digest>[-<recording digest>].instrument`.
  `recordings` and `recording_seconds` include the complete, readable
  recordings in this selection, even those already collected. For new
  files see `new_recordings` and `new_recording_seconds`. A nonzero
  new count requires `include_recordings:true` on publication.
  `other_files` counts files outside this selection in the instruments
  folder, including subfolders. `media_files` counts the files in the
  rest of the project media tree. Each count is null if a link, read
  failure or traversal of more than 65,536 entries prevents a full count.
  These files may include recordings which no player uses. Leaving out
  a recording during collection never removes it from the folder.
  A later Save As copies the whole media folder.
- Installation validates each independent voice and recording. Regenerate
  the DSP and require the exact plug-in ID. A different local script using
  that ID blocks the row. Reject links in place of instrument folders or
  files. If a collected file is absent, an exact installed definition
  can satisfy the row (`local_only:true`). A generated sampler stores
  `sample:<script digest>:<WAV digest>` in `properties.material`.
  Recognize an older library path by its matching script directory and
  hash-named WAV, using either separator. The
  [engine](engine.md) resolves the binding locally at patch application.
  Neither action reads the other studio's path.
- Publication returns `written` and `version`. After installing the group,
  rescan once and check that Script Player offers the instruments. A
  running song picks up new players and recordings in one plan refresh.
  This includes a player whose missing WAV has already been restored by
  another application. A frozen track keeps its print. Its player is available
  on unfreeze. Neither action edits the song, changes a patch or creates
  an undo step.
- A failed check prevents the entire selection from publishing. Check
  cancellation before publishing. Installation and collection use
  exclusive creation and cannot form a single transaction with the file
  system. An I/O or player failure can leave verified files in place.
  Check again to reuse them. Neither
  undo nor replay installs or deletes files.

## Working from a MIDI part

[ADR-0126](../decisions/0126-a-played-part.md) defines the copy that
a score can read alongside its audio `input`. A part is a performance
of one visible MIDI item. Lua receives ordinary numbers and tables.

### Capture and refresh

`music.check`, `music.preview`, `music.trace`, `music.instrument`,
`music.write` and `music.automate` take an optional `part`.

- A MIDI item ID requests a fresh reading. For a new score it supplies
  the start unless `bar` or `position` is given, and the length unless
  `length` is given. A library program keeps its example length unless
  marked `uses_part`. An existing target retains its own placement and
  period. Reading a part never moves the original.
- Omit `part` to keep the target's saved performance, even when changing
  the program. Supply the original ID again to refresh. Choose `"none"`
  to clear it, or a reference like `"saved:tk_1"` or `"saved:ai_1"`
  to borrow a stored copy. Such a reference supplies the length under
  the same rule but never the start.
- A take or drawing stores the [part](session-model.md#take-music-recipes-schema-225)
  by value. Opening, playing and replaying the result need no source
  item. History remaps the item hint when merging a branch. Only a fresh
  capture depends on that item's current state. A job borrowing a saved
  part requires that saved copy still to be present and unchanged at
  publication.
- A result with a part, including `music.get`, has a top-level `part`
  with `item`, `length`, `notes` and `controls` counts, `hash` and
  `status`. Count excluded system-exclusive messages in `ignored_sysex`
  when present. Strip instrument knob turns and report `ignored_turns`
  when nonzero. Count each affected strike once, including every pass
  of a loop, before identical plain notes merge. The hash and status
  depend only on the canonical sequence. Changes to knob turns alone
  leave the saved part current. `expect_part_hash` requires that hash
  on the performance being read, or gives `music.stale`. A saved copy
  has its own hash even when the source has changed.
- `current` means the same notes, controls and period, `changed` means
  different performance data, `missing` means the original item has gone
  and `unavailable` means it can no longer be read as a part. A part
  pasted across branches without a corresponding source is `detached`.
  It keeps the notes and has no `item`. Choose a new MIDI item with
  `part` to read a performance from this branch. These
  readings refer to the evaluation snapshot. A moved item can remain
  current. The recipe hash also includes the advisory item ID.

### Timing and controllers

Read the active MIDI take even on a muted item. Use the visible span,
offset and speed. Unroll each pass and resolve following pitches in
the song at that pass. A note held across the left cut starts at zero.
Use the item in isolation, before track effects. Round to 960 PPQ and
keep events inside the span, including one tick for a zero gate or an
attack rounded onto the end. Reject a rounded span outside one tick
through 4096 quarter beats. Limit the unfolded part to 4096 notes and
4096 controller events separately. Bound the walks before allocating
the full output. Oversize or unavailable parts give `music.part`.

`part_beats` is the captured length, or zero with no part. Each `part()`
returns a fresh phrase list, with `voice` of the form `ch1` through
`ch16` and `line` at the call. `part(fallback)` returns that table as
given if unbound. An empty bound part still takes precedence. A missing
part without a fallback gives `music.part`. `part_controls()` reads a
fresh list of `{beat, channel, kind, number, value}` with one-based
channels. Kinds are `cc`, `program`, `pressure`, `poly` and `bend`.
Only CC and poly pressure use `number`. Pitch bend ranges from −8192 to 8191.
`part_pedals()` returns positive-length spans in press order, with
`beat`, `duration`, `channel`, the initial `depth` and a boolean
`lifted`. A pedal still down at the end has `lifted=false` and runs
to the edge. Repeated depth changes above the threshold belong to one
span. Use `part_controls()` for all the values. The three part readers
together can return 65,536 entries in up to 256 reads.

`duration` measures the finger gate. `ring` includes a damper held at
note-off (CC64 at least 64, same channel). End the extension at pedal-up,
the next attack of that key on that channel or the end of the part.
A note-off precedes a pedal change at its tick. No controller is chased
from before the cut. `play` and `note` use the finger gate by default.
Writing `note(part())` carries note-off velocities and emits only notes.
Use `song_bar(beat)` for the one-based project bar and quarter beats
from its downbeat. The note's own `bar` and `beat_in_bar` share the
item-local convention of `phrase` even at an off-grid start.

## Working from a recording

Use `input:"it_1"` on a music action to select the interval covered by the
active take of an audio item. Its offset, rate and stretch markers locate the
edges. The input is the original signal there, before playback processing.
Clip away silence outside the recording. A loop supplies at most one full
turn starting at the selected frame. A range ending past the recording's
last frame continues at frame zero. `input.wrap` reports that case.
Consolidate first to capture repeated playback or adjusted timing.

Omitting `input` for an existing generated item reuses the stored
[recording range](session-model.md#take-music-recipes-schema-225).
`input:"saved:tk_1"` borrows the input interval previously used by another
take. `input:"saved:ai_1"` does the same for an automation item. The
referenced owner must exist when binding. Use `input:"none"` to clear
an inherited binding. The published recipe saves the recording's
SHA-256 and the start and length in frames. It also keeps the original
audio item ID when known, including through `saved:`. Older ranges
and recordings taken directly from instrument files have no item
hint. Replacing the original item does not retarget a score or
regenerate any outputs. Missing input prevents regeneration but leaves
ordinary playback and recipe inspection available. A background write
rechecks the input selection before committing.

### Comparing a saved range with the current take

See [ADR-0138](../decisions/0138-refresh-recording.md). `music.get`,
`music.list` and `music.check` report the chosen `input`. Its `hash`
identifies the whole recording. Its `range_hash` covers exactly the
selection. Hash the UTF-8 bytes of
`music-input/1:<hash>:<first_frame>:<frames>`, including the `sha256:`
prefix in `hash`, with decimal frame numbers. As with other guards
prefix the resulting lower-case hex SHA-256 with `sha256:`. The item ID
does not affect the digest.

Only an input with a known `item` reports `status`. A fresh selection
of that item would read the same range (`current`) or another
(`changed`), the item is gone (`missing`), or the item no longer
offers a usable audio range (`unavailable`). The first two cases
include `current_hash` for the interval available now. This compares
project metadata without touching the files or running a program.
A play-rate edit, stretch markers or a negative start offset on that item
add `input.notice` about the original timing, including in the check and
result of a group update. A range can be current even when the arrangement
plays the recording at another speed.

On an individual score action `expect_input_hash` guards the range
being used. Use `input.range_hash` from the check with the same
arguments. To choose today's performance, explicitly give `input`
with its item ID. Omitting it reads the saved copy. A mismatch fails
with `music.stale`. The guard does not follow a moving item by name,
or include gain, fades, pitch or effects.

The worker resolves relative media in the media folder with a fallback
beside the project, checking confinement in the chosen folder. It verifies
the digest before decoding. The registry retains one verified interval.
A new interval in the same file can reuse the digest when path, file size,
modification time and requested hash match. Changing the file invalidates
the entry when any of these changes.

A `Context` can bind one immutable mono or stereo recording of up to
12 million frames at 8,000 through 384,000 Hz. The units of `input_seconds`,
`input_rate`, `input_channels` and `input_frames` refer to that recording.
They are zero with no input. The program cannot choose a path or reach
another item.

- `sample(time, channel)` reads a signal of source times in seconds with
  cubic interpolation and zero outside the range. Channel 0 is the mean,
  1 is left, 2 is right. Omitting the channel gives the mean. Mono supplies
  both sides. A named voice using this operator emits an `AudioFile` member
  keyed `material`. The plug-in host prepares it at the device rate.
  `music.instrument` reports `requires_material` for such a voice. Library
  installation writes the excerpt as a digest-named WAV beside the script
  and returns its local path in `properties.material`. Track creation
  stores the portable `sample_input` reference instead. A script by
  itself needs a recording selected before it can sound.
- `level(start, duration)` returns RMS and peak over the intersection of a
  time interval with the recording. The default duration is 20 ms. Silence
  and an empty intersection return two zeroes. Include both channels when
  computing RMS to preserve the energy of out-of-phase sounds.
- `hits(sensitivity, min_gap_seconds)` calls the host's onset detector once. The result is an
  array with `seconds` from the beginning of the range, `beat` at that
  time relative to the score origin on the project tempo map, and
  `strength` from 0 to 1. Strength compares the peak of the next 20 ms
  with the loudest attack. Sensitivity is 0 through 1 and defaults to 0.5.
  A gap (default zero) drops attacks closer than this many seconds to
  the most recently accepted attack. Normalize after filtering. There
  can be at most 16,384 hits and 48 million measured frames across
  `hits` and `level` per compilation.
- `beat_at(seconds, starting_beat)` returns the score beat reached after
  that many seconds, through any tempo changes starting at the given
  score beat (default zero). Accept 0 to 86,400 elapsed seconds and a
  start within 0 to 4096 beats.
- `partials(start, duration, count)` and `pitches(start, duration, count)`
  expose [short-window spectra](core-analysis.md#31-short-windows-for-sound-design-and-accompaniment).
  Start and duration are seconds. Round both separately to source frames,
  then clip to the available recording. Duration defaults to 250 ms and
  must be positive and at most a second. The frame limit per window is
  131,072. Share the 512 windows with `cycle`. Count up to 8 million
  samples across `partials` and `pitches`, including both channels. Return the first `count` peaks (default 12, range 1–64)
  or likely fundamentals (default 6, range 1–16). Each entry has `hz`,
  fractional `midi`, nearest semitone `key`, signed deviation `cents`,
  linear `amplitude` and `strength` relative to the loudest returned
  component. A high partial may exceed MIDI range. Use its frequency
  directly. An empty result is an empty list.

## Inspecting a score

`report(name, value, ...)` snapshots one value or a list of several values.
The result of `music.check` includes these snapshots in `report`, keyed by
name. Values may be finite numbers, booleans, UTF-8 strings of up to 256
bytes without NUL, dense lists starting at 1 or objects keyed by valid
names. Sort object fields by key and treat an empty table as a list.
Reject signals, functions, mixed keys, gaps, duplicate report names and
nested tables deeper than four. A compilation can include 32 named
reports, 4096 values including tables and 32 KiB of text including names.
The snapshots never enter the recipe. A check with reports and no events
or named instruments returns `kind:"analysis"` and `renderable:false`.
Preview and take creation require events.

## The source library

[ADR-0122](../decisions/0122-music-source-library.md) defines the ownership
rules. The app and a standalone engine normally share the user's
`music-code` directory under the product data folder. An explicit
`--workdir` isolates it under that directory. An embedding host can supply
`AppOptions::musicDir`. Source files and Script Player instruments have
separate homes.

- `music.library.list` and `music.library.get` are queries. List uses an
  optional substring `search` with ASCII case folding, bytewise name order
  and a page size of 1 to 128, default 64. Pass `next` as `after` for the
  next page. Unreadable programs consume a slot and appear under `skipped`.
  Get returns the source, settings and whole-file SHA-256, including the
  settings header and any byte-order mark in the hash.
- `music.library.save` is an action. Supply a name and `source`, an `item`
  with music on its active take or an `automation_item`. With an item it copies the source,
  length, seed and changed controls. `material` and `uses_part` say whether
  a recording or MIDI part was used. The file contains neither binding. None of these operations runs the program, changes
  the session or clears redo.
- Identical saves can reuse a file. Replacing different contents requires
  `expect_hash` matching the current file. On a guarded replacement from
  source, omitted settings keep their old values. An explicit `controls`
  map replaces the previous map. Unknown header fields survive. The previous
  bytes go into `.history/<hex-digest>.lua` before atomic replacement.
  If a directory sync fails after publication, re-read and verify the
  bytes. A matching file returns its hash with a `warning` about durability.
  Project undo does not touch the folder.
- Wherever a music action accepts `source` it also accepts `library` instead.
  The host resolves a file once, before starting any worker. An optional
  `library_hash` refuses a changed revision. Explicit arguments override
  saved settings. Saved controls that have disappeared or no longer fit
  their ranges revert to the program's defaults. With an existing item the
  period, recording and part come from that take. The caller can change the
  recording or performance explicitly with `input` or `part`. All written takes are self-contained
  with respect to the library.

### Program files

Names are 1 to 96 UTF-8 bytes without the `.lua` extension. Avoid path
punctuation, control characters, leading or trailing dots and spaces,
reserved device names and differences in case alone. Saves check ASCII case
collisions. The library accepts regular files directly in its folder and
rejects symbolic links for files, the library itself and its history folder.

The file is UTF-8, optionally with a BOM. A first line starting with
`-- @music ` contains one JSON object. The header line is at most 32 KiB,
followed by a newline and 1 to 65536 bytes of source. A plain file without
this header uses the defaults. A minimal header looks like this.

```lua
-- @music {"schema":"supple.music-source/1.0","language":"lua/1"}
```

Optional fields are `about` (single line, 256 UTF-8 bytes), `length`
(4 beats), `seed` (1), `controls` (up to 64 name/value pairs, initially
empty), `material` and `uses_part` (both false). Get strips the header
before returning text.
With `part:"functions"` it returns just the nonblank prefix before the first
standalone `-- @example` line, omitting that line. Surrounding spaces or
tabs and LF or CRLF work. Markers inside strings and long comments are
ignored. The split does not check whether the prefix defines valid functions.
The full text, including any example, remains available by default.
