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
TOLERANCE = {"hum": 1e-10, "mouth": 1e-12, "plosive": 1e-10, "sibilance": 1e-10, "declip": 1e-9, "glitch": 1e-9,
             "speech": 1e-15,
             # Dither off on both sides and the reference on the CPU (tests/parity/test_denoise_parity.py). What
             # is left is float32 rounding in the network, ONNX Runtime here and torch there: 9.5e-5 at worst
             # on x64 Windows.
             "denoise": 3e-4}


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


def _quietest(x, sr, start, end):
    """Sample at the middle of the quietest 50 ms between two times (s): a place to cut between phrases."""
    width = sr // 20
    frames = (x[int(start * sr):int(end * sr)] ** 2).sum(axis=1)
    count = len(frames) // width
    energy = frames[:count * width].reshape(count, width).sum(axis=1)
    return int(start * sr) + int(np.argmin(energy)) * width + width // 2


def _speech_scene(sr, stereo):
    """The demo recording cut into three phrases, with what the speech module must tell apart in between:
    room tone, digital silence, a thud, clicks, a noise burst, a sustained chord, a hummed note, a whistle,
    and pauses on both sides of min_gap. Seeded, so both engines always see the same samples."""
    from scipy.signal import butter, resample_poly, sosfilt
    rng = np.random.default_rng(20261222)
    voice, voice_sr = demo()
    voice = voice.mean(axis=1)
    if sr != voice_sr:
        voice = resample_poly(voice, sr, voice_sr)
    cuts = [0, _quietest(voice[:, None], sr, 2.5, 4.0), _quietest(voice[:, None], sr, 6.0, 7.5), len(voice)]
    edge = np.sin(np.linspace(0, np.pi / 2, sr // 200)) ** 2
    phrases = []
    for a, b in zip(cuts[:-1], cuts[1:]):
        part = voice[a:b].copy()
        part[:len(edge)] *= edge
        part[-len(edge):] *= edge[::-1]
        phrases.append(part)

    def quiet(seconds):
        return np.zeros(int(seconds * sr))

    def t(seconds):
        return np.arange(int(seconds * sr)) / sr

    def shaped(x, attack=0.01):
        ramp = np.minimum(np.arange(len(x)) / (attack * sr), 1.0)
        return x * ramp * ramp[::-1]

    thud = (0.9 * np.sin(2 * np.pi * 80 * t(0.6)) * np.exp(-t(0.6) / 0.012)
            + 0.03 * np.sin(2 * np.pi * 70 * t(0.6)) * np.exp(-t(0.6) / 0.2))
    click = 0.5 * sosfilt(butter(4, 4000, "highpass", fs=sr, output="sos"), rng.standard_normal(int(0.004 * sr)))
    burst = shaped(0.08 * rng.standard_normal(int(0.45 * sr)))
    chord = shaped(sum(0.05 / h * np.sin(2 * np.pi * f * h * t(6.5) + h)
                       for f in (220.0, 277.18, 329.63) for h in (1, 2, 3)), 0.05)
    hum = shaped(sum(0.12 / h * np.sin(2 * np.pi * 185 * h * t(0.7) + 0.2 * h * np.sin(2 * np.pi * 5 * t(0.7)))
                     for h in (1, 2, 3, 4)), 0.03)
    whistle = shaped(0.1 * np.sin(2 * np.pi * 660 * t(0.8)) + 0.02 * np.sin(2 * np.pi * 1320 * t(0.8)), 0.03)
    parts = [quiet(1.2), phrases[0], quiet(0.2), phrases[0][:sr], quiet(0.9), thud, quiet(0.6), click, quiet(0.35),
             click, quiet(0.5), phrases[1], quiet(0.7), burst, quiet(0.8), hum, quiet(0.9), chord, quiet(0.6),
             whistle, quiet(0.5), phrases[2], quiet(0.25), click, quiet(1.0)]
    x = np.concatenate(parts)
    x = x + 10 ** (-62 / 20) * rng.standard_normal(len(x))       # room tone
    x = np.concatenate([x, np.zeros(sr)])                          # then the recorder stops: digital silence
    if stereo:
        other = 0.8 * x + 10 ** (-66 / 20) * rng.standard_normal(len(x))
        return np.ascontiguousarray(np.column_stack([x, other])), sr
    return np.ascontiguousarray(x[:, None]), sr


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
    "speech-48k": lambda: _speech_scene(48000, True),
    "speech-44k": lambda: _speech_scene(44100, False),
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


def native(audio, sr, modules, params, folder, extra=()):
    """The same chain through the built C++ engine. extra: more options for the tool."""
    import json
    folder = Path(folder)
    np.ascontiguousarray(audio, dtype="<f8").tofile(folder / "in.f64")
    cmd = [str(core_tool()), "--sr", str(sr), "--channels", str(audio.shape[1]), "--in", str(folder / "in.f64"),
           "--out", str(folder / "out.f64"), "--fixes", str(folder / "fixes.json")]
    for mid in modules:
        given = ",".join(f"{k}={v}" for k, v in params.get(mid, {}).items())
        cmd += ["--module", mid + (":" + given if given else "")]
    cmd += [str(arg) for arg in extra]
    done = subprocess.run(cmd, capture_output=True, text=True)
    assert done.returncode == 0, done.stderr
    out = np.fromfile(folder / "out.f64", dtype="<f8").reshape(-1, audio.shape[1])
    return out, json.loads((folder / "fixes.json").read_text(encoding="utf-8"))
