# OpenAudioFix Voice 0.1.0

[繁體中文](README.zh-TW.md) · [Shared presets](presets/) · [Signal path](dsp/VoiceProcessor.cpp)

A mono or stereo speech insert for mains hum, plosives and sibilance. Voice runs inside the DAW. It needs no Python server, network, GPU or Docker at playback. **[Download the Windows x64 VST3](https://github.com/romanticamaj/openaudiofix/releases/tag/plugin-v0.1.0)**, an unsigned evaluation build.

![OpenAudioFix Voice with the 60 Hz starting point, plosives at 55% and sibilance at 45%](../docs/screenshots/voice-en.png)

## Try it on Windows x64

1. Download `OpenAudioFix-Voice-0.1.0-Windows-x64.zip` from the [release page](https://github.com/romanticamaj/openaudiofix/releases/tag/plugin-v0.1.0) and check it against the `.sha256` file beside it. Extract first and close the DAW. Copy the **whole** `OpenAudioFix Voice.vst3` directory to `%LOCALAPPDATA%\Programs\Common\VST3`. If necessary, add that location to the host's scan paths or use `C:\Program Files\Common Files\VST3`. Keep one copy. Back up an existing version before replacing it. [VST3 locations](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical+Documentation/Locations+Format/Plugin+Locations.html)
2. Rescan VST3 and insert **OpenAudioFix Voice** on a voice track. Missing `MSVCP140` or `VCRUNTIME140`? Check Microsoft's [Visual C++ x64 runtime](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist?view=msvc-170).
3. The initial state passes audio through. Choose **Presets → Spoken word**. For stable mains noise, use the 50 or 60 Hz starting point and adjust the harmonic count. Check low notes for unwanted changes.
4. **A → B** overwrites B with the current repairs and mix. Select B, adjust it, then switch between A and B to compare. These changes notify the host, so check automation write mode first.
5. **Difference** plays the original minus the current mix. If whole words come through, try less processing. **Bypass** takes priority and returns the original signal. Turn both off before a final render.
6. To uninstall, close the host and remove the bundle you copied. Sessions using Voice still need it to reproduce the result.

## Controls and saved state

| Automation | What it does |
|---|---|
| Mains, Harmonics, Hum reduction | Off, 50 Hz or 60 Hz. The count includes the fundamental, from 1 to 8. Fixed notches may affect sustained musical notes. |
| Plosives, Sibilance | Dynamic attenuation of low-frequency bursts and sustained noisy consonants. Light is 35%, Strong is 70%. Sibilance requires a sample rate of at least 12 kHz. |
| Mix, Difference, Bypass | Blend dry to wet, audition what changed and check the original. With no change, Difference is silent. |

The two meters show the largest sample peak across channels in dBFS. Check final loudness and true peak in the host. The processor reports zero added samples. The device and host still buffer audio. The plug-in reports a four-second tail to accommodate the decay after a sustained mains tone stops. An automatic render-tail setting in your DAW may extend the exported file. Controls ramp for about 10 ms. The detectors use past samples and can miss the start of short events.

- **DAW session** saves all eight parameters, language, selected A/B slot and the other slot's repairs and mix. Both slots share monitoring switches.
- **Presets → Export JSON** saves just the current repair controls. Choose a `.json` filename to set the preset name. Enable at least one repair first.
- **Presets → Import JSON** accepts UTF-8 v1 files up to 64 KiB. Use only `hum`, `plosive` or `sibilance`, with manual `"50"` or `"60"` for hum. Auto detection and other modules require offline analysis. Rejected imports leave the current settings intact. A successful import resets Mix to 100% and clears Difference and Bypass.
- The [four examples](presets/) work with the web app and CLI. The real-time and offline detectors have different timing and gain curves. Their audio can differ with identical settings.
- Optional `.vstpreset` files restore the plug-in state. Load `.RfxChain` examples in REAPER's FX window after installing Voice. These chain files refer to the Windows VST3 by its registered ID.

For declipping, dropout repair, mouth clicks, GPU background repair and speech analysis, use the offline app.

## Build from the repository root

Use CMake 3.22+ with a C and C++17 toolchain. On Windows, an x64 Developer Command Prompt for Visual Studio 2022 with Desktop development with C++ works. The first full configuration downloads and verifies JUCE 9.0.7. The local evaluation ZIP picks up its verified vendor archive automatically. For a separate checkout with an extracted framework, add `-DFETCHCONTENT_SOURCE_DIR_JUCE:PATH=<absolute-path-to-extracted-JUCE>`. Builds leave the system plug-in folders alone.

```sh
cmake --preset native
cmake --build --preset native --parallel 2
ctest --preset native
```

The Windows bundle is at `build/native/native/plugin/OpenAudioFixPlugin_artefacts/Release/VST3/OpenAudioFix Voice.vst3`. CMake also declares AU on macOS. The current local validation covers Windows x64 VST3. For Linux see the [JUCE dependencies](https://github.com/juce-framework/JUCE/blob/9.0.7/docs/Linux%20Dependencies.md). On a headless runner use `xvfb-run -a ctest --preset native`.

The standalone core has its own network-free build without JUCE.

```sh
cmake --preset dsp
cmake --build --preset dsp --parallel 2
ctest --preset dsp
```

The full native build has eight tests, including Unicode paths and the reported tail length. In the full monorepo, pass `-DAFIX_TEST_PYTHON:FILEPATH=<absolute-python-path>` to the native configure command for a ninth test with the offline app's dependencies. Check that the exchange test ran and was not skipped. The dynamic host opens the actual just-built VST3, while the separate snapshot tool renders the editor component without capturing the desktop.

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

For a local evaluation ZIP, use a full Release build with host tests and the complete repository. Make the two verified upstream files available in `build/vendor`. This command neither installs nor publishes anything.

```powershell
New-Item -ItemType Directory -Force build/vendor
Invoke-WebRequest 'https://codeload.github.com/juce-framework/JUCE/tar.gz/refs/tags/9.0.7' -OutFile build/vendor/JUCE-9.0.7.tar.gz
Invoke-WebRequest 'https://www.gnu.org/licenses/agpl-3.0.txt' -OutFile build/vendor/AGPL-3.0.txt
python native/tools/package_windows.py --presets build/preset-formats
```

Omit `--presets build/preset-formats` to ship the JSON examples alone. The script verifies the archive and dynamically loads the extracted bundle. The output is in `build/dist`. Use the accompanying SHA256 file to check a copy.

## Licensing

Project-authored sources retain the [MIT licence](../LICENSE). JUCE modules are [dual-licensed](https://github.com/juce-framework/JUCE/blob/9.0.7/LICENSE.md). This local evaluation build uses the AGPLv3 option and includes the native sources, build instructions, framework archive and licence notices. Review the [GNU AGPLv3](https://www.gnu.org/licenses/agpl-3.0.en.html), [JUCE 9 EULA](https://juce.com/legal/juce-9-licence/) and [VST3 SDK terms](https://steinbergmedia.github.io/vst3_dev_portal/pages/VST%2B3%2BLicensing/Index.html) before distribution. The Windows x64 ZIP on the [release page](https://github.com/romanticamaj/openaudiofix/releases/tag/plugin-v0.1.0) is this AGPLv3 build with its corresponding source. It is unsigned.
