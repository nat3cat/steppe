# Audio from the disk

Which audio is held in memory and which is read while it plays, how the pages of the second kind get to the threads that
play them, and what happens when they come late or not at all. Why it is done this way is in
[ADR-0163](../decisions/0163-audio-from-the-disk.md).

| Part | Where |
| --- | --- |
| what is held, what is streamed, and every variant of a source | `host/engine/src/project/media_cache.cpp` |
| the audio an item, a clip or a print plays | `host/engine/src/disk/source_audio.h` |
| pages, and the threads that read them | `host/engine/src/disk/disk_reader.cpp` |
| a file, and a file at another rate, as pages | `host/engine/src/disk/page_sources.cpp` |
| the folder of converted audio | `host/engine/src/disk/audio_files.cpp` |
| what a plan will read, and asking for it in time | `host/engine/src/playback/plan_streams.cpp` |

## The promise

**What is read from the disk is what would be held in memory, sample for sample**, for every file format, sample rate,
playrate, stretch and warp. So a render stays bit for bit what the device hears, and whether a source is held can never
be heard. `host/engine/tests/disk/test_media_streams.cpp` compares the two; the CTest entries `engine.disk-audio.*` run
suites of the engine with every source on the disk. There is one exception: a stretch of a source too long to be stretched
in memory places its blocks differently from one that is not. It gives the same samples each time.

**No audio thread ever waits for the disk.** It asks early, looks before each block whether the audio has come, and lets
time stand still if it hasn't.

## Held or streamed

Sizes are counted in samples, all channels together, at the plan's rate.

- A source longer than 2^24 (just under three minutes of stereo at 48 kHz) is streamed.
- The rest is held as long as it takes at most 2^28 together. Over that, the longest are streamed first.
- A source counts once, however many takes and clips play it. They share its pages too.
- A source or variant can last 2^34 frames. Beyond that it is `engine.media_too_long`.

A project therefore plays whatever its length, and clips take nothing away from the arrangement.

**Converted audio.** A WAV file is read where it is; another sample rate and a varispeed are computed from its pages. FLAC
and MP3 can't be read from the middle, and a stretch or a warp needs its whole past, so these are written once, as float
WAV, into a folder of the user's cache:

- A file's name is a hash of everything its samples depend on. The next start, and every render, finds it again.
- A render of one track writes all that comes out of the [stretcher it shares](playrate.md#stretched-together), if there
  is room, since the next track's will ask for it.
- It is written beside its final name and renamed when it is complete. Two processes may make the same one.
- The folder holds 16 GiB at most, and never more than half of what the disk could give it. What was used last stays.
- **A file in use is not removed, by no process.** Whoever uses one gives it a second name: a hard link in a folder that
  its process has locked, as an unsaved project's is. Pruning leaves a file alone that has more than one name, and first
  removes the names of processes that are gone. On a volume without hard links a file counts as in use for an hour after
  it was last asked for.
- The folder can be deleted at any time. What still plays from it is converted again and goes on once it is there.
  A job does that, as after every edit. A plan built meanwhile (a seek, a loop, a MIDI port) takes over the audio the
  last one had (`MediaCache::planSources()`).
- If it can't be written, a source that fits in memory is held, and a longer one is `media.cache`.

**A file that is only listened to** ([an audition](realtime.md#what-the-callback-adds)) is always streamed and never converted:
`ListenPages` finds any place in a FLAC, MP3 or Ogg Vorbis file by the format's own index. A project's audio is not
read that way, because in a damaged file the samples could depend on where the reading began.

## Pages

A stream is cut into pages of 16,384 frames. The process has one `DiskReader` with two threads. Its pages are shared by
the running engine, renders and previews.

**An executor** calls `want` with the time each page is needed by, and `ready` before it plays. Both are free of locks and
allocation. It reads inside a `ReadSection`, and a page it can see stays valid until that ends: a page is first taken out
of reach, and freed once every section that was open then has closed.

**The threads** read the page due first. Of those that are late they take the one asked for last, because after a seek
that is where the listener is. Up to four more pages of the same stream follow while the disk is there. Finding a place
in a long MP3 file takes a pass over all of it, so a file that is only listened to never has both threads, and
`PageSource::stop` ends its read when it is stopped or files are to move.

**Memory.** Pages hold 2^26 samples (256 MiB); the page unused for longest makes room. Pages an executor asked for within
the last second stay even above that, and so do pinned ones. A request that nobody repeats for a second is dropped.

## Asking in time

What a plan reads is a function of the position, the loop and the launches, so `streamsReady` works it out before the
block runs:

- **the block itself**, with everything its nodes read around it: the leads of take effects and launches, latencies under a
  master playrate, a converter's reach. All of it must be there;
- **the three seconds after it**, across the end of the loop, with the time each page is due.

Anything a node reads outside these is a gap: silence, counted by the reader, and a bug. A new way of reading a source has
to be added in `plan_streams.cpp`. The entries `engine.disk-audio.*` fail on a gap.

**What comes without warning is pinned.** The first 0.75 s of every clip that can be launched stays in memory with its
plan. While the transport is stopped, what would play from the playhead is kept ready.

**A new plan** is published when it can go on playing from where the listener is, or after half a second.

## When the disk is late

The executor plays silence and its time stands still, as at a [start](realtime.md#transport). Nothing is skipped: the
song goes on with the sample it stopped at. Under rendering ahead there are three seconds of pages and 200 ms of finished
audio before that is heard.

`engine.status` counts the silent cycles in `disk_misses`, apart from `anticipation_misses`. A start or a seek that waits
for the disk is not counted. What reaches a running recording meanwhile has no place in the song: it is left out, counted
in `overflow_frames`, and the take goes on where the song does.

**A render waits** for each page it needs, in every other way that isn't real time (`Miss::Wait`).

## When it can't be read

A file must be the one it was when the plan was made. It is compared by identity, size and time before each page; a source
known by its content's hash only by its shape. If it changed (`engine.media_changed`) or can't be read, the stream is
silent from there on. It doesn't hold playback up, and `engine.error` says why, once. The next edit opens it again.

A render fails with that error instead of writing a file with silence in it.

**A first save moves an unsaved project's media** while they play. The reader closes its files for the move
(`MediaCache::letGo`), then reads them where they went. What is in memory plays on meanwhile.
