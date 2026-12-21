"""Run every test layer and stop at nothing: a report of all of them, non-zero if any failed.

    python tests/check_all.py [--full] [--native]

Types, unit tests, the production build, the real-browser tests, and Python (without the slow tests unless --full).
The browser tests need the build, so a failed build skips them. AFIX_PYTHON names the Python for the browser tests'
server. It defaults to the one running this script. Add --native to build and test the plug-in first and
pass the browser's shared preset download through the newly built JUCE reader. With --native the parity
gate in tests/parity must run: a missing repair core or plug-in is then a failure, not a skip.
"""
import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WEB = ROOT / "web"


def native_checks(env):
    # An old executable must never stand in for a failed configure, build or CTest run.
    env.pop("AFIX_NATIVE_PRESET_TOOL", None)
    build_env = env.copy()
    build_env.setdefault("CMAKE_BUILD_PARALLEL_LEVEL", "2")
    for cmd in (["cmake", "--preset", "native", f"-DAFIX_TEST_PYTHON:FILEPATH={sys.executable}"],
                ["cmake", "--build", "--preset", "native"], ["ctest", "--preset", "native"]):
        print("==", *cmd, flush=True)
        code = subprocess.run(cmd, cwd=ROOT, env=build_env).returncode
        if code:
            return code
    # The Python step then compares this build with the offline engine and may not skip.
    env["AFIX_REQUIRE_NATIVE"] = "1"
    folder = ROOT / "build/native/native/tests"
    name = "afix_editor_snapshot" + (".exe" if os.name == "nt" else "")
    for path in (folder / "Release" / name, folder / name):
        if path.is_file():
            env["AFIX_NATIVE_PRESET_TOOL"] = str(path)
            print(f"== browser preset reader {path}", flush=True)
            return 0
    print(f"== missing {name} in {folder}", flush=True)
    return 1


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--full", action="store_true", help="include slow public Python tests")
    parser.add_argument("--native", action="store_true", help="also build Voice, run CTest and check the browser export")
    args = parser.parse_args(argv)
    npx = "npx.cmd" if os.name == "nt" else "npx"
    npm = "npm.cmd" if os.name == "nt" else "npm"
    marks = "not private and not docker" if args.full else "not private and not docker and not slow"
    env = dict(os.environ, PYTHONUTF8="1", AFIX_PYTHON=os.environ.get("AFIX_PYTHON", sys.executable))
    steps = [
        ("types", [npx, "tsc", "--noEmit", "-p", "."], WEB),
        ("web", [npm, "test"], WEB),
        ("build", [npm, "run", "build"], WEB),
        ("browser", [npx, "playwright", "test", "--reporter=line"], WEB),
        ("python", [sys.executable, "-m", "pytest", "-q", "-m", marks, "tests"], ROOT),
    ]
    if args.native:
        steps.insert(0, ("native", None, ROOT))
    results = {}
    for name, cmd, cwd in steps:
        if name == "browser" and results.get("build") != 0:
            print(f"== {name}: skipped, the build failed", flush=True)
            results[name] = 1
            continue
        print(f"== {name}", flush=True)
        t0 = time.time()
        try:
            results[name] = native_checks(env) if name == "native" else subprocess.run(cmd, cwd=cwd, env=env).returncode
        except OSError as exc:
            print(f"== {name} could not start: {exc}", flush=True)
            results[name] = 1
        print(f"== {name}: {'ok' if results[name] == 0 else 'FAILED'} in {time.time() - t0:.0f} s", flush=True)
    print("\n" + "\n".join(f"{'ok    ' if c == 0 else 'FAILED'} {n}" for n, c in results.items()))
    return 1 if any(results.values()) else 0


if __name__ == "__main__":
    sys.exit(main())
