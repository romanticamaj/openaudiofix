"""Stage a local Windows evaluation bundle with the corresponding sources. No publishing."""
import argparse
import hashlib
import re
import subprocess
import tarfile
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BUNDLE = "OpenAudioFix Voice.vst3"
MODULE = f"{BUNDLE}/Contents/x86_64-win/{BUNDLE}"
METADATA = f"{BUNDLE}/Contents/Resources/moduleinfo.json"
AGPL_SHA = "0d96a4ff68ad6d4b6f1f30f713b18d5184912ba8dd389f86aa7710db079abcb0"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def read_sources(files):
    # Allow-list the native source tree. Never sweep a checkout, local model cache or recordings.
    for name in ("CMakeLists.txt", "CMakePresets.json", "LICENSE"):
        files[f"Source/{name}"] = (ROOT / name).read_bytes()
    for name in ("README.md", "README.zh-TW.md"):
        files[f"Source/native/{name}"] = (ROOT / "native" / name).read_bytes()
    for section in ("dsp", "plugin", "tests", "tools", "presets"):
        for src in sorted((ROOT / "native" / section).iterdir()):
            if src.is_file() and not src.is_symlink() and (src.name == "CMakeLists.txt" or src.suffix in
                                                        (".cpp", ".h", ".py", ".html", ".json", ".cjs")):
                files[f"Source/native/{section}/{src.name}"] = src.read_bytes()
    for lang in ("en", "zh-TW"):
        image = f"docs/screenshots/voice-{lang}.png"
        files[f"Source/{image}"] = (ROOT / image).read_bytes()


def add_licences(files, vendor, config):
    version = re.search(r"JUCE/tar.gz/refs/tags/([\d.]+)", config)[1]
    expected = re.search(r"URL_HASH SHA256=([a-f0-9]{64})", config)[1]
    archive = vendor / f"JUCE-{version}.tar.gz"
    data = archive.read_bytes()
    if digest(data) != expected:
        raise ValueError("JUCE source does not match CMake's pinned SHA256")
    agpl = (vendor / "AGPL-3.0.txt").read_bytes()
    if digest(agpl) != AGPL_SHA:
        raise ValueError("Expected the verified GNU AGPLv3 text. Check for an HTML response or changed source.")
    files["Licences/AGPL-3.0.txt"] = agpl
    files["Licences/OpenAudioFix-MIT.txt"] = (ROOT / "LICENSE").read_bytes()
    files[f"Source/vendor/{archive.name}"] = data
    vst = "modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt"
    with tarfile.open(archive, "r:gz") as source:
        for path, name in (("LICENSE.md", "JUCE-LICENSE.md"), ("JUCE.spdx.json", "JUCE.spdx.json"),
                           (vst, "Steinberg-VST3-SDK.txt")):
            with source.extractfile(f"JUCE-{version}/{path}") as member:
                files[f"Licences/{name}"] = member.read()
    return version


def package(build, output, vendor, presets):
    config = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    version = re.search(r"project\(OpenAudioFixNative VERSION ([\d.]+)", config)[1]
    base = build / "native/plugin/OpenAudioFixPlugin_artefacts/Release/VST3"
    files = {key: (base / key).read_bytes() for key in (MODULE, METADATA)}
    if (not files[MODULE].startswith(b"MZ")
            or f'"Version": "{version}"' not in files[METADATA].decode("utf-8")):
        raise ValueError("Expected the current x64 Windows Release bundle")
    read_sources(files)
    juce = add_licences(files, vendor, config)
    for path in sorted((ROOT / "native/presets").glob("*.json")):
        files[f"Presets/JSON/{path.name}"] = path.read_bytes()
        if presets:
            for extension, group in ((".vstpreset", "VST3"), (".RfxChain", "REAPER")):
                name = path.stem + extension
                files[f"Presets/{group}/{name}"] = (presets / name).read_bytes()
    instructions = (ROOT / "native/tools/INSTALL.txt").read_text(encoding="utf-8")
    files["START-HERE.txt"] = instructions.replace("@VOICE@", version).replace("@JUCE@", juce).encode("utf-8-sig")
    files["Source/native/tools/INSTALL.txt"] = (ROOT / "native/tools/INSTALL.txt").read_bytes()
    files["SHA256SUMS.txt"] = "".join(f"{digest(data)}  {key}\n" for key, data in sorted(files.items())).encode()
    output.mkdir(parents=True, exist_ok=True)
    destination = output / f"OpenAudioFix-Voice-{version}-Windows-x64.zip"
    with tempfile.TemporaryDirectory(prefix="check-", dir=output) as tmp:
        candidate = Path(tmp) / destination.name
        with zipfile.ZipFile(candidate, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=8) as archive:
            for name, data in sorted(files.items()):
                archive.writestr(name, data, compress_type=zipfile.ZIP_STORED if name.endswith(".gz") else None)
        with zipfile.ZipFile(candidate) as archive:
            if set(archive.namelist()) != set(files) or any(archive.read(k) != v for k, v in files.items()):
                raise ValueError("Archive verification failed")
            for name in (MODULE, METADATA):
                archive.extract(name, path=tmp)
        # Exercise the extracted module, never the one in the build tree or a globally installed copy.
        hosts = [build / "native/tests" / cfg / "afix_host_smoke.exe" for cfg in ("Release", "")]
        host = next(exe for exe in hosts if exe.is_file())
        subprocess.run([str(host), str(Path(tmp).resolve() / BUNDLE)], timeout=180, check=True)
        candidate.replace(destination)
    checksum = digest(destination.read_bytes())
    destination.with_suffix(".zip.sha256").write_text(f"{checksum}  {destination.name}\n", encoding="ascii")
    print(f"Verified {destination} ({len(files)} files, {destination.stat().st_size} bytes)\nSHA256 {checksum}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--build", type=Path, default=ROOT / "build/native")
    cli.add_argument("--output", type=Path, default=ROOT / "build/dist")
    cli.add_argument("--vendor", type=Path, default=ROOT / "build/vendor")
    cli.add_argument("--presets", type=Path, help="optional output of export_presets.py")
    args = cli.parse_args()
    package(args.build.resolve(), args.output.resolve(), args.vendor.resolve(), args.presets)
