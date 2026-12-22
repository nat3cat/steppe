# Alder

The stock electric piano: 73 keys, E1 to E7, in one script, `plugins/alder/script/alder.cpp`, with
no samples. What every stock plug-in promises is in
[stock plug-ins](stock-plugins.md#what-all-of-them-promise).

Each note is one decaying tine with its bell overtones and a low coupled mode, seen through a
magnetic pickup. **The pickup makes the tone.** The bark of a hard bass strike, the rich middle and
the nearly pure treble all come from one swing and one offset through one function.

The curves were fitted to jRhodes3d, Jeff Learman's recordings of a stage piano of 1977: every
fourth white key, up to five velocities. Only equations and fifteen anchors along the keyboard are
in the script ([fitting](fitting.md)); the samples, under CC BY-NC 4.0, are not ([credited in
THIRD_PARTY.md](../../THIRD_PARTY.md#recordings-the-instruments-were-fitted-to)). At their defaults,
and *Bark* at 50 %, the controls give the measured instrument.

## A voice

```
y  = w·d·(A sin p₁ + 0.3 Σ aᵦ sin pᵦ + 0.2 aₛ sin pₛ)        where the tine is, in gaps
e  = G·g(y − q)·ẏ + (the rest of the bell and the low mode)     what the pickup gives
g(u) = −u / (1 + u²)
```

- **Swing**: between the softest and the hardest measured strike the swing `A` grows by about 1.8 dB
  for ten steps of velocity, per key as fitted. *Dynamics* adds to what the pickup makes of it.
- **Pickup**: the offset `q` is set per key, and its sign alternates as on an instrument voiced by
  hand. `G` keeps a soft note's fundamental at one level on every key.
- **Bell**: three overtones near 7, 20 and 38 times the note. Only 30 % of them move the tine; the
  rest goes straight out. So a hard strike's bell stands out while the fundamental compresses.
- **Low mode**: most of it goes straight out, and a fifth moves the tine: the growl's sidebands.
- **Decay** is faster while the tine swings wide, most of all from A2 to B4. Its pitch then droops
  by up to 4 cents in the bass.
- **Strike**: a short contact, noise, and the harp's own thump and knock after the pickup.
- **Dampers** end a note faster in the treble than in the bass. A key struck again damps its old
  voice quickly.

*Age* scatters tuning, offset, bell and decay per key from a fixed seed, so a key always differs in
the same way.

## The stage

**The stereo double is a side signal.** The same voice is computed again a little sharp, high-passed,
and added to one side and taken from the other. Left plus right is the mono voice exactly.

*Per-note* vibrato pans each voice from its own start; *suitcase* is one sweep for all. Both keep
left plus right constant. After the shelves and the drive comes a small room, then a curve that
changes nothing up to +6 dBFS.

## Oversampling

Off by default, and never chosen from the sample rate: a session sounds alike and has the same
latency at every rate. `prepare()` alone reads it, and it restarts the plug-in. Frequencies, times and
noise are set for the voice's rate, so *Off* and *2x* agree below 10 kHz within 0.2 dB (measured), and
2x only removes the aliases of the pickup and the drive. Latency is 0 or 1 sample.

## Checks

`plugin.alder.response`: tuning in every stereo mode and at the ends of *Bark* and *Age*, the balance
of the registers, how long bass and treble ring after the key, at least 12 dB between soft and hard
from the pickup alone, and that oversampling moves neither pitch nor level.
