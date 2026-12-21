"""Independent VST3 audio checks and optional aligned WAVs. Requires pedalboard, numpy, soundfile."""
import argparse
import base64
import json
from pathlib import Path

import numpy as np
import soundfile as sf
from pedalboard import load_plugin


def load_voice(bundle):
    # Pedalboard on Windows expects the module inside the VST3 package.
    module = bundle / "Contents" / "x86_64-win" / bundle.name
    fx = load_plugin(str(module if module.is_file() else bundle))
    assert fx.name == "OpenAudioFix Voice"
    assert set(fx.parameters) == {
        "mains", "harmonics", "hum_reduction", "plosives", "sibilance", "mix", "difference", "bypass"
    }
    return fx


def component(audio, rate, hz):
    kernel = np.exp(-2j * np.pi * hz * np.arange(audio.shape[-1]) / rate)
    return np.abs(2 * (audio * kernel).mean(axis=-1))


def decibels(ratio):
    return 20 * np.log10(np.maximum(1e-12, ratio))


def check_tone(fx):
    rate = 48000
    phase = 2 * np.pi * np.arange(rate * 6) / rate
    mono = .18 * np.sin(50 * phase) + .21 * np.sin(997 * phase)
    stereo = np.array([mono, mono * .5], dtype=np.float32)
    assert np.array_equal(fx(stereo, rate, buffer_size=127), stereo)
    fx.mains, fx.harmonics = "50 Hz", 1
    wet = fx(stereo, rate, buffer_size=127)
    assert np.array_equal(wet, fx(stereo, rate, buffer_size=512))
    assert np.isfinite(wet).all() and wet.shape == stereo.shape
    selected = slice(rate * 3, rate * 5)
    for hz in (50, 997):
        change = decibels(component(wet[:, selected], rate, hz) / component(stereo[:, selected], rate, hz))
        print(f"{hz} Hz, change over seconds 3–5 (L/R): {change} dB")
        assert (change < -50).all() if hz == 50 else (abs(change) < .1).all()
    fx.mix = 50
    half = fx(stereo, rate, buffer_size=31)
    np.testing.assert_allclose(half, (stereo + wet) / 2, atol=1e-6)
    fx.difference = True
    removed = fx(stereo, rate, buffer_size=256)
    np.testing.assert_allclose(half + removed, stereo, atol=1e-6)
    fx.bypass = True
    assert np.array_equal(fx(stereo, rate), stereo)
    print("PASS default, full, half mix, difference, bypass and buffer independence")


def listen_page(folder, data, results, editor):
    """Single file, including media, so the handoff works offline under file://."""
    template = Path(__file__).with_suffix(".html").read_text(encoding="utf-8")
    encode = lambda path: base64.b64encode(path.read_bytes()).decode("ascii")
    peak = max(np.max(np.abs(audio)) for audio in data.values())
    peaks = [(np.max(np.abs(audio.reshape(800, -1)), axis=1) / peak).astype(float).round(4).tolist()
             for audio in data.values()]
    page = (template.replace("__EDITOR__", encode(editor))
            .replace("__FILES__", json.dumps([encode(folder / f"{key}.wav") for key in data]))
            .replace("__MEASUREMENT__", json.dumps(results))
            .replace("__PEAKS__", json.dumps(peaks)))
    (folder / "OpenAudioFix-Voice.html").write_text(page, encoding="utf-8")


def audition(fx, demo, folder, editor):
    source, rate = sf.read(demo, dtype="float32")
    if rate != 48000 or source.shape != (rate * 10,):
        raise ValueError("Expected the project's 10-second 48 kHz mono demo")
    # The original demo already contains clipping and dropouts. Keep them in the
    # reference. Measure only the additional, known synthetic interference.
    phase = 2 * np.pi * np.arange(source.size) / rate
    noisy = source + .045 * np.sin(60 * phase) + .025 * np.sin(120 * phase)
    n = int(.15 * rate)
    t = 2 * np.pi * np.arange(n) / rate
    events = {}
    for start in (1.6, 4.1, 6.3):
        events[start] = ("plosive", .20 * np.sin(54 * t) + .12 * np.sin(34 * t) + .11 * np.sin(86 * t))
    rng = np.random.default_rng(1202)
    for start in (2.2, 5.7, 8.8):
        hz = np.linspace(4900, 9900, 51)
        phases = rng.uniform(0, 2 * np.pi, hz.size)
        events[start] = ("sibilance", .021 * np.sin(np.outer(t, hz) + phases).sum(axis=1))
    for start, (_, burst) in events.items():
        i = round(start * rate)
        noisy[i:i+n] += burst * np.hanning(n)
    before = noisy.astype(np.float32)
    fx.mains, fx.harmonics, fx.hum_reduction = "60 Hz", 4, 85
    fx.plosives, fx.sibilance = 55, 45
    after = fx(before, rate, buffer_size=128)
    fx.difference = True
    difference = fx(before, rate, buffer_size=128)
    np.testing.assert_allclose(after + difference, before, atol=1e-6)
    data = {"input": before, "processed": after, "difference": difference, "reference": source}
    for audio in data.values():
        assert audio.shape == source.shape and np.max(np.abs(audio)) < 1

    def error(x, idx):
        return np.linalg.norm((x - source)[idx])

    results = {"rms_error_change_db": float(decibels(error(after, ...) / error(before, ...))), "events": []}
    for start, (kind, _) in sorted(events.items()):
        i = round(start * rate)
        window = slice(i, i + n)
        change = float(decibels(error(after, window) / error(before, window)))
        results["events"].append({"kind": kind, "start_s": start, "end_s": round(start + n / rate, 3),
                                  "rms_error_change_db": round(change, 3)})
    for hz in (60, 120):
        def component_error(x):
            return component((x - source)[rate:], rate, hz)
        results[f"error_{hz}hz_change_db"] = float(decibels(component_error(after) / component_error(before)))
    print(json.dumps(results, indent=2))
    assert results["rms_error_change_db"] < -1.0
    assert all(results[f"error_{hz}hz_change_db"] < -8.0 for hz in (60, 120))
    assert all(row["rms_error_change_db"] < 0.0 for row in results["events"])
    folder.mkdir(parents=True, exist_ok=True)
    for key, audio in data.items():
        sf.write(folder / f"{key}.wav", audio, rate, subtype="PCM_24")
    (folder / "measurement.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    if editor:
        listen_page(folder, data, results, editor)
    print(f"PASS aligned audition WAVs at {folder}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("--output", type=Path, help="also render the project demo into this scratch directory")
    parser.add_argument("--editor", type=Path, help="include an offline comparison page using this editor PNG")
    args = parser.parse_args()
    if args.editor and not args.output:
        parser.error("--editor requires --output")
    target = args.bundle.resolve(strict=True)
    check_tone(load_voice(target))
    if args.output:
        audition(load_voice(target), Path(__file__).resolve().parents[2] / "docs/demo/before.mp3", args.output, args.editor)
