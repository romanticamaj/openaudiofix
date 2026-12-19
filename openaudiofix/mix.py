"""Block-based common timeline used for mic audition, stems and stereo exports."""
import math
from dataclasses import dataclass
from functools import lru_cache

import numpy as np

RATE = 48000
WINDOW = RATE // 20
PHASES = 1024
PEAK_LIMIT = 10 ** (-1/20)


@dataclass(frozen=True)
class Track:
    id: str
    audio: np.ndarray
    sr: int
    offset_s: float = 0.
    drift_ppm: float = 0.
    gain_db: float = 0.
    mute: bool = False
    solo: bool = False
    invert: bool = False
    bleed_db: float = 0.

    @property
    def scale(self):
        return 1 + self.drift_ppm / 1e6

    @property
    def end(self):
        return self.offset_s + self.scale * len(self.audio)/self.sr


@dataclass
class Block:
    mix: np.ndarray
    stems: np.ndarray
    leak_frames: np.ndarray


def stereo(x):
    if x.shape[1] == 2:
        return x
    if x.shape[1] == 1:
        return np.broadcast_to(x, (len(x), 2))
    if x.shape[1] == 6:
        m = 10 ** (-3/20)
        coeff = np.array([[1, 0], [0, 1], [m, m], [m, m], [1, 0], [0, 1]])
        return x @ (coeff / coeff.sum(axis=0))
    return np.column_stack([x[:, ::2].mean(axis=1), x[:, 1::2].mean(axis=1)])


@lru_cache(maxsize=12)
def _bank(step):
    """Fractional delay coefficients with a lower cutoff when downsampling."""
    radius = max(16, min(80, math.ceil(16 * step)))
    taps = np.arange(1-radius, radius+1)
    shift = taps[None, :] - np.arange(PHASES+1)[:, None] / PHASES
    cutoff = min(1., 1 / step)
    # Kaiser-windowed sinc. Normalize each phase for unity DC gain.
    weights = np.sinc(cutoff*shift) * np.i0(8 * np.sqrt(np.maximum(0, 1 - (shift / radius)**2)))
    weights /= weights.sum(axis=1, keepdims=True)
    return taps, weights


def _aligned(track, first, n):
    """Read only samples needed for this block. Samples outside the track are zero."""
    out = np.zeros((n, 2))
    step = track.sr / (RATE * track.scale)
    offset = track.offset_s * RATE
    lo = max(first, math.ceil(offset-1e-8))
    hi = min(first+n, math.ceil(track.end*RATE-1e-8))
    if hi <= lo:
        return out
    if step == 1. and abs(offset-round(offset)) < 1e-8:
        a = lo-round(offset)
        out[lo-first:hi-first] = stereo(track.audio[a:a+hi-lo])
    else:
        taps, bank = _bank(step)
        for start in range(lo, hi, 8192):
            end = min(hi, start+8192)
            position = (np.arange(start, end) - offset) * step
            base = np.floor(position).astype(np.int64)
            phase = np.rint((position-base) * PHASES).astype(np.int32)
            left, right = base[0]+taps[0], base[-1]+taps[-1]+1
            src = stereo(track.audio[max(0,left):min(len(track.audio),right)])
            if left < 0 or right > len(track.audio):
                src = np.pad(src, ((max(0,-left), max(0,right-len(track.audio))), (0,0)))
            # Work on a strided view and two small gathers, even for long takes.
            gathered = np.lib.stride_tricks.sliding_window_view(src, len(taps), axis=0)[base-base[0]]
            out[start-first:end-first] = np.einsum("nt,nct->nc", bank[phase], gathered)
    if track.invert:
        out *= -1
    return out


def _leaks(stems):
    """Suggest only a weak, close copy of a louder microphone in the same 50 ms.

    Level dominance alone is insufficient. Require a coherent waveform within
    8 ms; unrelated voices, remote echoes and similarly loud voices pass through.
    """
    # Decimate both legs identically for the correlation measurement only.
    x = stems.mean(axis=2).reshape(len(stems), -1, WINDOW//4, 4).mean(axis=3)
    x -= x.mean(axis=2, keepdims=True)
    power = np.sum(x*x, axis=2)
    strongest = np.argmax(power, axis=0)
    cols = np.arange(x.shape[1])
    reference = power[strongest, cols]
    weak = ((power < .25 * reference) & (power > 1e-5 * reference) & (reference > x.shape[-1]*1e-8))
    rows, windows = np.where(weak)
    result = np.zeros_like(weak)
    if not len(rows):
        return result
    a = x[rows, windows]
    b = x[strongest[windows], windows]
    n = 2*x.shape[-1]
    cc = np.fft.irfft(np.fft.rfft(a, n=n) * np.conj(np.fft.rfft(b, n=n)), n=n)
    bound = round(.008 * RATE / 4)
    best = np.maximum(np.max(abs(cc[:, :bound+1]), axis=1), np.max(abs(cc[:, -bound:]), axis=1))
    similarity = best / np.sqrt(power[rows, windows]*reference[windows])
    result[rows, windows] = similarity >= .86
    return result


def _attenuate(audio, flags, db):
    # Fades are inside verified windows. Adjacent double talk stays byte-for-byte unchanged.
    level = 10 ** (-db / 20)
    width = WINDOW // 5
    fade = .5 - .5*np.cos(np.linspace(0, np.pi, width))
    for j in np.flatnonzero(flags[1:-1]) + 1:
        i = j*WINDOW
        envelope = np.full(WINDOW, level)
        if not flags[j-1]:
            envelope[:width] = 1 - (1-level)*fade
        if not flags[j+1]:
            envelope[-width:] = 1 - (1-level)*fade[::-1]
        audio[i:i+WINDOW] *= envelope[:, None]


class Timeline:
    def __init__(self, tracks):
        self.tracks = tracks
        self.origin = math.floor(min(0., *(t.offset_s for t in tracks))*RATE + 1e-8)
        self.origin_s = self.origin/RATE
        self.frames = math.ceil(max(t.end for t in tracks)*RATE - 1e-8) - self.origin
        solo = any(t.solo and not t.mute for t in tracks)
        self.gains = [0. if t.mute or (solo and not t.solo) else 10 ** (t.gain_db/20) for t in tracks]

    def blocks(self, start=0, count=None):
        """Fixed global windows ensure that a selection is identical to slicing a full render."""
        end = self.frames if count is None else min(self.frames, start+count)
        if not 0 <= start < end:
            raise ValueError("The requested interval is outside the mix.")
        for base in range(start//RATE * RATE, end, RATE):
            n = RATE + 2*WINDOW
            aligned = np.stack([_aligned(t, self.origin+base-WINDOW, n) for t in self.tracks])
            leaks = _leaks(aligned)
            for i, t in enumerate(self.tracks):
                if t.bleed_db:
                    _attenuate(aligned[i], leaks[i], t.bleed_db)
            lo = WINDOW + max(0, start-base)
            hi = WINDOW + min(RATE, end-base)
            stems = aligned[:, lo:hi]
            mixed = np.zeros((hi-lo, 2))
            for samples, gain in zip(stems, self.gains):
                if gain:
                    mixed += samples * gain
            detected = np.sum(np.repeat(leaks, WINDOW, axis=1)[:, lo:hi], axis=1)
            yield Block(mixed, stems, detected)


def headroom(peak):
    return min(1., PEAK_LIMIT / max(float(peak), 1e-12))
