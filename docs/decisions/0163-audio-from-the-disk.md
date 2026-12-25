# ADR-0163: Long audio plays from the disk, and time waits for it

The contract is [audio from the disk](../specs/disk-audio.md).

## Decision

- **Short audio is held, long audio is read while it plays**, a page at a time. What decides is the length, never
  what is heard: both give the same samples.
- **An executor asks early and never waits.** It names the pages of the next block and of the seconds after it. If the
  block's are missing, it plays silence and time stands still.
- **A plan can say what it will read.** The positions are computed from the transport, the loop and the launches, in one
  place, and not collected from the nodes as they run.
- **What can only be read from its start is converted once**, into a cache in the user's folder that is found again at the
  next start.
- **Reads that are not real time wait for the disk** (`Miss::Wait`): offline renders, and the main thread. They run the
  code of the audio path, so the wait there is a sanctioned system call. So is the wait of an executor under the reader's
  `patient` option, which only tests can set: a device run by hand has no clock for the disk to keep up with.

## Why

A project's audio had to fit into 2^28 samples, about 46 minutes of stereo. Beyond that it didn't play, clips were left
out before that, and a long recording took gigabytes of memory.

Time stands still because the alternatives can be heard for longer. A track that drops out while the others go on is a
wrong mix, and a recording made to it is made to the wrong song.

## Alternatives

- **Memory-mapped files:** a page that isn't there stops the audio thread, for as long as the disk likes, and a file that
  got shorter ends the process.
- **A ring for each track:** each seek, loop, launch and shared source needs another, and a new plan can't take them over.
- **Playing the other tracks on** when one is late: see above.
- **Streaming everything:** many short sounds would cost more reads than memory, and each launch would wait for one.
- **Decoding FLAC and MP3 while playing:** they start in the middle only with an index, and MP3 not exactly even then.
