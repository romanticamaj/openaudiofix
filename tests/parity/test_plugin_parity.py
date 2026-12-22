"""Gate: the plug-in's Full repair must give the same result as the Python engine.

A small host loads the built VST3, plays the recording once while the plug-in captures it,
waits for the repair and plays it again. What comes out must equal the offline result after
rounding to the 32-bit samples a host works with.

    cmake --preset native && cmake --build --preset native
    python -m pytest tests/parity/test_plugin_parity.py -q
    AFIX_PRIVATE_AUDIO=<folder> python -m pytest tests/parity/test_plugin_parity.py -m private -q
"""
import os
import subprocess
import zlib

import numpy as np
import pytest

from tests.conftest import REPO
from tests.parity import corpus
from tests.parity.test_core_parity import CHAINS

# One step of a 32-bit sample at full scale. The two engines agree far more closely in double
# precision, so a difference this small only appears where a value sits on a rounding boundary.
STEP = 2.0 ** -23
HUM = {"auto": 1 / 3, "50": 2 / 3, "60": 1.0}


def plugin_host():
    """The host tool and the VST3 bundle. Missing is a skip, or a failure when the gate demands it."""
    exe = "afix_host_smoke.exe" if os.name == "nt" else "afix_host_smoke"
    tests = REPO / "build" / "native" / "native" / "tests"
    built = [p for p in (tests / exe, tests / "Release" / exe) if p.is_file()]
    host = os.environ.get("AFIX_PLUGIN_HOST") or (built[0] if built else tests / exe)
    bundle = os.environ.get("AFIX_PLUGIN_VST3")
    if not bundle:
        found = sorted((REPO / "build" / "native" / "native" / "plugin").glob("**/VST3/OpenAudioFix Voice.vst3"))
        bundle = found[0] if found else None
    if bundle and os.path.isfile(host) and os.path.exists(bundle):
        return str(host), str(bundle)
    message = "the plug-in is not built (cmake --preset native && cmake --build --preset native)"
    if os.environ.get("AFIX_REQUIRE_NATIVE") == "1":
        pytest.fail(message)
    pytest.skip(message)


def settings(modules, params):
    """The plug-in parameters, as normalised values, for a chain of the offline app."""
    out = {}
    for mid in modules:
        given = params.get(mid, {})
        if mid == "declip":
            out["Full declip"] = 1
        elif mid == "denoise":
            out["Full background repair"] = 1
        elif mid == "glitch":
            out["Full glitch repair"] = 1
        elif mid == "speech":
            out["Full keep speech only"] = {"low": 1, "mid": 2, "high": 3}[given.get("sensitivity", "mid")] / 3
            out["Full speech lead-in"] = given.get("pad_before_ms", 50) / 1000
            out["Full speech tail"] = given.get("pad_after_ms", 100) / 1000
            out["Full shortest pause removed"] = given.get("min_gap_ms", 300) / 2000
        elif mid == "hum":
            out["Full mains hum"] = HUM[given.get("frequency", "auto")]
            out["Full harmonics"] = (given.get("harmonics", 5) - 1) / 7
            out["Full hum reduction"] = given.get("strength", 85) / 100
        else:
            name = {"mouth": "Full mouth clicks", "plosive": "Full plosives", "sibilance": "Full sibilance"}[mid]
            out[name] = given.get("strength", 65) / 100
    return out


def through_plugin(audio, sr, modules, params, folder, *extra):
    host, bundle = plugin_host()
    np.ascontiguousarray(audio, dtype="<f8").tofile(folder / "in.f64")
    cmd = [host, bundle, "--repair", "--sr", str(sr), "--channels", str(audio.shape[1]),
           "--in", str(folder / "in.f64"), "--out", str(folder / "out.f32"), *extra]
    for name, value in settings(modules, params).items():
        cmd += ["--set", f"{name}={value!r}"]
    env = dict(os.environ, AFIX_VOICE_DATA=str(folder / "takes"))
    done = subprocess.run(cmd, capture_output=True, text=True, env=env)
    assert done.returncode == 0, done.stdout + done.stderr
    return np.fromfile(folder / "out.f32", dtype="<f4").reshape(-1, audio.shape[1])


def compare(audio, sr, modules, params, tmp_path, record_property, key):
    # A host hands the plug-in 32-bit samples, so that is what both engines repair.
    audio = np.ascontiguousarray(audio, dtype=np.float32).astype(np.float64)
    expected, _ = corpus.reference(audio, sr, modules, params)
    # Vary how the host drives the plug-in: block size, timeline position, and a session reload.
    seed = zlib.crc32(key.encode())
    extra = ["--timeline", str(seed % 1_000_003)]
    if seed % 3:
        extra += ["--block", str((64, 480, 1024, 4096)[seed % 4])]
    if seed % 2:
        extra += ["--reload"]
    actual = through_plugin(audio, sr, modules, params, tmp_path, *extra).astype(np.float64)
    assert actual.shape == expected.shape
    rounded = expected.astype(np.float32).astype(np.float64)
    error = float(np.max(np.abs(actual - rounded))) if rounded.size else 0.
    record_property("max_abs_error", error)
    peak = max(1.0, float(np.max(np.abs(expected)))) if expected.size else 1.0
    assert error <= max(corpus.TOLERANCE[m] for m in modules) + STEP * peak, f"max abs error {error:.3e}"
    untouched = expected == audio
    assert np.array_equal(actual[untouched], audio[untouched])
    assert takes(tmp_path) == (1 if seed % 2 else 0), "a take file outlived a session that never saved it"


def takes(folder):
    return len(list((folder / "takes").glob("*.afixtake"))) if (folder / "takes").is_dir() else 0


@pytest.mark.native
@pytest.mark.parametrize("case", sorted(corpus.PUBLIC))
@pytest.mark.parametrize("chain", CHAINS, ids=[c[0] for c in CHAINS])
def test_public_audio(case, chain, tmp_path, record_property):
    plugin_host()
    audio, sr = corpus.PUBLIC[case]()
    compare(audio, sr, chain[1], chain[2], tmp_path, record_property, f"{case}/{chain[0]}")


@pytest.mark.native
@pytest.mark.private
@pytest.mark.parametrize("path", corpus.private_files(), ids=[p.stem for p in corpus.private_files()])
@pytest.mark.parametrize("chain", CHAINS, ids=[c[0] for c in CHAINS])
def test_private_recordings(path, chain, tmp_path, record_property):
    plugin_host()
    audio, sr = corpus.private(path)
    compare(audio, sr, chain[1], chain[2], tmp_path, record_property, f"{path.stem}/{chain[0]}")


@pytest.mark.native
def test_live_host_capture(tmp_path):
    """At real-time speed the capture must keep up without waiting for the worker."""
    plugin_host()
    audio, sr = corpus.PUBLIC["plosive-48000"]()
    audio = np.ascontiguousarray(audio, dtype=np.float32).astype(np.float64)
    expected, _ = corpus.reference(audio, sr, ["plosive", "sibilance"], {})
    actual = through_plugin(audio, sr, ["plosive", "sibilance"], {}, tmp_path, "--realtime", "--block", "256")
    assert np.max(np.abs(actual - expected.astype(np.float32))) <= corpus.TOLERANCE["plosive"] + STEP
