"""Install the built installer the way a person does, and check what a DAW would find. For CI machines.

    python native/tools/check_install.py --install-on-this-computer

This writes to the system's plug-in folders and needs administrator rights (sudo on macOS), so it refuses
to run without the option. It installs build/dist's installer with its defaults, then with no AFIX_*
variable set it checks that
  - the plug-in is where DAWs look and is the one from the release ZIP,
  - the plug-in's own code finds the installed model and accepts it as the published one,
  - the installed plug-in repairs a second of noise with Background repair.
On Windows it then uninstalls and checks that nothing is left. On macOS the Audio Unit is validated with
auval. A macOS package has no uninstaller, so the installed files stay: do not run this on your own Mac.
"""
import argparse
import os
import random
import re
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
NAME = "OpenAudioFix Voice"
MODEL = "mossformer2_se_48k.onnx"
MAC = sys.platform == "darwin"


def tool(build, name):
    exe = name + ("" if MAC else ".exe")
    return str(next(p for p in (build / "native/tests/Release" / exe, build / "native/tests" / exe) if p.is_file()))


def check(build, output):
    version = re.search(r"project\(OpenAudioFixNative VERSION ([\d.]+)", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))[1]
    env = {k: v for k, v in os.environ.items() if not k.startswith("AFIX_")}
    if MAC:
        package = output / f"OpenAudioFix-Voice-{version}-macOS-universal.pkg"
        shared = notes = Path("/Library/Application Support/OpenAudioFix/Voice")
        vst3 = Path("/Library/Audio/Plug-Ins/VST3") / f"{NAME}.vst3"
        component = Path("/Library/Audio/Plug-Ins/Components") / f"{NAME}.component"
        subprocess.run(["sudo", "installer", "-pkg", str(package), "-target", "/"], check=True)
        for bundle in (vst3, component):
            subprocess.run(["codesign", "--verify", "--deep", "--strict", str(bundle)], check=True)
        binary = vst3 / "Contents/MacOS" / NAME
    else:
        setup = output / f"OpenAudioFix-Voice-{version}-Windows-x64-Setup.exe"
        shared = Path(os.environ["ProgramData"]) / "OpenAudioFix" / "Voice"
        notes = Path(os.environ["ProgramW6432"]) / NAME
        vst3 = Path(os.environ["CommonProgramW6432"]) / "VST3" / f"{NAME}.vst3"
        subprocess.run([str(setup), "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"], check=True, timeout=900)
        binary = vst3 / "Contents/x86_64-win" / f"{NAME}.vst3"

    archive = output / f"OpenAudioFix-Voice-{version}-{'macOS-universal' if MAC else 'Windows-x64'}.zip"
    inside = f"{NAME}.vst3/" + binary.relative_to(vst3).as_posix()
    with zipfile.ZipFile(archive) as z:
        if z.read(inside) != binary.read_bytes():
            raise SystemExit(f"{binary} is not the plug-in of {archive.name}")
    for folder, name in ((shared, f"models/{MODEL}"), (shared, "models/MOSSFORMER2-LICENSE.txt"), (notes, "START-HERE.txt"),
                         (notes, "Licences/AGPL-3.0.txt"), (notes, "Presets/JSON/spoken-word.json")):
        if not (folder / name).is_file():
            raise SystemExit(f"{folder / name} was not installed")

    found = subprocess.run([tool(build, "afix_editor_snapshot"), "--model", "status"], capture_output=True, text=True,
                           env=env, timeout=300)
    line = (found.stdout.strip().splitlines() or [""])[-1]
    print(line)
    wanted = shared / "models" / MODEL
    if found.returncode != 0 or not line.startswith("state=ready ") or Path(line.partition(" file=")[2]) != wanted:
        raise SystemExit(f"The plug-in does not find the installed model: {found.stdout}{found.stderr}")

    with tempfile.TemporaryDirectory() as tmp:
        noise = random.Random(1)
        source, result = Path(tmp) / "in.f64", Path(tmp) / "out.f32"
        source.write_bytes(struct.pack("<48000d", *(noise.uniform(-0.1, 0.1) for _ in range(48000))))
        subprocess.run([tool(build, "afix_host_smoke"), str(vst3), "--repair", "--sr", "48000", "--channels", "1",
                        "--in", str(source), "--out", str(result), "--set", "Full background repair=1"],
                       check=True, env=env, timeout=600)
        if result.stat().st_size != 48000 * 4:
            raise SystemExit("The installed plug-in did not repair with the installed model")

    if MAC:
        # Only the installed Audio Unit may answer: a copy in the user's folder would be validated instead.
        own = Path.home() / "Library/Audio/Plug-Ins/Components" / f"{NAME}.component"
        subprocess.run(["rm", "-rf", str(own)], check=True)
        subprocess.run(["killall", "-9", "AudioComponentRegistrar"], check=False, capture_output=True)
        subprocess.run(["auval", "-v", "aufx", "Ofvx", "Oafx"], check=True, env=env)
    else:
        remover = next((notes / "uninstall").glob("unins*.exe"))
        subprocess.run([str(remover), "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"], check=True, timeout=300)
        import time
        for _ in range(100):
            left = [p for p in (vst3, shared / "models", notes) if p.exists()]
            if not left:
                break
            time.sleep(0.2)
        if left:
            raise SystemExit(f"The uninstaller left {left}")
    print(f"Installed, repaired and checked OpenAudioFix Voice {version}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--build", type=Path, default=ROOT / "build/native")
    cli.add_argument("--output", type=Path, default=ROOT / "build/dist")
    cli.add_argument("--install-on-this-computer", action="store_true", required=True)
    args = cli.parse_args()
    check(args.build.resolve(), args.output.resolve())
