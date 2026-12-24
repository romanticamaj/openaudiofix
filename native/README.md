# OpenAudioFix Voice 1.0.1

[繁體中文](README.zh-TW.md) · [Shared presets](presets/) · [Live signal path](dsp/VoiceProcessor.cpp) · [Repair core](core/)

A mono or stereo plug-in for speech tracks, for Windows and macOS. It has two modes.

- **Live** reduces mains hum, plosives and sibilance while you play, with no added latency.
- **Full** runs the repairs of the offline app inside the DAW and gives the same result as the app: declip, glitch repair, mains hum with automatic frequency, mouth clicks, plosives, background repair, sibilance and keep speech only.

Voice needs no Python, server, network, GPU or Docker. **[Download it from the release page](https://github.com/romanticamaj/openaudiofix/releases)**: a VST3 for Windows x64, and a VST3 and Audio Unit for macOS 11 or later on Apple silicon and Intel.

![OpenAudioFix Voice in Full mode with a repaired take](../docs/screenshots/voice-full-en.png)

## Install

**With the installer.** Close the DAW, then run `OpenAudioFix-Voice-1.0.1-Windows-x64-Setup.exe` on Windows or open `OpenAudioFix-Voice-1.0.1-macOS-universal.pkg` on a Mac. It installs the plug-in for every user of the computer, and the [model of Background repair](#the-background-repair-model) unless you untick it. On Windows, remove it again under **Installed apps**. A `.sha256` file beside each download lets you check it. An installer that is not signed makes Windows SmartScreen or macOS ask before it runs: the release notes say whether a build is signed.

| Installed | Windows | macOS |
|---|---|---|
| VST3 | `C:\Program Files\Common Files\VST3` | `/Library/Audio/Plug-Ins/VST3` |
| Audio Unit | | `/Library/Audio/Plug-Ins/Components` |
| Model | `%ProgramData%\OpenAudioFix\Voice\models` | `/Library/Application Support/OpenAudioFix/Voice/models` |
| Notes, licences, presets | `C:\Program Files\OpenAudioFix Voice` | `/Library/Application Support/OpenAudioFix/Voice` |

The ZIP archives below hold the plug-in alone, with its sources, for installing by hand.

**Windows x64 by hand.** Download `OpenAudioFix-Voice-1.0.1-Windows-x64.zip` and check it against the `.sha256` file beside it. Extract it and close the DAW. Copy the **whole** `OpenAudioFix Voice.vst3` directory to `C:\Program Files\Common Files\VST3`, or to `%LOCALAPPDATA%\Programs\Common\VST3` and add that folder to the host's scan paths. Keep one copy. If `MSVCP140` or `VCRUNTIME140` is missing, install Microsoft's [Visual C++ x64 runtime](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist?view=msvc-170).

**macOS by hand.** Download `OpenAudioFix-Voice-1.0.1-macOS-universal.zip`. Copy `OpenAudioFix Voice.vst3` to `~/Library/Audio/Plug-Ins/VST3` and `OpenAudioFix Voice.component` to `~/Library/Audio/Plug-Ins/Components`. An archive that Apple has not notarised is blocked after a download from the web. The release notes say whether a build is notarised. If it is not, remove the quarantine mark in Terminal and rescan:

```sh
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/"OpenAudioFix Voice.vst3"
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/"OpenAudioFix Voice.component"
```

Rescan plug-ins and insert **OpenAudioFix Voice** on a voice track. The initial state passes audio through. To uninstall, close the host and remove what you copied. Sessions that use Voice still need it.

## Live mode

![OpenAudioFix Voice in Live mode with the 60 Hz starting point, plosives at 55% and sibilance at 45%](../docs/screenshots/voice-en.png)

1. Choose **Presets → Spoken word**. For stable mains noise, use the 50 or 60 Hz starting point and adjust the harmonic count. Check low notes for unwanted changes.
2. **A → B** overwrites B with the current repairs and mix. Select B, adjust it, then switch between A and B to compare. These changes notify the host, so check automation write mode first.
3. **Difference** plays the original minus the current mix. If whole words come through, try less processing. **Bypass** takes priority and returns the original signal. Turn both off before a final render.

| Automation | What it does |
|---|---|
| Mains, Harmonics, Hum reduction | Off, 50 Hz or 60 Hz. The count includes the fundamental, from 1 to 8. Fixed notches may affect sustained musical notes. |
| Plosives, Sibilance | Dynamic attenuation of low-frequency bursts and sustained noisy consonants. Light is 35%, Strong is 70%. Sibilance requires a sample rate of at least 12 kHz. |
| Mix, Difference, Bypass | Blend dry to wet, audition what changed and check the original. With no change, Difference is silent. Both modes use these three. |

The two meters show the largest sample peak across channels in dBFS. Check final loudness and true peak in the host. The plug-in reports zero added samples and a four-second tail for the decay after a sustained mains tone stops. Controls ramp for about 10 ms. The live detectors use past samples only, so they can miss the start of a short event and their result differs from the offline app's. Use Full mode when the result has to match.

## Full mode

The offline repairs look at the whole recording, forwards and backwards. A plug-in only sees audio as the host plays it, so Full mode works in two passes.

1. Press **Full**, then choose the repairs. Each one has the same settings as in the app.
2. Press **Capture** and play the part once from its start to its end. Stop the host, or press **Stop and repair**. The capture is the audio that reaches the plug-in, after the plug-ins before it on the track.
3. The repair runs in the background and shows its progress. An offline bounce is captured as well, as fast as the host renders.
4. From then on, playing that part plays the repaired take in its place, at any block size and from any position. Outside the captured range, and wherever a repair changed nothing, the track passes through untouched.

**Repair again** applies changed settings to the audio already captured. **Clear** removes the take. The take summary lists how many places each repair fixed.

| Repair | Settings | Notes |
|---|---|---|
| Declip | on or off | Rebuilds peaks flattened by too much input gain. Peaks may then exceed 0 dBFS. |
| Glitch repair | on or off | Fixes ticks and skips where samples were lost. |
| Mains hum | Off, Auto, 50 Hz, 60 Hz. Harmonics 1 to 8. Reduction 0 to 100%. | Auto finds the frequency in the capture. It reports no fix when it finds no steady hum. |
| Mouth clicks, Plosives, Sibilance | 0 to 100%. 0% is off. | The same detectors as the app, which look ahead as well as back. |
| Background repair | on or off | Removes steady background noise with the MossFormer2 speech model. It runs on the processor, with no GPU, and needs [its model file](#the-background-repair-model). |
| Keep speech only | Off, Low, Mid, High sensitivity. Padding before and after, shortest gap. | Fades out everything between speech. Difference plays what was removed. |

Things to know:

- **The result matches the offline app.** A host works with 32-bit samples, so the comparison is made on those. The [parity gate](#the-parity-gate) checks it on every change.
- **Background repair matches as closely as the app matches itself.** The model adds a little random noise to its input on every run, so the app gives a slightly different result each time: about 58 dB below the signal on the demo recording. The plug-in differs from the app by no more than that. It uses fixed noise, so repairing the same capture again gives the same samples.
- **The take belongs to the audio it was captured from.** If the track changes, or a plug-in before Voice changes, the status line says that the track no longer matches. Capture again. The same goes for a new sample rate or channel count.
- **Takes are stored on this computer.** The DAW project remembers which take it uses. Only the samples a repair changed are stored, in `%APPDATA%\OpenAudioFix\Voice\takes` on Windows and `~/Library/Application Support/OpenAudioFix/Voice/takes` on macOS. After moving a project to another computer, capture again. A take that a saved project has used is never deleted by the plug-in. Empty the folder yourself when the projects that used it are gone.
- **One continuous pass.** A loop, a jump or a stop ends the capture. A capture can hold 30 minutes of mono or 15 minutes of stereo at 48 kHz. A longer pass is repaired up to that point and the rest plays unrepaired.
- **Mix, Difference and Bypass work on the take.** At 100% Mix the stored samples are played as they are.
- **Background repair takes time and space.** On a desktop processor it needs about as long as the part lasts. It changes every sample, so its take holds the whole capture: about 11 MB a minute for mono at 48 kHz.

### The background repair model

The network of Background repair is a 228 MB file, too large to put inside every copy of the plug-in. Without it everything else works. There are three ways to get it:

- **The installer** puts it in place for every user of the computer.
- **Download model**, in the Background repair row of Full mode, fetches it (206 MB) from this project's release page into your own folder. This is the only time the plug-in goes online, and only when you press the button. The row shows the progress, and the same button cancels. A host that keeps its plug-ins offline makes the download fail: use one of the other two ways there.
- **By hand**, for a computer that is not online: extract `OpenAudioFix-Voice-background-repair-model.zip` from the [release page](https://github.com/romanticamaj/openaudiofix/releases) and put `mossformer2_se_48k.onnx` in the folder that **Model folder** opens.

The plug-in looks in this order and uses the first model it finds. It notices a new file within a second, and the row then says **Model installed**.

| | Windows | macOS |
|---|---|---|
| 1. The file `AFIX_VOICE_MODEL` names | | |
| 2. Your own folder | `%APPDATA%\OpenAudioFix\Voice\models` | `~/Library/Application Support/OpenAudioFix/Voice/models` |
| 3. Every user's folder | `%ProgramData%\OpenAudioFix\Voice\models` | `/Library/Application Support/OpenAudioFix/Voice/models` |

In folders 2 and 3 the plug-in loads only the published model: the right size, and the SHA-256 it was built with. A download that was cut short or a file that was altered shows **Download again** and is never loaded. A file you name with the environment variable `AFIX_VOICE_MODEL` is used as it is, which is how you run your own export.

The file is the official [MossFormer2_SE_48K](https://huggingface.co/alibabasglab/MossFormer2_SE_48K) weights (Apache-2.0) in ONNX form. To create it yourself, run [`export_denoise_model.py`](tools/export_denoise_model.py) with a Python that has the app's Background repair module and the `onnx` package. The plug-in runs it with [ONNX Runtime](https://onnxruntime.ai) 1.20.1, which ships inside the plug-in and needs macOS 13.3 or later on a Mac.

Hosts can automate **Full repair** (the mode) and **Capture**. **Repair status** and **Repair progress** are read-only. The repair choices are parameters too, saved with the session, but they cannot be automated: changing them mid-song would not change a take that already exists.

## Presets and saved state

- **DAW session** saves every parameter of both modes, the language, the selected A/B slot, the other slot's repairs and mix, and which take Full mode plays. Sessions saved by 0.1.0 open in Live mode with their settings intact.
- **Presets → Export JSON** saves the repair controls of the mode you are in. Choose a `.json` filename to set the preset name. Enable at least one repair first.
- **Presets → Import JSON** accepts UTF-8 v1 files up to 64 KiB. Live mode takes `hum` with a fixed `"50"` or `"60"`, `plosive` and `sibilance`. Full mode takes every module of the app. A rejected import leaves the current settings intact.
- The [four examples](presets/) work in both modes, in the web app and in the CLI.
- Optional `.vstpreset` files restore the plug-in state. Load `.RfxChain` examples in REAPER's FX window after installing Voice. These chain files refer to the Windows VST3 by its registered ID.

## Build from the repository root

Use CMake 3.22+ with a C and C++17 toolchain: Visual Studio 2022 with Desktop development with C++ on Windows, Xcode command line tools on macOS. The first full configuration downloads and verifies JUCE 9.0.7. The release ZIP picks up its own vendor archive. For a separate checkout with an extracted framework, add `-DFETCHCONTENT_SOURCE_DIR_JUCE:PATH=<absolute-path-to-extracted-JUCE>`. Builds leave the system plug-in folders alone.

```sh
cmake --preset native
cmake --build --preset native --parallel 2
ctest --preset native
```

The bundles are in `build/native/native/plugin/OpenAudioFixPlugin_artefacts/Release/`, under `VST3/` and, on macOS, `AU/`. For the release's universal macOS binary, set `CMAKE_OSX_ARCHITECTURES="arm64;x86_64"` and `MACOSX_DEPLOYMENT_TARGET=11.0` in the environment before configuring. Linux builds the VST3 for testing; see the [JUCE dependencies](https://github.com/juce-framework/JUCE/blob/9.0.7/docs/Linux%20Dependencies.md) and use `xvfb-run -a ctest --preset native` on a headless runner.

The repair core and the live signal path build on their own, without JUCE or a network:

```sh
cmake --preset dsp
cmake --build --preset dsp --parallel 2
ctest --preset dsp
```

The native build has eleven tests. They cover the live signal path, both modes through a separate VST3 host, session state from this and the previous version, the editor in both languages and at three sizes, and Unicode paths. Pass `-DAFIX_TEST_PYTHON:FILEPATH=<absolute-python-path>` to the configure command for a twelfth test that exchanges presets with the offline app. Tests write their takes to the build folder, never to your own data folder.

## The parity gate

[`native/core`](core/) is a C++17 port of the offline app's repair modules. The Python engine stays the reference. [`tests/parity`](../tests/parity/) holds the gate that keeps the two the same, and it has to pass before a change to either side is merged.

```sh
python -m pytest tests/parity -q                                      # public audio
AFIX_PRIVATE_AUDIO=<folder of WAV files> python -m pytest tests/parity -m private -q
python tests/check_all.py --native                                    # everything, and the gate may not skip
```

- **Core.** [`test_core_parity.py`](../tests/parity/test_core_parity.py) runs each recording through both engines for every module, the shared presets and a chain of all modules. The fix lists must be identical, every sample must be within the module's tolerance in [`corpus.py`](../tests/parity/corpus.py), and samples the reference left alone must be bit-identical.
- **Plug-in.** [`test_plugin_parity.py`](../tests/parity/test_plugin_parity.py) loads the built VST3 in a test host, captures the recording, waits for the repair and plays it back with varying block sizes, timeline positions and a session reload. The output must equal the Python result rounded to 32-bit samples.
- **Background repair.** [`test_denoise_parity.py`](../tests/parity/test_denoise_parity.py) needs the model file and a Python with the app's Background repair module, named by `AFIX_DENOISE_MODEL` and `AFIX_DENOISE_PYTHON`. The reference is not repeatable, so there are two checks. With the model's random noise turned off on both sides, the results must agree within a fixed tolerance. With it on, the port must differ from one reference run by no more than twice the difference between two reference runs. `AFIX_REQUIRE_DENOISE=1` turns a skip into a failure.
- **Audio.** The public cases are the demo recording, synthetic defects and long sessions at 16, 44.1, 48 and 96 kHz. Your own recordings join the gate through `AFIX_PRIVATE_AUDIO`. They are read in place and never copied or committed.
- **CI.** The [native workflow](../.github/workflows/native.yml) runs the gate on Windows, macOS and Linux. With `AFIX_REQUIRE_NATIVE=1` a missing build is a failure instead of a skip. On macOS it also checks both architectures, runs Apple's `auval` on the Audio Unit and runs the Intel half under Rosetta.

When a port gets closer, tighten its tolerance. Never loosen one to make a failure pass. A new module is done when it has cases in the corpus that make it act and both tests pass.

## Optional Windows QA

In a separate Python 3.10–3.12 environment with the monorepo's core dependencies and `pedalboard==0.9.26`, use PowerShell from the repository root. [Pedalboard](https://spotify.github.io/pedalboard/reference/pedalboard.html) is only a test host. The commands below write to scratch folders.

```powershell
$voice = (Resolve-Path 'build/native/native/plugin/OpenAudioFixPlugin_artefacts/Release/VST3/OpenAudioFix Voice.vst3').Path
python native/tests/audition.py "$voice" --output build/audition --editor build/native/native/tests/editor-large.png
python native/tools/export_presets.py "$voice" build/preset-formats
```

Open `build/audition/OpenAudioFix-Voice.html` locally for synchronised playback. The generated files include the existing ten-second demo with synthetic tones and six bursts added. Compare with the original demo as a reference. The dry test also checks unchanged samples, 127 vs 512 frames, a partial mix and the residual. With the web project's Playwright and Chromium installed, run `node native/tests/check_audition.cjs build/audition` for a desktop and mobile-width playback check. For host stress testing, run [pluginval](https://github.com/Tracktion/pluginval) at levels 5 and 10.

```powershell
pluginval --strictness-level 5 --validate "$voice"
pluginval --strictness-level 10 --validate "$voice"
```

To cross-check REAPER, use a fresh scratch folder, the generated preset directory and
the mono test input. Load each of the four text files with [REAPER's batch converter](https://github.com/ReaTeam/Doc/blob/master/REAPER-CLI.md)
(`-batchconvert <absolute-path-to-job.txt>`) in a test profile that can locate this VST3.
The Python commands themselves do not start or configure REAPER.

```powershell
python native/tests/reaper_batch.py build/reaper-qa --presets build/preset-formats --prepare build/audition/input.wav
# Render all four jobs with REAPER here.
python native/tests/reaper_batch.py build/reaper-qa --presets build/preset-formats --verify "$voice"
```

Full repair needs a host with a transport. JUCE's AudioPluginHost has none: the plug-in loads there and
finds the installed model, but Capture stays at "Waiting for playback". To check the whole flow in REAPER,
install the plug-in with its model, then start REAPER with the generated script (`reaper.exe -new <flow.lua>`)
in a test profile. The script plays a public input once with the fader down, waits for the repair and renders.
The second command runs the core engine on the captured range and compares it with the render.

```powershell
python native/tests/reaper_full.py build/reaper-full --prepare
# Start REAPER with build/reaper-full/flow.lua and wait for RESULT in flow.log.
python native/tests/reaper_full.py build/reaper-full --verify "$env:ProgramData\OpenAudioFix\Voice\models\mossformer2_se_48k.onnx"
```

On Windows 11 with REAPER 7.74 and the 1.0.1 installer the render matched the core engine exactly.

## Release

`python native/tools/package.py` builds the archive for the system it runs on, from a full Release build with host tests: `OpenAudioFix-Voice-<version>-Windows-x64.zip` or `OpenAudioFix-Voice-<version>-macOS-universal.zip`. It needs the verified JUCE source archive in `build/vendor`. The script checks the archive, extracts it and loads the extracted plug-in in the test host before it writes anything to `build/dist`. It neither installs nor publishes.

```powershell
New-Item -ItemType Directory -Force build/vendor
Invoke-WebRequest 'https://codeload.github.com/juce-framework/JUCE/tar.gz/refs/tags/9.0.7' -OutFile build/vendor/JUCE-9.0.7.tar.gz
python native/tools/package.py --presets build/preset-formats
```

Omit `--presets build/preset-formats` to ship the JSON examples alone.

The [plug-in release workflow](../.github/workflows/plugin-release.yml) does all of this on Windows and macOS runners: build, CTest, the parity gate, `auval`, packaging. Run it by hand to get the two archives as workflow artifacts. A tag `plugin-v<version>` that matches the version in `CMakeLists.txt` also drafts a GitHub release with both archives for a person to review and publish. With the repository secrets `MACOS_CERTIFICATE`, `MACOS_CERTIFICATE_PASSWORD` and `MACOS_SIGNING_IDENTITY` the macOS plug-ins get a Developer ID signature, and with `MACOS_NOTARY_APPLE_ID`, `MACOS_NOTARY_TEAM_ID` and `MACOS_NOTARY_PASSWORD` they are notarised. Without them the macOS build keeps its ad-hoc signature and users remove the quarantine mark as described under [Install](#install). The Windows build is not code-signed.

## Licensing

Project-authored sources retain the [MIT licence](../LICENSE). JUCE modules are [dual-licensed](https://github.com/juce-framework/JUCE/blob/9.0.7/LICENSE.md). The released plug-in uses the AGPLv3 option, and its archive includes the native sources, build instructions, framework archive and licence notices. The repair core carries code from other projects under their own licences, listed in [THIRD_PARTY.md](../THIRD_PARTY.md) with the texts in [`core/third_party`](core/third_party/). Review the [GNU AGPLv3](https://www.gnu.org/licenses/agpl-3.0.en.html), [JUCE 9 EULA](https://juce.com/legal/juce-9-licence/) and [VST3 SDK terms](https://steinbergmedia.github.io/vst3_dev_portal/pages/VST%2B3%2BLicensing/Index.html) before redistributing a build of your own.
