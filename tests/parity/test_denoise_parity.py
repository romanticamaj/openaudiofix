"""Gate for the denoise module (Background repair) of the C++ repair core.

The Python reference needs torch and ClearVoice, which the test interpreter does not have, and the C++
engine needs the exported network. So this gate runs only when both are given:

    AFIX_DENOISE_PYTHON   an interpreter with torch and clearvoice; tests/parity/denoise_reference.py runs in it
    AFIX_DENOISE_MODEL    mossformer2_se_48k.onnx, created by native/tools/export_denoise_model.py
    AFIX_DENOISE_DEVICE   cpu keeps the reference off the GPU (optional)
    AFIX_REQUIRE_DENOISE  1 turns a missing piece from a skip into a failure

    cmake --preset dsp && cmake --build --preset dsp
    python -m pytest tests/parity -m denoise -q
    AFIX_PRIVATE_AUDIO=<folder> python -m pytest tests/parity -m "denoise and private" -q

The reference is not deterministic: ClearVoice adds fresh random dither to the network's input on every
run, and two runs on the demo recording differ by about 6e-3 at the worst sample. Parity therefore has two
definitions, and every recording is held to both. A third comparison takes the network out of the picture:

  same network  dither off on both sides and the reference's torch network swapped for the same ONNX file
                run by ONNX Runtime: everything else in the port must agree within SAME_NETWORK;
  strict        dither off on both sides: the engines must agree within TOLERANCE["denoise"] when the
                reference runs on the CPU and within GPU_TOLERANCE when it runs on a GPU. What separates
                them is float32 rounding in the network, which the network itself amplifies;
  statistical   dither on, the product default: a C++ result C must be as close to a reference run A as
                another reference run B is, rms(C-A) <= 2 rms(A-B) and max|C-A| <= 5 max|A-B|.

Two things keep the statistical comparison from being that simple, and both were measured:

  - One pair of reference runs is a poor measure of their spread. Over many runs of one recording rms(A-B)
    ranges over a factor of six, because the network now and then answers a small change in the noise with
    a large change in a few frames. Held to one pair and one seed, sound results failed three times in
    thirteen. So medians are compared: REFERENCE_RUNS reference runs give the spread (every pair of them),
    the C++ engine runs once per seed in SEEDS, and the median distance of a C++ result from a reference run
    is held to 2 and 5 times the median distance between two reference runs.
  - The engines also differ without any dither, by what the strict comparison measures. Against a reference
    on a GPU that is as large as the dither's own spread on quiet recordings. So the distance the same
    recording shows with the dither off is added to both limits. Against a reference on the CPU it is a
    hundredth of the spread and changes nothing.
"""
import json
import os
import subprocess
from pathlib import Path

import numpy as np
import pytest

from tests.parity import corpus

pytestmark = [pytest.mark.native, pytest.mark.denoise]

RUNNER = Path(__file__).with_name("denoise_reference.py")
RMS_FACTOR, MAX_FACTOR = 2.0, 5.0
REFERENCE_RUNS, SEEDS = 4, (0, 1, 2)
# Dither off, reference on a GPU: torch on CUDA and ONNX Runtime on the CPU round differently, and the
# network turns that into up to 8.5e-3 on the recordings here (torch on CUDA against torch on the CPU is
# just as far apart). The same comparison with the reference on the CPU is held to TOLERANCE["denoise"].
GPU_TOLERANCE = 2.5e-2
# Largest absolute sample difference when both engines run the same ONNX file with ONNX Runtime.
SAME_NETWORK = 2e-5
# Private recordings are cut to their first 30 s: the reference runs three times and the network on the CPU
# once per test, and the whole recordings would take many minutes each.
PRIVATE_SECONDS = 30


def setting(name):
    """An environment variable the gate needs. Missing is a skip, or a failure when the gate is demanded."""
    value = os.environ.get(name)
    if value and os.name == "nt" and not Path(value).is_file() and Path(value + ".exe").is_file():
        value += ".exe"   # .../Scripts/python names python.exe
    if value and Path(value).is_file():
        return value
    message = f"{name} is not set or not a file: the denoise gate needs it (see {Path(__file__).name})"
    if os.environ.get("AFIX_REQUIRE_DENOISE") == "1":
        pytest.fail(message)
    pytest.skip(message)


def options(dither=None, chunk=None, seed=None):
    extra = ["--denoise-model", setting("AFIX_DENOISE_MODEL")]
    if dither is not None:
        extra += ["--denoise-dither", dither]
    if chunk is not None:
        extra += ["--denoise-chunk", chunk]
    if seed is not None:
        extra += ["--denoise-seed", seed]
    return extra


class Reference:
    """The reference engine in the other interpreter. It starts on first use and keeps every result."""

    def __init__(self, folder):
        self.folder, self.process, self.results, self.device, self.count = Path(folder), None, {}, None, 0
        self.native = {}   # the C++ engine's results without dither, see without_dither

    def ask(self, job):
        if self.process is None:
            command = [setting("AFIX_DENOISE_PYTHON"), str(RUNNER)]
            if os.environ.get("AFIX_DENOISE_DEVICE"):
                command += ["--device", os.environ["AFIX_DENOISE_DEVICE"]]
            self.log = open(self.folder / "reference.log", "w", encoding="utf-8")
            self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log,
                                            text=True, encoding="utf-8")
            self.device = self.ask(dict(hello=True)).get("device")
        self.process.stdin.write(json.dumps(job) + "\n")
        self.process.stdin.flush()
        line = self.process.stdout.readline()
        if not line:
            self.log.flush()
            tail = (self.folder / "reference.log").read_text(encoding="utf-8", errors="replace")[-2000:]
            pytest.fail("the denoise reference stopped:\n" + tail)
        return json.loads(line)

    def run(self, key, audio, sr, modules, params=None, dither=True, chunk=None, runs=1, network=None):
        """`runs` reference results and the fixes, or the error text when the reference refuses the audio.
        `key` names the audio: the same key and settings are computed once per session."""
        key = (key, tuple(modules), json.dumps(params or {}, sort_keys=True), dither, chunk, runs, network)
        if key not in self.results:
            self.count += 1
            source = self.folder / f"{self.count}.in.f64"
            outputs = [self.folder / f"{self.count}.{i}.f64" for i in range(runs)]
            np.ascontiguousarray(audio, dtype="<f8").tofile(source)
            answer = self.ask(dict({"in": str(source)}, out=[str(p) for p in outputs], sr=sr,
                                   channels=audio.shape[1], modules=list(modules), params=params or {},
                                   dither=dither, chunk=chunk, network=network))
            if answer["ok"]:
                found = [np.fromfile(p, dtype="<f8").reshape(audio.shape) for p in outputs]
                self.results[key] = (found, answer["fixes"])
            else:
                self.results[key] = (None, answer["error"])
            for path in [source] + outputs:
                path.unlink(missing_ok=True)
        return self.results[key]

    def close(self):
        if self.process is not None:
            self.process.stdin.close()
            self.process.wait(timeout=60)
            self.log.close()


@pytest.fixture(scope="session")
def reference(tmp_path_factory):
    engine = Reference(tmp_path_factory.mktemp("denoise-reference"))
    yield engine
    engine.close()


def _demo_levels():
    """Two channels at different levels, the first above full scale: each channel gets its own input gain."""
    x, sr = corpus.demo()
    voice = x.mean(axis=1) / np.max(np.abs(x))
    return np.ascontiguousarray(np.column_stack([1.4 * voice, 0.3 * voice])), sr


def _demo_quiet():
    """Below SILENT_PEAK: the module passes the audio through without running the network."""
    x, sr = corpus.demo()
    return x * (2e-5 / np.max(np.abs(x))), sr


def _demo_one_sided():
    """Above SILENT_PEAK, but no sample above 32768 as 32-bit PCM: ClearVoice reads the file as 16-bit."""
    x, sr = corpus.demo()
    x = x * (6e-5 / np.max(np.abs(x)))
    if np.max(x) > -np.min(x):
        x = -x
    return np.minimum(x, 1.2e-5), sr


def _demo_short():
    """30 ms of voice: less than one 40 ms frame of the model."""
    x, sr = corpus.demo()
    at = int(np.argmax(np.abs(x[:, 0])))
    return np.ascontiguousarray(x[at - 720:at + 720]), sr


# name: (audio, part length in seconds or None for the module's own 300 s)
CASES = {
    "demo": (corpus.demo, None),                               # 48 kHz mono, one pass through the network
    "demo-levels": (_demo_levels, None),                       # per-channel gain
    "demo-parts": (corpus.demo, 4.0),                          # three parts: margins and two crossfades
    "session-44k": (corpus.PUBLIC["session-44k"], None),       # stereo, resampled, 4 s decoding windows
    "hum-16000-50": (corpus.PUBLIC["hum-16000-50"], None),     # stereo, resampled up by 3
    "hum-96000-60.08": (corpus.PUBLIC["hum-96000-60.08"], None),  # stereo, resampled down by 2
    "demo-quiet": (_demo_quiet, None),
    "demo-one-sided": (_demo_one_sided, None),
}


def errors(actual, expected):
    difference = actual - expected
    return float(np.max(np.abs(difference))) if difference.size else 0., float(np.sqrt(np.mean(difference ** 2)))


def without_dither(reference, key, audio, sr, modules, chunk, tmp_path, same_network=False):
    """Both engines with the dither off: (reference audio, reference fixes, C++ audio, C++ fixes). Kept for
    the session, because the comparison with dither needs the distance between these two as well."""
    model = setting("AFIX_DENOISE_MODEL") if same_network else None
    found, fixes = reference.run(key, audio, sr, modules, dither=False, chunk=chunk, network=model)
    if found is None and "onnxruntime" in fixes and os.environ.get("AFIX_REQUIRE_DENOISE") != "1":
        pytest.skip("the reference interpreter has no onnxruntime: " + fixes)
    assert found is not None, fixes
    name = (key, tuple(modules), chunk)
    if name not in reference.native:
        reference.native[name] = corpus.native(audio, sr, modules, {}, tmp_path, options(dither=0, chunk=chunk))
    return (found[0], fixes) + reference.native[name]


def strict(reference, key, audio, sr, modules, chunk, tmp_path, record_property, same_network=False):
    expected, fixes, actual, native_fixes = without_dither(reference, key, audio, sr, modules, chunk, tmp_path,
                                                           same_network)
    assert actual.shape == expected.shape
    assert native_fixes == fixes
    worst, rms = errors(actual, expected)
    record_property("reference_device", reference.device)
    record_property("max_abs_error", worst)
    record_property("rms_error", rms)
    record_property("output_rms", float(np.sqrt(np.mean(expected ** 2))))
    # The limits are for full scale 1.0. A result above full scale gets that much more room.
    on_cpu = str(reference.device).startswith("cpu")
    limit = SAME_NETWORK if same_network else corpus.TOLERANCE["denoise"] if on_cpu else GPU_TOLERANCE
    limit *= max(1.0, float(np.max(np.abs(expected))))
    record_property("limit", limit)
    assert worst <= limit, f"max abs error {worst:.3e}, rms {rms:.3e}"


def statistical(reference, key, audio, sr, chunk, tmp_path, record_property):
    runs, fixes = reference.run(key, audio, sr, ["denoise"], dither=True, chunk=chunk, runs=REFERENCE_RUNS)
    across, between = [], [errors(a, b) for i, a in enumerate(runs) for b in runs[:i]]
    for seed in SEEDS:
        actual, native_fixes = corpus.native(audio, sr, ["denoise"], {}, tmp_path, options(chunk=chunk, seed=seed))
        assert native_fixes == fixes
        across += [errors(actual, run) for run in runs]
    worst, rms = np.median(across, axis=0)
    spread_worst, spread_rms = np.median(between, axis=0)
    expected, _, actual, _ = without_dither(reference, key, audio, sr, ["denoise"], chunk, tmp_path)
    offset_worst, offset_rms = errors(actual, expected)
    limit_rms, limit_worst = RMS_FACTOR * spread_rms + offset_rms, MAX_FACTOR * spread_worst + offset_worst
    record_property("reference_device", reference.device)
    record_property("max_abs_error", worst)
    record_property("rms_error", rms)
    record_property("reference_spread_max", spread_worst)
    record_property("reference_spread_rms", spread_rms)
    record_property("rms_ratio", rms / spread_rms if spread_rms else 0.)
    record_property("max_ratio", worst / spread_worst if spread_worst else 0.)
    record_property("rms_of_limit", rms / limit_rms if limit_rms else 0.)
    record_property("max_of_limit", worst / limit_worst if limit_worst else 0.)
    assert rms <= limit_rms, f"rms {rms:.3e} against a reference spread of {spread_rms:.3e}"
    assert worst <= limit_worst, f"max {worst:.3e} against a reference spread of {spread_worst:.3e}"


@pytest.mark.parametrize("case", sorted(CASES))
def test_public_audio_same_network(case, reference, tmp_path, record_property):
    corpus.core_tool()
    build, chunk = CASES[case]
    audio, sr = build()
    strict(reference, case, audio, sr, ["denoise"], chunk, tmp_path, record_property, same_network=True)


@pytest.mark.parametrize("case", sorted(CASES))
def test_public_audio_without_dither(case, reference, tmp_path, record_property):
    corpus.core_tool()
    build, chunk = CASES[case]
    audio, sr = build()
    strict(reference, case, audio, sr, ["denoise"], chunk, tmp_path, record_property)


@pytest.mark.parametrize("case", sorted(CASES))
def test_public_audio_with_dither(case, reference, tmp_path, record_property):
    corpus.core_tool()
    build, chunk = CASES[case]
    audio, sr = build()
    statistical(reference, case, audio, sr, chunk, tmp_path, record_property)


def test_chain_around_denoise(reference, tmp_path, record_property):
    """Denoise between two ported modules, in the app's order: hum 23, denoise 30, sibilance 40."""
    corpus.core_tool()
    audio, sr = corpus.PUBLIC["demo-hum50"]()
    modules = ["hum", "denoise", "sibilance"]
    strict(reference, "demo-hum50", audio, sr, modules, None, tmp_path, record_property, same_network=True)
    strict(reference, "demo-hum50", audio, sr, modules, None, tmp_path, record_property)


def test_untouched_when_silent(reference, tmp_path):
    """A part the module skips must come back bit for bit, in both engines."""
    corpus.core_tool()
    audio, sr = _demo_quiet()
    (expected,), _ = reference.run("demo-quiet", audio, sr, ["denoise"], dither=False)
    actual, _ = corpus.native(audio, sr, ["denoise"], {}, tmp_path, options(dither=0))
    assert np.array_equal(expected, audio)
    assert np.array_equal(actual, audio)


def test_shorter_than_one_frame(reference, tmp_path):
    """The model needs 40 ms. The reference refuses less (torchaudio asserts), and so does the port."""
    corpus.core_tool()
    audio, sr = _demo_short()
    found, error = reference.run("demo-short", audio, sr, ["denoise"], dither=False)
    assert found is None and "window size" in error, error
    with pytest.raises(AssertionError, match="shorter than one frame of the model"):
        corpus.native(audio, sr, ["denoise"], {}, tmp_path, options(dither=0))


def test_seed_decides_the_dither(tmp_path, record_property):
    """The port's dither is seeded: the same seed repeats the result exactly, another seed moves it."""
    corpus.core_tool()
    audio, sr = corpus.demo()
    audio = audio[:3 * sr]
    first, _ = corpus.native(audio, sr, ["denoise"], {}, tmp_path, options(seed=1))
    again, _ = corpus.native(audio, sr, ["denoise"], {}, tmp_path, options(seed=1))
    other, _ = corpus.native(audio, sr, ["denoise"], {}, tmp_path, options(seed=2))
    assert np.array_equal(first, again)
    worst, rms = errors(other, first)
    record_property("seed_spread_max", worst)
    record_property("seed_spread_rms", rms)
    assert 0 < worst < 0.1


def test_missing_pieces_are_named(tmp_path):
    """No library, no model or a wrong model must end in an error that says which, never in a crash."""
    tool = corpus.core_tool()
    model = setting("AFIX_DENOISE_MODEL")
    audio, sr = corpus.demo()
    audio = audio[:sr]

    def refused(extra, word):
        with pytest.raises(AssertionError, match=word):
            corpus.native(audio, sr, ["denoise"], {}, tmp_path, extra)

    refused(["--denoise-model", tmp_path / "absent.onnx"], "model")
    refused(["--denoise-model", model, "--denoise-runtime", tmp_path / "absent.dll"], "ONNX Runtime")
    refused(["--denoise-model", model, "--denoise-runtime", "onnxruntime.dll"], "ONNX Runtime.*absolute")
    refused(["--denoise-model", model, "--denoise-runtime", tool], "ONNX Runtime")   # a file that is no library
    (tmp_path / "broken.onnx").write_bytes(b"not a model")
    refused(["--denoise-model", tmp_path / "broken.onnx"], "model")
    # Another network: the speech detector's ONNX file has other inputs.
    from openaudiofix import speech
    from openaudiofix.errors import ModuleUnavailable
    try:
        refused(["--denoise-model", speech.ensure_model(download=False)], "model.*not mossformer2_se_48k")
    except ModuleUnavailable:
        pass


def _private_cases():
    return corpus.private_files()


def _private(path):
    audio, sr = corpus.private(path)
    return np.ascontiguousarray(audio[:PRIVATE_SECONDS * sr]), sr


@pytest.mark.private
@pytest.mark.parametrize("path", _private_cases(), ids=[p.stem for p in _private_cases()])
def test_private_recordings_same_network(path, reference, tmp_path, record_property):
    corpus.core_tool()
    audio, sr = _private(path)
    strict(reference, path.stem, audio, sr, ["denoise"], None, tmp_path, record_property, same_network=True)


@pytest.mark.private
@pytest.mark.parametrize("path", _private_cases(), ids=[p.stem for p in _private_cases()])
def test_private_recordings_without_dither(path, reference, tmp_path, record_property):
    corpus.core_tool()
    audio, sr = _private(path)
    strict(reference, path.stem, audio, sr, ["denoise"], None, tmp_path, record_property)


@pytest.mark.private
@pytest.mark.parametrize("path", _private_cases(), ids=[p.stem for p in _private_cases()])
def test_private_recordings_with_dither(path, reference, tmp_path, record_property):
    corpus.core_tool()
    audio, sr = _private(path)
    statistical(reference, path.stem, audio, sr, None, tmp_path, record_property)
