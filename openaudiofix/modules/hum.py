"""Opt-in narrow notches for stable, harmonically related mains interference."""
import numpy as np
from scipy import signal

from ..presets import check_params
from .base import Fix, RepairModule, RepairResult, ScanResult


MIN_RATE = 2000
MIN_DURATION = 1.5


def _spectrum(x, sr):
    """Sample up to eight independent sections, including the start and end."""
    length = min(len(x), 2 * sr)
    if length < round(MIN_DURATION * sr) or sr < MIN_RATE:
        return None
    starts = np.linspace(0, len(x) - length, min(8, 1 + (len(x) - length) // (sr // 2)), dtype=int)
    stride = max(1, sr // 2000)
    rate = sr / stride
    clips = np.stack([signal.resample_poly(x[i:i+length], 1, stride) for i in starts])
    taper = np.hanning(clips.shape[1])
    nfft = int(2 ** np.ceil(np.log2(rate * 8)))
    spectrum = np.abs(np.fft.rfft((clips - clips.mean(axis=1, keepdims=True)) * taper, n=nfft))
    return np.fft.rfftfreq(nfft, 1 / rate), 2 * spectrum / taper.sum(), clips, rate


def _harmonic_coherence(clips, rate, hz, k):
    """Phase of an electrical overtone should follow k times the fundamental's phase.

    Subtracting phases within each clip cancels its start time, even when the
    fundamental is slightly off the FFT grid. Two nearby notes drift apart.
    """
    taper = np.hanning(clips.shape[1])
    angle = (-2j * np.pi * hz / rate) * np.arange(clips.shape[1])

    def phase(order):
        return np.angle(np.sum(clips * (taper * np.exp(order * angle)), axis=1))

    return abs(np.mean(np.exp(1j * (phase(k) - k * phase(1)))))


def _lines(data, nominal, harmonics, strict):
    """Require a stable fundamental. Auto mode also needs at least one overtone."""
    freq, spectra, clips, rate = data
    level = np.median(spectra, axis=0)
    threshold = max(2e-5, .015 * np.max(level))
    at = np.flatnonzero(np.abs(freq - nominal) <= .55)
    hz = float(freq[at[np.argmax(level[at])]])
    found = []
    for k in range(1, harmonics + 1):
        dist = np.abs(freq - k * hz)
        candidates = np.flatnonzero(dist <= .15 + .04 * k)
        i = candidates[np.argmax(level[candidates])]
        amp = level[i]
        nearby = level[(dist >= 2) & (dist <= 9)]
        floor = np.median(nearby)
        if amp < max(threshold, (10 if k == 1 else 4) * floor) or np.mean(spectra[:, i] > amp * .50) < .75:
            if k == 1:
                return []
            continue
        if k > 1:
            # Speech can mask a real harmonic. Only accept a lower contrast
            # with consistent phase across several windows. In auto mode also
            # veto a strong but independently drifting second note.
            coherence = _harmonic_coherence(clips, rate, hz, k) if len(clips) >= 4 else None
            if amp < 10 * floor and (coherence is None or coherence < .95):
                continue
            if strict and coherence is not None and coherence < .8:
                continue
        # A vibrato or a played/pulsing bass note produces sidebands or a
        # changing envelope. Do not use it as evidence of electrical hum.
        if k == 1 and strict:
            if np.max(level[(dist >= 1.75) & (dist <= 3.5)]) > amp * .27:
                return []
            width = round(rate / 4)
            blocks = clips[:, :clips.shape[1] // width * width].reshape(-1, width)
            phasor = np.exp(2j * np.pi * hz * np.arange(width) / rate) * np.hanning(width)
            a = np.abs(np.mean(blocks * phasor, axis=1))
            if np.std(a) > .28 * np.mean(a):
                return []
        found.append(float(freq[i]))
    return found if not strict or len(found) >= 2 else []


def _detect(x, sr, frequency, harmonics):
    data = _spectrum(x, sr)
    if data is None:
        return []
    if frequency != "auto":
        return _lines(data, int(frequency), harmonics, False)
    lines = [_lines(data, f, max(harmonics, 3), True) for f in (50, 60)]
    best = max(lines, key=len)
    return [h for h in best if h < (harmonics + .5) * best[0]]


def _filter(x, sr, lines, strength, progress):
    # Each biquad has a 1.3 Hz bandwidth. Zero-phase filtering avoids shifting
    # consonant transients. Overlap the edges so memory stays bounded for long files.
    sos = np.stack([np.r_[signal.iirnotch(f, f / 1.3, fs=sr)] for f in lines])
    result = np.empty_like(x)
    span = 20 * sr
    for start in range(0, len(x), span):
        end = min(len(x), start + span)
        a, b = max(0, start - 3 * sr), min(len(x), end + 3 * sr)
        y = signal.sosfiltfilt(sos, x[a:b], padlen=min(sr, b - a - 1))
        raw = x[start:end]
        result[start:end] = raw + strength * (y[start-a:end-a] - raw)
        progress(end / len(x))
    return result


class HumModule(RepairModule):
    id = "hum"
    name = "module.hum"
    default_order = 23
    opt_in = True
    whole_file = True
    min_rate = MIN_RATE
    min_duration = MIN_DURATION
    params = {"type": "object", "properties": {
        "frequency": {"type": "string", "enum": ["auto", "50", "60"], "default": "auto"},
        "harmonics": {"type": "integer", "minimum": 1, "maximum": 8, "default": 5},
        "strength": {"type": "integer", "minimum": 0, "maximum": 100, "default": 85},
    }, "additionalProperties": False}

    def scan(self, audio, sr):
        hits = [_detect(ch, sr, "auto", 5) for ch in audio.T]
        found = [h for h in hits if h]
        return ScanResult(self.id, bool(found), len(found),
                          {**self.scan_limit(audio, sr),
                           "mains_hz": round(found[0][0]) if found else None, "lines_hz": hits})

    def repair(self, audio, sr, params, progress):
        settings = check_params(self, params or {})
        x = np.asarray(audio, dtype=np.float64)
        out, fixes, lines = x.copy(), [], []
        strength = settings["strength"] / 100
        for c, ch in enumerate(x.T):
            progress(pct=100 * c / x.shape[1], message="analysing mains frequency")
            hits = _detect(ch, sr, settings["frequency"], settings["harmonics"]) if strength else []
            lines.append(hits)
            if hits:
                out[:, c] = _filter(ch, sr, hits, strength, lambda f: progress(
                    pct=100 * (c + f) / x.shape[1], message="filtering mains harmonics"))
                fixes.append(Fix(0, len(ch), c, "hum"))
        return RepairResult(out, fixes, {"params": settings, "lines_hz": lines})
