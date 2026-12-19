from dataclasses import replace

import numpy as np
import pytest

from tests.test_sync import recording, sample


def render(tracks, start=0, count=None):
    from openaudiofix.mix import Timeline
    timeline = Timeline(tracks)
    blocks = list(timeline.blocks(start, count))
    mixed = np.concatenate([b.mix for b in blocks])
    stems = np.concatenate([b.stems for b in blocks], axis=1)
    leaks = np.sum([b.leak_frames for b in blocks], axis=0)
    return timeline, mixed, stems, leaks


def test_negative_origin_end_padding_stereo_mono_faders_solo_mute_and_phase():
    from openaudiofix.mix import Track
    sr = 48000
    a = np.column_stack((np.ones(sr)*.1, np.ones(sr)*.3))
    b = np.ones((sr//2, 1))*.2
    tracks = [Track("a", a, sr), Track("b", b, sr, offset_s=-.25, gain_db=-6.020599913)]
    timeline, mixed, stems, _ = render(tracks)
    assert timeline.origin_s == -.25 and timeline.frames == round(sr * 1.25)
    assert mixed.shape == (timeline.frames, 2) and stems.shape == (2, timeline.frames, 2)
    assert not np.any(stems[0, :sr//4]) and not np.any(stems[1, sr//2:])
    np.testing.assert_allclose(mixed[0], [.1, .1])
    np.testing.assert_allclose(mixed[sr//3], [.2, .4])
    np.testing.assert_allclose(mixed[-1], [.1, .3])
    for ch in ([replace(tracks[0], solo=True), tracks[1]], [tracks[0], replace(tracks[1], mute=True)]):
        _, y, individual, _ = render(ch)
        np.testing.assert_array_equal(y, stems[0])
        np.testing.assert_array_equal(individual, stems)  # faders leave aligned stems intact
    _, y, individual, _ = render([tracks[0], replace(tracks[1], invert=True)])
    np.testing.assert_array_equal(individual[1], -stems[1])
    np.testing.assert_allclose(y[sr//3], [0, .2], atol=1e-10)


@pytest.mark.parametrize("rate,offset,ppm", [(44100, -.242, 153), (96000, .05673, -240), (16000, .02, 0)])
def test_drift_compensation_actually_aligns_both_ends_and_matches_preview(rate, offset, ppm):
    from openaudiofix.mix import Track
    sr = 48000
    a = recording(sr, 5)
    b = sample(a, sr, rate, offset, ppm)
    tracks = [Track("a", a[:, None], sr), Track("b", b[:, None], rate, offset_s=offset, drift_ppm=ppm)]
    _, mixed, stems, _ = render(tracks)
    for start in (sr, 4*sr):
        joined = stems[:, start:start+sr//3, 0]
        assert np.corrcoef(joined)[0, 1] > .995
    _, preview, parts, _ = render(tracks, 37601, 50333)
    np.testing.assert_array_equal(mixed[37601:37601+50333], preview)
    np.testing.assert_array_equal(stems[:, 37601:37601+50333], parts)


def test_reducer_only_attenuates_coherent_leakage_preserves_double_talk_delay_and_laughter():
    from openaudiofix.mix import Track
    sr = 48000
    near = recording(sr, 6)
    far = np.roll(near, round(.003*sr)) * .17
    other = recording(sr, 6, 132)
    far[2*sr:3*sr] += other[2*sr:3*sr]*.30
    far[3*sr:4*sr] = np.roll(near, sr//8)[3*sr:4*sr] * .18  # remote talk, not local spill
    far[4*sr:5*sr] = near[4*sr:5*sr] * .85  # correlated and loud in both microphones
    far[5*sr:] = 0
    a, b = Track("a", near[:, None], sr), Track("b", far[:, None], sr)
    _, baseline, clean, evidence = render([a, b])
    assert np.array_equal(clean[1, :, 0], far)
    assert evidence[0] == 0 and 1.8*sr <= evidence[1] <= 2.1*sr
    reduced = [replace(a, bleed_db=15), replace(b, bleed_db=15)]
    _, mixed, stems, leaks = render(reduced)
    assert mixed.shape == baseline.shape and np.isfinite(mixed).all()
    np.testing.assert_array_equal(clean[0], stems[0])
    leaked = slice(sr//4, int(1.75*sr))
    ratio = np.std(stems[1, leaked]) / np.std(clean[1, leaked])
    assert ratio == pytest.approx(10**(-15/20), abs=.01)
    assert np.array_equal(leaks, evidence)
    np.testing.assert_array_equal(stems[1, 2*sr:], clean[1, 2*sr:])
    _, preview, _, _ = render(reduced, 10003, 230117)
    np.testing.assert_array_equal(mixed[10003:240120], preview)


def test_48k_resampling_suppresses_ultrasonic_aliases():
    from openaudiofix.mix import Track
    t = np.arange(96000)/96000
    high = np.sin(2*np.pi*33500*t)
    _, mix, _, _ = render([Track("test", high[:, None], 96000)])
    assert np.std(mix[250:-250, 0]) < .004
