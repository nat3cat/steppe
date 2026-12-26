# core-analysis

`libs/core-analysis` (`supple::analysis`), with DSP from `libs/core-dsp` and files from `libs/audio-file`, MIT. It lets an agent
hear: a few numbers and words that describe a sound, always the same for the same sound.

Input is mono, stereo, 5.0 or 5.1 (L R C LFE Ls Rs) from 8 to 384 kHz. Except for loudness and stereo, it is mixed to mono
first. Frames below −70 dBFS don't count. What can't be measured is left out, never guessed.

**Reports are deterministic.** They are rounded (levels to 0.1, frequencies and times to three digits, ratios to three
decimals), so that compilers agree. Comparisons use the exact values.

## Loudness

ITU-R BS.1770-5, EBU R 128, Tech 3341 and 3342: momentary, short-term, integrated, range and true peak. The tests generate the
EBU's signals and check every result within its tolerance.

- Filters are computed for the actual sample rate and match the published coefficients at 48 kHz to 10⁻⁹.
- True peak uses four times the rate up to 48 kHz, twice up to 96, none above.
- The maxima are followed at every sample, not only at the ten readings a second. A short burst between two readings would
  read 0.2 LU low.
- `LoudnessMeter` runs on the audio thread after `prepare`. Its histogram agrees with the exact mode within 0.02 LU.
- Less than 400 ms has no integrated loudness. The report says so.

## Spectrum

Hann frames of about 43 ms, a quarter apart.

| | |
|---|---|
| centroid, rolloff | the balance point; where 85% of the power lies below |
| flatness | 0 is a tone. White noise reads about 0.56, not 1, because single frames are uneven |
| flux | how much changes from one frame to the next |
| bands | sub 20, low 60, low_mid 250, mid 500, high_mid 2k, presence 4k, air 6k to 20k Hz; dB relative to the whole |
| long-term spectrum | 31 third-octave bands. A full-scale sine is 0 dB in its band |
| tilt | dB per octave from 100 Hz to 10 kHz. Pink noise reads 0, white +3 |

## Pitch

- YIN, 30 Hz to 4 kHz. A sound is `pitched` when at least half of its frames have a clear period; otherwise there is no
  pitch in the report.
- Harmonics 1 to 8 (16 in full), relative to the first. Inharmonicity is how far the partials lie from whole multiples, 0 for
  a string that isn't stiff.

### Short windows

`windowSpectrum` finds the strongest partials and likely notes in one short window, for programs that ask many times. It adds
the power of both channels, so a tone that is inverted in one of them is still found. Close notes can merge, octaves can
be ambiguous, and it does not know where notes begin.

## Envelope

- **Attack** is from 10 to 90% of the peak. **Decay** is the time to fall 20 dB, **release** 60 dB after the note's end,
  extrapolated and marked so if the file stops earlier.
- **Onsets** need a rise of 6 dB. Without that rule, beating partials counted as attacks.

## Stereo

Correlation, width (0 mono, 0.5 unrelated, 1 inverted) for the whole and each band, balance, and **mono loss**: how much quieter
the sound becomes in mono.

## Comparing

- `compare` lists differences and marks those one would hear: 1 LU, 1.5 dB in a band, 10% of the centroid, 10 cents. The
  spectra are compared after matching their level, so a change of gain is no change of timbre.
- **A profile** (`supple.analysis-profile/1.0`) gives targets with tolerances, or ranges. The distance is in tolerances, and the
  [optimizer](optimizer.md) minimizes the weighted sum. A target that can't be measured counts as 10.
- **Masking** estimates how much of one sound another covers, in 24 critical bands. It helps to choose where to cut; it is
  not a model of hearing.

## Sound files

`libs/audio-file` reads WAV, RF64, AIFF, FLAC, MP3 and Ogg Vorbis and writes WAV, AIFF and FLAC, not on the audio
thread. `inspect` reads only the header.
A WAV whose data size is unknown (all ones, as a pipe leaves it) runs to the end of its file.

- `readAudio` holds a file's audio. `decodeAudio` hands the same samples over a run at a time and holds neither.
- `readAudioHead` reads one part: PCM jumps there, compressed files decode up to it.
- `FrameReader` keeps a file open and reads any frames of it, for files whose frames have one size: PCM, float and
  companded WAV and AIFF. It reads the file it opened, whatever has that name by now.
- `SeekReader` does so for every format, for listening: it finds a place by the format's index. The samples are
  `readAudio`'s, except in a damaged file.
- The encoders take a `FrameSource` and write to a `ByteSink`, a run at a time, and hold neither the audio nor the
  file. `WavEncoder` is one whose length is known only at the end. Those that take `AudioData` are the same.
- `AudioStore` keeps audio that is made before it is read: a short sound in memory, a longer one in a scratch file
  that the system deletes with the program.
- `openAudio` gives any file as a `FrameSource`. One that has to be decoded from its start goes into an `AudioStore` first.

Whichever way a sample is read, it is the same.

`WavStreamWriter` is for recording:

- `frames()` counts what is in the file, also after a failed write. A complete frame is never thrown away.
- The header has room for RF64. Past 4 GiB it is switched in place, and no audio moves.
- After a crash the header is repaired from the length of the file, not from the sizes it states, including a switch to RF64
  that was interrupted halfway.

## core-dsp

Filters, oversamplers, windows, FFT and resampling. `RealFft` and `resample` allocate. `WindowedResampler` gives
`resample`'s samples for any part of the output, from the part of the input that it reads.

**No class here may have the name of one in the plug-in framework**, which also uses `supple::dsp`. Programs link both, the
linker keeps one of each, and objects of one would run the code of the other. `engine-dsp-link.tests` builds them side by
side.
