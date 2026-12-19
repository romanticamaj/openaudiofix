<div align="center">
  <img src="docs/assets/logo.svg" width="84" alt="">
  <h1>OpenAudioFix</h1>
  <p><strong>Repair ruined recordings on your own computer.</strong><br>
  Repair clipped peaks and dropouts locally. Optional filters reduce noise or silence non-speech intervals.</p>
  <p>
    <a href="https://romanticamaj.github.io/openaudiofix/"><strong>Hear the demo</strong></a> ·
    <a href="#quick-start">Quick start</a> ·
    <a href="docs/how-it-works.md">How it works</a> ·
    <a href="README.zh-TW.md">繁體中文</a>
  </p>
  <p>
    <a href="https://github.com/romanticamaj/openaudiofix/actions/workflows/ci.yml"><img alt="CI" src="https://github.com/romanticamaj/openaudiofix/actions/workflows/ci.yml/badge.svg"></a>
    <a href="LICENSE"><img alt="MIT licence" src="https://img.shields.io/badge/license-MIT-8b7cf6"></a>
    <a href="https://github.com/romanticamaj/openaudiofix/releases"><img alt="Latest release" src="https://img.shields.io/github/v/release/romanticamaj/openaudiofix?color=8b7cf6"></a>
  </p>
</div>

<a href="https://romanticamaj.github.io/openaudiofix/"><img src="docs/screenshots/results.png" alt="The OpenAudioFix results workspace: a waveform with every fix marked, a spectrogram, and the list of repairs"></a>

## Why OpenAudioFix

You recorded the perfect take, then found the clipping. Or the ticks from an interface that dropped samples. Most
tools answer by regenerating the whole file. The local Declip and Glitch repairs leave samples outside the fix list alone before export.

- **Sample-level repairs.** In the demo clip, 94.5% of the samples are exactly as recorded.
- **You can check every fix.** Each repair is listed and marked on the waveform. Switch between the original, the
  result after each step, and a gain-adjusted difference on the same word.
- **Made for podcasts.** Recorded one mic per person? Drop all the tracks at once: one set of repairs for all of
  them. Each track keeps its own length and gain policy. Existing alignment is preserved.
- **Your audio stays with you.** In a local installation the browser sends recordings to your own server. No cloud account is required.

<img src="docs/assets/peaks.svg" alt="18 milliseconds of a real recording. Before: peaks cut flat at full scale. After: the peaks rebuilt.">

**[Listen to it →](https://romanticamaj.github.io/openaudiofix/)** Ten seconds of a real recording with 228 clipped
peaks and 3 dropouts. Switch between before, after and what was removed while it plays.

### Export fidelity

With standard integer PCM WAV (format code 1, 16/24/32-bit) and zero gain, a successful byte patch preserves
untouched regions. The export dialog reports the actual write mode. Other formats, whole-track processing or
gain changes can affect the entire signal. Float WAV keeps peaks above full scale and may round higher precision
samples. The difference preview uses its own gain. Speech and removed tracks together reconstruct the input
to the speech step at export gain, within output precision. They retain their original timing.

## What it repairs

| Module | Fixes | Needs |
|---|---|---|
| **Declip** | Peaks flattened by too much input gain | CPU |
| **Glitch repair** | Ticks and skips from audio-interface buffer dropouts | CPU |
| **Mains hum** | Stable 50 or 60 Hz hum and its harmonics | CPU, opt in |
| **Mouth clicks** | Brief isolated clicks between speech sounds | CPU, opt in |
| **Plosives** | Low-frequency air blasts near speech | CPU, opt in |
| **Background repair** | Noise and room sound, with MossFormer2 | NVIDIA GPU, optional |
| **Sibilance** | Sustained high-frequency frication in recordings sampled at 12 kHz or above | CPU, opt in |
| **Keep speech only** | Mutes gaps between detected speech intervals and saves the removed audio separately | CPU |

The four opt-in modules start off, even when the scan suggests a problem. In **Try a section**, choose a suggested voice edit to enable its module and audition it. Set strength to zero for bypass. Automatic hum detection looks for a steady fundamental and an overtone. A manual frequency can also affect a sustained bass note. Check the recording before committing to the full track.

## Reviewing a repair

Pick an edit and press **L** to loop it with adjustable context, or **Shift+L** to alternate Original and Processed. Press the same shortcut to stop. Key 3 switches to a manual difference loop. Select **Listen first** for examples of each problem, with speech gaps ranked by duration and other edits by the energy of the change. Mark edits as heard or for a later check.

Keeping the original for one edit restores that step's input in the affected channels and sample range. Later steps run again. The previous version stays available for playback, a float WAV download or restoration. Restore it to export all its files. Versions share the source and keep their own outputs. Cleanup affects only the active version. Delete old versions explicitly to reclaim their space. Starting a new chain resets review decisions.

## Batches, trials and delivery

- Drop unrelated recordings together and choose **Independent files**. Start pending files, retry failures or export just the completed recordings. The ZIP includes `batch-summary.json` with per-file status, settings and errors. Leave the default multitrack option selected for microphones from one session.
- Save or import **Repair presets** in the module panel. The same JSON works with `afix repair interview.wav --preset studio.json -o interview_fixed.wav`. The preset contains module settings. Install required modules separately. Speech can fetch its model on first use.
- Choose **Try a section** before starting or reprocessing. The first trial analyzes the original for clip thresholds, dropout grid and speech noise floor as needed. Up to 3 seconds on each side of a 30-second selection provide context. A/B playback uses a common gain. Only the latest trial is kept. Boundary effects and earlier steps can make a full repair sound different.
- **Loudness and delivery copy** compares the original and master before export gain. Save a separate PCM24 WAV at a fixed gain. Peak protection takes precedence over target loudness. The copy is measured again. Silence and clips below 400 ms have no loudness target.
- For compatible MP4 and MOV uploads, save another video with only the selected audio track encoded as AAC. Video, other audio and subtitles are copied. Use a WAV export if stream layout or timing cannot be preserved.

## Sync and mix

Open a multitrack project after at least two microphones have finished scanning. In **Sync and mix**, choose **Check sync**. The first microphone is the reference. Review timing and polarity, then use **Apply estimates**. A single clap can establish position. Measuring clock drift takes several shared sounds. An inconclusive match leaves that track's controls alone.

1. Choose the original tracks or, after all repairs finish, the repaired tracks. A positive offset starts a mic later. Positive drift stretches it. The overview scales each track independently.
2. Drag on the shared waveform, choose up to 30 seconds and use **Preview mix**. Try gain, solo, mute or polarity. If a weaker microphone carries a close copy of a louder one, try 9 dB of bleed reduction and check overlapping speech before increasing it. **Save controls** keeps your settings.
3. Use **Export mix and stems** to create a new 48 kHz stereo mix (PCM24, −1 dBFS sample-peak ceiling), aligned float stems and a JSON manifest. Stems include polarity and bleed reduction before fader, mute and solo. Preview and full mix protection are measured separately. The group’s normal track exports retain their own rates and lengths.

A new render keeps the last successful mix. Download from this panel before deleting an input or changing versions. A mix based on superseded inputs cannot be downloaded until those inputs are active again. See [how the algorithms work](docs/how-it-works.md).

These features are in the source checkout. The published 0.2.0 images below contain the earlier feature set. Use the source installation to test this checkout.

## Quick start

In the current checkout, open **New project → Try a 10-second example**. The app generates a stereo recording locally, inserts 32 dropouts and runs Glitch repair on CPU. Open **Example recording** below the waveform and select a time. Press **1** for Original, **2** for Processed or **3** for the gain-adjusted difference. Some dropouts in quiet passages need no repair. Delete the example like any other project.

For an export you want to keep, select a folder or download a copy. The results window groups files by use. Expand the saved count to check the actual paths, including numbered duplicates. Deleting a project also removes its working downloads.

For the current checkout use `docker compose up --build` or the local install below. The example image is a
published baseline and may lack newer features.

Start it with Docker, then open <http://127.0.0.1:8765/>:

```bash
docker run -p 127.0.0.1:8765:8765 -v openaudiofix-data:/data ghcr.io/romanticamaj/openaudiofix:0.2.0
```

Drop in a file, choose the repairs, listen, export. Any format ffmpeg reads is accepted, and export gives you a WAV.

<details>
<summary><strong>With an NVIDIA GPU (adds Background repair)</strong></summary>

You need the NVIDIA driver and the NVIDIA Container Toolkit. The image is about 9 GB because it carries PyTorch and
the model.

```bash
docker run --gpus all -p 127.0.0.1:8765:8765 -v openaudiofix-data:/data ghcr.io/romanticamaj/openaudiofix-gpu:0.2.0
```

Both images use the same data volume, so switching keeps your projects.
</details>

<details>
<summary><strong>Without Docker</strong></summary>

You need Python 3.10 to 3.12, Node.js and ffmpeg on `PATH`.

```bash
git clone https://github.com/romanticamaj/openaudiofix && cd openaudiofix
python -m venv .venv && . .venv/bin/activate      # Windows: .venv\Scripts\activate
pip install -e ".[server]"
cd web && npm ci && npm run build && cd ..
AFIX_WEB_DIST=web/dist python -m server.launcher  # Windows: set AFIX_WEB_DIST=web\dist first
```

Open **Modules & models → Background repair** to install the GPU module from the app (about 6 GB).
</details>

<details>
<summary><strong>Build the images yourself</strong></summary>

```bash
git clone https://github.com/romanticamaj/openaudiofix && cd openaudiofix
docker compose up -d --build
docker compose -f docker-compose.yml -f docker-compose.gpu.yml up -d --build   # GPU version
```
</details>

## Command line

```bash
pip install -e "."                            # run in this checkout for the current features
afix scan interview.wav                       # report what was found, change nothing
afix repair interview.wav -m glitch,declip    # repaired file, difference file and a CSV of every fix
afix repair interview.wav -m declip --float   # 32-bit float, no gain reduction
afix repair host.wav --preset studio.json -o host_fixed.wav
afix speech episode.wav                       # episode_speech.wav, episode_removed.wav, episode_removed.txt
afix speech host.wav guest.wav --out-dir edit # tracks of one session are split together
```

A scan labels deferred or unsupported checks. Use fresh output names. The CLI checks for collisions with inputs, the preset, the model and other outputs in the same run. Existing results from previous runs can still be overwritten.

You need ffmpeg on `PATH`. `afix --help` lists every option. The web app runs from Docker or a clone.

## Screenshots

<table>
  <tr>
    <td><img src="docs/screenshots/modules.png" alt="Detection results and module choice"></td>
    <td><img src="docs/screenshots/export.png" alt="The export dialog"></td>
  </tr>
  <tr>
    <td align="center">Scan first, then choose what to repair</td>
    <td align="center">Export without overwriting anything</td>
  </tr>
</table>

## How it compares

| | OpenAudioFix | Audacity | iZotope RX | Adobe Podcast |
|---|---|---|---|---|
| Open source | Yes (MIT) | Yes (GPL) | No | No |
| Price | Free | Free | Paid | Free tier, paid plans |
| Audio stays on your computer | Yes | Yes | Yes | No, it is uploaded |
| Lists every change | Yes | No | Partly | No |

RX has far more tools and years of refinement. OpenAudioFix does a few repairs, in the open, and shows its work.

## Good to know

- **Peaks above 0 dBFS are expected.** Rebuilt peaks were above it before the clipping. Export offers a 32-bit float
  file that keeps them, or your original bit depth lowered just enough to fit.
- **Lossy files work**, but repairs are better from WAV or FLAC.
- **It listens on `127.0.0.1` only.** To use your own hostname, set `AFIX_ALLOWED_HOSTS`. See
  [configuration](docs/configuration.md), which also covers folders and environment variables.
- **Unrelated names.** This project has no connection to the iOS and macOS app "AudioFix" or to the npm package `afix`.

## Contributing

Bug reports with a short sample of the audio help most. New repair modules and UI languages are welcome: see
[CONTRIBUTING.md](CONTRIBUTING.md). Every bug that gets fixed gets a test.

## License

[MIT](LICENSE). Third-party components are listed in [THIRD_PARTY.md](THIRD_PARTY.md).
