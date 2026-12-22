"""Gate: Background repair in the plug-in must give the result of the C++ repair core.

test_denoise_parity.py holds the core to the Python engine, which needs torch. This file needs only the
exported network, so it also runs where torch is not installed: the built VST3 is driven by the test host
with the model in place, and what it plays back must equal the core's result after rounding to the 32-bit
samples a host works with. Both use the same fixed dither, so the comparison is exact.

    AFIX_DENOISE_MODEL    mossformer2_se_48k.onnx, created by native/tools/export_denoise_model.py
    AFIX_REQUIRE_DENOISE  1 turns a missing model from a skip into a failure

    python -m pytest tests/parity/test_plugin_denoise.py -q
    AFIX_PRIVATE_AUDIO=<folder> python -m pytest tests/parity/test_plugin_denoise.py -m private -q
"""
import os
import subprocess

import numpy as np
import pytest

from tests.parity import corpus
from tests.parity.test_denoise_parity import PRIVATE_SECONDS, setting
from tests.parity.test_plugin_parity import STEP, plugin_host, takes, through_plugin

pytestmark = [pytest.mark.native, pytest.mark.denoise]

# name: (audio, chain, parameters, extra host options)
CASES = {
    "demo": (corpus.demo, ["denoise"], {}, ["--block", "480"]),                       # 48 kHz mono
    "session-44k": (corpus.PUBLIC["session-44k"], ["denoise"], {}, ["--reload"]),     # stereo, resampled
    "hum-96000-60.08": (corpus.PUBLIC["hum-96000-60.08"], ["denoise"], {}, ["--timeline", "123457"]),
    "chain": (corpus.PUBLIC["demo-hum50"], ["hum", "denoise", "sibilance"],
              {"hum": {"frequency": "auto", "harmonics": 5, "strength": 85}, "sibilance": {"strength": 65}},
              ["--block", "1024", "--reload"]),
}


def compare(audio, sr, modules, params, extra, tmp_path, record_property, monkeypatch):
    model = setting("AFIX_DENOISE_MODEL")
    plugin_host()
    corpus.core_tool()
    monkeypatch.setenv("AFIX_VOICE_MODEL", model)
    audio = np.ascontiguousarray(audio, dtype=np.float32).astype(np.float64)
    expected, _ = corpus.native(audio, sr, modules, params, tmp_path, ["--denoise-model", model])
    actual = through_plugin(audio, sr, modules, params, tmp_path, *extra).astype(np.float64)
    assert actual.shape == expected.shape
    assert not np.array_equal(actual, audio), "the plug-in played the capture back unrepaired"
    rounded = expected.astype(np.float32).astype(np.float64)
    error = float(np.max(np.abs(actual - rounded)))
    record_property("max_abs_error", error)
    assert error <= STEP * max(1.0, float(np.max(np.abs(expected)))), f"max abs error {error:.3e}"
    assert takes(tmp_path) == (1 if "--reload" in extra else 0)


@pytest.mark.parametrize("case", sorted(CASES))
def test_public_audio(case, tmp_path, record_property, monkeypatch):
    build, modules, params, extra = CASES[case]
    audio, sr = build()
    compare(audio, sr, modules, params, extra, tmp_path, record_property, monkeypatch)


@pytest.mark.private
@pytest.mark.parametrize("path", corpus.private_files(), ids=[p.stem for p in corpus.private_files()])
def test_private_recordings(path, tmp_path, record_property, monkeypatch):
    audio, sr = corpus.private(path)
    audio = np.ascontiguousarray(audio[:PRIVATE_SECONDS * sr])
    compare(audio, sr, ["denoise"], {}, [], tmp_path, record_property, monkeypatch)


def test_without_the_model_nothing_is_repaired(tmp_path, monkeypatch):
    """No model file: the repair must fail instead of handing back unrepaired audio as a take."""
    host, bundle = plugin_host()
    audio, sr = corpus.demo()
    audio = np.ascontiguousarray(audio[:sr], dtype=np.float32).astype(np.float64)
    audio.astype("<f8").tofile(tmp_path / "in.f64")
    env = dict(os.environ, AFIX_VOICE_DATA=str(tmp_path / "takes"), AFIX_VOICE_MODEL=str(tmp_path / "absent.onnx"))
    done = subprocess.run([host, bundle, "--repair", "--sr", str(sr), "--channels", "1", "--in", str(tmp_path / "in.f64"),
                           "--out", str(tmp_path / "out.f32"), "--set", "Full background repair=1"],
                          capture_output=True, text=True, env=env)
    assert done.returncode != 0, "the host reported a repair without a model"
    assert "Repair failed" in done.stdout + done.stderr, done.stdout + done.stderr
    assert takes(tmp_path) == 0
