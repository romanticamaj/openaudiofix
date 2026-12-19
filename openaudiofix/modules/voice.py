"""Common analysis and bounded edits for opt-in per-channel voice repairs."""
import numpy as np
from scipy import signal

from ..presets import check_params
from .base import Fix, RepairModule, RepairResult, ScanResult


def regions(mask, gap):
    """Join short holes in a Boolean mask, returning half-open sample intervals."""
    hits = np.flatnonzero(mask)
    if len(hits):
        breaks = np.flatnonzero(np.diff(hits) > gap + 1)
        for a, b in zip(np.r_[hits[0], hits[breaks+1]], np.r_[hits[breaks]+1, hits[-1]+1]):
            yield int(a), int(b)


def rms(x):
    return float(np.sqrt(np.mean(x*x))) if len(x) else 0.


def filtered(x, sr, cut, mode):
    return signal.sosfiltfilt(signal.butter(4, cut, fs=sr, btype=mode, output="sos"), x)


def powers(x, block):
    n = len(x) // block
    return np.mean(x[:n*block].reshape(n, block)**2, axis=1)


class LocalVoiceRepair(RepairModule):
    opt_in = True
    min_rate = 8000
    min_duration = .08
    params = {"type": "object", "properties": {
        "strength": {"type": "integer", "minimum": 0, "maximum": 100, "default": 65},
    }, "additionalProperties": False}

    def events(self, x, sr):
        """Yield start, end, and a locally repaired interval at maximum strength."""
        raise NotImplementedError

    def analyze(self, audio, sr, progress=None, out=None, strength=1.):
        if self.scan_limit(audio, sr):
            return []
        n, channels = audio.shape
        # Analyze bounded overlapping windows even on long recordings. Each event
        # is owned by the window containing its centre. All coordinates are absolute.
        span = 12 * sr
        hits = []
        for c, channel in enumerate(audio.T):
            previous = 0
            for start in range(0, n, span):
                if progress is not None:
                    progress(pct=100 * (c + start/n) / channels, message=self.id)
                end = min(n, start + span)
                left = max(0, start - sr)
                x = channel[left:min(n, end + sr)]
                if np.max(np.abs(x), initial=0) < 1e-5:
                    continue
                for a, b, repaired in self.events(x, sr):
                    i, j = a + left, b + left
                    if not start <= (i + j) // 2 < end or i < previous:
                        continue
                    if out is not None:
                        section = channel[i:j]
                        out[i:j, c] = section + strength * (repaired - section)
                    hits.append(Fix(i, j, c, self.id))
                    previous = j
        return sorted(hits, key=lambda f: f.start)

    def scan(self, audio, sr):
        hits = self.analyze(audio, sr)
        return ScanResult(self.id, bool(hits), len(hits), {
            **self.scan_limit(audio, sr),
            "examples": [dict(start=f.start/sr, end=f.end/sr, channel=f.channel) for f in hits[:12]]
        })

    def repair(self, audio, sr, params, progress):
        settings = check_params(self, params or {})
        strength = settings["strength"] / 100
        x = np.asarray(audio, dtype=np.float64)
        out = x.copy()
        fixes = self.analyze(x, sr, progress, out, strength) if strength else []
        return RepairResult(out, fixes, {"params": settings})


class BandRepair(LocalVoiceRepair):
    """Attenuate only the offending band, with a short raised-cosine transition."""
    max_cut = .8

    def events(self, x, sr):
        block = round(.005 * sr)
        band = self.band(x, sr)
        if band is None:
            return
        power = powers(band, block)
        rest = powers(x - band, block)
        active = self.candidates(power, rest)
        voice = filtered(x, sr, [180, min(3400, .4 * sr)], "bandpass")
        accepted = []
        for i, j in regions(active, 3):
            if not self.min_blocks <= j-i <= self.max_blocks:
                continue
            a, b = i * block, j * block
            around = round(.125 * sr)
            context = max(rms(voice[max(0, a-around):a]), rms(voice[b:b+around]))
            # No reliable speech context. A bass/drum hit or hiss by itself
            # does not justify changing an entire interval.
            if context < max(.0004, rms(band[a:b]) * .008):
                continue
            if not self.accept(x, band, a, b, power[i:j], sr):
                continue
            accepted.append((a, b))

        # Divide a short gap at its midpoint. Overlapping fades must never
        # cause a later burst to be dropped or edited twice.
        for k, (a, b) in enumerate(accepted):
            left = (accepted[k-1][1] + a)//2 if k else 0
            right = (b + accepted[k+1][0])//2 if k+1 < len(accepted) else len(x)
            start, end = max(left, a - 3*block), min(right, b + 3*block)
            envelope = np.ones(end-start)
            if start < a:
                width = a - start
                envelope[:width] = .5 - .5*np.cos(np.pi*np.arange(width) / width)
            if end > b:
                width = end - b
                envelope[-width:] = .5 - .5*np.cos(np.pi*np.arange(width)[::-1] / width)
            yield start, end, x[start:end] - self.max_cut * envelope * band[start:end]
