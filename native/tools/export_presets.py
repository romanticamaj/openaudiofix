"""Generate optional Windows VST3 / REAPER examples from the shared JSON files.

Only consumes our own compiled VST3. The REAPER wrapper is specific to this plug-in's
registered identity. Verify generated chains in the target REAPER version.
"""
import argparse
import base64
import json
import struct
from pathlib import Path

from pedalboard import load_plugin

NAME = "OpenAudioFix Voice"
CID = "ABCDEF019182FAEB4F6166784F667678"
REAPER_ID = 1088363976


def chain(preset):
    # Format notes: https://github.com/git-moss/ProjectConverter/blob/main/src/main/java/de/mossgrabers/projectconverter/format/reaper/model/VstChunkHandler.java
    # Only the known JUCE state layout for this plug-in: component then empty controller.
    tag, version, cid, offset = struct.unpack_from("<4sI32sQ", preset)
    if (tag, version, cid.decode("ascii")) != (b"VST3", 1, CID):
        raise ValueError("Wrong VST3 identity or preset version")
    chunks = struct.unpack_from("<4sI4sQQ4sQQ", preset, offset)
    if chunks != (b"List", 2, b"Comp", 48, offset - 48, b"Cont", offset, 0):
        raise ValueError("Unexpected VST3 preset layout")
    component = preset[48:offset]
    state = struct.pack("<II", len(component), 0x01000000) + component + bytes(8)
    # Two unmodified stereo channels in and out, opaque state, no parameter overrides.
    routing = struct.pack("<IQQ", 2, 1, 2)
    host = struct.pack("<II", REAPER_ID, 0xFEED5EEE) + routing * 2 + struct.pack("<III", len(state), 1, 0x100000)
    header = f'<VST "VST3: {NAME} (OpenAudioFix)" "{NAME}.vst3" 0 "" {REAPER_ID}{{{CID}}} ""'
    lines = ["BYPASS 0 0 0", header, base64.b64encode(host).decode("ascii")]
    lines.extend(base64.b64encode(state[i:i + 96]).decode("ascii") for i in range(0, len(state), 96))
    return "\n".join(lines + ["AAABAAAA", ">", "WAK 0 0", ""])


def export(bundle, output):
    binary = bundle / "Contents" / "x86_64-win" / f"{NAME}.vst3"
    examples = Path(__file__).resolve().parents[1] / "presets"
    if not list(examples.glob("*.json")):
        raise ValueError("Missing shared presets")
    output.mkdir(parents=True, exist_ok=True)
    for path in sorted(examples.glob("*.json")):
        source = json.loads(path.read_text(encoding="utf-8"))
        params = source["params"]
        if set(params) != set(source["modules"]) or set(params) - {"hum", "plosive", "sibilance"}:
            raise ValueError(f"Incompatible preset: {path}")
        values = {"plosives": params.get("plosive", {}).get("strength", 0),
                  "sibilance": params.get("sibilance", {}).get("strength", 0),
                  "mix": 100, "difference": False, "bypass": False, "mains": "Off"}
        if "hum" in params:
            hum = params["hum"]
            values.update(mains=hum["frequency"] + " Hz", harmonics=hum["harmonics"], hum_reduction=hum["strength"])
        fx = load_plugin(str(binary), parameter_values=values)
        if fx.name != NAME:
            raise ValueError("Unexpected VST3 name")
        data = fx.preset_data
        wrapper = chain(data)
        dest = output / (path.stem + ".vstpreset")
        dest.write_bytes(data)
        restored = load_plugin(str(binary))
        restored.load_preset(str(dest))
        for key, expected in values.items():
            actual = getattr(restored, key)
            if actual != expected:
                raise ValueError(f"{path.stem}: {key} restored {actual}, expected {expected}")
        (output / (path.stem + ".RfxChain")).write_text(wrapper, encoding="ascii", newline="\n")
        print(f"PASS {path.stem} VST3 save/load, generated REAPER chain")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    export(args.bundle.resolve(strict=True), args.output.resolve())
