# ADR-0020: Strips are stereo with extra channels beside them

## Decision

- **A strip has a main pair and up to 126 auxiliary channels.** Fader, pan, console, meters and the parent
  take the pair. Auxiliary channels are plain audio inside the strip. A route can read and write any of
  them, at its own level and mute and, for what it takes from the pair behind the fader, at the fader's. Only
  what it takes from pair to pair is panned and encoded.
- **Pins say which channels a plug-in reads, writes and is keyed by:** those of its strip or, in a take's
  chain and an input chain, those of the file and of the input. Its latency is applied to the other
  channels, so they stay together. In a rack cables do this.
- **A sidechain is a route to a plug-in** (`route.add {fx}`). It needs no channel numbers: the source's pair
  keys the plug-in's first two. A source's auxiliary channels, and a key wider than two, are named in the
  route's `channels`. It is aligned with the audio at that plug-in. It follows the source's mute after the
  fader, but ignores solo: soloing the bass must not stop its compressor from hearing the kick.
- **An instrument's further outputs get channels of their own** when it is added, and the routing matrix
  shows them by name. Effects stay as they are until someone pins them.
- **Every plug-in runs, whatever its main ports.** A mono one meets the pair in the host: half the sum in,
  the same signal out on both sides. Of a wider one (surround) the first two channels are the pair, and
  the pins go on past two for the others; a warning says how many are not connected. Its wet level mixes
  every channel of its main output with what that channel had. The audio passes a plug-in without an
  output, delayed by its latency.

## Alternatives

- **N-channel buffers everywhere,** as in REAPER: a rewrite of every path, and no clear meaning for pan and
  encoding beyond two channels.
- **Only channel numbers for sidechains:** possible with pins, but people and agents say "key the
  compressor with the kick".
- **Refusing mono plug-ins:** one of them would silence the whole project.
