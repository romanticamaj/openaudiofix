"""Audio the parity gate runs through both engines. Public cases are built from the demo
recording and synthetic defects. Private recordings are read from AFIX_PRIVATE_AUDIO."""
import functools
import os
import subprocess
import tempfile
from pathlib import Path

import numpy as np
import pytest

from openaudiofix import chain, io
from tests.conftest import PRIVATE_DIR, REPO
from tests.regression import public_cases
from tests.test_voice_repairs import scene

# Largest absolute sample difference allowed between the engines, per module, at full scale 1.0.
# Tighten a value when a port gets closer. Never loosen one to make a failure pass.
TOLERANCE = {"hum": 1e-10, "mouth": 1e-12, "plosive": 1e-10, "sibilance": 1e-10, "declip": 1e-6, "glitch": 1e-6}


def core_tool():
    """Path of the built afix_core. Missing is a skip, or a failure when the gate demands it."""
    given = os.environ.get("AFIX_NATIVE_CORE")
    exe = "afix_core.exe" if os.name == "nt" else "afix_core"
    # Visual Studio and Xcode put the tool in a Release folder, Ninja and Make beside the build files.
    found = [Path(given)] if given else [REPO / "build" / d / "native" / "core" / sub / exe
                                         for d in ("native", "dsp") for sub in ("", "Release")]
    for path in found:
        if path.is_file():
            return path
    message = "afix_core is not built (cmake --preset dsp && cmake --build --preset dsp, or set AFIX_NATIVE_CORE)"
    if os.environ.get("AFIX_REQUIRE_NATIVE") == "1":
        pytest.fail(message)
    pytest.skip(message)


@functools.lru_cache(maxsize=None)
def demo():
    src = io.decode(REPO / "docs" / "demo" / "before.mp3")
    return np.ascontiguousarray(src.audio, dtype=np.float64), src.sr


def _tone(t, f, amp, phase=0.):
    return amp * np.sin(2 * np.pi * f * t + phase)


def _hum(sr, base):
    t = np.arange(sr * 4) / sr
    voice = _tone(t, 173, .08) + _tone(t, 693, .035)
    return np.column_stack([voice + _tone(t, base, .05) + _tone(t, base * 2, .021, .5), voice]), sr


def _demo_hum(base):
    x, sr = demo()
    t = np.arange(len(x)) / sr
    return x * .5 + (_tone(t, base, .02) + _tone(t, 2 * base, .008, .4) + _tone(t, 3 * base, .004, 1.1))[:, None], sr


def _session(sr):
    """Half a minute with every voice defect, so events land on both sides of a 12 s window edge."""
    order = ["mouth", "plosive", "sibilance", "kick", "snare", "tone", "short_s", "plosive", "mouth", "sibilance"]
    parts = [scene(sr, order[i % len(order)])[0] for i in range(19)]
    x = np.concatenate(parts)
    t = np.arange(len(x)) / sr
    x[:, 1] += _tone(t, 60, .012) + _tone(t, 120, .005, .3)
    return x, sr


def _scene(sr, event):
    return scene(sr, event)[0], sr


def _public(name):
    def build():
        with tempfile.TemporaryDirectory() as folder:
            src = io.decode(public_cases.write_case(name, Path(folder) / "case.wav"))
            return np.ascontiguousarray(src.audio, dtype=np.float64), src.sr
    return build


PUBLIC = {
    "demo": demo,
    "demo-hum50": lambda: _demo_hum(50),
    "demo-hum60": lambda: _demo_hum(60.07),
    "session-48k": lambda: _session(48000),
    "session-44k": lambda: _session(44100),
    **{f"hum-{sr}-{base}": (lambda sr=sr, base=base: _hum(sr, base))
       for sr, base in ((16000, 50), (44100, 60), (48000, 49.85), (96000, 60.08))},
    **{f"{event}-{sr}": (lambda sr=sr, event=event: _scene(sr, event))
       for sr in (16000, 44100, 48000, 96000) for event in ("mouth", "plosive", "sibilance")},
    "synthetic-clipping": _public("declip"),
    "synthetic-dropouts": _public("glitch"),
}


def private_files():
    return sorted(PRIVATE_DIR.glob("*.wav")) if PRIVATE_DIR.is_dir() else []


def private(path):
    import soundfile as sf
    audio, sr = sf.read(str(path), dtype="float64", always_2d=True)
    return audio, sr


def reference(audio, sr, modules, params):
    """The offline Python engine: final audio and every fix, in stage order."""
    stages = chain.run_chain(audio, sr, modules, params)
    fixes = [dict(module=s.module, start=f.start, end=f.end, channel=f.channel, kind=f.kind)
             for s in stages for f in s.fixes]
    return stages[-1].audio, fixes


def native(audio, sr, modules, params, folder):
    """The same chain through the built C++ engine."""
    import json
    folder = Path(folder)
    np.ascontiguousarray(audio, dtype="<f8").tofile(folder / "in.f64")
    cmd = [str(core_tool()), "--sr", str(sr), "--channels", str(audio.shape[1]), "--in", str(folder / "in.f64"),
           "--out", str(folder / "out.f64"), "--fixes", str(folder / "fixes.json")]
    for mid in modules:
        given = ",".join(f"{k}={v}" for k, v in params.get(mid, {}).items())
        cmd += ["--module", mid + (":" + given if given else "")]
    done = subprocess.run(cmd, capture_output=True, text=True)
    assert done.returncode == 0, done.stderr
    out = np.fromfile(folder / "out.f64", dtype="<f8").reshape(-1, audio.shape[1])
    return out, json.loads((folder / "fixes.json").read_text(encoding="utf-8"))
