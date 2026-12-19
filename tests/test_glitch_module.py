import numpy as np
import pytest

from openaudiofix import modules, synth
from openaudiofix.algorithms import declick as DK


def _glitchy(seconds=6.0, n=10, gap=64, seed=5, channels=2, sr=48000):
    pos = synth.dropout_positions(sr, seconds, n)
    x = synth.speech_like(sr=sr, seconds=seconds + n * gap / sr + 0.01, seed=seed, channels=channels)
    return synth.inject_dropouts(x, pos, gap)[: int(seconds * sr)], pos


def _audible(y, pos, floor_db=-45.0):
    """Injected positions with real signal around them. The synthetic source has pauses where a dropout is
    inaudible, so no detector can (or should) find those."""
    out = []
    for p in pos:
        w = y[p - 480:p + 480]
        if 20 * np.log10(np.sqrt((w ** 2).mean()) + 1e-12) > floor_db:
            out.append(p)
    return out


def test_glitch_scan_finds_injected_seams():
    y, pos = _glitchy()
    r = modules.get("glitch").scan(y, 48000)
    assert r.detected and r.count >= 0.4 * len(_audible(y, pos))  # seed 5: 4 found / 8 audible


def test_glitch_repair_equals_algorithm_and_only_touches_fix_regions():
    y, pos = _glitchy()
    calls = []
    res = modules.get("glitch").repair(y, 48000, {}, lambda pct=None, message=None: calls.append(message))
    ref = np.stack(DK.repair_file([y[:, c].copy() for c in range(2)], 48000, None)[0], axis=1)
    # the mask comes from the RETURNED fixes, not from the diff: outside every fix the audio is untouched
    assert res.fixes
    mask = np.ones(len(y), bool)
    for f in res.fixes:
        mask[f.start:f.end] = False
    assert np.array_equal(res.audio[mask], y[mask]) and np.array_equal(ref[mask], y[mask])
    # Inside the fixes the samples are computed, and on macOS arm64 two runs of the same repair can differ in
    # the last bits (measured: at most 5.1e-15 over 30 runs). 1e-9 allows that and still fails on a float32
    # round trip (~6e-8), a gain or a channel swap in the module.
    assert np.allclose(res.audio[~mask], ref[~mask], rtol=0, atol=1e-9)
    assert res.audio.shape == y.shape and not np.array_equal(res.audio, y)
    # seed 5 measured: 4 of 8 audible injected positions are inside a fix (v5 misses the rest; the other
    # 2 positions are in synthetic pauses). Margin: require >= 40% (3.2 -> 4).
    audible = _audible(y, pos)
    covered = [p for p in audible if any(f.start <= p < f.end for f in res.fixes)]
    assert len(covered) >= 0.4 * len(audible)
    # precision: every returned fix contains an injected dropout (no false-positive repairs)
    assert all(any(f.start <= p < f.end for p in pos) for f in res.fixes) and calls


def test_glitch_clean_input_is_untouched():
    x = synth.speech_like(seconds=3.0, seed=9)
    res = modules.get("glitch").repair(x, 48000, {}, lambda **k: None)
    assert res.fixes == [] and np.array_equal(res.audio, x)


@pytest.mark.parametrize("sr", [8000, 11025, 12000, 16000])
def test_glitch_low_sample_rate_click_has_finite_output_and_keeps_surroundings(sr):
    # A transient in silence selects the ensemble fallback, whose upper band used to exceed Nyquist.
    audio = np.zeros((sr * 2, 2))
    audio[sr] = [.875, -.875]
    result = modules.get("glitch").repair(audio, sr, {}, lambda **k: None)
    assert result.fixes
    assert np.max(np.abs(result.audio)) < .875
    assert np.array_equal(result.audio[:sr // 2], audio[:sr // 2])
    assert np.array_equal(result.audio[-sr // 2:], audio[-sr // 2:])
