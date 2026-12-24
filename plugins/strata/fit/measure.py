# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Extract physical estimates and listening checks from two-channel bass takes."""

from dataclasses import dataclass
from pathlib import Path
import re

import numpy as np
import soundfile as sf
from scipy import optimize, signal, spatial

RATE = 24000
OPEN = (28, 33, 38, 43)
VELOCITY = {"A": .29, "B": .47, "C": .63, "D": .755, "E": .90, "F": 1.,
            "TA": .33, "TB": .565, "TC": .905}


@dataclass(frozen=True)
class Take:
    layer: str
    key: int
    index: int
    path: Path

    @property
    def string(self):
        return max(n for n in OPEN if n <= self.key)

    @property
    def ratio(self):
        return 2 ** ((self.key - self.string) / 12)


def takes(folder):
    """The note names in the maps are written an octave above sounding pitch."""
    bank = []
    for path in sorted(folder.glob("*.sfz")):
        family, _, tag = path.stem.rpartition("-")
        layer = ("T" if "Thumb" in family else "") + tag
        if layer not in VELOCITY and layer != "Xtras":
            continue
        regions = re.findall(r"sample=(.+)\npitch_keycenter=(\d+)", path.read_text(encoding="utf-8-sig"))
        for i, (sample, key) in enumerate(regions):
            bank.append(Take(layer, int(key) - 12, i, folder / sample.strip()))
    if any(not any(t.layer == name for t in bank) for name in (*VELOCITY, "Xtras")):
        raise ValueError("expected the SFZ directory with six finger, three thumb and one extras map")
    return bank


def audio(path, seconds):
    with sf.SoundFile(path) as f:
        if f.samplerate % RATE or f.channels != 2:
            raise ValueError(f"expected stereo at an integer multiple of {RATE} Hz in {path}")
        data = f.read(round(seconds * f.samplerate))
        return signal.resample_poly(data, 1, f.samplerate // RATE, axis=0)


def db(x):
    return 20 * np.log10(np.maximum(1.e-10, np.abs(x)))


def level(x):
    return db(np.sqrt(np.mean(x * x)))


def spectrum(x, start, end):
    y = x[round(RATE * start):round(RATE * end)]
    n = len(y)
    size = 1 << int(np.ceil(np.log2(5 * n)))
    z = np.fft.rfft(y * np.hanning(n)[:, None], size, axis=0) * 4 / n
    return z, RATE / size


def fall_pitch(x, at):
    """Follow the bottom octave through the release even if the second partial wins."""
    z, step = spectrum(x, at - .040, at + .040)
    a = np.linalg.norm(z, axis=1)
    hz = np.arange(len(a)) * step
    band = np.flatnonzero((hz >= 36) & (hz <= 128))
    weight = a[band] + .52 * a[2 * band] + .23 * a[3 * band]
    return step * band[np.argmax(weight)]


def peaks(x):
    # The neck has less overload. Read both coils at its peaks to preserve
    # their relative phase, even if the bridge has a stronger peak nearby.
    z, step = spectrum(x, .25, 1.12)
    bins = signal.find_peaks(np.abs(z[:, 0]), height=1.e-4, distance=13 / step)[0]
    a, b, c = db(z[bins - 1, 0]), db(z[bins, 0]), db(z[bins + 1, 0])
    shift = .5 * (c - a) / np.maximum(1.e-9, 2 * b - a - c)
    return (bins + shift) * step, z[bins]


@dataclass
class Modes:
    take: Take
    cents: float
    stiffness: float
    order: np.ndarray
    frequency: np.ndarray
    coils: np.ndarray

    @property
    def spatial_order(self):
        return self.order * self.take.ratio


def extract(take, x):
    """Find one coherent family of stiff-string partials among the amp products."""
    freq, levels = peaks(x)
    f0 = 440 * 2 ** ((take.key - 69) / 12)
    n = np.arange(1, int(3100 / f0) + 1)
    if len(freq) < 3:
        return None

    def nearest(prediction):
        i = np.searchsorted(freq, prediction).clip(1, len(freq) - 1)
        return i - (abs(prediction - freq[i - 1]) < abs(prediction - freq[i]))

    ratios = freq[nearest(n * f0)] / (n * f0)
    low = ratios[(n <= 5) & (abs(ratios - 1) < .038)]
    if not len(low):
        return None
    pitch = np.median(low[:3])
    options = np.geomspace(5.e-6, .001, 161)
    predict = f0 * pitch * n * np.sqrt(1 + options[:, None] * (n ** 2 - 4))
    i = nearest(predict)
    weight = np.clip((db(levels[i, 0]) + 77) / 25, .12, 1)
    error = (freq[i] - predict) / (1.3 + .002 * predict)
    rigidity = options[np.argmax(np.sum(weight / (1 + error ** 2), axis=1))]

    # Squared phase speed is affine in n^2. Reassign the inliers after
    # fitting, so the initial grid spacing does not quantise the result.
    for _ in range(4):
        predict = f0 * pitch * n * np.sqrt(1 + rigidity * (n ** 2 - 1))
        i = nearest(predict)
        valid = ((abs(freq[i] - predict) < 1.8 + .003 * predict)
                 & (db(levels[i, 0]) > -74) & (rigidity * n ** 2 < .35))
        if valid.sum() < 3:
            return None
        j = i[valid]
        m = n[valid]
        a = freq[j] / (f0 * m)
        w = np.clip((db(levels[j, 0]) + 73) / 20, .1, 1) / (.004 + .8 / predict[valid])
        design = np.column_stack((m ** 2 - 1, np.ones_like(m)))
        slope, intercept = np.linalg.lstsq(design * w[:, None], w * a ** 2, rcond=None)[0]
        if intercept < .9 or slope < 0:
            return None
        pitch, rigidity = np.sqrt(intercept), slope / intercept
    return Modes(take, 1200 * np.log2(pitch), rigidity, m, freq[j], levels[j])


def pickups(modes):
    """Cancel the excitation by dividing the bridge by the neck on each mode."""
    group = [m for m in modes if m.take.layer in ("A", "B", "TA", "TB")]
    f = np.concatenate([m.frequency for m in group])
    u = np.concatenate([m.spatial_order for m in group]) * np.pi
    neck, bridge = np.vstack([m.coils for m in group]).T
    relative = bridge / neck
    weight = np.clip((np.minimum(db(neck), db(bridge)) + 74) / 16, 0, 1)
    i, j = spatial.cKDTree(np.log(f)[:, None]).query_pairs(.055, output_type="ndarray").T

    def cost(points):
        a, b = np.sin(points[0] * u), np.sin(points[1] * u)
        # An aperture and the other polarisation keep a node from making
        # the ratio infinite. A sign change also turns the phase by pi.
        residual = db(relative) - .5 * db((.0006 + b * b) / (.0003 + a * a))
        phase = np.angle(relative * np.sign(a * b))
        mismatch = ((residual[i] - residual[j]) / 7) ** 2
        mismatch += 1.25 * (1 - np.cos(phase[i] - phase[j]))
        return np.mean(mismatch / (1 + mismatch) * weight[i] * weight[j])

    return optimize.differential_evolution(cost, ((.21, .28), (.09, .19)), seed=174,
                                           popsize=7, tol=.0002, workers=1).x


def phase_delay(modes, neck, bridge):
    """Effective lag, including filters, after correcting the signs at both pickups."""
    group = [m for m in modes if m.take.layer in ("A", "B", "TA", "TB")]
    f = np.concatenate([m.frequency for m in group])
    u = np.pi * np.concatenate([m.spatial_order for m in group])
    a, b = np.vstack([m.coils for m in group]).T
    polarity = np.sign(np.sin(neck * u) * np.sin(bridge * u))
    phase = np.exp(1j * np.angle(b / a)) * polarity
    weight = np.clip((np.minimum(db(a), db(b)) + 74) / 16, 0, 1)
    weight *= (f > 180) & (f < 2200)

    def error(delay):
        return -abs(np.sum(weight * phase * np.exp(2j * np.pi * f * delay)))

    return 1000 * optimize.minimize_scalar(error, bounds=(-.0005, .0007),
                                             method="bounded", options={"xatol": 1.e-9}).x


def plucking_point(modes, layer, neck, bridge):
    """Locate the repeated minima of the triangular displacement on soft strokes."""
    group = [m for m in modes if m.take.layer == layer and m.take.key <= 52]
    u = np.concatenate([m.spatial_order for m in group])
    f = np.concatenate([m.frequency for m in group])
    n = np.concatenate([m.order for m in group])
    volts = np.concatenate([m.coils[:, 0] for m in group])
    index = np.repeat(np.arange(len(group)), [len(m.order) for m in group])
    # Fit the broad common amplifier colour and a gain and tilt per take
    # as nuisance terms. Scan the contact position independently of them.
    per_note = np.eye(len(group))[index]
    distance = (np.log2(f[:, None] / 40) - np.arange(0, 6.6, .5)) / .5
    broad = np.maximum(0, 1 - abs(distance))
    design = np.column_stack((per_note, per_note * np.log1p((u[:, None] / 10) ** 2), broad))
    weight = np.clip((db(volts) + 76) / 23, 0, 1) * np.clip((27 - u) / 10, 0, 1)
    observed = db(volts * n) - db(np.hypot(np.sin(np.pi * u * neck), .053))
    # The thumb is assumed to rest on the neck side of the bridge pickup.
    points = np.arange(bridge if layer.startswith("T") else .05, .381, .001)
    force = db(np.hypot(np.sin(np.pi * u[:, None] * points), .08 + .005 * u[:, None]))
    target = weight[:, None] * (observed[:, None] - force)
    a = weight[:, None] * design
    residual = target - a @ np.linalg.lstsq(a, target, rcond=None)[0]
    return points[np.argmin(np.sum(np.log1p((residual / 4) ** 2), axis=0))]


def losses(modes, x):
    """Level change per second of the strongest resolved partials, both coils."""
    def amplitudes(start):
        z, step = spectrum(x, start, start + .24)
        bins = np.rint(modes.frequency / step).astype(int)
        return db(np.linalg.norm(z[bins], axis=1))

    a, b, c = amplitudes(.09), amplitudes(.76), amplitudes(1.62)
    good = (a > -55) & (b > -79)
    later = np.where(c > -79, (b - c) / .86, np.nan)
    return np.column_stack((modes.frequency[good], (a[good] - b[good]) / .67, later[good]))


def attack_pitch(modes, x, centre):
    """Excess cents above the same partials once the attack has passed."""
    f0 = 440 * 2 ** ((modes.take.key - 69) / 12)
    use = (modes.frequency < 780) & (modes.order <= 8) & (db(modes.coils[:, 0]) > -44)
    f = modes.frequency[use]
    if not len(f):
        return np.nan
    # Keep just under three fundamental periods in each window to reject
    # neighbouring partials. Read the extra phase advance over twelve ms.
    radius = round(1.4 * RATE / f0)
    step = round(.012 * RATE)
    start = round(centre * RATE) - step // 2
    t = np.arange(-radius, radius + 1)
    project = np.hanning(len(t)) * np.exp(-2j * np.pi * f[:, None] * t / RATE)
    a = project @ x[start + t, 0]
    b = project @ x[start + t + step, 0]
    rotation = 2 * np.pi * f * step / RATE
    extra = np.angle(b * a.conj() * np.exp(-1j * rotation)) / rotation
    good = abs(extra) < .08
    return np.median(1200 * np.log2(1 + extra[good])) if good.any() else np.nan


def centroid(x):
    f, _, z = signal.stft(x, RATE, nperseg=896, noverlap=800, padded=False, boundary=None)
    power = np.abs(z)
    return np.mean(np.sum(power * f[:, None], axis=0) / np.maximum(power.sum(axis=0), 1.e-12))


def measurements(x):
    mix = x.mean(axis=1)
    ring = x[round(.075 * RATE):round(.35 * RATE)]
    return np.array([level(mix[:round(.35 * RATE)]), db(max(abs(mix[:round(.04 * RATE)]))),
                     centroid(mix[round(.075 * RATE):round(.185 * RATE)]),
                     centroid(mix[round(.35 * RATE):round(.65 * RATE)]),
                     level(ring[:, 1]) - level(ring[:, 0]), np.corrcoef(ring.T)[0, 1]])
