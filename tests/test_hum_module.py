"""Stable electrical interference, weak harmonics, music negatives and opt-in controls."""
import numpy as np
import pytest

from openaudiofix import modules
from openaudiofix.errors import InputError


def tone(t, f, amp=1., phase=0.):
    return amp * np.sin(2 * np.pi * f * t + phase)


def amplitude(x, t, f):
    return 2 * abs(np.mean(x * np.exp(-2j * np.pi * f * t)))


@pytest.mark.parametrize("sr,base", [(16000, 50), (44100, 60), (48000, 49.85), (96000, 60.08)])
def test_hum_reduces_stable_harmonics_only_on_affected_channel(sr, base):
    m = modules.get("hum")
    t = np.arange(sr * 4) / sr
    voice = tone(t, 173, .08) + tone(t, 693, .035)
    x = np.column_stack([voice + tone(t, base, .05) + tone(t, base * 2, .021, .5), voice])
    original = x.copy()
    scan = m.scan(x, sr)
    assert scan.detected and scan.summary["mains_hz"] == round(base)
    events = []
    result = m.repair(x, sr, {"strength": 100}, lambda **kw: events.append(kw))
    y = result.audio
    assert events and y.shape == x.shape and np.isfinite(y).all()
    assert np.array_equal(x, original) and np.array_equal(y[:, 1], x[:, 1])
    assert [(f.start, f.end, f.channel) for f in result.fixes] == [(0, len(x), 0)]
    core = slice(sr // 2, -sr // 2)
    for f in (base, base * 2):
        assert amplitude(y[core, 0], t[core], f) < .10 * amplitude(x[core, 0], t[core], f)
    assert amplitude(y[core, 0], t[core], 173) == pytest.approx(.08, abs=.001)
    mid = m.repair(x, sr, {"strength": 50}, lambda **kw: None)
    np.testing.assert_allclose(mid.audio, (x + y) / 2, rtol=0, atol=1e-14)
    off = m.repair(x, sr, {"strength": 0}, lambda **kw: None)
    assert not off.fixes and np.array_equal(x, off.audio)


def test_single_bass_low_voice_and_vibrato_are_not_automatic_hum():
    sr = 48000
    t = np.arange(sr * 4) / sr
    mod = modules.get("hum")
    bass = tone(t, 60, .2)
    vibrato = np.sin(2*np.pi*50*t + .65*np.sin(2*np.pi*2*t))
    examples = (bass, tone(t, 120, .1) + tone(t, 240, .05), tone(t, 55, .1) + tone(t, 110, .06),
                vibrato + .4 * vibrato**2, (1 + np.sin(2*np.pi*t)) * (bass + tone(t, 120, .05)),
                np.zeros_like(t), np.ones_like(t)*.25, np.random.default_rng(9).normal(0, .03, len(t)))
    for i, v in enumerate(examples):
        x = v[:, None]
        assert not mod.scan(x, sr).detected, i
        result = mod.repair(x, sr, {}, lambda **kw: None)
        assert not result.fixes and np.array_equal(result.audio, x)
    forced = mod.repair(bass[:, None], sr, {"frequency": "60", "strength": 100}, lambda **kw: None)
    assert np.std(forced.audio[sr:-sr]) < .01
    with pytest.raises(InputError):
        mod.repair(bass[:, None], sr, {"frequency": "other"}, lambda **kw: None)
