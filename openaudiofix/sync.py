"""Estimate microphone start offsets and linear sample-clock differences on original tracks.

Time at the reference microphone = offset_s + local_time * (1 + drift_ppm / 1e6).
A single distinct event is evidence of position, never of a clock rate.
"""
from fractions import Fraction

import numpy as np
from scipy import signal

RATE = 8000
SEARCH_S = 30
MAX_PPM = 2000


def _read(audio, rate, begin, end):
    """A band-limited mono view on an 8 kHz time grid, also for 44.1 kHz sources."""
    left, right = round(begin * rate / RATE), round(end * rate / RATE)
    clip = np.asarray(audio[left:right], dtype=np.float64)
    if not len(clip):
        return np.zeros(0)
    mono = np.mean(clip, axis=1)
    # Some dual-mono recordings have inverted channels.
    if clip.shape[1] > 1 and np.std(mono) < .05 * np.std(clip[:, 0]):
        mono = clip[:, 0]
    ratio = Fraction(RATE, int(rate))
    y = signal.resample_poly(mono, ratio.numerator, ratio.denominator)
    return signal.sosfilt(signal.butter(3, [210, 3400], fs=RATE, btype="bandpass", output="sos"), y)


def _match(search, excerpt):
    """Normalized correlation at all valid lags, with a distant-competitor veto."""
    n = len(excerpt)
    energy = np.sum(excerpt**2)
    if n < RATE*.10 or len(search) < n or energy < n * 1e-12:
        return None
    sums = np.r_[0., np.cumsum(search**2)]
    powers = sums[n:] - sums[:-n]
    denom = np.sqrt(np.maximum(powers, max(n*1e-12, energy*1e-7)) * energy)
    scores = signal.correlate(search, excerpt, mode="valid", method="fft") / denom
    magnitude = np.abs(scores)
    k = int(np.argmax(magnitude))
    height = float(magnitude[k])
    if height < .27:
        return None
    gap = round(RATE * .012)
    other = max(magnitude[:max(0, k-gap)].max(initial=0), magnitude[k+gap:].max(initial=0))
    if other > .82 * height:
        return None
    # A short periodic query with very few possible lags is also ambiguous.
    if len(magnitude) <= gap * 2:
        ac = signal.correlate(excerpt, excerpt, mode="full", method="fft")
        if np.max(np.abs(ac[n+gap:]), initial=0) > .8*energy:
            return None
    fraction = 0.
    if 0 < k < len(magnitude)-1:
        left, right = magnitude[k-1], magnitude[k+1]
        curvature = 2*height-left-right
        if curvature > 1e-12:
            fraction = .5*(right-left)/curvature
    return k+fraction, min(1., height), bool(scores[k] < 0)


def _fit(points):
    """Find a consistent timebase while ignoring occasional unrelated words or reflections."""
    unknown = dict(status="unknown", offset_s=None, drift_ppm=None, correlation=None, anchors=[], inverted=False)
    if not points:
        return unknown
    points = sorted(points, key=lambda p: p[0])
    t, delta, score, negative = np.asarray(points).T
    # The best consensus among straight lines and constant-offset hypotheses.
    choices = [(d, 0.) for d in delta]
    for i in range(len(points)):
        for j in range(i+1, len(points)):
            if t[j]-t[i] >= 1.5:
                slope = (delta[j]-delta[i]) / (t[j]-t[i])
                if abs(slope)*1e6 <= MAX_PPM:
                    choices.append((delta[i]-slope*t[i], slope))
    masks = [np.abs(delta - (b + t*k)) < .001 for b, k in choices]
    keep = max(masks, key=lambda m: (int(m.sum()), score[m].sum()))
    if keep.sum()*2 <= len(t) or (keep.sum() == 1 and score[keep][0] < .65):
        return unknown
    t, delta, score, negative = (a[keep] for a in (t, delta, score, negative))
    ppm = None
    offset = float(np.median(delta))
    if len(t) >= 3 and np.ptp(t) >= 2:
        slope, intercept = np.polyfit(t, delta, 1, w=score)
        if abs(slope)*1e6 > MAX_PPM:
            return unknown
        ppm, offset = round(float(slope * 1e6), 3), float(intercept)
    elif np.ptp(delta) > .001:
        return unknown
    return dict(status="matched", offset_s=round(offset, 7), drift_ppm=ppm,
                inverted=bool(np.mean(negative) > .5), correlation=round(float(np.median(score)), 4),
                anchors=[dict(time_s=round(float(ti), 6), offset_s=round(float(d), 7),
                              correlation=round(float(c), 4)) for ti, d, c in zip(t, delta, score)])


def estimate(reference, ref_sr, track, sr, progress=None):
    """Match distinct excerpts across a take within ±30 s plus clock drift.

    Long recordings are sampled at spaced positions to bound CPU and memory.
    The most energetic event is also checked so a lone slate can be located.
    """
    a, b = round(len(reference)*RATE/ref_sr), round(len(track)*RATE/sr)
    if min(a, b) < RATE*.20:
        return _fit([])
    width = min(round(.55 * RATE), min(a, b) // 2)
    total = min(b, a + SEARCH_S*RATE)
    # Inspect every sample, including slates narrower than a millisecond. Cap the
    # scratch buffer by total samples regardless of sample rate and channel count.
    peak, index = -1., 0
    chunk = max(1, 524288 // track.shape[1])
    for begin in range(0, min(len(track), round(total*sr/RATE)), chunk):
        segment = np.abs(track[begin:begin+chunk])
        pos = int(segment.argmax())
        if segment.flat[pos] > peak:
            peak = float(segment.flat[pos])
            index = round((begin + pos // track.shape[1])*RATE/sr)
    if peak < 1e-6:
        return _fit([])
    starts = {max(0, min(b-width, index-width//2))}
    starts.update(np.linspace(0, total-width, min(11, max(3, int(total/width))), dtype=int).tolist())
    use_cache = max(a, b) <= 65*RATE
    if use_cache:
        ref, take = _read(reference, ref_sr, 0, a), _read(track, sr, 0, b)
    points = []
    for i, start in enumerate(sorted(starts)):
        if progress:
            progress(i/len(starts))
        margin = int(SEARCH_S*RATE + start * MAX_PPM/1e6)
        lo, hi = max(0, start-margin), min(a, start+width+margin)
        if hi-lo < width:
            continue
        if use_cache:
            search, y = ref[lo:hi], take[start:start+width]
        else:
            pad = min(start, RATE//10)
            y = _read(track, sr, start-pad, start+width)[pad:pad+width]
            search = _read(reference, ref_sr, lo, hi)
        match = _match(search, y)
        if match is None:
            continue
        k, correlation, inverted = match
        # The centre of energy is more useful than the nominal centre for a clap.
        power = y*y
        time = (start + np.sum(power*np.arange(len(y))) / np.sum(power)) / RATE
        point = (time, (lo+k-start)/RATE, correlation, inverted)
        for j, old in enumerate(points):
            if abs(time - old[0]) < .12:
                if correlation > old[2]:
                    points[j] = point
                break
        else:
            points.append(point)
    return _fit(points)
