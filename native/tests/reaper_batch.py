"""Prepare REAPER batch jobs or check their rendered WAVs against Pedalboard.

Never starts a DAW, installs an effect or changes a configuration. The local operator
controls the REAPER executable, profile and scan paths. Requires Windows x64.
"""
import argparse
from pathlib import Path

import numpy as np
import soundfile as sf
from pedalboard import load_plugin

NAMES = ("gentle-de-ess", "spoken-word", "voice-50-hz", "voice-60-hz")


def prepare(folder, presets, input_path):
    audio, rate = sf.read(input_path)
    if rate != 48000 or audio.shape != (480000,):
        raise ValueError("Use the 10-second mono input.wav from audition.py")
    # Include both mains frequencies. A quieter right channel tests stereo balance.
    wave = audio + .04 * np.sin(2 * np.pi * 50 * np.arange(audio.size) / rate)
    if np.max(abs(wave)) >= 1:
        raise ValueError("Test input would clip")
    if any(c in str(presets) for c in "'\t\r\n"):
        raise ValueError("Use a preset path without single quotes, tabs or newlines")
    folder.mkdir(parents=True, exist_ok=False)
    source = folder / "input.wav"
    sf.write(source, np.column_stack([wave, wave * .5]), rate, subtype="PCM_24")
    for name in NAMES:
        chain = (presets / f"{name}.RfxChain").resolve(strict=True)
        output = folder / f"{name}.wav"
        task = (f"{source}\t{output}\n<CONFIG\nNCH 2\nCPULIMIT 1\n"
                f"FX_NCH 2\nFXCHAIN '{chain}'\n>\n")
        (folder / f"{name}.txt").write_text(task, encoding="utf-8", newline="\n")
    print(f"Prepared {len(NAMES)} jobs in {folder}. Render each in REAPER, then run with --verify.")


def verify(folder, presets, bundle):
    samples, rate = sf.read(folder / "input.wav", dtype="float32")
    if rate != 48000 or samples.shape != (480000, 2):
        raise ValueError("Unexpected input format")
    binary = bundle / "Contents/x86_64-win" / bundle.name
    for name in NAMES:
        fx = load_plugin(str(binary))
        fx.load_preset(str(presets / f"{name}.vstpreset"))
        expected = fx(samples.T.copy(), rate, buffer_size=253).T
        actual, sr = sf.read(folder / f"{name}.wav")
        if rate != sr or actual.shape != expected.shape:
            raise AssertionError(f"{name}: unexpected output rate or channel layout")
        if np.max(np.abs(expected - samples)) < .001:
            raise AssertionError(f"{name}: test signal did not activate the effect")
        error = np.abs(actual - expected)
        if not np.isfinite(error).all() or np.max(error) >= 2e-6:
            raise AssertionError(f"{name}: unexpected signal difference {np.max(error)}")
        print(f"PASS {name}, {len(actual)} frames, max error {np.max(error):.3g}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("folder", type=Path, help="new scratch folder when preparing, same folder when verifying")
    cli.add_argument("--presets", type=Path, required=True, help="directory from export_presets.py")
    mode = cli.add_mutually_exclusive_group(required=True)
    mode.add_argument("--prepare", type=Path, metavar="INPUT_WAV")
    mode.add_argument("--verify", type=Path, metavar="VST3_BUNDLE")
    args = cli.parse_args()
    location = args.folder.resolve()
    examples = args.presets.resolve(strict=True)
    if args.prepare:
        prepare(location, examples, args.prepare)
    else:
        verify(location, examples, args.verify.resolve(strict=True))
