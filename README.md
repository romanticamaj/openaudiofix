<div align="center">
  <img src="docs/assets/logo.svg" width="84" alt="">
  <h1>OpenAudioFix</h1>
  <p><strong>Repair damaged recordings on your own computer.</strong><br>
  Rebuild clipped peaks, fix dropouts, clean up speech and mix several microphones.<br>
  Hear every edit before you keep it.</p>
  <p>
    <a href="https://romanticamaj.github.io/openaudiofix/"><strong>Hear the demo</strong></a> ·
    <a href="#quick-start">Quick start</a> ·
    <a href="#voice-plug-in">Voice plug-in</a> ·
    <a href="#documentation">Docs</a> ·
    <a href="CHANGELOG.md">Changelog</a> ·
    <a href="README.zh-TW.md">繁體中文</a>
  </p>
  <p>
    <a href="https://github.com/romanticamaj/openaudiofix/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/romanticamaj/openaudiofix/actions/workflows/ci.yml/badge.svg"></a>
    <a href="https://github.com/romanticamaj/openaudiofix/actions/workflows/native.yml"><img alt="Native plug-in build" src="https://github.com/romanticamaj/openaudiofix/actions/workflows/native.yml/badge.svg"></a>
    <a href="https://github.com/romanticamaj/openaudiofix/releases"><img alt="Latest published app release" src="https://img.shields.io/github/v/release/romanticamaj/openaudiofix?color=8b7cf6&label=app"></a>
    <a href="https://github.com/romanticamaj/openaudiofix/releases"><img alt="Voice plug-in 1.0.1" src="https://img.shields.io/badge/Voice%20plug--in-1.0.1-8b7cf6"></a>
    <img alt="Python 3.10 to 3.12" src="https://img.shields.io/badge/python-3.10%E2%80%933.12-8b7cf6">
    <a href="LICENSE"><img alt="MIT licence" src="https://img.shields.io/badge/license-MIT-8b7cf6"></a>
  </p>
</div>

![OpenAudioFix with the waveform, spectrogram and 11 edits grouped into 8 listening segments](docs/screenshots/v050-studio-en.png)

## Why OpenAudioFix

- **You hear what changed.** Switch between the original, the repair and their difference at the same playback position, or loop one word.
- **Every edit can be undone.** Keep the original for a single edit, queue several decisions and apply them together, or restore an earlier version.
- **Untouched audio stays untouched.** For local repairs on integer PCM WAV at zero gain, samples outside the repaired ranges keep their original bytes. See [export fidelity](#export-fidelity).
- **Your recordings stay with you.** The browser talks to a server on your own computer. No cloud account or upload is required.
- **It covers the whole job.** Eight repair modules, batches, multi-microphone sync and mixing, loudness-checked delivery copies, video with replaced audio, a CLI and a real-time DAW plug-in.
- **It is open and tested.** MIT-licensed sources, with [768 public test cases](docs/verification.zh-TW.md) for v0.5.0.

## Hear it first

**[Play the 10-second recording](https://romanticamaj.github.io/openaudiofix/)** with 228 clipped peaks and 3 dropouts. In that example, 94.5% of samples stayed unchanged. Nothing to install.

<img src="docs/assets/peaks.svg" alt="18 milliseconds of a recording showing clipped peaks before repair and the reconstructed waveform after repair.">

## Pick your starting point

| What you have | What to use | What you get |
|---|---|---|
| One audio or video file | **New project** in the web app | [Review each edit](#reviewing-a-repair) and save a WAV or a new video. |
| One mic per speaker | **One multitrack project** | [Align and mix](#sync-and-mix) the tracks or keep each at its own length. |
| Several episodes | **Independent files** | [Run a batch](#batches-trials-and-delivery), retry failed files and save results in one ZIP. |
| A voice track in a DAW | [OpenAudioFix Voice](#voice-plug-in) | [Download the plug-in](https://github.com/romanticamaj/openaudiofix/releases) for Windows or macOS. Adjust hum, plosives and sibilance live, or run the app's repairs on the track with the same result. |
| A script or a server | [`afix` command line](#command-line) | Scan and repair files without the browser. |

## Quick start

You need Python 3.10–3.12, Node.js 22 with npm, and `ffmpeg` and `ffprobe` on `PATH`.

```bash
git clone https://github.com/romanticamaj/openaudiofix.git
cd openaudiofix
```

<details open>
<summary><strong>Windows (PowerShell)</strong></summary>

```powershell
python -m venv .venv
.venv/Scripts/python -m pip install -e ".[server]"
npm --prefix web ci
npm --prefix web run build
$env:AFIX_WEB_DIST = (Resolve-Path web/dist).Path
.venv/Scripts/python -m server.launcher
```

</details>

<details>
<summary><strong>macOS or Linux</strong></summary>

```bash
python3 -m venv .venv
.venv/bin/python -m pip install -e ".[server]"
npm --prefix web ci
npm --prefix web run build
AFIX_WEB_DIST="$PWD/web/dist" .venv/bin/python -m server.launcher
```

</details>

<details>
<summary><strong>Docker Compose (build this checkout)</strong></summary>

The CPU and NVIDIA configurations share the same `openaudiofix-data` volume. Choose one. This command builds and starts the CPU version.

```bash
docker compose up -d --build
```

For GPU background repair, install the NVIDIA driver and NVIDIA Container Toolkit on the host before starting the GPU version.

```bash
docker compose -f docker-compose.yml -f docker-compose.gpu.yml up -d --build
```

Stop the service with `docker compose stop`. Keep the data volume when you upgrade.

</details>

Open <http://127.0.0.1:8765/>. The server listens on the local computer only. To start it again later, run just the command that sets `AFIX_WEB_DIST` and starts the server (two lines in PowerShell). Stop it with **Ctrl+C**.

**No recording at hand?** Choose **New project → Try a 10-second example**. The app generates stereo audio locally, inserts 32 dropouts and repairs them on the CPU. Press **1** for Original, **2** for Processed or **3** for the difference, then choose **Export**.

> [!NOTE]
> `main` is version 0.5.0 plus the changes listed as [Unreleased](CHANGELOG.md#unreleased). The published [v0.2.0 Docker images](https://github.com/romanticamaj/openaudiofix/blob/v0.2.0/README.md#quick-start) predate review history, batches and mixing, so build from source for the features on this page.

<details>
<summary><strong>Upgrading an existing installation</strong></summary>

<a id="upgrading"></a>

Stop the old server and back up the **entire work data folder** shown in **Settings → Storage**. Keep `afix.db`, source recordings and results together. With Docker, back up the `openaudiofix-data` volume. Start the new build with the existing data. To roll back, restore the backup first. See [upgrade notes](CHANGELOG.md#upgrading-from-02x) for older speech projects.

</details>

For **Background repair** on a native installation, open **Modules & models → Background repair**. The optional NVIDIA packages and model need about 6 GB. See [configuration](docs/configuration.md) for storage, host names and model locations.

## What it repairs

| Module | Fixes | Needs |
|---|---|---|
| **Declip** | Peaks flattened by too much input gain | CPU |
| **Glitch repair** | Ticks and skips from audio-interface buffer dropouts | CPU |
| **Mains hum** | Stable 50 or 60 Hz hum and its harmonics | CPU, opt in |
| **Mouth clicks** | Brief isolated clicks between speech sounds | CPU, opt in |
| **Plosives** | Low-frequency air blasts near speech | CPU, opt in |
| **Sibilance** | Harsh “s” sounds in audio sampled at 12 kHz or above | CPU, opt in |
| **Background repair** | Room noise and reverb, using MossFormer2 | NVIDIA GPU |
| **Keep speech only** | Mutes gaps outside detected speech and saves the removed audio separately | CPU |

The four opt-in modules stay off until you enable them, even when the scan suggests a problem. In **Try a section**, choose a suggested voice edit to enable its module and audition it. Set strength to zero for bypass. Automatic hum detection looks for a steady fundamental and an overtone. A manual frequency can also affect a sustained bass note, so check the recording before committing to the full track.

**Keep speech only** may download the Silero speech model on first use. Noise that overlaps speech can remain. For the best source quality, use WAV or FLAC when available. [How the algorithms work](docs/how-it-works.md)

## Reviewing a repair

Choose **Listen first** for a sample of each issue. The list prioritizes long speech gaps and edits with a large change in signal energy. Flag an edit with **Check later** or mark it as heard. Nearby edits can share a listening segment.

| Shortcut | Action |
|---|---|
| **Space** | Play or pause. |
| **1** / **2** / **3** | Hear the original, processed audio or difference at the same position. |
| **←** / **→** | Jump to the previous or next listening segment. |
| **L** | Loop the selected segment with adjustable context. |
| **Shift+L** | Alternate Original and Processed on each pass. Press again to stop looping. |

- **Keep original for this edit** restores the input to that step in the affected channels and time range. Later steps run again.
- **Queue several decisions** and apply them together. The chain is rebuilt once and one new version is created.
- **Compare a loop as uncompressed audio.** Original, result and difference share one gain and stay in step when you switch.
- **Versions** stay available for playback, a float WAV download or restoration. Restore one to export all its files. Cleanup affects only the active version, so delete old versions explicitly to reclaim space.

<table>
  <tr>
    <th>Review on a narrow screen</th>
    <th>Download the master, difference and repair records</th>
  </tr>
  <tr>
    <td width="32%"><img src="docs/screenshots/v050-mobile-en.png" alt="Playback controls and repair markers in a 390-pixel viewport"></td>
    <td><img src="docs/screenshots/v050-export-en.png" alt="Export summary showing format, gain and separate download groups"></td>
  </tr>
</table>

## Batches, trials and delivery

- **Independent files** lets you start pending episodes, retry failures or export just the completed recordings. The ZIP includes `batch-summary.json` with per-file status, settings and errors.
- **Repair presets** store module choices and settings. Export a JSON preset to use in the CLI or import it on another machine. For an imported name already in use, choose **Save a copy** with a new name, or cancel. Click **Apply** to change the track. Install the required modules separately.
- **Try a section** previews up to 30 seconds before a full repair. It uses the original for analysis, up to 3 seconds of context on each side and a common A/B gain. Only the latest trial is kept. Boundaries and earlier steps can affect the full result.
- **Loudness and delivery copy** compares the original and master before export gain. Save a separate PCM24 WAV at fixed gain. True-peak protection takes precedence over target loudness. The app measures the copy again. Silence and clips shorter than 400 ms have no loudness target.
- **Video** exports a new MP4 or MOV with the selected audio track encoded as AAC. Compatible video, other audio streams and subtitles are copied. Use WAV if the container, streams or timing cannot be preserved.

## Sync and mix

Open a multitrack project after at least two microphones have finished scanning. In **Sync and mix**, choose **Check sync**. The app searches up to 30 seconds in either direction for sounds shared with the first microphone. Review timing and polarity, then use **Apply estimates**. A single clap can establish position. Measuring clock drift takes several shared sounds. An inconclusive match leaves that track's controls alone.

![Host and guest waveforms aligned using ten shared sounds, with per-mic controls and stereo preview](docs/screenshots/v050-mix-en.png)

1. **Choose the sources.** Use the original tracks or, once repairs finish, the repaired ones. Each microphone can also choose its own, so a track that needs no repair can join a mix of repaired tracks. A positive offset starts a mic later. Positive drift stretches it.
2. **Preview.** Drag on the shared waveform, choose up to 30 seconds and use **Preview mix**. Try gain, solo, mute or polarity. If a weaker microphone carries a close copy of a louder one, try 9 dB of bleed reduction and check overlapping speech before increasing it. **Save controls** keeps your settings.
3. **Export.** See the download size and the space needed first. **Export mix and stems** creates a 48 kHz stereo mix (PCM24, −1 dBFS sample-peak ceiling), aligned float stems and a JSON manifest. **Mix only** writes the same mix as a single WAV. Stems include polarity and bleed reduction before fader, mute and solo.
4. **Check the level.** A finished mix shows integrated loudness, true peak and sample peak. Save a delivery copy at a chosen loudness and ceiling. When it falls short of the target, the app says which peak limited it.
5. **Hand off to a DAW.** A mix of repaired tracks offers **Repair markers (CSV)** with 48 kHz positions for applied and kept edits, each stem's name, mute/solo inclusion and review status. Check the target DAW's time units before importing. [Column reference in Traditional Chinese](docs/daw-markers.zh-TW.md)

When you start a new export, the project keeps only the last successful mix from earlier runs. Download any mixes you want to keep before starting another export, deleting an input or changing versions. A mix based on superseded inputs cannot be downloaded until those inputs are active again.

## Voice plug-in

**OpenAudioFix Voice** is a mono or stereo plug-in for speech tracks on Windows and macOS. It runs inside the DAW with no server, network, GPU or Python.

![OpenAudioFix Voice in Full mode with a repaired take](docs/screenshots/voice-full-en.png)

- **Live mode** reduces mains hum, plosives and sibilance while you play, with no added latency.
- **Full mode** runs the app's repairs on the track: declip, glitch repair, mains hum, mouth clicks, plosives, background repair, sibilance and keep speech only. Capture the part once, and from then on it plays repaired. The result is the same as the app's, and a [parity gate](native/README.md#the-parity-gate) checks that on every change.

- **[Download Voice 1.0.1](https://github.com/romanticamaj/openaudiofix/releases)**: a VST3 for Windows x64, and a universal VST3 and Audio Unit for macOS 11 or later. Use the installer (`Setup.exe` or `.pkg`), or the ZIP, which holds the plug-in with presets, sources and licences. [Installation and both modes](native/README.md)
- Compare two live settings in A/B, listen to the difference and automate the controls. The resizable editor supports English and Traditional Chinese.
- The app, CLI and plug-in exchange [JSON presets](native/presets/). Background repair runs on the processor in the plug-in, with no GPU. It needs a [228 MB model file](native/README.md#the-background-repair-model), which the installer brings along and the plug-in can download itself.
- Linux builds from source with CMake for testing. [Build instructions](native/README.md#build-from-the-repository-root)

Web, Python and Docker installations do not compile JUCE. The native build has its own version and tests.

## Command line

The native install includes `afix`. For a CLI-only setup, run `python -m pip install -e .` in an active virtual environment with FFmpeg and ffprobe on `PATH`. Use `.venv/Scripts/python -m openaudiofix` instead of `afix` in PowerShell if you have not activated the environment.

```bash
afix scan docs/demo/before.mp3
afix repair interview.wav -m declip,glitch -o interview_fixed.wav
afix repair interview.wav -m declip --float -o interview_float.wav
afix repair host.wav --preset studio.json -o host_fixed.wav
afix speech host.wav guest.wav --out-dir edit
```

`scan` reports what can be checked before repair. `repair` writes a WAV and a CSV of edits. It also writes a difference WAV when the signal changed, unless you pass `--no-diff`. Export `studio.json` from **Repair presets** before using `--preset`.

`speech` treats multiple inputs as one session and writes speech, removed audio and text labels for each track. Use the same sample rate and match track lengths to within 10 ms. See `afix --help`.

Choose fresh output names. The CLI checks for collisions with inputs, presets, models and other outputs in the same run. **Results from previous runs can still be overwritten.**

## Export fidelity

For local repairs such as Declip and Glitch repair, a successful byte patch at zero gain preserves untouched regions in standard integer PCM WAV (format code 1, 16/24/32-bit). Check the write mode and gain shown in **Export**. Format conversion, whole-track processing or gain changes can affect the entire signal.

Float WAV keeps peaks above 0 dBFS and may round higher-precision samples. The difference track is the original minus the processed signal. Its listening gain is set separately. Speech and removed tracks added together reproduce the input to the speech step at export gain, within output precision.

## Documentation

| Topic | Where |
|---|---|
| How each repair works | [docs/how-it-works.md](docs/how-it-works.md) |
| Storage, host names, model locations | [docs/configuration.md](docs/configuration.md) |
| Voice plug-in: install, controls, build, QA | [native/README.md](native/README.md) |
| Repair-marker CSV columns | [docs/daw-markers.zh-TW.md](docs/daw-markers.zh-TW.md) (Traditional Chinese) |
| Verification runs and the case list | [docs/verification.zh-TW.md](docs/verification.zh-TW.md) · [test-matrix.zh-TW.csv](docs/test-matrix.zh-TW.csv) (Traditional Chinese) |
| What changed in each version | [CHANGELOG.md](CHANGELOG.md) |
| Reporting a vulnerability | [SECURITY.md](SECURITY.md) |

## Project status

| Part | Version | Where to get it |
|---|---|---|
| Web app and CLI | 0.5.0 plus [unreleased changes](CHANGELOG.md#unreleased) | Build `main` from source |
| Published app release | 0.2.0 | [GitHub Releases](https://github.com/romanticamaj/openaudiofix/releases/tag/v0.2.0) and Docker images |
| Voice plug-in | 1.0.1, Windows x64 VST3 and macOS universal VST3 and Audio Unit | [GitHub Releases](https://github.com/romanticamaj/openaudiofix/releases) |

| Version | Main changes | Public test cases |
|---|---|---:|
| [0.5.0](CHANGELOG.md#050) | Microphone sync, mixes, stems, four CPU repairs and a built-in example | 768 |
| [0.4.0](CHANGELOG.md#040) | Independent batches, presets, trials, loudness and video delivery | 616 |
| [0.3.0](CHANGELOG.md#030) | A/B loops, per-edit decisions and restorable versions | 593 |
| [0.2.1](CHANGELOG.md#021) | Speech re-export after cleanup, navigation and export details | 581 |

Counts include cases carried forward from earlier versions. The 2026-12-19 Windows run passed all 768 public cases at `92d8fac`. The RTX 5070 Ti and two-hour mix checks ran separately. Docker was excluded. For playback, Chrome and Edge passed the full browser workflows. Windows Playwright Firefox required muted audio and WebKit failed playback.

## Contributing

Bug reports with a short recording you can share help most. New repair modules and UI languages are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md). Each bug fix gets a regression test.

With the web, Python and native development tools installed, run `python tests/check_all.py --native --full` from the repository root for the [combined checks](CONTRIBUTING.md#optional-native-work).

## License

Project-authored sources use [MIT](LICENSE). Combined JUCE plug-ins have [additional licensing terms](native/README.md#licensing). Third-party components are listed in [THIRD_PARTY.md](THIRD_PARTY.md). This project has no connection to the iOS and macOS app AudioFix or the npm package `afix`.
