# Grains

Two short pieces made from one recording. Pollen is a grain cloud and Held
breath is a spectral freeze. Each is a single score that reads the
recording bound as its input (Material), computes the piece with buffers
and plays the result. They use the three functions in
[music grains](../../specs/music-grains.md): `b:read`, and the streamed
forms of `buffer.mix` and `buffer.istft`.

| File | What it is |
| --- | --- |
| [cloud.lua](cloud.lua) | **Pollen**: 900 pitched grains in 12 s, panned across the stereo field |
| [freeze.lua](freeze.lua) | **Held breath**: 20 s phase vocoder that plays, slows, holds one moment, then drifts on |
| [reference.py](reference.py) | Independent NumPy replay of both pieces |
| [briefs/](briefs) | The same briefs written with the earlier functions, kept for measurement |

## Hear it

Use a 48 kHz project at 120 BPM. Bind any mono or stereo recording as the
input. A voice or a sustained instrument works best for Held breath. The
measurements below used `plugins/coppice/samples/voice.flac`, which is
4 s long. Over MCP:

```jsonl
{"command":"music.check","args":{"source":"<cloud.lua>","input":"it_1","length":26}}
{"command":"music.preview","args":{"source":"<cloud.lua>","input":"it_1","length":26}}
{"command":"music.preview","args":{"source":"<freeze.lua>","input":"it_1","length":42}}
```

Replace `<cloud.lua>` and `<freeze.lua>` with the file's text and `it_1`
with the audio item. In the editor, paste a file into a music draft of 26
beats (Pollen) or 42 beats (Held breath), choose the recording as
Material and press **Preview**. Both pieces render offline only, like
every score that plays a buffer.

## What to listen for

- **Pollen**: the read head sweeps from 10 % to 90 % of the recording
  while five read speeds (unison, fifth, octave, octave down, twelfth)
  rotate. Golden-ratio steps scatter each grain's start, timing, gain and
  pan, so the cloud shimmers without repeating. Nothing uses `rand()`, so
  NumPy can replay it exactly.
- **Held breath**: two seconds at the original speed, a slow stop at 60 %
  of the recording, six seconds holding that one moment, then a slow
  drift to the end. The hold is a steady drone. Each bin keeps the phase
  step of the frame it froze on.

## Check it against NumPy

Render a preview at 48 kHz, save each channel as raw 32-bit float, and
convert the input the same way:

```sh
ffmpeg -i plugins/coppice/samples/voice.flac -ac 1 -f f32le -acodec pcm_f32le voice.f32
python3 docs/demos/grains/reference.py cloud voice.f32 left.f32 right.f32
python3 docs/demos/grains/reference.py freeze voice.f32 out.f32
```

The reference is written from the buffer contracts, not from Steppe's
code. It implements Catmull-Rom from its definition, the centred
periodic-Hann STFT and the squared-window overlap-add. Measured on this
checkout's Debug build, Interactive profile:

| Piece | Work (units of 600 M) | Peak live buffers | Agreement with NumPy |
| --- | --- | --- | --- |
| Pollen, voice.flac | 91.9 M | 10.6 MiB | 151.9 dB, both channels |
| Pollen, break.flac | 91.9 M | 10.9 MiB | 152.0 / 151.9 dB |
| Held breath, voice.flac | 376.2 M | 27.9 MiB | 151.8 dB |
| Held breath, break.flac | 376.2 M | 27.9 MiB | 151.9 dB |

About 150 dB is the float rounding of the rendered output. The comparison
stops 5 ms before the end, where the renderer fades every note out. A
cancel at 100 ms or 300 ms stops either piece within 7 ms.

## The briefs before and after

The files in [briefs/](briefs) build the same pieces with the functions
that existed before `read` and the streamed forms. They show what failed
or came close:

| Brief | Work | Peak live | Outcome |
| --- | --- | --- | --- |
| `cloud-resample.lua`: `resample` per grain | over 600 M | — | `music.limit` near grain 670 |
| `cloud-interp.lua`: linear `interp`, list `mix` | 100.6 M | 96 MiB | works, but linear: 54 dB from Catmull-Rom |
| `cloud-list.lua`: `read`, list `mix` | 46.1 M | 80.8 MiB | works; 3600 grains over 48 s pass 128 MiB |
| `stretch-list.lua`: list of frames, then `istft` | 374.2 M | 83.6 MiB | works; 40 s needs Background (139 MiB) |

Streamed, `cloud-list.lua` keeps its 46.1 M units and drops to 6.2 MiB.
cloud.lua is its stereo version. freeze.lua is bit-identical to
`stretch-list.lua` before its final `normalize`, at 26.1 MiB. The figures
come from [music grains](../../specs/music-grains.md#evidence).
