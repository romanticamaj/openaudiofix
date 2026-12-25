"""Build the release ZIP of OpenAudioFix Voice for this computer's system, with the corresponding sources.

    python native/tools/package.py [--presets build/preset-formats]

Windows gives OpenAudioFix-Voice-<version>-Windows-x64.zip with the VST3. macOS gives
OpenAudioFix-Voice-<version>-macOS-universal.zip with the VST3 and the Audio Unit for Apple silicon and Intel.
The archive is read back, the plug-in inside it is loaded by the test host, and only then is it moved into
place. Nothing is published.
"""
import argparse
import hashlib
import os
import re
import stat
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
NAME = "OpenAudioFix Voice"
VST3 = f"{NAME}.vst3"
AU = f"{NAME}.component"
AGPL_SHA = "0d96a4ff68ad6d4b6f1f30f713b18d5184912ba8dd389f86aa7710db079abcb0"
MAC = sys.platform == "darwin"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def read_sources(files):
    # Allow-list the native source tree. Never sweep a checkout, local model cache or recordings.
    for name in ("CMakeLists.txt", "CMakePresets.json", "LICENSE", "THIRD_PARTY.md"):
        files[f"Source/{name}"] = (ROOT / name).read_bytes()
    for name in ("README.md", "README.zh-TW.md"):
        files[f"Source/native/{name}"] = (ROOT / "native" / name).read_bytes()
    kinds = (".cpp", ".h", ".hpp", ".py", ".html", ".json", ".cjs", ".md", ".txt", ".cmake", ".bin")
    for section in ("dsp", "core", "core/third_party", "plugin", "tests", "tools", "presets", "licences"):
        for src in sorted((ROOT / "native" / section).iterdir()):
            if src.is_file() and not src.is_symlink() and src.suffix in kinds:
                files[f"Source/native/{section}/{src.name}"] = src.read_bytes()
    files["Source/native/assets/icon-1024.png"] = (ROOT / "native/assets/icon-1024.png").read_bytes()
    for lang in ("en", "zh-TW"):
        for image in (f"docs/screenshots/voice-{lang}.png", f"docs/screenshots/voice-full-{lang}.png"):
            files[f"Source/{image}"] = (ROOT / image).read_bytes()


def add_licences(files, vendor, config, build):
    version = re.search(r"JUCE/tar.gz/refs/tags/([\d.]+)", config)[1]
    expected = re.search(r"URL_HASH SHA256=([a-f0-9]{64})", config)[1]
    archive = vendor / f"JUCE-{version}.tar.gz"
    data = archive.read_bytes()
    if digest(data) != expected:
        raise ValueError("JUCE source does not match CMake's pinned SHA256")
    # The text travels with the repository, so packaging does not depend on reaching gnu.org. A checkout
    # may have changed its line ends: the hash is of the text as the FSF publishes it.
    agpl = (ROOT / "native/licences/AGPL-3.0.txt").read_bytes().replace(b"\r\n", b"\n")
    if digest(agpl) != AGPL_SHA:
        raise ValueError("native/licences/AGPL-3.0.txt is not the GNU AGPLv3 text as published")
    files["Licences/AGPL-3.0.txt"] = agpl
    files["Licences/OpenAudioFix-MIT.txt"] = (ROOT / "LICENSE").read_bytes()
    # Code the repair core carries from other projects: PocketFFT, and whatever else is added beside it.
    for notice in sorted((ROOT / "native/core/third_party").glob("*-LICENSE.*")):
        files[f"Licences/{notice.name}"] = notice.read_bytes()
    # ONNX Runtime travels inside the plug-in, so its own notices travel with the archive.
    notices = next((build / "_deps").glob("afix_onnxruntime-src/ThirdPartyNotices.txt"), None)
    if notices is None:
        raise ValueError("ONNX Runtime notices not found in the build folder")
    files["Licences/ONNXRUNTIME-ThirdPartyNotices.txt"] = notices.read_bytes()
    files[f"Source/vendor/{archive.name}"] = data
    vst = "modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt"
    with tarfile.open(archive, "r:gz") as source:
        for path, name in (("LICENSE.md", "JUCE-LICENSE.md"), ("JUCE.spdx.json", "JUCE.spdx.json"),
                           (vst, "Steinberg-VST3-SDK.txt")):
            with source.extractfile(f"JUCE-{version}/{path}") as member:
                files[f"Licences/{name}"] = member.read()
    return version


def read_bundle(folder, bundle, files, modes):
    """Every file of a plug-in bundle, with its permission bits. A bundle here holds no links."""
    top = folder / bundle
    if not top.is_dir():
        raise ValueError(f"Missing {top}")
    for path in sorted(top.rglob("*")):
        if path.is_symlink():
            raise ValueError(f"Unexpected link in the bundle: {path}")
        if path.is_file():
            key = f"{bundle}/{path.relative_to(top).as_posix()}"
            files[key] = path.read_bytes()
            modes[key] = stat.S_IMODE(path.stat().st_mode)


def check_binaries(base, version):
    if not MAC:
        module = (base / "VST3" / VST3 / "Contents/x86_64-win" / VST3).read_bytes()
        info = (base / "VST3" / VST3 / "Contents/Resources/moduleinfo.json").read_text(encoding="utf-8")
        if not module.startswith(b"MZ") or f'"Version": "{version}"' not in info:
            raise ValueError("Expected the current x64 Windows Release bundle")
        return
    for bundle in (base / "VST3" / VST3, base / "AU" / AU):
        binary = bundle / "Contents/MacOS" / NAME
        archs = subprocess.run(["lipo", "-archs", str(binary)], capture_output=True, text=True, check=True).stdout.split()
        if set(archs) != {"arm64", "x86_64"}:
            raise ValueError(f"{bundle.name} is not a universal binary: {archs}")
        subprocess.run(["codesign", "--verify", "--deep", "--strict", str(bundle)], check=True)
        plist = (bundle / "Contents/Info.plist").read_text(encoding="utf-8")
        if f"<string>{version}</string>" not in plist:
            raise ValueError(f"{bundle.name} does not carry version {version}")


def package(build, output, vendor, presets):
    config = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    version = re.search(r"project\(OpenAudioFixNative VERSION ([\d.]+)", config)[1]
    base = build / "native/plugin/OpenAudioFixPlugin_artefacts/Release"
    check_binaries(base, version)
    files, modes = {}, {}
    read_bundle(base / "VST3", VST3, files, modes)
    if MAC:
        read_bundle(base / "AU", AU, files, modes)
    read_sources(files)
    juce = add_licences(files, vendor, config, build)
    for path in sorted((ROOT / "native/presets").glob("*.json")):
        files[f"Presets/JSON/{path.name}"] = path.read_bytes()
        if presets:
            for extension, group in ((".vstpreset", "VST3"), (".RfxChain", "REAPER")):
                name = path.stem + extension
                files[f"Presets/{group}/{name}"] = (presets / name).read_bytes()
    instructions = (ROOT / "native/tools/INSTALL.txt").read_text(encoding="utf-8")
    files["START-HERE.txt"] = instructions.replace("@VOICE@", version).replace("@JUCE@", juce).encode("utf-8-sig")
    files["SHA256SUMS.txt"] = "".join(f"{digest(data)}  {key}\n" for key, data in sorted(files.items())).encode()
    output.mkdir(parents=True, exist_ok=True)
    destination = output / f"OpenAudioFix-Voice-{version}-{'macOS-universal' if MAC else 'Windows-x64'}.zip"
    with tempfile.TemporaryDirectory(prefix="check-", dir=output) as tmp:
        candidate = Path(tmp) / destination.name
        with zipfile.ZipFile(candidate, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=8) as archive:
            for name, data in sorted(files.items()):
                entry = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
                entry.compress_type = zipfile.ZIP_STORED if name.endswith(".gz") else zipfile.ZIP_DEFLATED
                # Keep the executable bit, or macOS will not load the plug-in after extraction.
                entry.external_attr = (stat.S_IFREG | modes.get(name, 0o644)) << 16
                archive.writestr(entry, data)
        with zipfile.ZipFile(candidate) as archive:
            if set(archive.namelist()) != set(files) or any(archive.read(k) != v for k, v in files.items()):
                raise ValueError("Archive verification failed")
        # Exercise the extracted plug-in, never the one in the build tree or a globally installed copy.
        extracted = Path(tmp) / "extracted"
        if MAC:
            subprocess.run(["ditto", "-x", "-k", str(candidate), str(extracted)], check=True)
            subprocess.run(["codesign", "--verify", "--deep", "--strict", str(extracted / VST3)], check=True)
            subprocess.run(["codesign", "--verify", "--deep", "--strict", str(extracted / AU)], check=True)
        else:
            with zipfile.ZipFile(candidate) as archive:
                archive.extractall(extracted, [k for k in files if k.startswith(VST3 + "/")])
        exe = "afix_host_smoke" + ("" if MAC else ".exe")
        host = next(p for p in (build / "native/tests/Release" / exe, build / "native/tests" / exe) if p.is_file())
        env = dict(os.environ, AFIX_VOICE_DATA=str(Path(tmp) / "takes"))
        subprocess.run([str(host), str(extracted.resolve() / VST3)], timeout=300, check=True, env=env)
        candidate.replace(destination)
    checksum = digest(destination.read_bytes())
    destination.with_suffix(".zip.sha256").write_text(f"{checksum}  {destination.name}\n", encoding="ascii", newline="\n")
    print(f"Verified {destination} ({len(files)} files, {destination.stat().st_size} bytes)\nSHA256 {checksum}")


def package_model(model, build, output):
    """The network of Background repair as its own download, with its licence. The built plug-in must repair with it."""
    data = model.read_bytes()
    if len(data) < 100_000_000:
        raise ValueError(f"{model} is too small to be the MossFormer2_SE_48K network")
    # The plug-in downloads this archive and installs only the model it was built to expect.
    published = re.search(r'modelHash = "([a-f0-9]{64})"', (ROOT / "native/plugin/Model.cpp").read_text(encoding="utf-8"))[1]
    if digest(data) != published:
        raise ValueError(f"{model} is not the published model (SHA-256 {published})")
    name = "mossformer2_se_48k.onnx"
    readme = (
        "OpenAudioFix Voice: the model of Background repair\r\n\r\n"
        "The plug-in's Download model button and the installer both put this file in place for you. To do\r\n"
        f"it by hand, for a computer that is not online, put {name} in\r\n"
        "  Windows  %APPDATA%\\OpenAudioFix\\Voice\\models\r\n"
        "  macOS    ~/Library/Application Support/OpenAudioFix/Voice/models\r\n"
        "for yourself, or for every user of the computer in\r\n"
        "  Windows  %ProgramData%\\OpenAudioFix\\Voice\\models\r\n"
        "  macOS    /Library/Application Support/OpenAudioFix/Voice/models\r\n"
        "The Model folder button in the plug-in's Full mode opens the first folder. The plug-in notices the\r\n"
        "file within a second and checks that it is this exact file before it uses it.\r\n\r\n"
        f"SHA256 {digest(data)}\r\n"
        "Licence: Apache-2.0, see MOSSFORMER2-LICENSE.txt.\r\n").encode("utf-8-sig")
    files = {name: data, "README.txt": readme,
             "MOSSFORMER2-LICENSE.txt": (ROOT / "native/core/third_party/MOSSFORMER2-LICENSE.txt").read_bytes()}
    exe = "afix_host_smoke" + ("" if os.name != "nt" else ".exe")
    host = next(p for p in (build / "native/tests/Release" / exe, build / "native/tests" / exe) if p.is_file())
    bundle = next((build / "native/plugin/OpenAudioFixPlugin_artefacts").glob("**/VST3/OpenAudioFix Voice.vst3"))
    output.mkdir(parents=True, exist_ok=True)
    destination = output / "OpenAudioFix-Voice-background-repair-model.zip"
    with tempfile.TemporaryDirectory(prefix="check-", dir=output) as tmp:
        # One second of noise through the built plug-in proves that it accepts this file.
        import random
        import struct
        noise = random.Random(1)
        (Path(tmp) / "in.f64").write_bytes(struct.pack("<48000d", *(noise.uniform(-0.1, 0.1) for _ in range(48000))))
        env = dict(os.environ, AFIX_VOICE_DATA=str(Path(tmp) / "takes"), AFIX_VOICE_MODEL=str(model))
        subprocess.run([str(host), str(bundle), "--repair", "--sr", "48000", "--channels", "1", "--in", str(Path(tmp) / "in.f64"),
                        "--out", str(Path(tmp) / "out.f32"), "--set", "Full background repair=1"],
                       timeout=600, check=True, env=env)
        if (Path(tmp) / "out.f32").stat().st_size != 48000 * 4:
            raise ValueError("The plug-in did not repair with this model")
        candidate = Path(tmp) / destination.name
        with zipfile.ZipFile(candidate, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
            for key, value in sorted(files.items()):
                archive.writestr(zipfile.ZipInfo(key, date_time=(2026, 1, 1, 0, 0, 0)), value,
                                 compress_type=zipfile.ZIP_DEFLATED)
        with zipfile.ZipFile(candidate) as archive:
            if set(archive.namelist()) != set(files) or any(archive.read(k) != v for k, v in files.items()):
                raise ValueError("Archive verification failed")
        candidate.replace(destination)
    checksum = digest(destination.read_bytes())
    destination.with_suffix(".zip.sha256").write_text(f"{checksum}  {destination.name}\n", encoding="ascii", newline="\n")
    print(f"Verified {destination} ({destination.stat().st_size} bytes)\nSHA256 {checksum}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--build", type=Path, default=ROOT / "build/native")
    cli.add_argument("--output", type=Path, default=ROOT / "build/dist")
    cli.add_argument("--vendor", type=Path, default=ROOT / "build/vendor")
    cli.add_argument("--presets", type=Path, help="optional output of export_presets.py")
    cli.add_argument("--model", type=Path, help="package this mossformer2_se_48k.onnx as the model download instead")
    args = cli.parse_args()
    if args.model:
        package_model(args.model.resolve(), args.build.resolve(), args.output.resolve())
        sys.exit(0)
    package(args.build.resolve(), args.output.resolve(), args.vendor.resolve(), args.presets)
