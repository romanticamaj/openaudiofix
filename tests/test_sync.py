"""Clock alignment evidence, including minimal evidence and false positives."""
import numpy as np
import pytest
from scipy import signal


def recording(sr, seconds=12, seed=137):
    t = np.arange(round(sr*seconds)) / sr
    x = signal.sosfilt(signal.butter(3, [170, 2500], fs=sr, btype="bandpass", output="sos"),
                       np.random.default_rng(seed).standard_normal(len(t)))
    return x * (.1 + .08*np.cos(2*np.pi*2.37*t))


def sample(x, sr, other_rate, offset, ppm, seconds=None):
    t = np.arange(round(other_rate * (seconds or (len(x)/sr)))) / other_rate
    return np.interp((offset + t * (1 + ppm / 1e6)) * sr, np.arange(len(x)), x, left=0, right=0)


@pytest.mark.parametrize("offset, ppm, other_rate", [
    (.257, 0, 48000), (-.163, 0, 44100), (-.0758, 145, 44100), (.61, -86, 32000),
    (-1.1, -300, 16000), (1.42, 385, 48000),
])
def test_align_mixed_rates_recovers_start_and_clock_slope(offset, ppm, other_rate):
    from openaudiofix.sync import estimate
    x = recording(48000)
    y = sample(x, 48000, other_rate, offset, ppm) + recording(other_rate, seed=48) * .28
    y[3*other_rate:4*other_rate] = 0
    result = estimate(x[:, None], 48000, np.stack([y, y*.8], axis=1), other_rate)
    assert result["status"] == "matched", result
    assert result["offset_s"] == pytest.approx(offset, abs=.00024)
    assert result["drift_ppm"] == pytest.approx(ppm, abs=17)
    assert len(result["anchors"]) >= 3
    assert 0.45 < result["correlation"] <= 1
    assert result["anchors"][-1]["time_s"] - result["anchors"][0]["time_s"] > 4


def test_one_clap_can_only_prove_an_offset():
    from openaudiofix.sync import estimate
    sr = 48000
    a = np.zeros((sr * 8, 1))
    b = a.copy()
    clap = recording(sr, .04) * np.hanning(round(.04*sr))
    i, j = round(sr*1.37), round(sr*3.74)
    a[i:i+len(clap), 0] = clap
    b[j:j+len(clap), 0] = .27*clap
    r = estimate(a, sr, b, sr)
    assert r["status"] == "matched" and r["offset_s"] == pytest.approx(-2.37, abs=.0001)
    assert r["drift_ppm"] is None


@pytest.mark.parametrize("kind", ["unrelated", "silent", "periodic", "short"])
def test_unknown_never_reports_a_zero_offset_or_zero_drift(kind):
    from openaudiofix.sync import estimate
    sr = 16000
    a = recording(sr, 4)
    b = recording(sr, 4, seed=773)
    if kind == "silent":
        b[:] = 0
    if kind == "periodic":
        a = b = np.sin(2*np.pi*450*np.arange(sr*4)/sr)
    if kind == "short":
        a = b = a[:10]
    result = estimate(a[:, None], sr, b[:, None], sr)
    assert result["status"] == "unknown" and result["offset_s"] is None and result["drift_ppm"] is None
    assert result["anchors"] == []


def test_lone_sample_between_millisecond_boundaries_can_anchor_a_long_recording():
    from openaudiofix.sync import estimate
    sr = 16000
    ref = np.zeros((sr * 71, 1))
    mic = ref.copy()
    ref[sr * 11 + 5] = .5
    mic[sr * 31 + 5] = .4
    result = estimate(ref, sr, mic, sr)
    assert result["status"] == "matched", result
    assert result["offset_s"] == pytest.approx(-20., abs=.00013)
    assert result["drift_ppm"] is None


def test_long_opposite_polarity_recording_with_false_anchor_and_nonmatching_closing_section():
    from openaudiofix.sync import estimate
    sr, other = 16000, 22050
    x = recording(sr, 93)
    y = -sample(x, sr, other, 12.381, 211, seconds=78)
    y[7*other:10*other] = -sample(x, sr, other, 18.2, 211, seconds=3)
    y[61*other:] = recording(other, 17, seed=47)
    result = estimate(x[:, None], sr, np.stack([y, -y], axis=1), other)
    assert result["status"] == "matched" and result["inverted"], result
    assert result["offset_s"] == pytest.approx(12.381, abs=.00025)
    assert result["drift_ppm"] == pytest.approx(211, abs=8)
    assert len(result["anchors"]) >= 4


def test_anchor_outside_search_window_is_not_applied():
    from openaudiofix.sync import estimate
    sr = 8000
    x = recording(sr, 46)
    r = estimate(x[:, None], sr, x[33*sr:, None], sr)
    assert r["status"] == "unknown" and r["offset_s"] is None
