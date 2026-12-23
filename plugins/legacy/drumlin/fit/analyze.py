#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Drumlin's analysis kit: what a set of drum-kit recordings measures as.

One analyzer for reference recordings (stereo overheads, one hit a file) and
for Drumlin's own stereo renders: both go through the same functions, so a
side-by-side table compares like with like. drumlin-fit's score (fit.cpp) is
this file's `score`, in C++. Needs numpy only (no scipy, no ffmpeg).

  analyze.py measure <wav_dir> [--sfz <dir>] [--out measurements.json] [--jobs N]
  analyze.py file <wav>                       one file's measures, as JSON
  analyze.py curves <measurements.json> [--out synthesis_curves.json]
  analyze.py compare <ref.json> <render.json> side-by-side per layer
  analyze.py score <ref.wav> <render.wav> [--longest S]
                                              the fit score of one pair, part by part
  analyze.py summary <measurements.json>      the tables, as text

File names: <articulation>[_OH]_<layer>_<n>.wav, layer one of PP P MP F FF Ghost
(a render set uses the same names, so it maps onto the reference's layers).

Nothing here writes audio. The recordings stay where they are; the outputs are
numbers (levels, frequencies, times, smoothed band curves).
"""
import argparse
import json
import math
import os
import re
import struct
import sys
from collections import defaultdict
from concurrent.futures import ProcessPoolExecutor

import numpy as np

EPS = 1e-30
LAYER_ORDER = ["Ghost", "PP", "P", "MP", "F", "FF"]
NAME_RE = re.compile(r"^(?P<art>[A-Za-z0-9]+?)(?:_OH)?_(?P<layer>Ghost|PP|P|MP|FF|F)_?(?P<n>\d*)\.wav$")

# Time windows after the hit (seconds): the spectral anatomy's four spans.
WINDOWS = {"hit": (0.0, 0.010), "early": (0.010, 0.060), "body": (0.060, 0.250), "tail": (0.250, 1.5)}
THIRD_CENTRES = [25.0 * 2.0 ** (k / 3.0) for k in range(30)]  # 25 Hz .. 20.3 kHz
OCT_CENTRES = [63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0]
MAP_TIMES = [0.005, 0.010, 0.020, 0.040, 0.080, 0.160, 0.320, 0.640, 1.280, 2.560, 5.120]
STEREO_BANDS = {"low": (40.0, 300.0), "mid": (300.0, 3000.0), "high": (3000.0, 16000.0)}
# The score's level over time counts down to this far under the recording's loudest frame: below
# it is the room dying away, many frames a search would cover with a ring twice too long.
LEVEL_FLOOR_DB = 50.0

# What each articulation is, for the measures that only make sense for some.
MEMBRANES = ("kick", "kick2", "snare", "snare2", "snareOFF", "snare2OFF", "hiTom", "loTom")
F0_RANGE = {"kick": (35, 120), "kick2": (35, 120), "snare": (120, 420), "snare2": (120, 420),
            "snareOFF": (120, 420), "snare2OFF": (120, 420), "hiTom": (70, 260), "loTom": (50, 200)}
IMPULSIVE = ("snareStick", "hihatClosed", "cowbell", "snare", "snare2", "kick", "kick2")


# --------------------------------------------------------------------------------------------
# Files
# --------------------------------------------------------------------------------------------

def read_wav(path):
    """A WAV as (float64 [frames, 2], rate): PCM 8/16/24/32 or float 32/64, any chunk order.
    Mono is copied to both channels; more than two channels keep the first two."""
    with open(path, "rb") as fh:
        b = fh.read()
    if b[:4] != b"RIFF" or b[8:12] != b"WAVE":
        raise ValueError(f"{path}: not a RIFF/WAVE file")
    i, fmt, data = 12, None, None
    while i + 8 <= len(b):
        cid, size = b[i:i + 4], struct.unpack("<I", b[i + 4:i + 8])[0]
        if cid == b"fmt ":
            tag, ch, rate, _, _, bits = struct.unpack("<HHIIHH", b[i + 8:i + 24])
            if tag == 0xFFFE and size >= 26:  # WAVE_FORMAT_EXTENSIBLE: the real tag
                tag = struct.unpack("<H", b[i + 32:i + 34])[0]
            fmt = (tag, ch, rate, bits)
        elif cid == b"data":
            data = (i + 8, min(size, len(b) - i - 8))
            break
        i += 8 + size + (size & 1)
    if fmt is None or data is None:
        raise ValueError(f"{path}: no fmt or data chunk")
    tag, ch, rate, bits = fmt
    off, size = data
    width = bits // 8
    count = size // (width * ch) * ch
    if tag == 3:
        x = np.frombuffer(b, dtype="<f4" if bits == 32 else "<f8", count=count, offset=off).astype(np.float64)
    elif bits == 24:
        raw = np.frombuffer(b, dtype=np.uint8, count=count * 3, offset=off).reshape(-1, 3).astype(np.int32)
        v = raw[:, 0] | (raw[:, 1] << 8) | (raw[:, 2] << 16)
        x = np.where(v >= 1 << 23, v - (1 << 24), v) / float(1 << 23)
    elif bits == 16:
        x = np.frombuffer(b, dtype="<i2", count=count, offset=off) / 32768.0
    elif bits == 32:
        x = np.frombuffer(b, dtype="<i4", count=count, offset=off) / 2147483648.0
    elif bits == 8:
        x = (np.frombuffer(b, dtype=np.uint8, count=count, offset=off).astype(np.float64) - 128.0) / 128.0
    else:
        raise ValueError(f"{path}: {bits}-bit samples")
    x = x.reshape(-1, ch)
    if ch == 1:
        x = np.repeat(x, 2, axis=1)
    return np.ascontiguousarray(x[:, :2]), rate


def parse_name(name):
    m = NAME_RE.match(name)
    if not m:
        return None
    return m.group("art"), m.group("layer"), int(m.group("n") or 0)


def parse_sfz(folder):
    """Every region of the folder's ALL.sfz (or of each .sfz): sample -> its group's opcodes."""
    out, groups = {}, []
    files = [f for f in sorted(os.listdir(folder)) if f.lower().endswith(".sfz")]
    if "ALL.sfz" in files:
        files = ["ALL.sfz"]
    for fn in files:
        group = {}
        with open(os.path.join(folder, fn), encoding="latin-1") as fh:
            for line in fh:
                line = line.split("//")[0].strip()
                if not line:
                    continue
                ops = dict(re.findall(r"([a-z_0-9]+)=(\S+)", line))
                if line.startswith("<group>"):
                    group = {k: (float(v) if re.fullmatch(r"-?[\d.]+", v) else v) for k, v in ops.items()}
                    group["regions"] = 0
                    groups.append(group)
                elif line.startswith("<region>") and "sample" in ops:
                    base = ops["sample"].replace("\\", "/").split("/")[-1]
                    out[base] = group
                    group["regions"] += 1
    return out, groups


def sfz_gain_db(veltrack, vel):
    """SFZ's amp_veltrack: the gain in dB of velocity `vel` (1..127)."""
    t = veltrack / 100.0
    return 20.0 * math.log10(max(1.0 - t + t * (vel / 127.0) ** 2, 1e-6))


# --------------------------------------------------------------------------------------------
# Small tools
# --------------------------------------------------------------------------------------------

def db(p):
    return 10.0 * np.log10(np.maximum(p, EPS))


def rms_db(x):
    return float(10.0 * math.log10(float(np.mean(np.square(x))) + EPS)) if len(x) else -300.0


def moving_power(p, win):
    """Mean of p over `win` samples ending at each index (p: power per sample)."""
    c = np.concatenate(([0.0], np.cumsum(p)))
    out = np.empty(len(p))
    i = np.arange(len(p))
    lo = np.maximum(i + 1 - win, 0)
    out[:] = (c[i + 1] - c[lo]) / (i + 1 - lo)
    return out


def envelope_db(x, sr, win_s, hop_s):
    """Level (dB) of both channels' mean power in centred windows; and their times."""
    p = np.mean(np.square(x), axis=1) if x.ndim == 2 else np.square(x)
    win, hop = max(1, int(round(win_s * sr))), max(1, int(round(hop_s * sr)))
    c = np.concatenate(([0.0], np.cumsum(p)))
    centres = np.arange(0, len(p), hop)
    lo = np.clip(centres - win // 2, 0, len(p))
    hi = np.clip(centres + (win - win // 2), 0, len(p))
    e = (c[hi] - c[lo]) / np.maximum(hi - lo, 1)
    return db(e), centres / sr


def find_onset(x, sr):
    """(fine onset, score hit) in samples: the first sample 30 dB under the peak (and clear of
    the noise before it) within 25 ms before the quarter-peak sample, and that sample."""
    m = np.max(np.abs(x), axis=1)
    peak = float(m.max())
    if peak <= 0.0:
        return 0, 0
    hit = int(np.argmax(m > 0.25 * peak))
    lo = max(0, hit - int(0.025 * sr))
    pre = m[:max(lo, 1)]
    noise = float(np.sqrt(np.mean(pre ** 2))) if lo > int(0.002 * sr) else 0.0
    thr = max(peak * 10 ** (-30 / 20.0), 6.0 * noise)
    above = np.nonzero(m[lo:hit + 1] > thr)[0]
    return (lo + int(above[0]) if len(above) else hit), hit


def taper(n, ramp):
    w = np.ones(n)
    r = min(ramp, n // 2)
    if r > 0:
        t = 0.5 - 0.5 * np.cos(np.pi * (np.arange(r) + 0.5) / r)
        w[:r] = t
        w[-r:] = t[::-1]
    return w


def power_spectrum(seg, sr, ramp_s, nfft=None):
    """Both channels' summed power spectrum of a segment (tapered ends), per bin as mean-square
    density: sum over bins of P = the segment's mean square (per channel average)."""
    n = len(seg)
    if n < 8:
        return np.zeros(5), np.linspace(0, sr / 2, 5)
    w = taper(n, max(1, int(ramp_s * sr)))
    nfft = nfft or max(8192, 1 << int(math.ceil(math.log2(n))))
    X = np.fft.rfft(seg * w[:, None], n=nfft, axis=0)
    P = np.sum(np.abs(X) ** 2, axis=1) * (2.0 / (nfft * np.sum(w ** 2))) / seg.shape[1]
    return P, np.fft.rfftfreq(nfft, 1.0 / sr)


def band_sums(P, f, centres, ratio):
    """Power in bands centred on `centres`, each from c/ratio to c*ratio."""
    c = np.concatenate(([0.0], np.cumsum(P)))
    out = []
    for fc in centres:
        a = int(np.searchsorted(f, fc / ratio))
        b = int(np.searchsorted(f, fc * ratio))
        out.append(c[max(b, a + 1)] - c[a] if a < len(P) else 0.0)
    return np.array(out)


def centroid(P, f, lo=50.0, hi=20000.0):
    m = (f >= lo) & (f <= hi)
    s = float(np.sum(P[m]))
    return float(np.sum(f[m] * P[m]) / s) if s > 0 else 0.0


def band_power(P, f, lo, hi):
    m = (f >= lo) & (f < hi)
    return float(np.sum(P[m]))


def first_below(level, times, start, drop, hold):
    """The first time after index `start` that `level` is `drop` dB under level[start] and stays
    there for `hold` frames; None if the file ends first."""
    target = level[start] - drop
    below = level[start:] < target
    if not below.any():
        return None
    idx = np.nonzero(below)[0]
    for i in idx:
        j = start + i
        if np.all(level[j:j + hold] < target):
            return float(times[j] - times[start])
    return None


def slope_db_s(level, times, a, b):
    """Least-squares slope (dB/s, negative for a decay) of level over indices [a, b)."""
    if b - a < 4:
        return None
    t = times[a:b] - times[a]
    A = np.vstack([t, np.ones_like(t)]).T
    s = np.linalg.lstsq(A, level[a:b], rcond=None)[0][0]
    return float(s)


def r(v, n=3):
    """Round for the JSON (None passes)."""
    if v is None:
        return None
    if isinstance(v, (list, tuple, np.ndarray)):
        return [r(u, n) for u in v]
    v = float(v)
    return None if not math.isfinite(v) else round(v, n)


# --------------------------------------------------------------------------------------------
# Measures of one file
# --------------------------------------------------------------------------------------------

def measure_level(x, sr, on, hit):
    m = np.max(np.abs(x), axis=1)
    peak = float(m.max())
    out = {"peak_db": 20 * math.log10(peak + 1e-12),
           "peak_l_db": 20 * math.log10(float(np.abs(x[:, 0]).max()) + 1e-12),
           "peak_r_db": 20 * math.log10(float(np.abs(x[:, 1]).max()) + 1e-12)}
    lev, t = envelope_db(x, sr, 0.020, 0.002)
    ipk = int(np.argmax(lev))
    end60 = first_below(lev, t, ipk, 60.0, 10)
    stop = len(x) if end60 is None else min(len(x), int((t[ipk] + end60) * sr))
    out["rms_active_db"] = rms_db(x[on:stop])
    out["rms_250ms_db"] = rms_db(x[on:on + int(0.25 * sr)])
    out["rms_1s_db"] = rms_db(x[on:on + sr])
    # Crest: peak over RMS of the first 60 ms, and per 5 ms window (the fit's crest part).
    seg = x[hit:hit + int(0.060 * sr)]
    out["crest60_db"] = 20 * math.log10(float(np.abs(seg).max()) + 1e-12) - rms_db(seg)
    w = int(0.005 * sr)
    cr, lv = [], []
    mid = np.mean(x, axis=1)
    for k in range(12):
        s = mid[hit + k * w: hit + (k + 1) * w]
        if len(s) < w:
            break
        rr = math.sqrt(float(np.mean(s ** 2)) + 1e-24)
        cr.append(20 * math.log10((float(np.abs(s).max()) + 1e-12) / rr))
        lv.append(20 * math.log10(rr))
    if cr:
        keep = [c for c, l in zip(cr, lv) if l > max(lv) - 30.0]
        out["crest5ms_mean_db"] = float(np.mean(keep))
        out["crest5ms_first_db"] = float(cr[0])
    # The recording's own noise floor, 14-22 kHz, where it sits flat: with one gain setting
    # for a session it tells the level the hit had before the file was normalized.
    out.update(noise_floor(x, sr))
    return out, lev, t, ipk


def noise_floor(x, sr):
    win = int(0.020 * sr)
    mid = np.mean(x, axis=1)
    n = len(mid) // win
    if n < 6 or sr < 44000:
        return {"noise_hf_db": None, "noise_valid": False}
    X = np.fft.rfft(mid[:n * win].reshape(n, win) * np.hanning(win), axis=1)
    f = np.fft.rfftfreq(win, 1.0 / sr)
    band = (f >= 14000) & (f < 22000)
    lev = db(np.sum(np.abs(X[:, band]) ** 2, axis=1) * 4.0 / win / win)
    lev = np.where(lev < -150, np.nan, lev)  # digital silence is not the room
    best, valid = None, False
    top = float(np.nanmax(lev)) if np.any(~np.isnan(lev)) else 0.0
    # A plateau: four windows in a row within 2 dB and at least 25 dB under the band's loudest
    # window (a sound still dying away is not the floor), the lowest such run's mean.
    for i in range(0, n - 3):
        w4 = lev[i:i + 4]
        if np.any(np.isnan(w4)) or np.ptp(w4) > 2.0 or np.mean(w4) > top - 25.0:
            continue
        mean = float(np.mean(w4))
        if best is None or mean < best:
            best, valid = mean, True
    if best is None:
        fin = lev[~np.isnan(lev)]
        best = float(np.min(fin)) if len(fin) else None
    return {"noise_hf_db": best, "noise_valid": valid}


def measure_attack(x, sr, on):
    p = np.mean(np.square(x), axis=1)
    win = max(2, int(0.001 * sr))
    e = np.sqrt(moving_power(p, win))
    seg = e[on:on + int(0.120 * sr)]
    if len(seg) < 8:
        return {}
    ipk = int(np.argmax(seg))
    top = seg[ipk]
    up = seg[:ipk + 1]
    i10 = int(np.argmax(up >= 0.1 * top))
    i90 = int(np.argmax(up >= 0.9 * top))
    return {"rise_10_90_ms": 1000.0 * (i90 - i10) / sr, "t_peak_ms": 1000.0 * ipk / sr}


def measure_decay(lev, t, ipk):
    out = {}
    for drop in (10, 20, 30, 40, 60):
        v = first_below(lev, t, ipk, float(drop), 10)
        out[f"t{drop}_ms"] = None if v is None else 1000.0 * v
    out["end_level_db"] = float(lev[-1] - lev[ipk])  # how far it had fallen where the file ends
    i10 = first_below(lev, t, ipk, 10.0, 1)
    i35 = first_below(lev, t, ipk, 35.0, 1)
    hop = t[1] - t[0] if len(t) > 1 else 1.0
    a = ipk if i10 is None else ipk + int(round(i10 / hop))
    early = slope_db_s(lev, t, ipk, max(a, ipk + 4)) if i10 is not None else None
    b = len(lev) if i35 is None else ipk + int(round(i35 / hop))
    late = slope_db_s(lev, t, a, b) if i10 is not None else None
    out["decay_early_db_s"] = early
    out["decay_late_db_s"] = late
    return out


def measure_spectra(x, sr, on):
    """Third-octave levels in the four spans, centroids, tilt, and a 1/24-octave fine curve."""
    out = {"third_db": {}, "centroid_hz": {}, "hf_lf_db": {}, "tilt_db_oct": {}}
    for name, (a, b) in WINDOWS.items():
        s0, s1 = on + int(a * sr), min(len(x), on + int(b * sr))
        if name == "hit":
            s0 = max(0, s0 - int(0.0005 * sr))
        if s1 - s0 < int(0.004 * sr) or (name == "tail" and s1 - s0 < int(0.08 * sr)):
            continue
        P, f = power_spectrum(x[s0:s1], sr, 0.001 if name == "hit" else 0.005)
        bands = db(band_sums(P, f, THIRD_CENTRES, 2 ** (1 / 6.0)))
        out["third_db"][name] = bands
        out["centroid_hz"][name] = centroid(P, f)
        out["hf_lf_db"][name] = float(db(band_power(P, f, 2000, 16000)) - db(band_power(P, f, 40, 400)))
        k = [i for i, c in enumerate(THIRD_CENTRES) if 100 <= c <= 10000]
        oct_ = np.log2(np.array([THIRD_CENTRES[i] for i in k]))
        out["tilt_db_oct"][name] = float(np.polyfit(oct_, bands[k], 1)[0])
    # The whole first 250 ms: the hit as the ear takes it.
    P, f = power_spectrum(x[on:min(len(x), on + int(0.25 * sr))], sr, 0.002)
    out["centroid_hz"]["first250"] = centroid(P, f)
    out["hf_lf_db"]["first250"] = float(db(band_power(P, f, 2000, 16000)) - db(band_power(P, f, 40, 400)))
    # Fine curve: body and tail (60 ms .. 1.5 s), 1/24-octave bands from 100 Hz.
    s0, s1 = on + int(0.060 * sr), min(len(x), on + int(1.5 * sr))
    if s1 - s0 > int(0.05 * sr):
        P, f = power_spectrum(x[s0:s1], sr, 0.01, nfft=1 << 17)
        cs = [100.0 * 2 ** (k / 24.0) for k in range(184)]
        out["fine24_db"] = db(band_sums(P, f, cs, 2 ** (1 / 48.0)))
    return out


def measure_octave_map(x, sr, on):
    """Each octave band's level over time (dB at MAP_TIMES after the hit, 20 ms windows; the
    first three in 5 ms windows) and its decay: what a band-noise recipe is fitted to."""
    n = min(len(x) - on, int(12.0 * sr))
    pad = int(0.02 * sr)
    seg = x[max(0, on - pad): on + n]
    off = on - max(0, on - pad)
    nfft = 1 << int(math.ceil(math.log2(len(seg))))
    X = np.fft.rfft(seg, n=nfft, axis=0)
    f = np.fft.rfftfreq(nfft, 1.0 / sr)
    out = {"level_db": [], "peak_db": [], "t_peak_ms": [], "t20_ms": [], "t40_ms": [],
           "early_db_s": [], "late_db_s": []}
    for fc in OCT_CENTRES:
        lo, hi = fc / math.sqrt(2), fc * math.sqrt(2)
        g = np.clip((f - lo * 0.94) / (lo * 0.06 + 1e-9), 0, 1) * np.clip((hi * 1.06 - f) / (hi * 0.06), 0, 1)
        y = np.fft.irfft(X * g[:, None], n=nfft, axis=0)[:len(seg)]
        p = np.mean(y ** 2, axis=1)
        slow, ts = envelope_db(p_as_x(p), sr, 0.020, 0.002)
        fast, tf = envelope_db(p_as_x(p), sr, 0.005, 0.001)
        row = []
        for tm in MAP_TIMES:
            src, tt = (fast, tf) if tm < 0.02 else (slow, ts)
            i = int(round((off / sr + tm) / (tt[1] - tt[0])))
            row.append(float(src[i]) if i < len(src) else None)
        out["level_db"].append(row)
        i0 = int(off / sr / 0.002)
        ipk = i0 + int(np.argmax(slow[i0:])) if i0 < len(slow) else 0
        out["peak_db"].append(float(slow[ipk]))
        out["t_peak_ms"].append(1000.0 * (ts[ipk] - off / sr))
        for drop, key in ((20.0, "t20_ms"), (40.0, "t40_ms")):
            v = first_below(slow, ts, ipk, drop, 10)
            out[key].append(None if v is None else 1000.0 * v)
        i10 = first_below(slow, ts, ipk, 10.0, 1)
        i35 = first_below(slow, ts, ipk, 35.0, 1)
        if i10 is None:
            out["early_db_s"].append(None)
            out["late_db_s"].append(None)
        else:
            a = ipk + int(round(i10 / 0.002))
            b = len(slow) if i35 is None else ipk + int(round(i35 / 0.002))
            out["early_db_s"].append(slope_db_s(slow, ts, ipk, max(a, ipk + 4)))
            out["late_db_s"].append(slope_db_s(slow, ts, a, b))
    return out


def p_as_x(p):
    """envelope_db squares its input: hand it the root of a power series."""
    return np.sqrt(np.maximum(p, 0.0))


def log_floor(Pdb, f, res=0.0, half_oct=1 / 6.0):
    """The spectrum's floor: the median of the dB spectrum within +-1/6 octave of each bin (and
    never less than five resolution widths either side, so a low drum's fundamental does not
    fill its own floor), taken on a 1/24-octave grid and interpolated."""
    lo, hi = max(f[1], 20.0), f[-1]
    grid = lo * 2 ** (np.arange(0, int(24 * math.log2(hi / lo)) + 2) / 24.0)
    med = np.empty(len(grid))
    for i, g in enumerate(grid):
        half = max(g * (2 ** half_oct - 1.0), 5.0 * res)
        a = int(np.searchsorted(f, max(g - half, 0.0)))
        b = max(a + 1, int(np.searchsorted(f, g + half)))
        med[i] = np.median(Pdb[a:b])
    return np.interp(np.log(np.maximum(f, lo)), np.log(grid), med)


def track_partial(mid, sr, f0, bw):
    """A partial's amplitude (linear) and frequency over time: heterodyned to 0 Hz, low-passed
    (boxcar decimation, then a short Hann) to `bw` Hz either side."""
    n = len(mid)
    y = mid * np.exp(-2j * np.pi * f0 * np.arange(n) / sr)
    D = max(1, int(sr / (8.0 * bw)))
    m = n // D
    if m < 12:
        return None
    yd = y[:m * D].reshape(m, D).mean(axis=1)
    k = np.hanning(9)
    k /= k.sum()
    yd = np.convolve(yd, k, "same")
    fs = sr / D
    amp = 2.0 * np.abs(yd)
    ph = np.unwrap(np.angle(yd))
    fi = f0 + np.gradient(ph) * fs / (2 * np.pi)
    return amp, fi, fs


def measure_partials(x, sr, on, limit=14):
    """The strongest narrow peaks of the body (15 ms .. 1.5 s after the hit): frequency, -3 dB
    width, prominence over the third-octave floor, level, when it peaks, early and late decay,
    and whether it is a tonal mode or a noisy band."""
    s0, s1 = on + int(0.015 * sr), min(len(x), on + int(1.5 * sr))
    n = s1 - s0
    if n < int(0.04 * sr):
        return [], {}
    w = np.hanning(n)
    nfft = min(1 << 20, 1 << int(math.ceil(math.log2(n * 4))))
    X = np.fft.rfft(x[s0:s1] * w[:, None], n=nfft, axis=0)
    P = np.sum(np.abs(X) ** 2, axis=1)
    f = np.fft.rfftfreq(nfft, 1.0 / sr)
    res = 1.44 * sr / n  # a Hann window's -3 dB width
    # Smooth over half a main lobe so one partial is one peak.
    k = max(1, int(0.5 * res / (sr / nfft)))
    Ps = np.convolve(P, np.ones(k) / k, "same") if k > 1 else P
    Pdb = db(Ps)
    floor = log_floor(Pdb, f, res)
    prom = Pdb - floor
    lo, hi = int(np.searchsorted(f, 28.0)), int(np.searchsorted(f, 16000.0))
    seg = Pdb[lo:hi]
    is_peak = (seg[1:-1] > seg[:-2]) & (seg[1:-1] >= seg[2:]) & (prom[lo + 1:hi - 1] >= 8.0)
    idx = lo + 1 + np.nonzero(is_peak)[0]
    if len(idx) == 0:
        return [], {"resolution_hz": res}
    top = float(Pdb[idx].max())
    # Strongest first, at least 1.5 main lobes apart.
    order = idx[np.argsort(-Pdb[idx])]
    chosen = []
    for i in order:
        if all(abs(f[i] - f[j]) > max(1.5 * res, 0.012 * f[i]) for j in chosen):
            chosen.append(int(i))
        if len(chosen) >= limit:
            break
    mid_full = np.mean(x[max(0, on - int(0.004 * sr)): min(len(x), on + int(4.0 * sr))], axis=1)
    pre = (on - max(0, on - int(0.004 * sr))) / sr
    out = []
    for i in chosen:
        fp, half = f[i], Pdb[i] - 3.0
        a = i
        while a > 1 and Pdb[a] > half:
            a -= 1
        b = i
        while b < len(Pdb) - 2 and Pdb[b] > half:
            b += 1
        fa = f[a] + (half - Pdb[a]) / max(Pdb[a + 1] - Pdb[a], 1e-9) * (f[a + 1] - f[a])
        fb = f[b] - (half - Pdb[b]) / max(Pdb[b - 1] - Pdb[b], 1e-9) * (f[b] - f[b - 1])
        bw = max(fb - fa, sr / nfft)
        part = {"hz": fp, "bw_hz": bw, "prom_db": float(prom[i]), "rel_db": float(Pdb[i] - top)}
        near = min([abs(fp - f[j]) for j in chosen if j != i] or [1e9])
        lp = min(max(2.5 * bw, 0.08 * fp, 6.0), max(0.45 * near, 4.0), 0.35 * fp, 80.0)
        tr = track_partial(mid_full, sr, fp, lp)
        tau_e = tau_l = None
        ripple = None
        if tr is not None:
            amp, fi, fs = tr
            adb = 20 * np.log10(amp + 1e-12)
            t = np.arange(len(amp)) / fs - pre
            i0 = int(np.searchsorted(t, 0.0))
            ipk = i0 + int(np.argmax(adb[i0:]))
            part["t_peak_ms"] = 1000.0 * float(t[ipk])
            i10 = first_below(adb, t, ipk, 10.0, 1)
            i35 = first_below(adb, t, ipk, 35.0, 1)
            if i10 is not None:
                ia = ipk + max(4, int(round(i10 * fs)))
                se = slope_db_s(adb, t, ipk, ia)
                ib = len(adb) if i35 is None else ipk + int(round(i35 * fs))
                sl = slope_db_s(adb, t, ia, ib)
                tau_e = None if not se or se >= 0 else -8.686 / se
                tau_l = None if not sl or sl >= 0 else -8.686 / sl
                # How far the envelope strays from two straight slopes: a mode's falls
                # smoothly; a band of noise flutters (about 5 dB), and so does a beating pair.
                res_ = []
                for a_, b_ in ((ipk, ia), (ia, ib)):
                    if b_ - a_ >= 4:
                        tt = t[a_:b_] - t[a_]
                        c = np.polyfit(tt, adb[a_:b_], 1)
                        res_.append(adb[a_:b_] - np.polyval(c, tt))
                if res_:
                    ripple = float(np.sqrt(np.mean(np.concatenate(res_) ** 2)))
                # Glide: the frequency near the peak against the frequency late in the decay.
                wgt = amp ** 2
                e = slice(ipk, max(ipk + 2, ipk + int(round(i10 * fs * 0.5))))
                l = slice(ia, max(ia + 2, ib))
                fe = float(np.sum(fi[e] * wgt[e]) / (np.sum(wgt[e]) + EPS))
                fl = float(np.sum(fi[l] * wgt[l]) / (np.sum(wgt[l]) + EPS))
                if fe > 0 and fl > 0:
                    part["glide_cents"] = 1200.0 * math.log2(fe / fl)
        part["tau_early_ms"] = None if tau_e is None else 1000.0 * tau_e
        part["tau_late_ms"] = None if tau_l is None else 1000.0 * tau_l
        # A tonal mode stands well out of its third of an octave, is no wider than the
        # analysis can resolve (twice the window's width), rings for some periods and falls
        # smoothly. Anything else is a band of noise, and is synthesized as one.
        tau = max(tau_e or 0.0, tau_l or 0.0)
        part["ripple_db"] = ripple
        part["width_ratio"] = bw / res
        periods = tau * fp
        tonal = (part["prom_db"] >= 12.0 and part["width_ratio"] <= 2.0 and periods >= 4.0
                 and ripple is not None and ripple <= 3.0)
        part["kind"] = "mode" if tonal else "band"
        out.append(part)
    # How peaky the spectrum is, as the fit's ring part sees it (5.9 Hz bins, 0.25 .. 1.5 s).
    return out, {"resolution_hz": res}


def measure_fundamental(x, sr, on, art):
    """A membrane's fundamental and how its pitch falls after the hit (the head's tension):
    f(t) = f_inf + D exp(-t/tau), fitted to the band's instantaneous frequency."""
    lo_hz, hi_hz = F0_RANGE[art]
    n = min(len(x) - on, int(1.2 * sr))
    pad = int(0.02 * sr)
    a0 = max(0, on - pad)
    seg = np.mean(x[a0: on + n], axis=1)
    off = on - a0
    nfft = 1 << int(math.ceil(math.log2(len(seg) * 2)))
    X = np.fft.fft(seg, n=nfft)
    f = np.fft.fftfreq(nfft, 1.0 / sr)
    # The fundamental: the strongest bin of the body in the drum's range.
    body = seg[off + int(0.02 * sr):]
    if len(body) < int(0.05 * sr):
        return {}
    B = np.abs(np.fft.rfft(body * np.hanning(len(body)), n=nfft)) ** 2
    fb = np.fft.rfftfreq(nfft, 1.0 / sr)
    m = (fb >= lo_hz) & (fb <= hi_hz)
    if not m.any():
        return {}
    f0 = float(fb[m][np.argmax(B[m])])
    # Analytic signal of 0.6 f0 .. 1.7 f0.
    g = np.clip((f - 0.55 * f0) / (0.1 * f0), 0, 1) * np.clip((1.8 * f0 - f) / (0.15 * f0), 0, 1)
    z = np.fft.ifft(X * g * 2.0)[:len(seg)]
    amp = np.abs(z)
    fi = np.gradient(np.unwrap(np.angle(z))) * sr / (2 * np.pi)
    per = int(sr / f0)
    w2 = amp ** 2
    k = np.ones(per) / per
    fs_ = np.convolve(fi * w2, k, "same") / (np.convolve(w2, k, "same") + EPS)
    start = off + per  # one period in: clear of the band filter's own ringing at the hit
    top = float(amp[off:].max())
    quiet = np.nonzero(amp[start:] < top * 10 ** (-30 / 20.0))[0]
    stop = start + (int(quiet[0]) if len(quiet) else len(amp) - start - per)
    stop = min(stop, len(amp) - per)
    if stop - start < 3 * per:
        return {"f0_hz": f0}
    t = (np.arange(start, stop) - off) / sr
    y, wt = fs_[start:stop], w2[start:stop]
    best = None
    for tau in np.geomspace(0.004, 0.5, 48):
        A = np.vstack([np.ones_like(t), np.exp(-t / tau)]).T * np.sqrt(wt)[:, None]
        sol, res_, _, _ = np.linalg.lstsq(A, y * np.sqrt(wt), rcond=None)
        err = float(np.sum((A @ sol - y * np.sqrt(wt)) ** 2))
        if best is None or err < best[0]:
            best = (err, tau, sol[0], sol[1])
    _, tau, finf, d = best
    out = {"f0_hz": f0, "f_late_hz": float(finf), "bend_tau_ms": 1000.0 * tau}
    # The fundamental band's own decay (dB/s -> time constant), early (to -10 dB) and late.
    adb = 20 * np.log10(np.convolve(amp, k, "same") + 1e-12)
    tt = np.arange(len(adb)) / sr
    ipk = off + int(np.argmax(adb[off:len(adb) - per]))
    i10 = first_below(adb, tt, ipk, 10.0, 1)
    i30 = first_below(adb, tt, ipk, 30.0, 1)
    if i10 is not None:
        ia = ipk + int(i10 * sr)
        ib = len(adb) - per if i30 is None else ipk + int(i30 * sr)
        se, sl = slope_db_s(adb, tt, ipk, ia), slope_db_s(adb, tt, ia, ib)
        out["f0_tau_early_ms"] = None if not se or se >= 0 else -8686.0 / se
        out["f0_tau_late_ms"] = None if not sl or sl >= 0 else -8686.0 / sl
        out["f0_t_peak_ms"] = 1000.0 * (ipk - off) / sr
    if finf > 0:
        for tm, key in ((0.0, "bend_st_0"), (0.010, "bend_st_10ms"), (0.030, "bend_st_30ms")):
            v = finf + d * math.exp(-tm / tau)
            out[key] = 12.0 * math.log2(max(v, 1e-3) / finf)
        # Without the model: the measured pitch one period in, against the late pitch.
        late = float(np.sum(y[len(y) // 2:] * wt[len(y) // 2:]) / (np.sum(wt[len(y) // 2:]) + EPS))
        out["bend_st_first_period"] = 12.0 * math.log2(max(float(y[0]), 1e-3) / late)
        out["f_first_period_hz"] = float(y[0])
    return out


def band_corr(FL, FR, f, lo, hi):
    m = (f >= lo) & (f < hi)
    num = float(np.real(np.sum(FL[m] * np.conj(FR[m]))))
    den = math.sqrt(float(np.sum(np.abs(FL[m]) ** 2)) * float(np.sum(np.abs(FR[m]) ** 2))) + EPS
    return num / den


def band_ild(FL, FR, f, lo, hi):
    m = (f >= lo) & (f < hi)
    return float(db(np.sum(np.abs(FL[m]) ** 2)) - db(np.sum(np.abs(FR[m]) ** 2)))


def stereo_window(x, sr, s0, s1, ramp_s):
    seg = x[s0:s1]
    if len(seg) < 32:
        return None
    w = taper(len(seg), max(1, int(ramp_s * sr)))
    nfft = max(4096, 1 << int(math.ceil(math.log2(len(seg)))))
    FL = np.fft.rfft(seg[:, 0] * w, n=nfft)
    FR = np.fft.rfft(seg[:, 1] * w, n=nfft)
    return FL, FR, np.fft.rfftfreq(nfft, 1.0 / sr)


def measure_stereo(x, sr, on):
    """ILD (dB, positive: left louder) and ITD (ms, positive: left first) of the direct sound's
    first 10 ms; correlation and ILD per band in the attack (0-30 ms) and the sustain."""
    out = {}
    a = stereo_window(x, sr, max(0, on - int(0.001 * sr)), on + int(0.010 * sr), 0.001)
    if a is None:
        return out
    FL, FR, f = a
    out["ild_10ms_db"] = band_ild(FL, FR, f, 40.0, 20000.0)
    for name, (lo, hi) in STEREO_BANDS.items():
        out[f"ild_10ms_{name}_db"] = band_ild(FL, FR, f, lo, hi)
    # ITD: the cross-correlation of 300 Hz .. 8 kHz, interpolated 16x, within +-1.2 ms.
    for label, phat in (("itd_ms", False), ("itd_phat_ms", True)):
        C = FL * np.conj(FR)
        g = ((f >= 300.0) & (f < 8000.0)).astype(float)
        if phat:
            C = C / (np.abs(C) + 1e-12 * np.max(np.abs(C)) + EPS)
        up = 16
        n = (len(f) - 1) * 2
        Cz = np.zeros(n * up // 2 + 1, dtype=complex)
        Cz[:len(C)] = C * g
        cc = np.fft.irfft(Cz, n=n * up)
        maxlag = int(0.0025 * sr * up)
        lags = np.concatenate((np.arange(0, maxlag + 1), np.arange(-maxlag, 0)))
        vals = cc[lags]
        k = int(np.argmax(vals))
        # cc[lag] peaks where L(t + lag) matches R(t): lag > 0 means left is late.
        out[label] = -1000.0 * lags[k] / (sr * up)
        if not phat:
            out["itd_conf"] = float(vals[k] / (np.sqrt(np.mean(vals ** 2)) + EPS))
    # The channels' own first arrivals (each channel's first sample over a fifth of its own
    # peak in the first 15 ms): steadier than a correlation where the two sides are not alike.
    w0, w1 = max(0, on - int(0.003 * sr)), min(len(x), on + int(0.015 * sr))
    e = np.abs(x[w0:w1])
    if len(e) > 8 and e[:, 0].max() > 0 and e[:, 1].max() > 0:
        tl = int(np.argmax(e[:, 0] > 0.2 * e[:, 0].max()))
        tr = int(np.argmax(e[:, 1] > 0.2 * e[:, 1].max()))
        out["onset_lr_ms"] = 1000.0 * (tr - tl) / sr  # positive: left first
    for span, s0, s1, ramp in (("attack", on, on + int(0.030 * sr), 0.002),
                               ("sustain", on + int(0.060 * sr), min(len(x), on + int(1.5 * sr)), 0.01)):
        a = stereo_window(x, sr, s0, s1, ramp)
        if a is None or s1 - s0 < int(0.02 * sr):
            continue
        FL, FR, f = a
        out[f"ild_{span}_db"] = band_ild(FL, FR, f, 40.0, 20000.0)
        for name, (lo, hi) in STEREO_BANDS.items():
            out[f"corr_{span}_{name}"] = band_corr(FL, FR, f, lo, hi)
            out[f"ild_{span}_{name}_db"] = band_ild(FL, FR, f, lo, hi)
    return out


def measure_room(x, sr, on):
    """Clarity (early over late energy, dB) at 5, 20 and 50 ms, the band-wise reverberation
    time from the backward-integrated decay (-5 .. -25 dB, as T60), and the high band's
    energy-time curve of the first 60 ms (0.25 ms steps, re its peak) for early reflections.
    A drum's own ring is in all of these: only a short, dry source shows the room."""
    out = {}
    seg = x[on:]
    p = np.mean(seg ** 2, axis=1)
    total = float(np.sum(p)) + EPS
    for ms in (5, 20, 50):
        k = int(ms * 0.001 * sr)
        e = float(np.sum(p[:k]))
        out[f"c{ms}_db"] = float(db(e) - db(max(total - e, EPS)))
    nfft = 1 << int(math.ceil(math.log2(max(len(seg), 1024))))
    X = np.fft.rfft(seg, n=nfft, axis=0)
    f = np.fft.rfftfreq(nfft, 1.0 / sr)
    for name, (lo, hi) in STEREO_BANDS.items():
        g = np.clip((f - lo * 0.9) / (lo * 0.1), 0, 1) * np.clip((hi * 1.1 - f) / (hi * 0.1), 0, 1)
        y = np.fft.irfft(X * g[:, None], n=nfft, axis=0)[:len(seg)]
        pb = np.mean(y ** 2, axis=1)
        # Stop the integral where the smoothed level meets the noise (the last 5 %'s level + 6 dB).
        lev, t = envelope_db(p_as_x(pb), sr, 0.020, 0.005)
        noise = float(np.median(lev[-max(4, len(lev) // 20):])) + 6.0
        ipk = int(np.argmax(lev))
        below = np.nonzero(lev[ipk:] < noise)[0]
        stop = len(pb) if not len(below) else int(t[ipk + below[0]] * sr)
        sch = np.cumsum(pb[:stop][::-1])[::-1]
        sdb = db(sch / (sch[0] + EPS))
        i5 = int(np.argmax(sdb < -5.0))
        i25 = int(np.argmax(sdb < -25.0))
        i10 = int(np.argmax(sdb < -10.0))
        tt = np.arange(len(sdb)) / sr
        if i25 > i5 + 16:
            s = np.polyfit(tt[i5:i25], sdb[i5:i25], 1)[0]
            out[f"t60_from_t20_{name}_s"] = float(-60.0 / s) if s < 0 else None
        if i10 > 16:
            s = np.polyfit(tt[:i10], sdb[:i10], 1)[0]
            out[f"edt_{name}_s"] = float(-60.0 / s) if s < 0 else None
        if name == "high":
            k = int(0.00025 * sr)
            pre = int(0.002 * sr)
            a0 = max(0, on - pre)
            yy = np.fft.irfft(np.fft.rfft(x[a0: on + int(0.062 * sr)], n=8192, axis=0) *
                              (np.clip((np.fft.rfftfreq(8192, 1.0 / sr) - 1800) / 400, 0, 1))[:, None],
                              n=8192, axis=0)[:on - a0 + int(0.062 * sr)]
            pe = np.mean(yy ** 2, axis=1)
            start = on - a0
            m = (len(pe) - start) // k
            etc = db(pe[start:start + m * k].reshape(m, k).mean(axis=1))
            out["etc_high_db"] = etc[:240] - float(np.max(etc[:240]))
    return out


def ring_stats(x, sr, hit):
    """How far the recording's own narrow peaks stand above their third of an octave in the
    fit's ring spans: the level a render may reach without counting as a ring."""
    mid = np.mean(x, axis=1)
    out = {}
    for k, (a, b) in enumerate(RING_SPANS):
        s0, s1 = hit + int(a * sr), min(len(mid), hit + int(b * sr))
        if s1 - s0 < 512:
            continue
        pts = 1024
        while pts < 8192 and pts * 2 <= s1 - s0:
            pts *= 2
        fine = fine_spectrum(mid, sr, s0, s1, pts)
        prom = prominence(fine, pts, sr)
        keep = fine > fine.max() - 50.0
        if keep.sum() > 20:
            out[f"span{k}_p99_db"] = float(np.percentile(prom[keep], 99))
            out[f"span{k}_max_db"] = float(prom[keep].max())
            out[f"span{k}_points"] = pts
    return out


def measure_file(path, art=None, layer=None, rr=0):
    x, sr = read_wav(path)
    name = os.path.basename(path)
    if art is None:
        parsed = parse_name(name)
        art, layer, rr = parsed if parsed else (os.path.splitext(name)[0], "F", 0)
    # A file with more than one take in it (one of the reference's is 44 s long): the first
    # hit only, up to 12 s.
    x = x[: int(12.0 * sr)]
    on, hit = find_onset(x, sr)
    out = {"file": name, "art": art, "layer": layer, "rr": rr, "sr": sr,
           "dur_s": len(x) / sr, "onset_ms": 1000.0 * on / sr, "hit_ms": 1000.0 * hit / sr,
           "onset_cut": bool(on < int(0.0003 * sr))}
    level, lev, t, ipk = measure_level(x, sr, on, hit)
    out["level"] = level
    out["attack"] = measure_attack(x, sr, on)
    out["decay"] = measure_decay(lev, t, ipk)
    out["spectra"] = measure_spectra(x, sr, on)
    out["octaves"] = measure_octave_map(x, sr, on)
    parts, info = measure_partials(x, sr, on)
    out["partials"] = parts
    out["partial_info"] = info
    if art in MEMBRANES:
        out["fundamental"] = measure_fundamental(x, sr, on, art)
    out["stereo"] = measure_stereo(x, sr, on)
    out["room"] = measure_room(x, sr, on)
    out["ring"] = ring_stats(x, sr, hit)
    return out


# --------------------------------------------------------------------------------------------
# The fit's score, at the files' own rate and in stereo
# --------------------------------------------------------------------------------------------
# A port of plugins/legacy/drumlin/fit's seven parts (hit, body, level, wave, fine, crest, ring) from
# mono 44.1 kHz to the mid signal at the file's rate, with the ring's fourth span for long
# sounds, and two new parts: stereo (ILD and correlation per band, attack and sustain) and,
# across a piece's layers, velocity (compare()).

RING_SPANS = [(0.005, 0.06), (0.06, 0.25), (0.25, 1.5), (1.5, 6.0)]
RING_SLACK = 10.0
RANK_SLACK = 6.0  # the ring's slack by rank (the fitter's `ring rank`)
TAIL_FROM, TAIL_SIZE, TAIL_HOP, TAIL_FLOOR_DB = 2.0, 4096, 2048, 40.0
# A plate's three further parts (the fitter's `attack`, `wash` and `flutter`), in frames at 48 kHz.
ATTACK_SIZE, ATTACK_HOP, ATTACK_FRAMES, ATTACK_PRE, ATTACK_FLOOR_DB = 128, 24, 33, 48, 40.0
ATTACK_SPANS = (1, 5, 10, 19, 33)  # each span's first frame: to 1 ms after the hit, 3.5, 8 and 15 ms
WASH_FROM, WASH_TO, WASH_FLOOR_DB = 1440, 96000, 50.0
FLUTTER_FROM, FLUTTER_TO, FLUTTER_SIZE, FLUTTER_HOP = 14400, 168000, 1024, 240


def frames_of(x, start, size, hop, count):
    idx = start + hop * np.arange(count)[:, None] + np.arange(size)[None, :] - size // 2
    ok = (idx >= 0) & (idx < len(x))
    return np.where(ok, x[np.clip(idx, 0, len(x) - 1)], 0.0)


def make_bands(sr, size, lo_hz, hi_hz, count):
    bin_hz = sr / size
    lo, hi, last = [], [], -1
    for k in range(count):
        a = lo_hz * (hi_hz / lo_hz) ** (k / count)
        z = lo_hz * (hi_hz / lo_hz) ** ((k + 1) / count)
        l = max(last + 1, int(a / bin_hz))
        h = min(max(l + 1, int(z / bin_hz)), size // 2)
        if l >= h:
            continue
        lo.append(l)
        hi.append(h)
        last = h - 1
    return lo, hi


def energy_map(x, start, frames, size, hop, bands):
    w = 0.5 - 0.5 * np.cos(2 * np.pi * (np.arange(size) + 0.5) / size)
    S = np.abs(np.fft.rfft(frames_of(x, start, size, hop, frames) * w, axis=1)) ** 2
    c = np.concatenate((np.zeros((frames, 1)), np.cumsum(S, axis=1)), axis=1)
    lo, hi = bands
    return 10 * np.log10(c[:, hi] - c[:, lo] + 1e-20)


def fine_spectrum(x, sr, start, stop, n=2048):
    lo, hi = int(150.0 * n / sr), int(20000.0 * n / sr)
    w = 0.5 - 0.5 * np.cos(2 * np.pi * (np.arange(n) + 0.5) / n)
    count = max(1, (stop - start - n) // (n // 4) + 1)
    S = np.abs(np.fft.rfft(frames_of(x, start + n // 2, n, n // 4, count) * w, axis=1)) ** 2
    return 10 * np.log10(S[:, lo:hi].mean(axis=0) + 1e-20)


def prominence(fine, points, sr):
    lo, n = int(150.0 * points / sr), len(fine)
    c = np.concatenate(([0.0], np.cumsum(fine)))
    k = lo + np.arange(n)
    a = np.maximum(0, (k / 1.12).astype(int) - lo)
    b = np.minimum(n, (k * 1.12).astype(int) - lo + 1)
    return fine - (c[b] - c[a]) / np.maximum(1, b - a)


def thirds(points, n, sr):
    """The fine bins' third octaves from 150 Hz, none under eight bins: their edges."""
    lo, edges, hz = int(150.0 * points / sr), [0], 150.0 * 2.0 ** (1 / 3.0)
    while True:
        e = int(hz * points / sr) - lo
        if e >= n:
            break
        if e > edges[-1] + 7:
            edges.append(e)
        hz *= 2.0 ** (1 / 3.0)
    return edges + [n]


def ranked(prom, edges):
    """Prominences sorted within each third octave, the most first."""
    out = prom.copy()
    for a, b in zip(edges[:-1], edges[1:]):
        out[a:b] = np.sort(prom[a:b])[::-1]
    return out


def texture_of(pa, pb, points, sr):
    """How far two spectra's prominences lie apart rank by rank in each third octave from
    500 Hz to 12 kHz: the RMS over the thirds of each one's mean difference (dB). Noise through
    a band spreads 2 to 3 dB and a ride's partials 9 to 13, wherever the partials are."""
    lo, edges = int(150.0 * points / sr), thirds(points, len(pa), sr)
    ra, rb, d = ranked(pa, edges), ranked(pb, edges), []
    for a, b in zip(edges[:-1], edges[1:]):
        if (lo + a) * sr / points < 300.0 or (lo + b) * sr / points > 12000.0:
            continue
        d.append(float(np.mean(np.abs(ra[a:b] - rb[a:b]))))
    return math.sqrt(float(np.mean(np.square(d)))) if d else 0.0


def map_distance(a, b, top, floor_db, weight=None):
    fl = top - floor_db
    d = np.maximum(a, fl) - np.maximum(b, fl)
    if weight is None:
        return float(np.mean(d ** 2))
    w = weight[:, None] if d.ndim == 2 else weight
    return float(np.sum(w * d ** 2) / max(np.sum(w) * (d.shape[1] if d.ndim == 2 else 1), 1e-9))


def hit_at(m):
    return int(np.argmax(np.abs(m) > 0.25 * np.max(np.abs(m))))


def stereo_vector(x, sr, hit):
    """The stereo image at the hit and after it: each band's level difference and six times its
    correlation, and how much each of them counts (all of it when the band holds a hundredth of
    its window's energy or more, none at a ten thousandth: a splash's lowest band is the stand's
    rumble, not the splash)."""
    v, heard = [], []
    for s0, s1, ramp in ((hit, hit + int(0.030 * sr), 0.002),
                         (hit + int(0.060 * sr), min(len(x), hit + int(1.5 * sr)), 0.01)):
        a = stereo_window(x, sr, s0, s1, ramp)
        power = []
        for lo, hi in STEREO_BANDS.values():
            if a is None:
                v += [0.0, 6.0]
                power.append(1.0)
            else:
                v += [band_ild(a[0], a[1], a[2], lo, hi), 6.0 * band_corr(a[0], a[1], a[2], lo, hi)]
                power.append(band_power(np.abs(a[0]) ** 2 + np.abs(a[1]) ** 2, a[2], lo, hi))
        for p in power:
            w = 1.0 if a is None else min(1.0, max(0.0, (db(p / (sum(power) + EPS)) + 40.0) / 20.0))
            heard += [w, w]
    return np.array(v), np.array(heard)


def score_pair(xa, xb, sr, wave_ms=20.0, before=0.01, longest=2.0):
    """Recording xa against render xb ([frames, 2] each): the parts in dB, as the fitter's."""
    a, b = np.mean(xa, axis=1), np.mean(xb, axis=1)
    at, shift = hit_at(a), hit_at(b) - hit_at(a)
    pre = int(before * sr)
    after = min(len(a) - at, int(longest * sr))
    hs, hh = int(round(0.006 * sr / 2)) * 2, max(1, int(round(0.00075 * sr)))
    hit_bands = make_bands(sr, hs, 150.0, 20000.0, 28)
    body_bands = make_bands(sr, 2048, 25.0, 20000.0, 44)
    hit_frames = (pre + int(0.06 * sr)) // hh
    body_frames = max(1, (pre + after) // 256)
    lhop, lwin = int(0.002 * sr), int(0.008 * sr)
    level_frames = max(1, (pre + after) // lhop)
    out = {}
    ha = energy_map(a, at - pre, hit_frames, hs, hh, hit_bands)
    hb = energy_map(b, at - pre + shift, hit_frames, hs, hh, hit_bands)
    out["hit"] = math.sqrt(map_distance(ha, hb, ha.max(), 60.0))
    ba = energy_map(a, at - pre, body_frames, 2048, 256, body_bands)
    bb = energy_map(b, at - pre + shift, body_frames, 2048, 256, body_bands)

    def weigh(frames, hop):
        sec = (np.arange(frames) * hop - pre) / sr
        return np.where(sec < 0, 0.5, 1.0 / (1.0 + np.maximum(sec, 0) / 0.08))
    out["body"] = math.sqrt(map_distance(ba, bb, ba.max(), 70.0, weigh(body_frames, 256)))

    def levels(x, start):
        return 10 * np.log10(np.mean(frames_of(x, start, lwin, lhop, level_frames) ** 2, axis=1) + 1e-20)
    la, lb = levels(a, at - pre), levels(b, at - pre + shift)
    out["level"] = math.sqrt(map_distance(la, lb, la.max(), LEVEL_FLOOR_DB, weigh(level_frames, lhop)))
    n = int(wave_ms * 0.001 * sr)
    k0 = int(0.001 * sr)
    sa = a[max(0, at - k0): at + n]
    sb = b[max(0, at + shift - k0): at + shift + n]
    m = min(len(sa), len(sb))
    out["wave"] = 10.0 * (1.0 - float(np.dot(sa[:m], sb[:m])) /
                          math.sqrt(float(np.dot(sa[:m], sa[:m])) * float(np.dot(sb[:m], sb[:m])) + 1e-30))
    f0, f1 = at + int(0.005 * sr), at + after
    fa, fb = fine_spectrum(a, sr, f0, f1), fine_spectrum(b, sr, f0 + shift, f1 + shift)
    out["fine"] = math.sqrt(map_distance(fa, fb, fa.max(), 60.0))
    ring, textures = 0.0, []
    for s, e in RING_SPANS:
        s0, s1 = at + int(s * sr), min(at + min(len(a) - at, int(6.0 * sr)), at + int(e * sr))
        if s1 - s0 < 512:
            continue
        pts = 1024
        while pts < 8192 and pts * 2 <= s1 - s0:
            pts *= 2
        ra = fine_spectrum(a, sr, s0, s1, pts)
        rb = fine_spectrum(b, sr, s0 + shift, s1 + shift, pts)
        pa, pb = prominence(ra, pts, sr), prominence(rb, pts, sr)
        over = pb - np.maximum(pa, 0.0) - RING_SLACK
        over = np.where((rb >= ra.max() - 50.0) & (over > 0), over, 0.0)
        ring = max(ring, math.sqrt(float(np.sum(over ** 2)) / 8.0))
        if pts == 8192 and s >= 0.06:
            textures.append(texture_of(pa, pb, pts, sr))
    out["ring"] = ring
    # Two parts for a plate's ring, outside the total: the texture of the spans from 60 ms on,
    # and the tail's band levels from 2 s after the hit (when the window reaches that far).
    out["texture"] = math.sqrt(float(np.mean(np.square(textures)))) if textures else 0.0
    tail_frames = max(0, (after - int(TAIL_FROM * sr) - TAIL_SIZE // 2) // TAIL_HOP)
    out["tail"] = 0.0
    if tail_frames > 0:
        tail_bands = make_bands(sr, TAIL_SIZE, 250.0, 16000.0, 12)
        ta = energy_map(a, at + int(TAIL_FROM * sr), tail_frames, TAIL_SIZE, TAIL_HOP, tail_bands)
        tb = energy_map(b, at + int(TAIL_FROM * sr) + shift, tail_frames, TAIL_SIZE, TAIL_HOP, tail_bands)
        out["tail"] = math.sqrt(map_distance(ta, tb, ta.max(), TAIL_FLOOR_DB))
    # Three more, outside the total as well. The attack: seven bands in four spans of the first
    # 15 ms. The wash: the tail's bands from 0.1 s to 2 s. The flutter: how far each third of an
    # octave from 1 to 8 kHz strays from its own smooth decay, six times the difference.
    attack_bands = make_bands(sr, ATTACK_SIZE, 1147.0, 21000.0, 7)

    def spans(x, start):
        p = 10 ** (0.1 * energy_map(x, start, ATTACK_FRAMES, ATTACK_SIZE, ATTACK_HOP, attack_bands))
        return 10 * np.log10(np.array([np.mean(p[f0:f1], axis=0) for f0, f1 in
                                       zip(ATTACK_SPANS[:-1], ATTACK_SPANS[1:])]) + 1e-20)
    aa, ab = spans(a, at - ATTACK_PRE), spans(b, at - ATTACK_PRE + shift)
    out["attack"] = math.sqrt(map_distance(aa, ab, aa.max(), ATTACK_FLOOR_DB))
    wash_frames = max(0, (min(after, WASH_TO) - WASH_FROM - TAIL_SIZE // 2) // TAIL_HOP)
    out["wash"] = 0.0
    if wash_frames > 0:
        wash_bands = make_bands(sr, TAIL_SIZE, 250.0, 16000.0, 12)
        wa = energy_map(a, at + WASH_FROM, wash_frames, TAIL_SIZE, TAIL_HOP, wash_bands)
        wb = energy_map(b, at + WASH_FROM + shift, wash_frames, TAIL_SIZE, TAIL_HOP, wash_bands)
        out["wash"] = math.sqrt(map_distance(wa, wb, wa.max(), WASH_FLOOR_DB))
    flutter_frames = (min(after, FLUTTER_TO) - FLUTTER_FROM - FLUTTER_SIZE // 2) // FLUTTER_HOP
    out["flutter"] = 0.0
    if flutter_frames >= 100:
        flutter_bands = make_bands(sr, FLUTTER_SIZE, 1000.0, 8000.0, 9)
        t = np.linspace(-1.0, 1.0, flutter_frames)

        def flutter(x, start):
            m = energy_map(x, start, flutter_frames, FLUTTER_SIZE, FLUTTER_HOP, flutter_bands)
            fit = np.polynomial.polynomial.polyval(t, np.polynomial.polynomial.polyfit(t, m, 2))
            return np.sqrt(np.mean((m - fit.T) ** 2, axis=0))
        d = 6.0 * (flutter(b, at + FLUTTER_FROM + shift) - flutter(a, at + FLUTTER_FROM))
        out["flutter"] = math.sqrt(float(np.mean(d ** 2)))
    w = int(0.005 * sr)
    count = min(after, int(0.06 * sr)) // w

    def crests(x, start):
        fr = frames_of(x, start + w // 2, w, w, count)
        rms = np.sqrt(np.mean(fr ** 2, axis=1))
        return 20 * np.log10((np.abs(fr).max(axis=1) + 1e-12) / (rms + 1e-12)), 20 * np.log10(rms + 1e-12)
    ca, cla = crests(a, at)
    cb, _ = crests(b, at + shift)
    keep = cla > cla.max() - 30.0
    out["crest"] = math.sqrt(float(np.mean((ca[keep] - cb[keep]) ** 2))) if keep.any() else 0.0
    va, heard = stereo_vector(xa, sr, at)
    vb, _ = stereo_vector(xb, sr, at + shift)
    out["stereo"] = math.sqrt(float(np.sum(heard * (va - vb) ** 2)) / max(float(np.sum(heard)), 1e-9))
    parts = [out[k] for k in ("hit", "body", "level", "fine", "crest", "stereo")]
    out["total"] = float(np.mean(parts)) + out["ring"]
    out["total_with_wave"] = out["total"] + out["wave"]
    return out


# --------------------------------------------------------------------------------------------
# Aggregation: a layer's round-robin hits together
# --------------------------------------------------------------------------------------------

def ring_prominences(x, sr, points_cap=None):
    """A hit's fine spectra and prominences in the ring's spans: [(points, fine, prom)]."""
    mid = np.mean(x, axis=1)
    at = hit_at(mid)
    out = []
    for k, (a, b) in enumerate(RING_SPANS):
        s0, s1 = at + int(a * sr), min(len(mid), at + int(b * sr))
        pts = 1024
        while pts < 8192 and pts * 2 <= s1 - s0:
            pts *= 2
        if points_cap:
            pts = min(pts, points_cap[k]) if points_cap[k] else 0
        if s1 - s0 < 512 or pts == 0:
            out.append(None)
            continue
        fine = fine_spectrum(mid, sr, s0, s1, pts)
        out.append((pts, fine, prominence(fine, pts, sr)))
    return out


def ring_multi_floor(xs, sr, rank_slack=None):
    """The ring of each hit against all the layer's other hits together: a narrow peak counts
    only where it stands further out than in ANY of the others (their prominence's maximum per
    bin, widened a bin either side). A cymbal's real partials differ from hit to hit, so one
    hit against one other rings (5 to 19); against the set it does not. With `rank_slack` (the
    fitter's `ring rank`) a peak is also allowed where it stands out no further than the
    others' peaks of the same rank in its third octave, by more than that slack."""
    first = [ring_prominences(x, sr) for x in xs]
    cap = [min((h[k][0] for h in first if h[k] is not None), default=0)
           if all(h[k] is not None for h in first) else 0 for k in range(len(RING_SPANS))]
    hits = [ring_prominences(x, sr, cap) for x in xs]
    scores = []
    for i, h in enumerate(hits):
        worst = 0.0
        for k in range(len(RING_SPANS)):
            if h[k] is None:
                continue
            others = [g[k] for j, g in enumerate(hits) if j != i and g[k] is not None]
            if not others:
                continue
            ref = np.max([o[2] for o in others], axis=0)
            ref = np.maximum(ref, np.maximum(np.roll(ref, 1), np.roll(ref, -1)))
            top = max(float(o[1].max()) for o in others)
            allow = np.maximum(ref, 0.0) + RING_SLACK
            if rank_slack is not None:
                prom, edges = h[k][2], thirds(h[k][0], len(h[k][2]), sr)
                most = np.max([ranked(o[2], edges) for o in others], axis=0)
                for a, b in zip(edges[:-1], edges[1:]):
                    by_rank = np.empty(b - a)
                    by_rank[np.argsort(-prom[a:b], kind="stable")] = most[a:b]
                    allow[a:b] = np.maximum(allow[a:b], np.maximum(by_rank, 0.0) + rank_slack)
            over = h[k][2] - allow
            over = np.where((h[k][1] >= top - 50.0) & (over > 0), over, 0.0)
            worst = max(worst, math.sqrt(float(np.sum(over ** 2)) / 8.0))
        scores.append(worst)
    return scores


def stat(vals):
    v = np.array([u for u in vals if u is not None and math.isfinite(u)], dtype=float)
    if len(v) == 0:
        return None
    return {"mean": r(v.mean()), "median": r(np.median(v)), "std": r(v.std(ddof=1) if len(v) > 1 else 0.0),
            "min": r(v.min()), "max": r(v.max()), "n": int(len(v))}


def pct_std(vals):
    """Standard deviation of a positive quantity as a percentage (of its log)."""
    v = np.array([u for u in vals if u is not None and u > 0 and math.isfinite(u)], dtype=float)
    return None if len(v) < 2 else r(100.0 * float(np.std(np.log(v), ddof=1)))


def cents_std(vals):
    v = np.array([u for u in vals if u is not None and u > 0 and math.isfinite(u)], dtype=float)
    return None if len(v) < 2 else r(1200.0 * float(np.std(np.log2(v), ddof=1)))


def db_std(vals):
    v = np.array([u for u in vals if u is not None and math.isfinite(u)], dtype=float)
    return None if len(v) < 2 else r(float(np.std(v, ddof=1)))


def power_mean_db(rows):
    rows = [np.array(x, dtype=float) for x in rows if x is not None]
    if not rows:
        return None
    n = min(len(x) for x in rows)
    return r(db(np.mean([10 ** (x[:n] / 10.0) for x in rows], axis=0)), 2)


def cluster_partials(files):
    """Partials that recur across the round-robin hits (within 2.5 %): a real mode is at the
    same frequency in every hit; a noise peak is not."""
    allp = [(p["hz"], i, p) for i, m in enumerate(files) for p in m["partials"]]
    allp.sort(key=lambda u: u[0])
    clusters, cur = [], []
    for hz, i, p in allp:
        if cur and hz > cur[0][0] * 1.025:
            clusters.append(cur)
            cur = []
        cur.append((hz, i, p))
    if cur:
        clusters.append(cur)
    out = []
    for c in clusters:
        hits = {i for _, i, _ in c}
        ps = [p for _, _, p in c]
        frac = len(hits) / len(files)
        med = lambda k: (lambda v: r(float(np.median(v))) if len(v) else None)(
            [p[k] for p in ps if p.get(k) is not None])
        modes = sum(1 for p in ps if p["kind"] == "mode") / len(ps)
        out.append({"hz": med("hz"), "hz_std_cents": cents_std([p["hz"] for p in ps]),
                    "in_hits": r(frac, 2), "bw_hz": med("bw_hz"), "prom_db": med("prom_db"),
                    "rel_db": med("rel_db"), "t_peak_ms": med("t_peak_ms"),
                    "tau_early_ms": med("tau_early_ms"), "tau_late_ms": med("tau_late_ms"),
                    "glide_cents": med("glide_cents"), "ripple_db": med("ripple_db"),
                    "width_ratio": med("width_ratio"),
                    "mode_share": r(modes, 2),
                    "kind": "mode" if (modes >= 0.5 and frac >= 0.6) else "band"})
    out.sort(key=lambda c: (-(c["in_hits"] >= 0.6), -(c["rel_db"] or -99)))
    return out[:16]


def fine_peaks(fine_db):
    """Peaks of the averaged 1/24-octave curve over its own third-octave smoothing: the
    clusters of partials a band of noise should sit on (frequency, how far out, how wide)."""
    x = np.array(fine_db, dtype=float)
    k = np.ones(9) / 9.0  # 9/24 octave
    sm = np.convolve(np.pad(x, 4, mode="edge"), k, "valid")
    d = x - sm
    out = []
    for i in range(2, len(x) - 2):
        if d[i] > 2.0 and x[i] >= x[i - 1] and x[i] >= x[i + 1]:
            a = i
            while a > 0 and d[a] > d[i] / 2:
                a -= 1
            b = i
            while b < len(x) - 1 and d[b] > d[i] / 2:
                b += 1
            out.append({"hz": r(100.0 * 2 ** (i / 24.0), 1), "over_db": r(d[i], 1),
                        "level_db": r(x[i] - x.max(), 1), "width_oct": r((b - a) / 24.0, 3)})
    out.sort(key=lambda p: -p["level_db"])
    return out[:12]


def etc_reflections(etc):
    """Early reflections in an averaged high-band energy-time curve (0.25 ms steps): peaks
    3 dB over the curve's own 4 ms median, later than 0.8 ms after the direct peak."""
    e = np.array(etc, dtype=float)
    i0 = int(np.argmax(e))
    out = []
    for i in range(i0 + 4, len(e) - 2):
        a, b = max(0, i - 8), min(len(e), i + 9)
        med = float(np.median(e[a:b]))
        if e[i] - med > 3.0 and e[i] >= e[i - 1] and e[i] >= e[i + 1]:
            out.append({"delay_ms": r((i - i0) * 0.25, 2), "level_db": r(e[i] - e[i0], 1)})
    return out[:12]


def aggregate_layer(files, wav_dir, sfz):
    files = sorted(files, key=lambda m: m["rr"])
    g = lambda *ks: [reduce_get(m, ks) for m in files]
    art, layer = files[0]["art"], files[0]["layer"]
    out = {"art": art, "layer": layer, "hits": len(files), "files": [m["file"] for m in files]}
    grp = next((sfz[m["file"]] for m in files if m["file"] in sfz), None)
    if grp:
        vt = grp.get("amp_veltrack", 100.0)
        lo, hi = int(grp.get("lovel", 1)), int(grp.get("hivel", 127))
        out["sfz"] = {k: grp[k] for k in ("key", "volume", "amp_veltrack", "lovel", "hivel", "group", "off_by",
                                          "ampeg_release", "seq_length", "locc64", "hicc64") if k in grp}
        out["sfz"].setdefault("volume", 0.0)
        out["sfz"]["mapped_hits"] = sum(1 for m in files if m["file"] in sfz)
        out["sfz"]["vel_centre"] = (lo + hi) / 2.0
        out["sfz"]["gain_at_hivel_db"] = r(sfz_gain_db(vt, hi) + out["sfz"]["volume"])
        out["sfz"]["gain_at_lovel_db"] = r(sfz_gain_db(vt, lo) + out["sfz"]["volume"])
    out["dur_s"] = stat(g("dur_s"))
    out["onset_cut_share"] = r(np.mean([1.0 if m["onset_cut"] else 0.0 for m in files]), 2)
    for sect, keys in (("level", ["peak_db", "rms_active_db", "rms_250ms_db", "rms_1s_db", "crest60_db",
                                  "crest5ms_mean_db", "crest5ms_first_db"]),
                       ("attack", ["rise_10_90_ms", "t_peak_ms"]),
                       ("decay", ["t10_ms", "t20_ms", "t30_ms", "t40_ms", "t60_ms", "end_level_db",
                                  "decay_early_db_s", "decay_late_db_s"]),
                       ("fundamental", ["f0_hz", "f_late_hz", "bend_st_0", "bend_st_10ms", "bend_st_30ms",
                                        "bend_tau_ms", "bend_st_first_period", "f_first_period_hz",
                                        "f0_tau_early_ms", "f0_tau_late_ms", "f0_t_peak_ms"]),
                       ("stereo", sorted({k for m in files for k in m.get("stereo", {})})),
                       ("room", ["c5_db", "c20_db", "c50_db"] +
                        [f"{p}_{b}_s" for p in ("t60_from_t20", "edt") for b in STEREO_BANDS]),
                       ("ring", sorted({k for m in files for k in m.get("ring", {}) if not k.endswith("points")}))):
        out[sect] = {k: stat(g(sect, k)) for k in keys if any(v is not None for v in g(sect, k))}
    # The level before normalization: minus the noise floor, valid plateaus only.
    nz = [-m["level"]["noise_hf_db"] for m in files if m["level"].get("noise_valid")]
    out["level"]["noise_ref_level_db"] = stat(nz)
    out["level"]["noise_valid_share"] = r(len(nz) / len(files), 2)
    out["spectra"] = {
        "third_db": {w: power_mean_db([m["spectra"]["third_db"].get(w) for m in files]) for w in WINDOWS},
        "centroid_hz": {w: stat(g("spectra", "centroid_hz", w)) for w in list(WINDOWS) + ["first250"]},
        "hf_lf_db": {w: stat(g("spectra", "hf_lf_db", w)) for w in list(WINDOWS) + ["first250"]},
        "tilt_db_oct": {w: stat(g("spectra", "tilt_db_oct", w)) for w in WINDOWS},
        "fine24_db": power_mean_db([m["spectra"].get("fine24_db") for m in files])}
    if out["spectra"]["fine24_db"]:
        out["spectra"]["clusters"] = fine_peaks(out["spectra"]["fine24_db"])
    oc = {}
    for key in ("peak_db", "t_peak_ms", "t20_ms", "t40_ms", "early_db_s", "late_db_s"):
        oc[key] = [(lambda s: None if s is None else s["median"])(stat([m["octaves"][key][b] for m in files]))
                   for b in range(len(OCT_CENTRES))]
    oc["level_db"] = [[(lambda s: None if s is None else s["mean"])(
        stat([m["octaves"]["level_db"][b][k] for m in files])) for k in range(len(MAP_TIMES))]
        for b in range(len(OCT_CENTRES))]
    out["octaves"] = oc
    out["partials"] = cluster_partials(files)
    etcs = [m["room"].get("etc_high_db") for m in files if m["room"].get("etc_high_db") is not None]
    if etcs:
        out["room"]["etc_high_db"] = power_mean_db(etcs)
        out["room"]["reflections"] = etc_reflections(out["room"]["etc_high_db"])
    # Hit-to-hit variation: what Humanize is calibrated to.
    out["variation"] = {
        "hits": len(files),
        "rms_250ms_db": db_std(g("level", "rms_250ms_db")),
        "rms_active_db": db_std(g("level", "rms_active_db")),
        "noise_ref_level_db": db_std(nz) if len(nz) >= 3 else None,
        "crest60_db": db_std(g("level", "crest60_db")),
        "f0_cents": cents_std(g("fundamental", "f_late_hz")) if art in MEMBRANES else None,
        "f0_peak_cents": cents_std(g("fundamental", "f0_hz")) if art in MEMBRANES else None,
        "bend_st": db_std(g("fundamental", "bend_st_10ms")) if art in MEMBRANES else None,
        "centroid_pct": pct_std(g("spectra", "centroid_hz", "first250")),
        "hit_centroid_pct": pct_std(g("spectra", "centroid_hz", "hit")),
        "hit_hf_lf_db": db_std(g("spectra", "hf_lf_db", "hit")),
        "body_hf_lf_db": db_std(g("spectra", "hf_lf_db", "body")),
        "decay_t20_pct": pct_std(g("decay", "t20_ms")),
        "decay_t40_pct": pct_std(g("decay", "t40_ms")),
        "rise_pct": pct_std(g("attack", "rise_10_90_ms")),
        "ild_10ms_db": db_std(g("stereo", "ild_10ms_db")),
        "ild_sustain_db": db_std(g("stereo", "ild_sustain_db")),
        "itd_ms": db_std(g("stereo", "itd_ms")),
        "third_body_db": (lambda rows: r(float(np.mean(np.std(rows, axis=0, ddof=1)[6:27])))
                          if len(rows) > 1 else None)(
            np.array([m["spectra"]["third_db"]["body"] for m in files if "body" in m["spectra"]["third_db"]])),
    }
    # The floor: each hit scored against the next, as a render would be against it.
    if wav_dir and len(files) >= 2:
        parts = defaultdict(list)
        pairs = list(zip(files[:-1], files[1:]))[:8]
        for a, b in pairs:
            xa, sr = read_wav(os.path.join(wav_dir, a["file"]))
            xb, _ = read_wav(os.path.join(wav_dir, b["file"]))
            for k, v in score_pair(xa[: 12 * sr], xb[: 12 * sr], sr).items():
                parts[k].append(v)
        out["floor"] = {k: {"mean": r(np.mean(v)), "min": r(np.min(v)), "max": r(np.max(v))}
                        for k, v in parts.items()}
        out["floor"]["pairs"] = len(pairs)
        if len(files) >= 3:
            xs = []
            for m in files[:12]:
                xx, sr = read_wav(os.path.join(wav_dir, m["file"]))
                xs.append(xx[: 12 * sr])
            rm = ring_multi_floor(xs, sr)
            out["floor"]["ring_multi"] = {"mean": r(np.mean(rm)), "min": r(np.min(rm)), "max": r(np.max(rm))}
    return out


def reduce_get(m, keys):
    for k in keys:
        if not isinstance(m, dict) or k not in m:
            return None
        m = m[k]
    return m


def _measure_job(args):
    path, art, layer, rr = args
    try:
        return measure_file(path, art, layer, rr)
    except Exception as e:  # one bad file must not lose the run
        return {"file": os.path.basename(path), "error": f"{type(e).__name__}: {e}"}


def _aggregate_job(args):
    return aggregate_layer(*args)


def jsonable(o):
    if isinstance(o, dict):
        return {k: jsonable(v) for k, v in o.items()}
    if isinstance(o, (list, tuple)):
        return [jsonable(v) for v in o]
    if isinstance(o, np.ndarray):
        return [jsonable(v) for v in o.tolist()]
    if isinstance(o, (np.floating, float)):
        return r(float(o))
    if isinstance(o, (np.integer,)):
        return int(o)
    if isinstance(o, np.bool_):
        return bool(o)
    return o


def cmd_measure(a):
    names = sorted(f for f in os.listdir(a.wav_dir) if f.lower().endswith(".wav"))
    jobs, skipped = [], []
    for n in names:
        p = parse_name(n)
        if p:
            jobs.append((os.path.join(a.wav_dir, n),) + p)
        else:
            skipped.append(n)
    sfz, groups = parse_sfz(a.sfz) if a.sfz else ({}, [])
    with ProcessPoolExecutor(a.jobs) as ex:
        files = list(ex.map(_measure_job, jobs, chunksize=4))
    errors = [m for m in files if "error" in m]
    files = [m for m in files if "error" not in m]
    layers = defaultdict(list)
    for m in files:
        layers[(m["art"], m["layer"])].append(m)
    keys = sorted(layers, key=lambda k: (k[0], LAYER_ORDER.index(k[1])))
    with ProcessPoolExecutor(a.jobs) as ex:
        aggs = list(ex.map(_aggregate_job, [(layers[k], a.wav_dir, sfz) for k in keys]))
    result = {
        "schema": "drumlin.measurements.v1",
        "source": {"dir": os.path.basename(os.path.normpath(a.wav_dir)), "files": len(names), "measured": len(files),
                   "unparsed": skipped, "errors": errors, "sfz_regions": len(sfz),
                   "unmapped_in_sfz": sorted(m["file"] for m in files if sfz and m["file"] not in sfz),
                   "sfz_missing_files": sorted(s for s in sfz if s not in set(names))},
        "axes": {"third_centres_hz": r(THIRD_CENTRES, 1), "octave_centres_hz": OCT_CENTRES,
                 "map_times_s": MAP_TIMES, "windows_s": WINDOWS, "fine24_from_hz": 100.0,
                 "stereo_bands_hz": STEREO_BANDS, "etc_step_ms": 0.25,
                 "signs": "ILD > 0: left louder; ITD > 0: left first"},
        "sfz_groups": groups,
        "layers": {f"{k[0]}/{k[1]}": v for k, v in zip(keys, aggs)},
        "files": {m["file"]: {k: v for k, v in m.items() if k != "file"} for m in files},
    }
    # The per-file ETC and fine curves are in the layers; drop them per file to keep this small.
    for m in result["files"].values():
        m["room"].pop("etc_high_db", None)
        m["spectra"].pop("fine24_db", None)
    with open(a.out, "w") as fh:
        json.dump(jsonable(result), fh, separators=(",", ":"))
    print(f"{len(files)} files in {len(aggs)} layers -> {a.out} ({os.path.getsize(a.out) / 1e6:.1f} MB)"
          f"{'; unparsed: ' + ', '.join(skipped) if skipped else ''}"
          f"{'; ERRORS: ' + str(errors) if errors else ''}")


def cmd_file(a):
    print(json.dumps(jsonable(measure_file(a.wav)), indent=1))


def cmd_score(a):
    xa, sr = read_wav(a.ref)
    xb, sr2 = read_wav(a.render)
    if sr != sr2:
        sys.exit(f"rates differ: {sr} and {sr2}")
    for k, v in score_pair(xa, xb, sr, longest=a.longest).items():
        print(f"{k:16s} {v:7.3f}")


# --------------------------------------------------------------------------------------------
# compare: reference against render, layer by layer
# --------------------------------------------------------------------------------------------

COMPARE_ROWS = [
    ("rms 250 ms dB", ("level", "rms_250ms_db", "mean")), ("crest dB", ("level", "crest60_db", "mean")),
    ("rise ms", ("attack", "rise_10_90_ms", "median")), ("t20 ms", ("decay", "t20_ms", "median")),
    ("t40 ms", ("decay", "t40_ms", "median")), ("f0 Hz", ("fundamental", "f_late_hz", "median")),
    ("bend st", ("fundamental", "bend_st_10ms", "median")),
    ("centroid Hz", ("spectra", "centroid_hz", "first250", "mean")),
    ("hit hf/lf dB", ("spectra", "hf_lf_db", "hit", "mean")),
    ("body hf/lf dB", ("spectra", "hf_lf_db", "body", "mean")),
    ("ILD dB", ("stereo", "ild_10ms_db", "mean")), ("ITD ms", ("stereo", "itd_ms", "median")),
    ("corr mid sus", ("stereo", "corr_sustain_mid", "mean")),
    ("corr high sus", ("stereo", "corr_sustain_high", "mean")),
]


def velocity_term(ref_layers, ren_layers):
    """Across a piece's layers: how the render's level, brightness and bend move with the
    strike against how the recording's do (each re the hardest layer), RMS in dB."""
    d = []
    top = ref_layers[-1]
    rtop = ren_layers.get(top["layer"])
    if rtop is None:
        return None
    for lay in ref_layers[:-1]:
        ren = ren_layers.get(lay["layer"])
        if ren is None:
            continue
        for path, scale in ((("spectra", "hf_lf_db", "hit", "mean"), 1.0),
                            (("spectra", "hf_lf_db", "body", "mean"), 1.0),
                            (("fundamental", "bend_st_10ms", "median"), 6.0),
                            (("level", "crest60_db", "mean"), 1.0)):
            v = [reduce_get(x, path) for x in (lay, top, ren, rtop)]
            if None in v:
                continue
            d.append(scale * ((v[0] - v[1]) - (v[2] - v[3])))
        c = [reduce_get(x, ("spectra", "centroid_hz", "first250", "mean")) for x in (lay, top, ren, rtop)]
        if None not in c and min(c) > 0:
            d.append(6.0 * (math.log2(c[0] / c[1]) - math.log2(c[2] / c[3])))
    return math.sqrt(float(np.mean(np.square(d)))) if d else None


def cmd_compare(a):
    ref = json.load(open(a.ref))["layers"]
    ren = json.load(open(a.render))["layers"]
    arts = defaultdict(list)
    for k, v in ref.items():
        arts[v["art"]].append(v)
    for art, lays in arts.items():
        lays.sort(key=lambda v: LAYER_ORDER.index(v["layer"]))
        got = {v["layer"]: ren[f"{art}/{v['layer']}"] for v in lays if f"{art}/{v['layer']}" in ren}
        if not got:
            continue
        print(f"\n== {art}")
        for lay in lays:
            if lay["layer"] not in got:
                continue
            print(f"  {lay['layer']:5s} {'':14s} {'ref':>9s} {'render':>9s} {'diff':>8s}")
            for label, path in COMPARE_ROWS:
                x, y = reduce_get(lay, path), reduce_get(got[lay["layer"]], path)
                if x is None or y is None:
                    continue
                print(f"        {label:14s} {x:9.2f} {y:9.2f} {y - x:+8.2f}")
            tr, tn = lay["spectra"]["third_db"].get("body"), got[lay["layer"]]["spectra"]["third_db"].get("body")
            if tr and tn:
                dd = np.array(tn) - np.array(tr)
                dd -= np.mean(dd[6:27])
                print(f"        {'body 1/3-oct rms':14s} {'':9s} {'':9s} {float(np.sqrt(np.mean(dd[6:27] ** 2))):8.2f}")
        vt = velocity_term(lays, got)
        if vt is not None:
            print(f"  velocity term {vt:.2f} dB")


# CURVES-BEGIN
# --------------------------------------------------------------------------------------------
# curves: the compact anchors the engine is written from; summary: the tables
# --------------------------------------------------------------------------------------------

# Generic descriptions only: no maker or model names leave this kit.
PIECES = {
    "kick": ("kick", "18x18 birch stave kick, harder beater"),
    "kick2": ("kick", "18x18 birch stave kick, rounder and deader"),
    "snare": ("snare", "14x5 birch stave snare with mahogany stripes, wires on"),
    "snareOFF": ("snare", "14x5 stave snare, wires off"),
    "snareStick": ("snare", "14x5 stave snare, cross-stick"),
    "snare2": ("snare", "14x6 birch and mahogany stave snare, dry head, wires on"),
    "snare2OFF": ("snare", "14x6 stave snare, wires off"),
    "hiTom": ("tom", "12x7 birch stave rack tom"),
    "loTom": ("tom", "14x14 birch stave floor tom"),
    "hihatClosed": ("hat", "14 inch hi-hat, closed"),
    "hihatOpen": ("hat", "14 inch hi-hat, open"),
    "hihatFoot": ("hat", "14 inch hi-hat, foot chick"),
    "hihatFootStomp": ("hat", "14 inch hi-hat, foot splash"),
    "ride1": ("ride", "20 inch bright medium ride, bow"),
    "ride1Bell": ("ride", "20 inch bright medium ride, bell"),
    "ride2": ("ride", "20 inch dark medium ride, bow"),
    "ride2Bell": ("ride", "20 inch dark medium ride, bell"),
    "ride2Crash": ("ride", "20 inch dark medium ride, crashed on the edge"),
    "ride2CrashChoke": ("choke", "20 inch dark ride, hand choke"),
    "crash1": ("crash", "18 inch medium crash"),
    "crash1Choke": ("choke", "18 inch medium crash, hand choke"),
    "crash2": ("crash", "20 inch thin crash"),
    "crash2Choke": ("choke", "20 inch thin crash, hand choke"),
    "crash3": ("crash", "16 inch crash"),
    "china1": ("crash", "20 inch china"),
    "china1Choke": ("choke", "20 inch china, hand choke"),
    "china2": ("crash", "18 inch china"),
    "china2Choke": ("choke", "18 inch china, hand choke"),
    "splash1": ("crash", "8 inch splash"),
    "bellchime": ("perc", "6 inch accent bell cymbal"),
    "cowbell": ("perc", "cowbell"),
}
for _i in range(1, 8):
    PIECES[f"hihatSemiOpen{_i}"] = ("hat", f"14 inch hi-hat, semi-open step {_i} of 7")
HAT_STEPS = ["hihatClosed"] + [f"hihatSemiOpen{i}" for i in range(1, 8)] + ["hihatOpen"]
PIECE_ORDER = ["kick", "kick2", "snare", "snareOFF", "snareStick", "snare2", "snare2OFF", "hiTom", "loTom"] + \
    HAT_STEPS + ["hihatFoot", "hihatFootStomp", "ride1", "ride1Bell", "ride2", "ride2Bell", "ride2Crash",
                 "crash1", "crash2", "crash3", "china1", "china2", "splash1", "bellchime", "cowbell",
                 "crash1Choke", "crash2Choke", "china1Choke", "china2Choke", "ride2CrashChoke"]
DRUM_ID = {"kick": "kick", "kick2": "kick", "snare": "snare1", "snareOFF": "snare1", "snare2": "snare2",
           "snare2OFF": "snare2", "hiTom": "hiTom", "loTom": "loTom"}
DRY = ["snareStick/F", "hihatClosed/P", "hihatClosed/F", "hihatFoot/MP", "cowbell/P", "cowbell/MP", "cowbell/FF",
       "snareOFF/P", "snareOFF/F", "snare2OFF/P", "snare2OFF/F", "kick/P", "kick/F", "kick/FF", "kick2/P",
       "kick2/F", "kick2/FF", "snare/Ghost", "snare2/Ghost"]


def G(d, *ks):
    return reduce_get(d, ks)


def layers_of(L, art):
    out = [v for v in L.values() if v["art"] == art]
    return sorted(out, key=lambda v: LAYER_ORDER.index(v["layer"]))


def top_layer(L, art):
    ls = layers_of(L, art)
    return ls[-1] if ls else None


def pan_of(ild_db):
    """A constant-power pan position (-100 left .. 100 right) that gives this level difference."""
    if ild_db is None:
        return None
    return r(100.0 * ((4.0 / math.pi) * math.atan(10 ** (-ild_db / 20.0)) - 1.0), 1)


def ref_level(v):
    """A layer's level before normalization (dB, arbitrary zero) where its floor is trusted."""
    if v["level"].get("noise_valid_share", 0) < 0.6:
        return None
    return G(v, "level", "noise_ref_level_db", "median")


def build_curves(M):
    L = M["layers"]
    ax = M["axes"]
    C = {"schema": "drumlin.synthesis_curves.v1",
         "note": "Numbers measured from the reference overheads: anchors, rates and smoothed band "
                 "levels. No audio, spectra of single hits or impulse responses. Interpolate between "
                 "anchors; never play a table back.",
         "axes": {k: ax[k] for k in ("third_centres_hz", "octave_centres_hz", "map_times_s", "signs")},
         "pieces": {a: {"family": PIECES[a][0], "is": PIECES[a][1]} for a in PIECE_ORDER if top_layer(L, a)}}
    funds = {}
    for a in MEMBRANES:
        t = top_layer(L, a)
        if t:
            funds[a] = G(t, "fundamental", "f0_hz", "median")
    # --- velocity: each piece's layers as anchors over the strike
    vel = {}
    for a in PIECE_ORDER:
        ls = layers_of(L, a)
        if not ls:
            continue
        top = ls[-1]
        rows = []
        for v in ls:
            s = v.get("sfz", {})
            ref, reft = ref_level(v), ref_level(top)
            rows.append({
                "layer": v["layer"], "hits": v["hits"], "vel_lo": s.get("lovel"), "vel_hi": s.get("hivel"),
                "sfz_volume_db": s.get("volume"), "sfz_gain_at_hivel_db": s.get("gain_at_hivel_db"),
                "level_re_top_db": None if ref is None or reft is None else r(ref - reft, 1),
                "rms_250ms_db": G(v, "level", "rms_250ms_db", "mean"), "crest60_db": G(v, "level", "crest60_db", "mean"),
                "rise_ms": G(v, "attack", "rise_10_90_ms", "median"),
                "centroid_hz": G(v, "spectra", "centroid_hz", "first250", "mean"),
                "hit_centroid_hz": G(v, "spectra", "centroid_hz", "hit", "mean"),
                "hit_hf_lf_db": G(v, "spectra", "hf_lf_db", "hit", "mean"),
                "body_hf_lf_db": G(v, "spectra", "hf_lf_db", "body", "mean"),
                "hit_tilt_db_oct": G(v, "spectra", "tilt_db_oct", "hit", "mean"),
                "bend_st_10ms": G(v, "fundamental", "bend_st_10ms", "median"),
                "bend_st_first_period": G(v, "fundamental", "bend_st_first_period", "median"),
                "bend_tau_ms": G(v, "fundamental", "bend_tau_ms", "median"),
                "f0_tau_early_ms": G(v, "fundamental", "f0_tau_early_ms", "median"),
                "f0_tau_late_ms": G(v, "fundamental", "f0_tau_late_ms", "median"),
                "t20_ms": G(v, "decay", "t20_ms", "median"), "t40_ms": G(v, "decay", "t40_ms", "median"),
                "t60_ms": G(v, "decay", "t60_ms", "median")})
        vel[a] = rows
    C["velocity"] = vel
    # --- membranes: fundamental, modes (ratios), sympathetic guests
    mem = {}
    for a in MEMBRANES:
        t = top_layer(L, a)
        if not t:
            continue
        f0 = funds[a]
        modes = []
        for p in sorted(t["partials"], key=lambda p: p["hz"]):
            if p["in_hits"] < 0.6 or p["hz"] > 1600:
                continue
            guest = next((b for b, fb in funds.items() if DRUM_ID[b] != DRUM_ID[a] and fb
                          and abs(p["hz"] / fb - 1) < 0.015), None)
            modes.append({"hz": p["hz"], "ratio": r(p["hz"] / f0, 3), "rel_db": p["rel_db"], "kind": p["kind"],
                          "tau_early_ms": p["tau_early_ms"], "tau_late_ms": p["tau_late_ms"],
                          "bw_hz": p["bw_hz"], "hz_std_cents": p["hz_std_cents"], "guest_of": guest})
        mem[a] = {"f0_hz": f0, "f0_tau_early_ms": G(t, "fundamental", "f0_tau_early_ms", "median"),
                  "f0_tau_late_ms": G(t, "fundamental", "f0_tau_late_ms", "median"),
                  "f0_t_peak_ms": G(t, "fundamental", "f0_t_peak_ms", "median"), "modes": modes,
                  "octave_t20_ms": t["octaves"]["t20_ms"], "octave_t40_ms": t["octaves"]["t40_ms"],
                  "octave_peak_db": t["octaves"]["peak_db"],
                  "third_db": {w: t["spectra"]["third_db"].get(w) for w in WINDOWS}}
    C["membranes"] = mem
    # --- toms: the two measured drums and the four keys they are scaled to
    hi, lo = mem.get("hiTom"), mem.get("loTom")
    if hi and lo:
        def tomrow(name, key, inch, frac, measured):
            # frac: 0 at the 14 inch floor tom, 1 at the 12 inch rack tom, in log frequency
            # Pitch follows frac; everything else stops at the measured drums (no extrapolating).
            fc = min(max(frac, 0.0), 1.0)
            lerp = lambda x, y: None if x is None or y is None else x + (y - x) * fc
            geo = lambda x, y, f=None: None if not x or not y else x * (y / x) ** (fc if f is None else f)
            vh, vl = vel["hiTom"][-1], vel["loTom"][-1]
            return {"key": key, "name": name, "shell_inches": inch, "measured": measured,
                    "f0_hz": r(geo(lo["f0_hz"], hi["f0_hz"], frac), 1),
                    "f0_tau_late_ms": r(geo(lo["f0_tau_late_ms"], hi["f0_tau_late_ms"]), 0),
                    "bend_st_10ms_ff": r(lerp(vl["bend_st_10ms"], vh["bend_st_10ms"]), 2),
                    "bend_tau_ms_ff": r(geo(vl["bend_tau_ms"], vh["bend_tau_ms"]), 0),
                    "rise_ms": r(geo(vl["rise_ms"], vh["rise_ms"]), 1),
                    "centroid_hz_ff": r(geo(vl["centroid_hz"], vh["centroid_hz"]), 0),
                    "ild_db": r(lerp(G(top_layer(L, "loTom"), "stereo", "ild_10ms_db", "mean"),
                                     G(top_layer(L, "hiTom"), "stereo", "ild_10ms_db", "mean")), 1)}
        C["toms"] = {"law": "log-linear in frequency between the measured 14 inch (frac 0) and 12 inch "
                            "(frac 1) drums; the high tom extrapolates a fourth above the rack tom",
                     "keys": [tomrow("tom_floor", 41, "14x14", 0.0, True),
                              tomrow("tom_low", 45, "13x9 (virtual)", 0.5, False),
                              tomrow("tom_mid", 47, "12x7", 1.0, True),
                              tomrow("tom_high", 50, "10x6.5 (virtual)",
                                     1.0 + (5.0 / 12.0) / math.log2(hi["f0_hz"] / lo["f0_hz"]), False)]}
    # --- snare wires: on minus off, band by band and span by span
    wires = {}
    for on, off in (("snare", "snareOFF"), ("snare2", "snare2OFF")):
        a, b = L.get(f"{on}/F"), L.get(f"{off}/F")
        if not a or not b:
            continue
        ra, rb = ref_level(a), ref_level(b)
        shift = (ra - rb) if ra is not None and rb is not None else 0.0
        diff = {}
        for w in WINDOWS:
            x, y = a["spectra"]["third_db"].get(w), b["spectra"]["third_db"].get(w)
            if x and y:
                diff[w] = r(np.array(x) - np.array(y) + shift, 1)
        body = np.array(a["spectra"]["third_db"]["body"])
        wire_band = [None if d < 10.0 else r(lv - float(np.max(body[np.array(diff["body"]) >= 10.0])), 1)
                     for lv, d in zip(body, diff["body"])]
        exc = []
        for v in layers_of(L, on):
            o = v["octaves"]
            exc.append({"layer": v["layer"], "vel_centre": G(v, "sfz", "vel_centre"),
                        "body_hf_lf_db": G(v, "spectra", "hf_lf_db", "body", "mean"),
                        "hit_hf_lf_db": G(v, "spectra", "hf_lf_db", "hit", "mean"),
                        "wire_4k_minus_shell_250_peak_db": r(o["peak_db"][6] - o["peak_db"][2], 1),
                        "wire_t_peak_ms_4k": o["t_peak_ms"][6], "wire_t20_ms_4k": o["t20_ms"][6],
                        "wire_t40_ms_4k": o["t40_ms"][6], "wire_t20_ms_8k": o["t20_ms"][7],
                        "wire_t40_ms_8k": o["t40_ms"][7]})
        wires[on] = {"level_shift_applied_db": r(shift, 1), "on_minus_off_third_db": diff,
                     "wire_band_shape_body_db": wire_band, "by_layer": exc,
                     "off_t20_ms_octaves": b["octaves"]["t20_ms"], "on_t20_ms_octaves": a["octaves"]["t20_ms"],
                     "off_t40_ms_octaves": b["octaves"]["t40_ms"], "on_t40_ms_octaves": a["octaves"]["t40_ms"]}
    C["snare_wires"] = wires
    # --- hi-hat: the nine steps from closed to open, soft and hard
    def metal(v):
        o = v["octaves"]
        return {"layer": v["layer"], "hits": v["hits"], "t20_ms": G(v, "decay", "t20_ms", "median"),
                "t40_ms": G(v, "decay", "t40_ms", "median"), "t60_ms": G(v, "decay", "t60_ms", "median"),
                "rise_ms": G(v, "attack", "rise_10_90_ms", "median"),
                "centroid_hz": {w: G(v, "spectra", "centroid_hz", w, "mean") for w in ("hit", "early", "body", "tail")},
                "rms_250ms_db": G(v, "level", "rms_250ms_db", "mean"), "rms_1s_db": G(v, "level", "rms_1s_db", "mean"),
                "octave_peak_db": o["peak_db"], "octave_t_peak_ms": o["t_peak_ms"], "octave_t20_ms": o["t20_ms"],
                "octave_t40_ms": o["t40_ms"], "octave_late_db_s": o["late_db_s"], "octave_level_db": o["level_db"],
                "third_db": {w: v["spectra"]["third_db"].get(w) for w in WINDOWS},
                "clusters": v["spectra"].get("clusters", [])[:8],
                "modes": [{"hz": p["hz"], "rel_db": p["rel_db"], "tau_late_ms": p["tau_late_ms"],
                           "bw_hz": p["bw_hz"], "prom_db": p["prom_db"]}
                          for p in v["partials"] if p["kind"] == "mode" and p["in_hits"] >= 0.6
                          and (p["rel_db"] or -99) >= -25.0],
                "ring_p99_db": [G(v, "ring", f"span{k}_p99_db", "mean") for k in range(4)]}
    C["hihat"] = {"steps": [{"step": i, "openness": r(i / 8.0, 3), "art": a,
                             "layers": [metal(v) for v in layers_of(L, a)]} for i, a in enumerate(HAT_STEPS)],
                  "foot_chick": [metal(v) for v in layers_of(L, "hihatFoot")],
                  "foot_splash": [metal(v) for v in layers_of(L, "hihatFootStomp")]}
    C["cymbals"] = {a: [metal(v) for v in layers_of(L, a)] for a in PIECE_ORDER
                    if PIECES[a][0] in ("ride", "crash", "perc") and layers_of(L, a)}
    # --- chokes: the hand's damping, band by band
    chokes = {}
    for c, o in (("crash1Choke", "crash1"), ("crash2Choke", "crash2"), ("china1Choke", "china1"),
                 ("china2Choke", "china2"), ("ride2CrashChoke", "ride2Crash")):
        v, u = top_layer(L, c), top_layer(L, o)
        if not v or not u:
            continue
        rate = lambda t: None if not t else r(20000.0 / t, 0)
        chokes[o] = {"grab_t_peak_ms": G(v, "attack", "t_peak_ms", "median"),
                     "grab_rise_ms": G(v, "attack", "rise_10_90_ms", "median"),
                     "sfz_choke_volume_db": G(v, "sfz", "volume"), "sfz_open_volume_db": G(u, "sfz", "volume"),
                     "sfz_open_release_s": G(u, "sfz", "ampeg_release"),
                     "choked_t20_ms": G(v, "decay", "t20_ms", "median"), "choked_t40_ms": G(v, "decay", "t40_ms", "median"),
                     "open_t20_ms": G(u, "decay", "t20_ms", "median"), "open_t40_ms": G(u, "decay", "t40_ms", "median"),
                     "choked_octave_db_s": [rate(t) for t in v["octaves"]["t20_ms"]],
                     "open_octave_db_s": [rate(t) for t in u["octaves"]["t20_ms"]],
                     "choked_octave_t_peak_ms": v["octaves"]["t_peak_ms"],
                     "choked_octave_peak_db": v["octaves"]["peak_db"],
                     "choked_centroid_hz": G(v, "spectra", "centroid_hz", "first250", "mean"),
                     "open_centroid_hz": G(u, "spectra", "centroid_hz", "first250", "mean")}
    C["chokes"] = chokes
    # --- the stage: where each piece sits between the two microphones
    stage = {}
    for a in PIECE_ORDER:
        t = top_layer(L, a)
        if not t:
            continue
        s = t["stereo"]
        m = lambda k, q="mean": G(s, k, q)
        stage[a] = {"ild_direct_db": m("ild_10ms_db"),
                    "ild_direct_bands_db": [m(f"ild_10ms_{b}_db") for b in STEREO_BANDS],
                    "ild_sustain_db": m("ild_sustain_db"),
                    "ild_sustain_bands_db": [m(f"ild_sustain_{b}_db") for b in STEREO_BANDS],
                    "onset_lr_ms": m("onset_lr_ms", "median"), "onset_lr_std_ms": m("onset_lr_ms", "std"),
                    "xcorr_itd_ms": m("itd_ms", "median"),
                    "corr_attack": [m(f"corr_attack_{b}") for b in STEREO_BANDS],
                    "corr_sustain": [m(f"corr_sustain_{b}") for b in STEREO_BANDS],
                    "pan_pct": pan_of(m("ild_sustain_db") if PIECES[a][0] in ("ride", "crash", "choke")
                                      else m("ild_10ms_db"))}
    C["stage"] = stage
    # --- the room: an upper bound per band from the driest sources' late decay
    t60 = []
    for b in range(len(OCT_CENTRES)):
        cand = sorted(-60.0 / s for k in DRY if k in L for s in [L[k]["octaves"]["late_db_s"][b]]
                      if s is not None and s < -20.0)
        t60.append(r(cand[1] if len(cand) > 1 else (cand[0] if cand else None), 2))
    refl = defaultdict(list)
    for k, v in L.items():
        if v["art"] in MEMBRANES or v["art"] in ("snareStick", "cowbell"):
            for x in v["room"].get("reflections", []):
                for lo_, hi_ in ((0.8, 3.0), (3.0, 7.5), (7.5, 15.0), (15.0, 25.0), (25.0, 45.0)):
                    if lo_ <= x["delay_ms"] < hi_:
                        refl[(lo_, hi_)].append(x)
    C["room"] = {
        "t60_upper_bound_s_octaves": t60,
        "how": "second-fastest late decay (-10 .. -35 dB) of each octave band over the short, dry sources; "
               "the room cannot ring longer than this, and may ring less",
        "clarity_db": {k: {q: G(L[k], "room", q, "median") for q in ("c5_db", "c20_db", "c50_db")}
                       for k in ("snareStick/F", "hihatClosed/P", "hihatClosed/F", "cowbell/P", "snareOFF/F", "kick/FF")
                       if k in L},
        "reflections": [{"window_ms": list(w), "delay_ms": r(np.median([x["delay_ms"] for x in xs]), 2),
                         "level_db": r(np.median([x["level_db"] for x in xs]), 1), "seen_in_layers": len(xs)}
                        for w, xs in sorted(refl.items())],
        "etc_high_db": {k: L[k]["room"].get("etc_high_db") for k in ("snareStick/F", "snareOFF/F", "kick/FF", "hiTom/FF")
                        if k in L}}
    # --- humanize: the spread between hits of one layer, per family (medians over layers)
    fam = defaultdict(lambda: defaultdict(list))
    for k, v in L.items():
        f_ = PIECES.get(v["art"], ("other",))[0]
        if v["hits"] < 4 or f_ == "choke":
            continue
        va = v["variation"]
        t = next((p for p in v["partials"] if G(v, "fundamental", "f0_hz", "median") and
                  abs(p["hz"] / G(v, "fundamental", "f0_hz", "median") - 1) < 0.03), None)
        for key, val in (("level_db", va.get("noise_ref_level_db")), ("shape_rms_db", va.get("rms_250ms_db")),
                         ("crest_db", va.get("crest60_db")), ("pitch_cents", t["hz_std_cents"] if t else None),
                         ("bend_st", va.get("bend_st") if v["art"] not in ("snare2", "snare2OFF") else None),
                         ("centroid_pct", va.get("centroid_pct")), ("hit_centroid_pct", va.get("hit_centroid_pct")),
                         ("hit_brightness_db", va.get("hit_hf_lf_db")), ("body_brightness_db", va.get("body_hf_lf_db")),
                         ("decay_pct", va.get("decay_t20_pct")), ("decay_t40_pct", va.get("decay_t40_pct")),
                         ("ild_db", va.get("ild_10ms_db")), ("ild_sustain_db", va.get("ild_sustain_db")),
                         ("band_levels_db", va.get("third_body_db"))):
            if val is not None:
                fam[f_][key].append(val)
    C["humanize"] = {"what": "standard deviation between round-robin hits of one layer; 100 % Humanize",
                     "families": {f_: {k: r(float(np.median(v)), 2) for k, v in d.items()} for f_, d in fam.items()},
                     "note": "level_db is from each hit's own noise floor (files are peak-normalized) and "
                             "includes about 0.5-1 dB of estimation error; pitch_cents is the sustained "
                             "fundamental's spread, at the analysis's resolution (2-4 cents)"}
    # --- the mix: what each piece's top layer sat at
    snare_ref = ref_level(L["snare/FF"]) if "snare/FF" in L else None
    C["mix"] = {a: {"sfz_volume_db": G(top_layer(L, a), "sfz", "volume"),
                    "level_re_snare_db": (lambda x: None if x is None or snare_ref is None else r(x - snare_ref, 1))(
                        ref_level(top_layer(L, a))),
                    "rms_250ms_db": G(top_layer(L, a), "level", "rms_250ms_db", "mean")}
                for a in PIECE_ORDER if top_layer(L, a)}
    C["floor"] = {k: {q: v["floor"][q]["mean"] for q in ("hit", "body", "level", "wave", "fine", "crest", "stereo",
                                                           "ring", "ring_multi", "total") if q in v["floor"]}
                  for k, v in L.items() if "floor" in v}
    return C


def cmd_curves(a):
    M = json.load(open(a.measurements))
    C = build_curves(M)
    with open(a.out, "w") as fh:
        json.dump(jsonable(C), fh, separators=(",", ":"))
    print(f"{a.out}: {os.path.getsize(a.out) / 1e3:.0f} kB, sections: {', '.join(C)}")


def fmt(v, p=1, dash="–"):
    if v is None:
        return dash
    return f"{v:.{p}f}"


def table(head, rows):
    out = ["| " + " | ".join(head) + " |", "|" + "|".join("---" for _ in head) + "|"]
    out += ["| " + " | ".join(str(c) for c in row) + " |" for row in rows]
    return "\n".join(out)


def build_tables(M):
    L, C, T = M["layers"], build_curves(M), {}
    key = lambda k: (PIECE_ORDER.index(L[k]["art"]), LAYER_ORDER.index(L[k]["layer"]))
    keys = sorted(L, key=key)
    name = lambda a: PIECES[a][1]
    # T1 inventory and mapping
    rows = []
    for a in PIECE_ORDER:
        ls = layers_of(L, a)
        if not ls:
            continue
        s = ls[-1].get("sfz", {})
        rows.append([name(a), " ".join(f"{v['layer']}×{v['hits']}" for v in ls),
                     " ".join(f"{int(v['sfz']['lovel'])}–{int(v['sfz']['hivel'])}" if "lovel" in v.get("sfz", {})
                              else "1–127" for v in ls),
                     fmt(s.get("key"), 0), " ".join(fmt(G(v, "sfz", "volume"), 0) for v in ls),
                     " ".join(fmt(G(v, "sfz", "amp_veltrack"), 0) for v in ls),
                     ("chokes " + fmt(s.get("group"), 0)) if "group" in s else
                     (("cut by " + fmt(s.get("off_by"), 0)) if "off_by" in s else "–"),
                     fmt(s.get("ampeg_release"), 1), f"{fmt(G(ls[-1], 'dur_s', 'min'), 2)}–{fmt(G(ls[-1], 'dur_s', 'max'), 2)}"])
    T["inventory"] = table(["Piece", "Layers × hits", "Velocity ranges", "Map key", "Volume dB", "Vel. track %",
                            "Choke", "Release s", "Length s (top layer)"], rows)
    # T2 levels
    rows = []
    for k in keys:
        v = L[k]
        if PIECES[v["art"]][0] == "choke":
            continue
        vv = next(x for x in C["velocity"][v["art"]] if x["layer"] == v["layer"])
        rows.append([name(v["art"]), v["layer"], fmt(vv["sfz_volume_db"], 0), fmt(vv["sfz_gain_at_hivel_db"]),
                     fmt(vv["level_re_top_db"]), fmt(G(v, "level", "rms_250ms_db", "mean")),
                     fmt(G(v, "level", "rms_1s_db", "mean")), fmt(G(v, "level", "crest60_db", "mean")),
                     fmt(G(v, "level", "crest5ms_mean_db", "mean"))])
    T["levels"] = table(["Piece", "Layer", "Map volume dB", "Map gain at layer top dB", "Measured level re top layer dB",
                         "RMS 250 ms dBFS", "RMS 1 s dBFS", "Crest 60 ms dB", "Crest 5 ms windows dB"], rows)
    rows = []
    for a in PIECE_ORDER:
        m = C["mix"].get(a)
        if m and PIECES[a][0] != "choke":
            rows.append([name(a), fmt(m["sfz_volume_db"], 0), fmt(m["level_re_snare_db"]),
                         fmt(None if m["sfz_volume_db"] is None else m["sfz_volume_db"] + m["rms_250ms_db"])])
    T["mix"] = table(["Piece (top layer)", "Map volume dB", "Level re snare from noise floor dB",
                      "Volume + RMS 250 ms dB"], rows)
    # T3 membranes
    rows = []
    for a in MEMBRANES:
        m = C["membranes"].get(a)
        if not m:
            continue
        own = [x for x in m["modes"] if not x["guest_of"]][:9]
        rows.append([name(a), fmt(m["f0_hz"]), fmt(m["f0_tau_early_ms"], 0), fmt(m["f0_tau_late_ms"], 0),
                     " ".join(f"{x['ratio']:.2f}({fmt(x['rel_db'], 0)})" for x in own),
                     " ".join(f"{x['hz']:.0f}←{PIECES[x['guest_of']][1].split(',')[0].split(' ', 1)[1]}"
                              for x in m["modes"] if x["guest_of"]) or "–"])
    T["membranes"] = table(["Drum", "f0 Hz", "f0 τ early ms", "f0 τ late ms",
                            "Stable partials: ratio to f0 (level dB re strongest)", "Sympathetic guests"], rows)
    rows = []
    for a in ("kick", "kick2", "hiTom", "loTom", "snare", "snareOFF"):
        for x in C["velocity"].get(a, []):
            rows.append([name(a), x["layer"], fmt(x["bend_st_first_period"], 2), fmt(x["bend_st_10ms"], 2),
                         fmt(x["bend_tau_ms"], 0), fmt(x["f0_tau_early_ms"], 0), fmt(x["f0_tau_late_ms"], 0)])
    T["bend"] = table(["Drum", "Layer", "Pitch one period in, st above late", "Fitted bend at 10 ms st",
                       "Bend τ ms", "f0 τ early ms", "f0 τ late ms"], rows)
    # T4 velocity transformation
    rows = []
    for a in PIECE_ORDER:
        if PIECES[a][0] == "choke" or len(C["velocity"].get(a, [])) < 2:
            continue
        for x in C["velocity"][a]:
            rows.append([name(a), x["layer"], fmt(x["centroid_hz"], 0), fmt(x["hit_centroid_hz"], 0),
                         fmt(x["hit_hf_lf_db"]), fmt(x["body_hf_lf_db"]), fmt(x["hit_tilt_db_oct"]),
                         fmt(x["rise_ms"]), fmt(x["crest60_db"]), fmt(x["t20_ms"], 0), fmt(x["t40_ms"], 0)])
    T["velocity"] = table(["Piece", "Layer", "Centroid 250 ms Hz", "Centroid hit Hz", "Hit HF/LF dB", "Body HF/LF dB",
                           "Hit tilt dB/oct", "Rise ms", "Crest dB", "t20 ms", "t40 ms"], rows)
    # T5 snare wires
    th = M["axes"]["third_centres_hz"]
    pick = sorted({min(range(len(th)), key=lambda i, t=t: abs(math.log(th[i] / t)))
                   for t in (125, 250, 500, 1000, 2000, 4000, 8000, 12800, 16000)})
    rows = []
    for a, w in C["snare_wires"].items():
        for span in WINDOWS:
            d = w["on_minus_off_third_db"].get(span)
            if d:
                rows.append([name(a).split(",")[0], span] + [fmt(d[i], 0) for i in pick])
    T["wires"] = table(["Snare", "Span"] + [f"{th[i]:.0f} Hz" for i in pick], rows)
    rows = []
    for a, w in C["snare_wires"].items():
        for e in w["by_layer"]:
            rows.append([name(a).split(",")[0], e["layer"], fmt(e["vel_centre"], 0), fmt(e["hit_hf_lf_db"]),
                         fmt(e["body_hf_lf_db"]), fmt(e["wire_4k_minus_shell_250_peak_db"]),
                         fmt(e["wire_t_peak_ms_4k"], 0), fmt(e["wire_t20_ms_4k"], 0), fmt(e["wire_t40_ms_4k"], 0),
                         fmt(e["wire_t20_ms_8k"], 0), fmt(e["wire_t40_ms_8k"], 0)])
        rows.append([name(a).split(",")[0], "wires off F", "–", "–", "–", "–", "–",
                     fmt(w["off_t20_ms_octaves"][6], 0), fmt(w["off_t40_ms_octaves"][6], 0),
                     fmt(w["off_t20_ms_octaves"][7], 0), fmt(w["off_t40_ms_octaves"][7], 0)])
    T["wire_layers"] = table(["Snare", "Layer", "Vel.", "Hit HF/LF dB", "Body HF/LF dB", "4 kHz peak − 250 Hz peak dB",
                              "4 kHz peaks at ms", "4 kHz t20 ms", "4 kHz t40 ms", "8 kHz t20 ms", "8 kHz t40 ms"], rows)
    # T6 hi-hat
    rows = []
    for st in C["hihat"]["steps"] + [{"step": "foot chick", "layers": C["hihat"]["foot_chick"]},
                                     {"step": "foot splash", "layers": C["hihat"]["foot_splash"]}]:
        for x in st["layers"]:
            rows.append([st["step"], x["layer"], fmt(x["t20_ms"], 0), fmt(x["t40_ms"], 0), fmt(x["t60_ms"], 0),
                         fmt(x["rise_ms"]), fmt(x["centroid_hz"]["hit"], 0), fmt(x["centroid_hz"]["body"], 0),
                         fmt(x["octave_peak_db"][3] - x["octave_peak_db"][7]),
                         fmt(x["octave_t40_ms"][4], 0), fmt(x["octave_t40_ms"][6], 0), fmt(x["octave_t40_ms"][7], 0),
                         fmt(x["octave_t40_ms"][8], 0), fmt(x["rms_1s_db"]),
                         " ".join(f"{c['hz'] / 1000:.1f}k" for c in x["clusters"][:5])])
    T["hihat"] = table(["Step", "Layer", "t20 ms", "t40 ms", "t60 ms", "Rise ms", "Centroid hit Hz", "Centroid body Hz",
                        "500 Hz − 8 kHz band peak dB", "1 kHz t40", "4 kHz t40", "8 kHz t40", "16 kHz t40",
                        "RMS 1 s dBFS", "Strongest clusters"], rows)
    # T7 cymbals
    rows = []
    for a, ls in C["cymbals"].items():
        for x in ls:
            rows.append([name(a), x["layer"], fmt(x["t20_ms"], 0), fmt(x["t40_ms"], 0), fmt(x["t60_ms"], 0),
                         fmt(x["rise_ms"]), fmt(x["centroid_hz"]["hit"], 0), fmt(x["centroid_hz"]["body"], 0),
                         fmt(x["centroid_hz"]["tail"], 0),
                         "/".join(fmt(x["octave_t_peak_ms"][b], 0) for b in (3, 5, 7)),
                         "/".join(fmt(x["octave_t40_ms"][b], 0) for b in (3, 5, 7)),
                         " ".join(f"{c['hz']:.0f}" for c in x["clusters"][:5]),
                         " ".join(f"{m['hz']:.0f}({fmt(m['rel_db'], 0)},{fmt(m['tau_late_ms'], 0)}ms)"
                                  for m in x["modes"][:5]) or "–",
                         fmt(max([p for p in x["ring_p99_db"] if p is not None], default=None))])
    T["cymbals"] = table(["Piece", "Layer", "t20 ms", "t40 ms", "t60 ms", "Rise ms", "Centroid hit Hz", "body Hz",
                          "tail Hz", "Band peaks at ms (500/2k/8k)", "Band t40 ms (500/2k/8k)",
                          "Strongest clusters Hz", "Tonal modes Hz (dB, τ late)", "Own peak prominence p99 dB"], rows)
    # T8 chokes
    rows = []
    for a, c in C["chokes"].items():
        rows.append([name(a), fmt(c["grab_t_peak_ms"], 0), fmt(c["choked_t20_ms"], 0), fmt(c["choked_t40_ms"], 0),
                     fmt(c["open_t20_ms"], 0), fmt(c["open_t40_ms"], 0),
                     "/".join(fmt(c["choked_octave_db_s"][b], 0) for b in (2, 4, 6, 7, 8)),
                     "/".join(fmt(c["open_octave_db_s"][b], 0) for b in (2, 4, 6, 7, 8)),
                     fmt(c["sfz_choke_volume_db"], 0), fmt(c["sfz_open_release_s"], 1)])
    T["chokes"] = table(["Cymbal", "Grab peaks at ms", "Choked t20 ms", "Choked t40 ms", "Open t20 ms", "Open t40 ms",
                         "Choked dB/s at 250/1k/4k/8k/16k", "Open dB/s at 250/1k/4k/8k/16k", "Choke sample volume dB",
                         "Open hit's release s"], rows)
    # T9 variation
    cols = ["level_db", "shape_rms_db", "pitch_cents", "bend_st", "centroid_pct", "hit_centroid_pct",
            "hit_brightness_db", "body_brightness_db", "decay_pct", "ild_db", "band_levels_db"]
    rows = [[f_] + [fmt(d.get(c), 2) for c in cols] for f_, d in C["humanize"]["families"].items()]
    T["variation"] = table(["Family", "Level dB", "Shape (RMS) dB", "Pitch cents", "Bend st", "Centroid %",
                            "Hit centroid %", "Hit HF/LF dB", "Body HF/LF dB", "Decay t20 %", "ILD dB",
                            "1/3-oct body dB"], rows)
    # T10 stage
    rows = []
    for a, s in C["stage"].items():
        if PIECES[a][0] == "choke" or a.startswith("hihatSemiOpen"):
            continue
        rows.append([name(a), fmt(s["ild_direct_db"]), "/".join(fmt(x) for x in s["ild_direct_bands_db"]),
                     fmt(s["ild_sustain_db"]), fmt(s["onset_lr_ms"], 2), fmt(s["onset_lr_std_ms"], 2),
                     "/".join(fmt(x, 2) for x in s["corr_attack"]), "/".join(fmt(x, 2) for x in s["corr_sustain"]),
                     fmt(s["pan_pct"], 0)])
    T["stage"] = table(["Piece", "ILD first 10 ms dB", "ILD low/mid/high dB", "ILD sustain dB", "Left first by ms",
                        "± ms", "Correlation attack low/mid/high", "Correlation sustain low/mid/high",
                        "Pan % (− left)"], rows)
    # T11 room
    R = C["room"]
    T["room_t60"] = table(["Octave band Hz"] + [f"{c:.0f}" for c in OCT_CENTRES],
                          [["T60 upper bound s"] + [fmt(t, 2) for t in R["t60_upper_bound_s_octaves"]]])
    T["room_refl"] = table(["Window ms", "Median delay ms", "Median level dB re direct", "Seen in layers"],
                           [[f"{x['window_ms'][0]}–{x['window_ms'][1]}", fmt(x["delay_ms"], 2), fmt(x["level_db"]),
                             x["seen_in_layers"]] for x in R["reflections"]])
    T["room_clarity"] = table(["Source", "C5 dB", "C20 dB", "C50 dB"],
                              [[name(L[k]["art"]) + " " + L[k]["layer"], fmt(c["c5_db"]), fmt(c["c20_db"]), fmt(c["c50_db"])]
                               for k, c in R["clarity_db"].items()])
    # T12 floors
    rows = []
    for k in keys:
        f_ = C["floor"].get(k)
        if f_:
            rows.append([name(L[k]["art"]), L[k]["layer"], L[k]["hits"]] +
                        [fmt(f_.get(q), 2) for q in ("hit", "body", "level", "wave", "fine", "crest", "stereo", "ring",
                                                     "ring_multi", "total")])
    T["floor"] = table(["Piece", "Layer", "Hits", "Hit", "Body", "Level", "Wave", "Fine", "Crest", "Stereo",
                        "Ring (one hit)", "Ring (against the set)", "Total"], rows)
    return T


def cmd_summary(a):
    T = build_tables(json.load(open(a.measurements)))
    for k, v in T.items():
        if a.table in (None, k):
            print(f"\n### {k}\n\n{v}")


def register_curves(sub):
    p = sub.add_parser("curves")
    p.add_argument("measurements")
    p.add_argument("--out", default="synthesis_curves.json")
    p.set_defaults(fn=cmd_curves)
    p = sub.add_parser("summary")
    p.add_argument("measurements")
    p.add_argument("--table")
    p.set_defaults(fn=cmd_summary)
# CURVES-END


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("measure")
    p.add_argument("wav_dir")
    p.add_argument("--sfz")
    p.add_argument("--out", default="measurements.json")
    p.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 2))
    p.set_defaults(fn=cmd_measure)
    p = sub.add_parser("file")
    p.add_argument("wav")
    p.set_defaults(fn=cmd_file)
    p = sub.add_parser("score")
    p.add_argument("ref")
    p.add_argument("render")
    p.add_argument("--longest", type=float, default=2.0,
                   help="seconds compared after the hit (the spec's window; 7 for a plate's piece)")
    p.set_defaults(fn=cmd_score)
    p = sub.add_parser("compare")
    p.add_argument("ref")
    p.add_argument("render")
    p.set_defaults(fn=cmd_compare)
    register_curves(sub)
    a = ap.parse_args()
    a.fn(a)


if __name__ == "__main__":
    main()
