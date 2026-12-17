# Nobody Moves

Seven fingers go down together. A little over a minute later they
come up. In between there's a tune, somebody starts a motor under
the floor, and a wind band rises out of the water.

## Play it

1. Open `nobody-moves.json`. Choose **File → Project instruments…**,
   then **Bring into this studio** to install **Hush**.
2. Play **main** from the beginning. At bar 5 the low D and A start
   to run. At bar 9 listen above them for a whistle.
3. Switch to **Mirror** and play from the beginning again. The bottom
   keys give their pressure curves to the top ones and vice versa.
   Listen at bar 5 for the motor in the treble. The middle E keeps
   the same curve. The notes and the instrument never change.
4. On **Mirror**, before making another edit, **Undo** once. You're
   hearing the first performance again. **Redo** turns it over.

The mixes are also in `Nobody Moves.wav` and `Mirror.wav`. If you start
the transport halfway through the piece you miss the only attack.
Return to the beginning or use the piano roll to hear a selection.

## Change the tune

On **main**, open the MIDI item in the piano roll. Right-click F4
and choose **Draw finger pressure**. Press `A` to hear just that finger.
Press `A` again to stop. The first hill is the third note of the tune.
Draw a much lower hill in its place and listen to the chord. A softer F
makes a hole between E and A. One **Undo** brings F back.

Keep F4 selected. Zoom out with the wheel over the roll until you
can see bars 9 to 11. Drag from 9 to 11 along the bar numbers.
The three little hills you hear all come from the key you pressed
back in bar 1. Change one and press `A` to hear the same stretch.
Click **Clear** by the numbers to return to whole notes.

The seven notes are D3, A3, D4, E4, F4, A4 and C5. Each has its own
lane. The music you see is in [pressure.lua](pressure.lua). Each
`arc` names a key, the start and width in beats, the strength of the
press and how far along the hill to put its peak. The clock speeds up
and slows down over the same written beats.

## Take Hush home

Open [hush.instrument](hush.instrument) from **File → Open instrument…**.
Choose **Hold 2 s** and play F4. Try **Pressure** at 0, 64 and 127
on that same key. At rest you hear the hammer. The reed opens with
the press. Lean hard enough and it starts to whistle. Inside the key
you can follow **Pressure** into the two lowpass filters that round
off the player's gestures.

Make a playable track and try it with a keyboard that sends polyphonic
aftertouch. A quick press low down gets a knock. Try **Knuckle** at
both ends of its range. On an ordinary keyboard, raise **Weight** to
bring out the wind across all the keys. The slow response and the
sharp one are both in [hush.lua](hush.lua). The room belongs to the
track.

## Build the session

From the repository root with the dev build on Linux, choose a new
folder or leave it off for a temporary test.

```sh
python3 docs/demos/nobody-moves/make_session.py build/dev/host/engine/steppe-engine /tmp/nobody-moves
```

The builder writes the piece in Steppe, exchanges the pressure curves
in one edit and collects the player. A second studio brings in Hush.
It checks both mixes against the originals, hears E and F in isolation
and undoes the exchange. A third studio opens only the instrument and
compares three pressures on one key.
