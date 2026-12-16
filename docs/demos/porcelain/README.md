# Porcelain

A pianist asks the same question twice. A second player has a cup, a
fingernail and a wet finger. What should they play in the silence?

Listen to the first seven seconds of `porcelain.wav`, then the same
passage in `porcelain-short.wav`. In the first take the piano is still
ringing when the hands leave the keys. The cup sings the end of the tune
backwards. In the second the sound dies away. The cup taps out a little
answer and gives the pianist their next note.

Both performances use the same 64 notes, right down to the speed of each
finger lifting. Only the damper pedal changes.

## Open the session

From the root of a dev checkout, choose a new folder for the session.

```sh
python3 docs/demos/porcelain/make_session.py build/dev/host/engine/steppe-engine build/porcelain
```

Open `build/porcelain/porcelain.json` and press Play. Switch from **main**
to **Short-pedal** for the second performance. Keep the `media` folder
beside the project when you move it. The WAV files at the top level are
the finished mixes. The session itself needs no extra instruments.

## Sit in for a player

1. Double-click **Hands** on **main**. Follow the stepped line beneath
   the notes. The sustain pedal is down whenever it reaches 64. Lower
   **Pedal** to about 0.55 and listen to the MIDI preview. The player
   lets the strings go earlier. Write a **New take**.
2. Play the project. The other two musicians still have their old parts.
   Double-click **Felt**, choose **MIDI part → Update from …** and try
   **In mix**. Write the take when you like it. Do the same for
   **Partner**. Listen for the point where the cup changes its mind.
3. Try a change of your own in the piano roll. Catch the first pause
   with the pedal, or cut it short. In **Hands**, leave **Keep piano-roll
   edits** on when you change the code. **Use code for this lane** lets you compare
   the written pedal with yours while keeping the notes you changed.
4. Solo **Cup** and unmute it for a moment. Steppe makes this recording
   too. There is a strike, a long circle of the finger and the small
   sound of the cup meeting its saucer. Mute it and clear the solo
   before you play the duet again.

## How the answer works

[Hands](hands.lua) interpolates between two pedal performances and
writes the result as MIDI controller 64. [Felt](felt.lua) plays the
pianist's part through a pair of slightly mistuned strings. A hammer
sets the same wooden board moving under every key. **Hardness** lets
more of the upper partials through.

[Partner](partner.lua) reads both the MIDI part and the [cup](cup.lua)
recording. It measures the cup's pitch, finds the longest stretch of
steady rubbing and plays overlapping pieces of it in tune with the
piano. A lifted finger with the pedal still down leaves room for a sung
note. A short release gets a tap whose weight comes from the release
velocity. Try **Rim** and **Taps** separately.

In the last few seconds the cup rings alone. The more notes it learned
to sing, the closer its overtones have come to whole multiples of the
pianist's pitch. Compare the two endings.

The programs read a whole performance in advance. The four phrases,
pauses and replies are worked out again each time you update the part.
The builder reopens both branches with an empty personal library, checks
the performances and renders the mixes again from the saved project.
