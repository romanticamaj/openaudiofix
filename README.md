<div align="center">
  <img src="docs/assets/logo.svg" width="84" alt="">
  <h1>OpenAudioFix</h1>
  <p><strong>Repair and mix recordings on your own computer.</strong><br>
  Fix clipped peaks and dropouts, compare each edit and bring multiple microphones into sync.</p>
  <p>
    <a href="https://romanticamaj.github.io/openaudiofix/"><strong>Hear the demo</strong></a> ·
    <a href="#quick-start">Quick start</a> ·
    <a href="native/README.md">Voice plug-in</a> ·
    <a href="CHANGELOG.md">Release notes</a> ·
    <a href="docs/how-it-works.md">How it works</a> ·
    <a href="README.zh-TW.md">繁體中文</a>
  </p>
  <p>
    <a href="https://github.com/romanticamaj/openaudiofix/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/romanticamaj/openaudiofix/actions/workflows/ci.yml/badge.svg"></a>
    <a href="LICENSE"><img alt="MIT licence" src="https://img.shields.io/badge/license-MIT-8b7cf6"></a>
    <a href="https://github.com/romanticamaj/openaudiofix/releases"><img alt="Latest published release" src="https://img.shields.io/github/v/release/romanticamaj/openaudiofix?color=8b7cf6"></a>
  </p>
</div>

**[In development](CHANGELOG.md#unreleased)** · [OpenAudioFix Voice](native/README.md) is a JUCE speech insert for your DAW. The web app now exports repair markers on the mix timeline. Both are in this source tree.

**[New in v0.5.0](CHANGELOG.md#050)** · Sync microphones, export a mix and aligned stems, or try four new CPU repairs for mains hum, mouth clicks, plosives and sibilance. [Upgrade an existing installation](#upgrading).

![OpenAudioFix v0.5.0 with the waveform, spectrogram and 11 edits grouped into 8 listening segments](docs/screenshots/v050-studio-en.png)

## Why OpenAudioFix

Listen to the same word before and after each step. Keep the edits you like, undo individual changes and restore an earlier version if needed. With a local installation, the browser sends audio to the server on your own computer. No cloud account is required.

**[Hear the 10-second recording](https://romanticamaj.github.io/openaudiofix/)** with 228 clipped peaks and 3 dropouts. In that example, 94.5% of samples stayed unchanged. Switch between the original, the repair and their difference during playback.

<img src="docs/assets/peaks.svg" alt="18 milliseconds of a recording showing clipped peaks before repair and the reconstructed waveform after repair.">

| What you have | What to choose | What you get |
|---|---|---|
| One audio or video file | **New project** | [Review each edit](#reviewing-a-repair) and save a WAV or a new video. |
| One mic per speaker | **One multitrack project** | [Align and mix](#sync-and-mix) the tracks or keep each at its own length. |
| Several episodes | **Independent files** | [Run a batch](#batches-trials-and-delivery), retry failed files and save results in one ZIP. |
| Live speech in a DAW | [OpenAudioFix Voice](native/README.md) | Adjust hum, plosives and sibilance during playback. Compare settings in A/B. |

## Quick start

Run the commands below from the **v0.5.0 source folder** containing `pyproject.toml` and `web/`. For published versions, get the matching source archive from [GitHub Releases](https://github.com/romanticamaj/openaudiofix/releases). The [v0.2.0 Docker images](https://github.com/romanticamaj/openaudiofix/blob/v0.2.0/README.md#quick-start) predate review history, independent batches and mixing.

### Upgrading

Stop the old server and back up the **entire work data folder** shown in **Settings → Storage**. Keep `afix.db`, source recordings and results together. With Docker, back up the `openaudiofix-data` volume. Start the new build with the existing data. To roll back, restore the backup first. See [upgrade notes](CHANGELOG.md#upgrading-from-02x) for older speech projects.

### Run from source

Choose one setup below. For a native install, use Python 3.10–3.12, Node.js 22 with npm, and `ffmpeg` and `ffprobe` on `PATH`. To restart after setup, run just the command that sets `AFIX_WEB_DIST` and starts the server (two lines in PowerShell). Stop it with **Ctrl+C**.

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

Open <http://127.0.0.1:8765/>. The default server listens on the local computer only. For **Background repair** on a native installation, open **Modules & models → Background repair**. The optional NVIDIA packages and model need about 6 GB. See [configuration](docs/configuration.md) for storage, host names and model locations.

### Try it without a recording

1. Choose **New project → Try a 10-second example**. The app generates stereo audio locally, inserts 32 dropouts and runs Glitch repair on the CPU. This built-in exercise is separate from the online recording above.
2. Under the waveform, open **Example recording** and pick a time. Press **1** for Original, **2** for Processed or **3** for the gain-adjusted difference. Dropouts in quiet passages may need no repair.
3. Choose **Export** and save or download a copy to keep. Expand the saved file count to see the actual paths, including numbered duplicates. Deleting the project removes its working files. You can delete the example like any other project.

## What it repairs

| Module | Fixes | Needs |
|---|---|---|
| **Declip** | Peaks flattened by too much input gain | CPU |
| **Glitch repair** | Ticks and skips from audio-interface buffer dropouts | CPU |
| **Mains hum** | Stable 50 or 60 Hz hum and its harmonics | CPU, opt in |
| **Mouth clicks** | Brief isolated clicks between speech sounds | CPU, opt in |
| **Plosives** | Low-frequency air blasts near speech | CPU, opt in |
| **Background repair** | Room noise and reverb | NVIDIA GPU |
| **Sibilance** | Harsh “s” sounds in audio sampled at 12 kHz or above | CPU, opt in |
| **Keep speech only** | Mutes gaps outside detected speech and saves the removed audio separately | CPU |

The four opt-in modules stay off until you enable them, even when the scan suggests a problem. In **Try a section**, choose a suggested voice edit to enable its module and audition it. Set strength to zero for bypass. Automatic hum detection looks for a steady fundamental and an overtone. A manual frequency can also affect a sustained bass note. Check the recording before committing to the full track.

**Background repair** uses MossFormer2 on an NVIDIA GPU. **Keep speech only** may download the Silero speech model on first use. Noise that overlaps speech can remain. For the best source quality, use WAV or FLAC when available.

## Reviewing a repair

Choose **Listen first** for a sample of each issue. The list prioritizes long speech gaps and edits with a large change in signal energy. Flag an edit with **Check later** or mark it as heard. Nearby edits can share a listening segment.

| Shortcut | Action |
|---|---|
| **Space** | Play or pause. |
| **1** / **2** / **3** | Hear the original, processed audio or difference at the same position. |
| **←** / **→** | Jump to the previous or next listening segment. |
| **L** | Loop the selected segment with adjustable context. |
| **Shift+L** | Alternate Original and Processed on each pass. Press again to stop looping. |

**Keep original for this edit** restores the input to that step in the affected channels and time range. Later steps run again. The previous version stays available for playback, a float WAV download or restoration. Restore it to export all its files. Versions share the source and keep their own outputs. Cleanup affects only the active version. Delete old versions explicitly to reclaim space. A new repair chain starts with fresh review decisions.

## Batches, trials and delivery

- **Independent files** lets you start pending episodes, retry failures or export just the completed recordings. The ZIP includes `batch-summary.json` with per-file status, settings and errors.
- **Repair presets** store module choices and settings. Export a JSON preset to use in the CLI or import it on another machine. For an imported name already in use, choose **Save a copy** with a new name, or cancel. Click **Apply** to change the track. Install the required modules separately.
- **Try a section** previews up to 30 seconds before a full repair. It uses the original for analysis, up to 3 seconds of context on each side and a common A/B gain. Only the latest trial is kept. Boundaries and earlier steps can affect the full result.
- **Loudness and delivery copy** compares the original and master before export gain. Save a separate PCM24 WAV at fixed gain. True-peak protection takes precedence over target loudness. The app measures the copy again. Silence and clips shorter than 400 ms have no loudness target.
- **Video** exports a new MP4 or MOV with the selected audio track encoded as AAC. Compatible video, other audio streams and subtitles are copied. Use WAV if the container, streams or timing cannot be preserved.

## Sync and mix

Open a multitrack project after at least two microphones have finished scanning. In **Sync and mix**, choose **Check sync**. The app searches up to 30 seconds in either direction for sounds shared with the first microphone. Review timing and polarity, then use **Apply estimates**. A single clap can establish position. Measuring clock drift takes several shared sounds. An inconclusive match leaves that track's controls alone.

1. Choose the original tracks or, after all repairs finish, the repaired tracks. A positive offset starts a mic later. Positive drift stretches it. The overview scales each track independently.
2. Drag on the shared waveform, choose up to 30 seconds and use **Preview mix**. Try gain, solo, mute or polarity. If a weaker microphone carries a close copy of a louder one, try 9 dB of bleed reduction and check overlapping speech before increasing it. **Save controls** keeps your settings.
3. Use **Export mix and stems** to create a new 48 kHz stereo mix (PCM24, −1 dBFS sample-peak ceiling), aligned float stems and a JSON manifest. Stems include polarity and bleed reduction before fader, mute and solo. Preview and full mix protection are measured separately. The group’s normal track exports retain their own rates and lengths.

On this development branch, a completed mix of repaired tracks also offers **Repair markers (CSV)**. Get precise 48 kHz positions for applied and kept edits, with each stem's name, mute/solo inclusion and current review status. The CSV is separate from the original ZIP. It uses a generic schema. Check the target DAW's time units before importing. [Column reference in Traditional Chinese](docs/daw-markers.zh-TW.md)

This branch also adds four mix options. See the download size and required space before exporting, or choose **Mix only**. Let each microphone use its original or repaired audio. Read integrated loudness, true peak and sample peak on a finished mix and save a delivery copy with a ceiling. In a single track, queue several keep decisions and apply them together, and compare a looped section as uncompressed audio. See the [changelog](CHANGELOG.md#unreleased).

When you start a new export, the project keeps only the last successful mix from earlier runs. Download any mixes you want to keep before starting another export, deleting an input or changing versions. A mix based on superseded inputs cannot be downloaded until those inputs are active again. See [how the algorithms work](docs/how-it-works.md).

<details>
<summary>See a two-microphone sync check and mix preview</summary>

![Host and guest waveforms aligned using ten shared sounds, with per-mic controls and stereo preview](docs/screenshots/v050-mix-en.png)

</details>

## Export fidelity

For local repairs such as Declip and Glitch repair, a successful byte patch at zero gain preserves untouched regions in standard integer PCM WAV (format code 1, 16/24/32-bit). Check the write mode and gain shown in **Export**. Format conversion, whole-track processing or gain changes can affect the entire signal.

Float WAV keeps peaks above 0 dBFS and may round higher-precision samples. The difference track is the original minus the processed signal. Its listening gain is set separately. Speech and removed tracks added together reproduce the input to the speech step at export gain, within output precision.

## Screenshots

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

## Voice plug-in

[Build or install Voice](native/README.md) from this monorepo. The optional native build has its own version and tests. Python, Web and Docker installations do not compile JUCE. Voice needs no running server. The app and plug-in exchange [JSON repair settings](native/presets/) for their three shared controls. Choose a fixed 50 or 60 Hz for hum. The offline app retains all eight file repair modules.

With the web, Python and native development tools installed, run `python tests/check_all.py --native --full` from the repository root for the [combined checks](CONTRIBUTING.md#optional-native-work).

<details>
<summary>See the resizable plug-in and A/B controls</summary>

![OpenAudioFix Voice with a 60 Hz filter and live input and output meters](docs/screenshots/voice-en.png)

</details>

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

## Release notes and testing

| Version | Main changes | Public test cases |
|---|---|---:|
| [0.5.0](CHANGELOG.md#050) | Microphone sync, mixes, stems, four CPU repairs and a built-in example | 768 |
| [0.4.0](CHANGELOG.md#040) | Independent batches, presets, trials, loudness and video delivery | 616 |
| [0.3.0](CHANGELOG.md#030) | A/B loops, per-edit decisions and restorable versions | 593 |
| [0.2.1](CHANGELOG.md#021) | Speech re-export after cleanup, navigation and export details | 581 |

Counts include cases carried forward from earlier versions. The 2026-12-19 Windows run passed all 768 public cases at `92d8fac`. The RTX 5070 Ti and two-hour mix checks ran separately. Docker was excluded. For playback, Chrome and Edge passed the full browser workflows. Windows Playwright Firefox required muted audio and WebKit failed playback. See [verification details](docs/verification.zh-TW.md) and the [case list](docs/test-matrix.zh-TW.csv) in Traditional Chinese.

## Contributing

Bug reports with a short recording you can share help most. New repair modules and UI languages are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md). Each bug fix gets a regression test.

## License

Project-authored sources use [MIT](LICENSE). Combined JUCE plug-ins have [additional licensing terms](native/README.md#licensing). Third-party components are listed in [THIRD_PARTY.md](THIRD_PARTY.md). This project has no connection to the iOS and macOS app AudioFix or the npm package `afix`.
