"""Compare the app's normalize() with the compiled JUCE preset codec (optional)."""
import json
import subprocess
import sys
from importlib.util import find_spec
from pathlib import Path


def preset(name, **modules):
    return {"name": name, "schema_version": 1, "modules": list(modules), "params": modules}


def check_export(actual, expected, normalize):
    # Check the raw export too: normalize() adds defaults and ignores unknown
    # root fields, which could otherwise mask a missed control or leaked state.
    portable = {k: v for k, v in expected.items() if k != "engine"}
    if actual != portable or normalize(actual) != expected:
        raise AssertionError(f"Preset mismatch\nwanted {portable!r}\nactual {actual!r}")


def main(binary):
    # The app's module registry also imports soundfile through algorithms.wavio.
    missing = [p for p in ("numpy", "scipy", "soundfile") if find_spec(p) is None]
    if missing:
        print(f"SKIP preset exchange requires {', '.join(missing)}")
        return 77

    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    from openaudiofix.errors import InputError
    from openaudiofix.presets import normalize

    # The first document is independently constructed by the native exporter.
    native = normalize(preset("錄音室人聲",
                              hum={"frequency": "60", "harmonics": 8, "strength": 81},
                              plosive={"strength": 62}, sibilance={"strength": 47}))
    valid = [
        normalize(preset("  遠端「訪談」  ", sibilance={}, plosive={}, hum={"frequency": "50"})),
        normalize(preset('Voice "A"', plosive={"strength": 1})),
        normalize(preset("齒音", sibilance={"strength": 100})),
    ]
    examples = sorted((Path(__file__).resolve().parents[1] / "presets").glob("*.json"))
    if not examples:
        raise AssertionError("Shared voice presets are missing")
    for path in examples:
        doc = json.loads(path.read_text(encoding="utf-8"))
        normalized = normalize(doc)
        check_export(doc, normalized, normalize)
        valid.append(normalized)

    # Exercise every integer percentage through float controls, both mains
    # choices and all harmonic counts, including zero reduction with mains on.
    for level in range(101):
        valid.append(normalize(preset(f"hum {level}", hum={
            "frequency": "60" if level % 2 else "50",
            "strength": level,
            "harmonics": level % 8 + 1,
        })))

    rejected = [
        (normalize(preset("autodetect", hum={})), "autoFrequency"),
        (normalize(preset("offline", plosive={}, declip={})), "unsupportedModule"),
    ]
    for bad, reason in [
        (preset("unknown", unknown={}), "unsupportedModule"),
        (preset("  ", plosive={}), "invalid"),
        (preset("bad strength", sibilance={"strength": 101}), "invalid"),
        (preset("wrong type", hum={"frequency": 50}), "invalid"),
        (preset("wrong version", plosive={}) | {"schema_version": 2}, "invalid"),
    ]:
        try:
            normalize(bad)
        except InputError:
            rejected.append((bad, reason))
        else:
            raise AssertionError(f"Python accepted malformed fixture {bad!r}")

    docs = valid + [doc for doc, _ in rejected]
    result = subprocess.run(
        [binary, "--preset-tests", "--exchange"],
        input="".join(json.dumps(doc, ensure_ascii=False) + "\n" for doc in docs),
        capture_output=True, encoding="utf-8", timeout=30,
    )
    if result.returncode:
        raise RuntimeError(f"Native codec exited {result.returncode}: {result.stderr}")
    results = [json.loads(line) for line in result.stdout.splitlines()]
    if len(results) != len(docs) + 1:
        raise AssertionError(f"Expected {len(docs) + 1} native responses, got {len(results)}")
    for actual, expected in zip(results, [native] + valid):
        check_export(actual, expected, normalize)
    for actual, (doc, reason) in zip(results[1 + len(valid):], rejected):
        if actual != {"error": reason}:
            raise AssertionError(f"Expected {reason} for {doc!r}, got {actual!r}")

    print(f"PASS native export, {len(valid)} Python round trips and {len(rejected)} rejections")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1]))
