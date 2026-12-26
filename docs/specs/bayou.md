# Bayou

[Bayou](../../plugins/bayou/script/bayou.cpp) is a two-manual electric
organ. Type **A** followed by **888000000** and play a low chord.
Hold the chord, pull the 1-foot drawbar down and press Space. The high
harmonics spin up first. Lift all the keys and strike again to hear
the percussive tone come back.

## Registrations

Each set of nine drawbars is a registration. Zero closes a contact at
the mixer. From 1 to 8 each step doubles its power before loading. The
lengths above the bars are in feet. The third bar plays at written pitch.

| Bar | 16 | 5 1/3 | 8 | 4 | 2 2/3 | 2 | 1 3/5 | 1 1/3 | 1 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Standard offset in semitones | −12 | +7 | 0 | +12 | +19 | +24 | +28 | +31 | +36 |

Pull a bar down to open it. Drag across a set to draw a contour.
Shift holds one bar and Alt writes to both sets. Click a bar and
use the left and right arrows to move, up and down to push and pull,
or type the number you want. Double-click resets a bar.

Click the nine digits, or press A or B with the editor focused.
The ninth digit applies the registration in one gesture. Press Enter
to keep the other digits, Tab to go to the other set or Esc to cancel.
To A and To B copy a registration. Shift-click either to swap them.
Zero closes the whole set. Shift-click Zero to recall its initial levels.

| Mode | Assignment |
| --- | --- |
| Blend | Interpolate the contact gains from A to B while playing. Click Listen or press Shift+A or Shift+B to hear one set in Blend. |
| Split | B through Last B Key, A above. Shift-click the keyboard to set the boundary and enter Split. |
| Channels | B on MIDI channel 2, A on every other channel. The drawn keyboard plays channel 1. |

Try **Bars on the wheel**. Hold a key and roll the mod wheel up. It
pulls the second registration into the mix and opens the expression
pedal with it. In Split or Channels the pedal still moves both manuals
and Blend has no effect.

**W** opens Wiring. Assign each bar a semitone offset, shared across
the manuals. The bottom row gives the note that middle C will play.
Try Fourth stack on a single-note line or restore Standard. The
division and wiring latch at key-down. Drawing a bar affects the notes
already on it.

## Play and Build

Percussion feeds a decaying second or third harmonic into A and Blend,
even if all nine bars are in. The offsets of the contacts do not affect
this pitch. Phrase borrows from one capacitor that refills when every
upper key lifts. The strip shows the strike fading, then the charge
returning. Each gives every key its own attack. Decay measures a fall
of 40 dB.

**V** cycles through three depths of vibrato and off. **C** does the same
for chorus. Space changes speaker speed. **P** parks both rotors. Turn
Cabinet down to keep the scanner and hear the console directly. Swell
darkens the sound as you back off. Touch adds velocity control of level.
Strike velocity always changes the timing of contact closures.
Each key responds to pressure, pan, volume and pitch. MIDI pitch bend
covers two semitones in either direction.

Play has the performance controls. Build adjusts the generator, touch
and microphone pair. Drag or scroll, hold Shift for fine control, or
click and type a value. Tab moves along a row, arrow keys step, Enter
applies, Delete resets. **H** opens the playing guide.

## The circuit

A [generator](../../plugins/bayou/script/loom.h) drives 91 wheels from
C1 to F♯8. Requests outside the range fold back in octaves. A4 sets
shaft speed. Gear tuning moves from equal temperament to integer tooth
ratios. Octaves on each stack share a phase. Runout changes the speed
of all stacks together. The clearance of the pickup controls the second
and third harmonics, and Leakage couples in a neighbouring winding.
No recording or file is required.

Each of 40 [keys](../../plugins/bayou/script/wiring.h) closes nine wires.
The jump in voltage when a wire makes, bounces or opens excites a
resonance in the circuit. The click follows the waveform at contact.
A wheel feeds every key and bar connected to it from one source
impedance. The row below the registrations marks these connections in
green, shared ones in gold. The sustain pedal defers the opening of the
contacts.

A [moving brush](../../plugins/bayou/script/brush.h) samples a line
of 18 taps. Each adds two allpass sections, together about 64 microseconds
at low frequencies. The brush spans three neighbouring taps. Chorus
adds in the straight signal. Width moves the brushes apart. The
[rotary speaker](whorl.md) splits the result between a horn and a drum
with opposite rotations. The dry console shares the cabinet latency,
232 frames at 48 kHz, throughout the blend.

[Processor tests](../../plugins/bayou/tests/generator.cpp) cover the
shaft, the contacts, the scanner, channel assignment, pedal and stealing.
[Response tests](../../plugins/stock/response/bayou.py) play through the
built module, measure the harmonics and attack and operate the controls.
