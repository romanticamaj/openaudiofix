"""Objective stress cases for short mouth clicks, wind blasts and high-frequency frication."""
import numpy as np
import pytest
from scipy import signal

from openaudiofix import chain, modules
from openaudiofix.errors import InputError

IDS = ("mouth", "plosive", "sibilance")


def scene(sr, event, duration=1.6):
    n = int(sr * duration)
    t = np.arange(n) / sr
    clean = (.045 * np.sin(2*np.pi*201*t) + .024 * np.sin(2*np.pi*397*t)
             + .01 * np.sin(2*np.pi*1190*t)) * (.95 + .05*np.cos(2*np.pi*3*t))
    rng = np.random.default_rng(177)
    burst = np.zeros(n)
    a = int(.76 * sr)
    if event == "mouth":
        b = a + round(.001 * sr)
        u = np.arange(b - a) / sr
        burst[a:b] = .49 * np.exp(-u / .00025) * np.cos(2*np.pi*4600*u)
    elif event in ("plosive", "sibilance", "kick", "snare", "tone", "short_s"):
        b = a + int((.022 if event == "short_s" else .145) * sr)
        u = np.arange(b - a) / sr
        noise = rng.standard_normal(len(u))
        if event == "plosive":
            raw = signal.sosfilt(signal.butter(3, 92, fs=sr, output="sos"), noise)
            burst[a:b] = (.18 * raw / np.std(raw) + .24*np.sin(2*np.pi*58*u)) * np.hanning(len(u))
        if event == "kick":
            burst[a:b] = .58*np.sin(2*np.pi*(115*u - 220*u*u)) * np.exp(-25*u)
        if event == "snare":
            burst[a:b] = .2*noise*np.exp(-26*u)
        if event == "tone":
            burst[a:b] = .18*np.sin(2*np.pi*5800*u)*np.hanning(len(u))
        if event in ("sibilance", "short_s"):
            filtered = signal.sosfilt(signal.butter(4, [4800, min(10100, sr*.46)], btype="bandpass", fs=sr, output="sos"), noise)
            burst[a:b] = .125*filtered/np.std(filtered)*np.hanning(len(u))
    else:
        b = a
    return np.column_stack((clean + burst, clean)), clean, slice(a, b)


@pytest.mark.parametrize("sr", [16000, 44100, 48000, 96000])
@pytest.mark.parametrize("mid", IDS)
def test_selective_attenuation_is_local_and_auditable(sr, mid):
    m = modules.get(mid)
    x, voice, where = scene(sr, mid)
    before = x.copy()
    detected = m.scan(x, sr)
    assert detected.detected and detected.count == 1
    assert abs(detected.summary["examples"][0]["start"] - .76) < .08
    events = []
    result = m.repair(x, sr, {"strength": 100}, lambda **kw: events.append(kw))
    assert events and result.audio.shape == x.shape and np.isfinite(result.audio).all()
    assert len(result.fixes) == 1 and result.fixes[0].channel == 0
    f = result.fixes[0]
    assert where.start - sr*.08 < f.start < where.stop and where.start < f.end < where.stop + sr*.08
    assert np.array_equal(before, x)
    chain.verify_unchanged(before, result.audio, result.fixes)
    original_error = np.linalg.norm((x[:, 0] - voice)[where])
    error = np.linalg.norm((result.audio[:, 0] - voice)[where])
    assert error < original_error * (.40 if mid == "mouth" else .67)
    if mid == "sibilance":
        assert error > original_error * .15  # do not erase the consonant
    half = m.repair(x, sr, {"strength": 50}, lambda **kw: None)
    np.testing.assert_allclose(half.audio, (before + result.audio)/2, rtol=0, atol=1e-14)
    none = m.repair(x, sr, {"strength": 0}, lambda **kw: None)
    assert np.array_equal(none.audio, before) and not none.fixes
    with pytest.raises(InputError):
        m.repair(x, sr, {"strength": 101}, lambda **kw: None)


@pytest.mark.parametrize("mid", IDS)
@pytest.mark.parametrize("event", ["voice", "kick", "snare", "tone", "short_s"])
def test_preserve_voice_drum_attacks_tones_and_short_consonants(event, mid):
    sr = 48000
    x, _, _ = scene(sr, event)
    mod = modules.get(mid)
    assert not mod.scan(x, sr).detected
    repaired = mod.repair(x, sr, {}, lambda **kw: None)
    assert not repaired.fixes and np.array_equal(repaired.audio, x)


@pytest.mark.parametrize("mid", ["hum", *IDS])
@pytest.mark.parametrize("n", [1, 12, 190, 16000])
def test_silent_or_tiny_multichannel_clips_are_safe(mid, n):
    m = modules.get(mid)
    x = np.zeros((n, 6))
    assert not m.scan(x, 8000).detected
    result = m.repair(x, 8000, {}, lambda **kw: None)
    assert not result.fixes and np.array_equal(x, result.audio)


def test_large_integer_in_preset_is_a_validation_error():
    from openaudiofix import presets
    with pytest.raises(InputError):
        presets.normalize({"name": "voice", "schema_version": 1, "modules": ["sibilance"],
                           "params": {"sibilance": {"strength": 10**400}}})


@pytest.mark.parametrize("mid,spacing_ms", [("plosive", 125), ("sibilance", 115)])
def test_adjacent_bursts_share_fade_space_without_skipping_the_second_edit(mid, spacing_ms):
    sr = 48000
    x, clean, where = scene(sr, mid)
    shift = round(spacing_ms * .001 * sr)
    x[:, 0] += np.roll(x[:, 0] - clean, shift)
    repaired = modules.get(mid).repair(x, sr, {"strength": 100}, lambda **k: None)
    assert len(repaired.fixes) == 2
    assert repaired.fixes[0].end <= repaired.fixes[1].start
    chain.verify_unchanged(x, repaired.audio, repaired.fixes)
    for i in (0, shift):
        center = where.start + i + round(.070 * sr)
        window = slice(center - 850, center + 850)
        assert np.std((repaired.audio[:, 0] - clean)[window]) < .65*np.std((x[:, 0] - clean)[window])


@pytest.mark.parametrize("mid", IDS)
@pytest.mark.parametrize("sr", [16000, 44100])
def test_block_boundary_produces_one_fix_in_the_correct_channel(mid, sr):
    x, _, where = scene(sr, mid)
    a = 12*sr - where.start - (where.stop - where.start)//2
    data = np.zeros((sr * 15, 2))
    data[a:a+len(x)] = x[:, ::-1]
    result = modules.get(mid).repair(data, sr, {}, lambda **k: None)
    assert len(result.fixes) == 1
    hit = result.fixes[0]
    assert hit.start < 12*sr < hit.end and hit.channel == 1
    chain.verify_unchanged(data, result.audio, result.fixes)


@pytest.mark.parametrize("mid", IDS)
def test_planted_events_on_the_public_voice_at_default_strength(mid, demo_voice, record_property):
    """Measure only the injected windows. Natural candidates elsewhere have no ground-truth labels."""
    original, sr = demo_voice
    example, clean, event = scene(sr, mid)
    burst = example[event, 0] - clean[event]
    dirty = original.copy()
    windows = []
    for seconds in (.5, 1.9, 3.3, 4.7, 6.1, 7.5, 8.9):
        start = round(seconds * sr)
        where = slice(start, start + len(burst))
        dirty[where] += burst
        windows.append(where)
    mod = modules.get(mid)
    result = mod.repair(dirty[:, None], sr, {}, lambda **kw: None)
    chain.verify_unchanged(dirty[:, None], result.audio, result.fixes)
    residual = result.audio[:, 0] - original
    change_db = 20 * np.log10([np.linalg.norm(residual[w]) / np.linalg.norm(burst) for w in windows])
    hits = int(np.count_nonzero(change_db < -3))
    record_property("improved_windows", hits)
    record_property("median_error_change_db", round(float(np.median(change_db)), 2))
    assert hits >= 6 and np.median(change_db) < -4
    assert np.max(change_db) < .01  # a conservative miss can leave a window unchanged
