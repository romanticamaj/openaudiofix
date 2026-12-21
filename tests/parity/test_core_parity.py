"""Gate: the C++ repair core must give the same result as the Python engine.

Same fixes, and every sample within the module's tolerance. Run it after any change to
openaudiofix/modules, openaudiofix/algorithms or native/core.

    cmake --preset dsp && cmake --build --preset dsp
    python -m pytest tests/parity -q                      # public audio
    AFIX_PRIVATE_AUDIO=<folder> python -m pytest tests/parity -m private -q
"""
import json
import os

import numpy as np
import pytest

from tests.conftest import REPO
from tests.parity import corpus

VOICE = ("hum", "mouth", "plosive", "sibilance")
# Modules the gate covers. AFIX_PARITY_MODULES narrows or widens it while a port is in progress.
PORTED = tuple(os.environ.get("AFIX_PARITY_MODULES", ",".join(("declip", "glitch") + VOICE + ("speech",))).split(","))
PRESETS = sorted((REPO / "native" / "presets").glob("*.json"))


def chains():
    """Module lists and settings every recording is run through."""
    for mid in PORTED:
        yield mid, [mid], {}
        if mid in VOICE:
            yield mid + "-full", [mid], {mid: {"strength": 100}}
    if "hum" in PORTED:
        yield "hum-50", ["hum"], {"hum": {"frequency": "50", "harmonics": 4}}
        yield "hum-60", ["hum"], {"hum": {"frequency": "60", "harmonics": 8, "strength": 100}}
    if "speech" in PORTED:
        yield "speech-high", ["speech"], {"speech": {"sensitivity": "high"}}
        yield "speech-low", ["speech"], {"speech": {"sensitivity": "low"}}
        yield "speech-tight", ["speech"], {"speech": {"pad_before_ms": 0, "pad_after_ms": 0, "min_gap_ms": 0}}
        if {"hum", "plosive", "sibilance"} <= set(PORTED):
            yield "voice-speech", ["hum", "plosive", "sibilance", "speech"], {}
    for path in PRESETS:
        doc = json.loads(path.read_text(encoding="utf-8"))
        if set(doc["modules"]) <= set(PORTED):
            yield "preset-" + path.stem, doc["modules"], doc["params"]
    if len(PORTED) > 1:
        yield "all", list(PORTED), {}


CHAINS = list(chains())


def compare(audio, sr, modules, params, tmp_path, record_property):
    expected, fixes = corpus.reference(audio, sr, modules, params)
    actual, native_fixes = corpus.native(audio, sr, modules, params, tmp_path)
    assert actual.shape == expected.shape
    assert native_fixes == fixes
    error = float(np.max(np.abs(actual - expected))) if expected.size else 0.
    record_property("max_abs_error", error)
    record_property("fixes", len(fixes))
    assert error <= max(corpus.TOLERANCE[m] for m in modules), f"max abs error {error:.3e}"
    # Samples the reference left alone must be bit-identical in the port too.
    untouched = expected == audio
    assert np.array_equal(actual[untouched], audio[untouched])


@pytest.mark.native
@pytest.mark.parametrize("case", sorted(corpus.PUBLIC))
@pytest.mark.parametrize("chain", CHAINS, ids=[c[0] for c in CHAINS])
def test_public_audio(case, chain, tmp_path, record_property):
    corpus.core_tool()
    audio, sr = corpus.PUBLIC[case]()
    compare(audio, sr, chain[1], chain[2], tmp_path, record_property)


@pytest.mark.native
@pytest.mark.private
@pytest.mark.parametrize("path", corpus.private_files(), ids=[p.stem for p in corpus.private_files()])
@pytest.mark.parametrize("chain", CHAINS, ids=[c[0] for c in CHAINS])
def test_private_recordings(path, chain, tmp_path, record_property):
    corpus.core_tool()
    audio, sr = corpus.private(path)
    compare(audio, sr, chain[1], chain[2], tmp_path, record_property)


@pytest.mark.native
@pytest.mark.skipif("speech" not in PORTED, reason="speech is not in AFIX_PARITY_MODULES")
@pytest.mark.parametrize("case", sorted(corpus.PUBLIC))
def test_speech_decisions(case, tmp_path):
    """The speech module's fixes are all "removed". What it took each island for must agree too."""
    from openaudiofix import chain as engine
    corpus.core_tool()
    audio, sr = corpus.PUBLIC[case]()
    notes = engine.run_chain(audio, sr, ["speech"], {})[-1].notes
    corpus.native(audio, sr, ["speech"], {}, tmp_path, ["--speech-notes", tmp_path / "notes.json"])
    found = json.loads((tmp_path / "notes.json").read_text(encoding="utf-8"))
    kinds = [kind for _, _, kind in found["islands"]]
    assert {kind: kinds.count(kind) for kind in notes["islands"]} == notes["islands"]
    assert len(kinds) == sum(notes["islands"].values())
    assert found["labels"] == notes["labels"]
    assert found["calibrated"] == notes["calibrated"]
    for key in ("floor_db", "open_db", "close_db", "speech_floor_db"):
        if notes[key] is None:
            assert found[key] is None
        else:   # the reference reports these rounded to 0.1 dB
            assert abs(found[key] - notes[key]) <= 0.05 + 1e-9, key


@pytest.mark.native
def test_speech_detector(tmp_path):
    """The C++ forward pass of the speech detector against ONNX Runtime on the same 16 kHz samples, and the
    committed weights against the model they were taken from."""
    import importlib.util
    import subprocess
    from openaudiofix import speech
    from openaudiofix.errors import ModuleUnavailable
    tool = corpus.core_tool()
    try:
        model = speech.ensure_model(download=False)
        detector = speech.SileroVAD(model)
    except ModuleUnavailable as e:
        pytest.skip(str(e))
    spec = importlib.util.spec_from_file_location("extract_silero", REPO / "native" / "tools" / "extract_silero.py")
    extract_silero = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(extract_silero)
    assert extract_silero.OUTPUT.read_bytes() == extract_silero.extract(model.read_bytes())

    audio, sr = corpus.demo()
    voice = speech.to_vad_rate(audio, sr)
    rng = np.random.default_rng(16000)
    t = np.arange(8 * speech.VAD_SR) / speech.VAD_SR
    signals = {"voice": voice, "quiet voice": .01 * voice,
               "voice in noise": voice + .02 * rng.standard_normal(len(voice)),
               "noise": .1 * rng.standard_normal(len(t)), "silence": np.zeros(len(t)),
               "tone": .2 * np.sin(2 * np.pi * 150 * t) + .1 * np.sin(2 * np.pi * 300 * t)}
    for name, x in signals.items():
        expected = detector.probs(x)
        np.ascontiguousarray(x, dtype="<f8").tofile(tmp_path / "in.f64")
        done = subprocess.run([str(tool), "--sr", str(speech.VAD_SR), "--channels", "1", "--in",
                               str(tmp_path / "in.f64"), "--vad", str(tmp_path / "probs.f32")],
                              capture_output=True, text=True)
        assert done.returncode == 0, done.stderr
        actual = np.fromfile(tmp_path / "probs.f32", dtype="<f4")
        assert actual.shape == expected.shape, name
        # float32 sums in another order than ONNX Runtime's: about 2.5e-6 at worst on these signals
        assert float(np.max(np.abs(actual.astype(np.float64) - expected))) <= 1e-5, name


@pytest.mark.parametrize("bad", [np.nan, np.inf, -np.inf])
def test_non_finite_samples_are_refused(bad, tmp_path):
    """A host can deliver NaN or infinity. The engine must stop with an error, never read out of bounds."""
    audio = np.random.default_rng(7).normal(0, 0.1, (48000, 1))
    audio[1234, 0] = bad
    for mid in PORTED:
        with pytest.raises(AssertionError, match="finite"):
            corpus.native(audio, 48000, [mid], {}, tmp_path)
