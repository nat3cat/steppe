# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Short measurements on dsp.test's uncompressed float WAVs. All times in seconds."""

import math
import struct
import sys
import wave
from array import array
from pathlib import Path


def db(amplitude):
    return 20 * math.log10(max(abs(amplitude), 1e-12))


def rms(samples):
    return math.sqrt(sum(v * v for v in samples) / len(samples))


def tone(samples, hz, rate):
    """Hann-weighted peak amplitude in dB, at any frequency."""
    theta = 2 * math.pi * hz / rate
    phi = 2 * math.pi / len(samples)
    real = imag = 0.0
    for i, v in enumerate(samples):
        a = v * (1 - math.cos(i * phi))
        real += a * math.cos(i * theta)
        imag += a * math.sin(i * theta)
    return db(2 * math.hypot(real, imag) / len(samples))


def write_pcm(path, rate, *channels):
    """Make a short PCM16 stimulus exactly representable in the host's float buffers."""
    if not channels or len({len(c) for c in channels}) != 1:
        raise ValueError("Expected equally long channels")
    values = array("h", (round(x * 32768) for frame in zip(*channels) for x in frame))
    if sys.byteorder != "little":
        values.byteswap()
    with wave.open(str(path), "wb") as wav:
        wav.setparams((len(channels), 2, rate, 0, "NONE", ""))
        wav.writeframes(values.tobytes())
    return str(path.resolve())


def read_float(path):
    """Return the sample rate, channel count and interleaved float32 array."""
    with Path(path).open("rb") as src:
        head = src.read(12)
        if head[:4] != b"RIFF" or head[8:] != b"WAVE":
            raise ValueError(f"Expected a RIFF WAVE file at {path}")
        channels = 0
        while chunk := src.read(8):
            name, size = struct.unpack("<4sI", chunk)
            if name == b"fmt ":
                codec, channels, rate, _, _, bits = struct.unpack("<HHIIHH", src.read(16))
                if codec != 3 or bits != 32 or channels not in (1, 2):
                    raise ValueError(f"Expected float32 mono or stereo audio in {path}")
                size -= 16
            if name == b"data":
                if not channels or size % (channels * 4):
                    raise ValueError(f"Missing format or incomplete frames in {path}")
                audio = array("f")
                audio.fromfile(src, size // 4)
                if sys.byteorder != "little":
                    audio.byteswap()
                return rate, channels, audio
            src.seek(size + (size & 1), 1)
    raise ValueError(f"Missing data chunk in {path}")


class Sound:
    def __init__(self, result, signal=0):
        # A MIDI render has one path. A dsp.test can save several signals.
        source = result["signals"][signal] if "signals" in result else result
        self.rate, self.channels, self.audio = read_float(source["path"])
        if "signals" in result and self.rate != result["sample_rate"]:
            raise ValueError("Saved signal has the wrong sample rate")

    def channel(self, start=0.0, end=None, index=0):
        if index >= self.channels:
            raise ValueError(f"Missing channel {index}")
        a = round(start * self.rate) * self.channels
        b = None if end is None else round(end * self.rate) * self.channels
        return self.audio[a + index:b:self.channels]

    def level(self, start, end):
        return db(rms(self.audio[round(start * self.rate) * self.channels:
                                 round(end * self.rate) * self.channels]))

    def tone(self, hz, start, end, index=0):
        return tone(self.channel(start, end, index), hz, self.rate)
