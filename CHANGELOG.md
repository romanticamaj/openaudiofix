# Changelog

[繁體中文](CHANGELOG.zh-TW.md) · [Installation](README.md#quick-start) · [Published releases](https://github.com/romanticamaj/openaudiofix/releases)

These notes describe the source tree. Check the published releases for available tags and builds. OpenAudioFix follows [Semantic Versioning](https://semver.org/).

## Unreleased

### OpenAudioFix Voice 1.0.0

- **Full mode brings the offline repairs into the DAW, with the same result as the app.** Choose declip, glitch repair, mains hum with automatic frequency, mouth clicks, plosives, background repair, sibilance or keep speech only. Press Capture and play the part once. The repair runs in the background, and from then on that part plays repaired, at any block size and from any position. Repair again with new settings without a second capture. Live mode is unchanged and still adds no latency.
- **Windows and macOS.** The release has a VST3 for Windows x64, and a universal VST3 and Audio Unit for macOS 11 or later on Apple silicon and Intel.
- **One repair engine in two languages, held together by a gate.** [`native/core`](native/core/) is a C++17 port of the Python repair modules. [`tests/parity`](tests/parity/) compares the two on public audio and on your own recordings: identical fix lists, samples within a per-module tolerance, untouched samples bit-identical. A second test drives the built VST3 through a host and compares what it plays with the Python result. CI runs the gate on Windows, macOS and Linux, and `python tests/check_all.py --native` runs it locally.
- The take is stored on your computer and the DAW project remembers it. The plug-in tells you when the track no longer matches the capture, when the sample rate or channel count changed, and when settings changed after the repair.
- Background repair runs in the plug-in on the processor, with no GPU and no Python. Its 228 MB model file is a separate download that goes into the plug-in's models folder. The app's own result varies a little from run to run, and the plug-in stays within that variation.
- Full mode imports and exports the app's JSON presets for every module. Sessions saved by Voice 0.1.0 open with their settings intact.
- Hosts can automate the mode and Capture, and read the repair status and progress.
- [`native/tools/package.py`](native/tools/package.py) builds and verifies the archive for either system. The [plug-in release workflow](.github/workflows/plugin-release.yml) builds, tests and packages both, validates the Audio Unit with `auval`, and drafts a release for a `plugin-v` tag. macOS builds are notarised only when the repository holds a Developer ID. [Installation, modes and the gate](native/README.md)

### OpenAudioFix Voice 0.1.0 preview

- Insert the optional JUCE VST3 on mono or stereo speech tracks. Adjust manual 50/60 Hz hum and harmonics, plosives, sibilance and the dry/wet mix. Use Difference or Bypass to check each change. Voice reports zero added samples and a four-second tail for the decay after a steady hum stops. Hosts that append tails automatically may extend the render.
- Compare and copy A/B settings, automate eight controls and restore both settings and the editor language with the session. The resizable editor supports English and Traditional Chinese.
- Exchange shared [JSON presets](native/presets/) with the app and CLI. Incompatible settings are rejected before changing the active controls. The real-time processor has its own signal path. File repair, speech analysis and GPU jobs stay in the offline app.
- Import a revised JSON preset in the web app under a new name. Save a copy or cancel without overwriting the original or changing the current track. Both forms accept up to 100 Unicode code points, including emoji.
- [Native build and testing](native/README.md) have their own version and CMake presets. Windows x64 VST3 was exercised locally. The Apple AU target and Linux builds still need platform verification. An unsigned Windows x64 evaluation ZIP with sources and licences is on the [plug-in release page](https://github.com/romanticamaj/openaudiofix/releases/tag/plugin-v0.1.0).

### Mix delivery and faster review

- **A finished mix shows integrated loudness, true peak and sample peak.** A true peak above −1 dBTP is flagged. Save a separate 24-bit WAV at a chosen loudness and ceiling. The copy uses one fixed gain, and when it falls short of the target it says whether the true peak or the sample peak limited it. The mix, stems and ZIP stay as exported. Older mixes can be measured on request.
- **See the download size, the space needed while exporting and the free space before a mix export.** Choose "Mix only" to write a single WAV with no aligned stems or ZIP. Its audio is sample-identical to the mix in the full export and it needs about 22 bytes per frame. The full export remains the default.
- **Each microphone can use its original or its repaired audio.** A track that needs no repair can join a mix of repaired tracks. A mix is tied only to the repair versions it used, so repairing another track does not make it stale. The repair-marker CSV lists only tracks mixed from repaired audio.
- **Queue several "keep original" or "apply again" decisions and apply them together.** The chain is rebuilt once and one new version is created. The list shows how many decisions are waiting and can be cancelled as a whole. If the run fails, restore the previous version and the list is still there.
- **Compare a looped section as uncompressed audio.** Original, result and difference share one gain and loop in step, so switching keeps the position. The audio is held in browser memory only, and the section can be downloaded as WAV. Ordinary listening still uses the fast preview.

### Multitrack handoff

- Download a separate repair-marker CSV for completed mixes made with repaired tracks. Locate each applied or kept edit at the aligned 48 kHz position, including drift and timeline origin. Review marks can be refreshed without re-exporting the audio.
- CSV availability follows each mix's source version. The original ZIP stays intact. Track names with spreadsheet formula prefixes are escaped. See the [timeline and field guide](docs/daw-markers.zh-TW.md).

## 0.5.0

**Sync microphones, listen to the mix and export aligned tracks.** Four optional CPU repairs address mains hum, mouth clicks, plosives and sibilance. To try the editor without a recording, choose **New project → Try a 10-second example**.

### Sync and mix

- Check the original recordings against the first microphone. Review shared sounds, offset, clock drift and polarity before applying estimates. A single clap can establish the start time. Drift needs matches at different times. Inconclusive estimates leave manual settings intact.
- Audition up to 30 seconds of original or repaired tracks on one timeline. Save gain, mute, solo, polarity and bleed reduction per microphone.
- Export a separate 48 kHz stereo PCM24 mix, aligned float WAV stems and a JSON manifest. Stems include polarity and bleed reduction before gain, mute and solo. Standard track exports keep their original rates and lengths. Download older mixes before exporting again. Only the last successful mix is retained when the next export starts.

### Repair and review

- Try a suggested voice edit before processing the whole recording. Adjust the strength or keep the input to an individual edit. The four new modules stay off until selected.
- Automatic hum detection checks the phase of harmonics over time to avoid treating sustained bass notes as interference. Sibilance repair requires a sample rate of at least 12 kHz.
- Jump to known dropouts in the built-in example. The interface follows the browser language until you set a preference. Compact layouts put progress, suggested repairs and playback first.
- Retry a failed preview without rerunning the repair. Scans distinguish checks deferred until repair from unsupported checks. Exports group files by use and show the actual difference gain, write mode and saved paths.

### Fixes

- Prevent duplicate SQLite migrations and retry transient database locks when workers start together. Release database handles on shutdown and prevent a late GPU worker restart.
- Preserve completed folder saves if another file fails. Concurrent saves use distinct names. The CLI rejects output paths that collide with an input, preset, model or another output in the same run. Existing files from earlier runs can still be overwritten.
- Keep the active project visible during imports. Discard stale responses after a rename or deletion. Serve the spectrogram even when the preview cache cannot be written.
- Fix Glitch repair on low-rate speech recordings, include mix files in storage totals, release Windows file handles after rejected requests and discard unfinished renders on cancellation.

### Upgrading from 0.2.x

Stop the previous server and back up the **entire work data folder**, including `afix.db`, sources and results. For Docker, back up the `openaudiofix-data` volume. Start the new version with that data. Keep the backup for rollback. If cleanup in an older version already removed the input to **Keep speech only**, rerun the repair from the original before re-exporting.

### Verification and known limits

- On 2026-12-19, the Windows run at `92d8fac` passed 490 Python tests, 269 Vitest tests and 9 Chromium workflows (**768 total**), plus type checking and the production build. A staged upgrade from 0.2.0 preserved both WAV exports byte for byte. An eight-module run on an RTX 5070 Ti and a two-hour synthetic mix were checked separately.
- Chrome and Edge passed the same nine workflows. Windows Playwright Firefox required muted playback. Windows Playwright WebKit failed audio playback. Safari and physical phones were not tested. Docker, private recordings and remote CI were outside this run. See the [verification report](docs/verification.zh-TW.md) and [test matrix](docs/test-matrix.zh-TW.csv) in Traditional Chinese.

## 0.4.0

**Process independent recordings in batches and prepare delivery copies.**

- Select **Independent files** to process unrelated recordings. Start pending files, retry failed or cancelled items and download completed results with a per-file `batch-summary.json`.
- Save named presets and exchange versioned JSON between the browser and `afix repair --preset`. Presets carry settings only.
- Try up to 30 seconds before a full repair. The trial uses the original recording for analysis, up to three seconds of context on each side and the same CPU or GPU queues as a full job.
- Measure loudness, true peak, sample peak and silence. Save a separate fixed-gain PCM24 WAV. The true-peak ceiling takes priority over target loudness. The app measures the copy again after writing it.
- Replace the selected audio stream with repaired AAC in a new, compatible MP4 or MOV. Copy the video, other audio streams and subtitles without re-encoding them.

## 0.3.0

**Review a repair one edit at a time and restore earlier versions.**

- Press **L** to loop a section with adjustable context or **Shift+L** to alternate Original and Processed. **Listen first** prioritizes long speech gaps, high-energy changes and examples of each issue. Mark edits as heard or flag them for review.
- Choose **Keep original for this edit** to restore that step’s input in the affected region. Later steps run again in a new version. Previous versions retain their settings, previews and results.
- Restore or delete old versions explicitly. Cleanup affects the active version only. Disk checks account for retained files, and interrupted group repairs preserve per-track history.

## 0.2.1

**Fix re-export after cleanup and make repair results easier to check.**

- Keep the input to **Keep speech only** through cleanup and restart. Warn about missing data in older projects before writing any tracks.
- Show modules in processing order, separate individual edits from listening segments and fix navigation through filtered results and segments near the start.
- Put playback first on narrow screens. Show source size, total project storage and reclaimable space separately.
- Report difference preview gain, format, sample rate, channels, export gain and byte preservation. Warn about overload even if the displayed gain rounds to zero.

## 0.2.0

### New
- **Multitrack projects.** A podcast recorded one mic per person is one project: one set of repairs for every
  track; start, cancel and retry them together; switch tracks at the same playback position; export every
  track into one folder or a zip, preserving each track’s own length.
- **New project page.** Drop one file or several tracks, see each upload's progress and when it is done, then go on.
- **Progress tells slow from stuck.** Each step shows how long it usually takes and when work was last seen; no
  work for 3 minutes says it may be stuck, with a report to copy.
- **New icon**: the oaf waveform, with one violet sample for the one that was repaired (a bar mark at small sizes).

### Improved
- The listening bar speaks plainly: Original · Processed · What was removed, one row of step buttons instead of
  two menus, and a line that says what is playing.
- Background repair works through long files in parts sized to the free memory, and its progress moves part by
  part instead of sitting still.
- Background repair install progress shows on every page, with a notice when it finishes or fails.
- Module settings fold into one line with the current values; the projects list shows module icons; work in
  progress reads "Processing"; recent projects show a multitrack project once.
- README, demo page and screenshots updated.

### Fixed
- Background repair could hang forever on long files (its input is now read without ffmpeg).
- Background repair ran out of memory on an hour-long track.
- Dropdown lists could show white with unreadable text.
- Two audio-stream pickers on one page unchecked each other.

## 0.1.1

- The GPU Docker image builds again: the GPU install now works with pip older than 24.1.

## 0.1.0

First public release.

### Repairs
- Declip: rebuilds flattened peaks with a frame-joint AR solve averaged with A-SPADE.
- Glitch repair: fixes buffer-dropout seams with a phase-aligned micro-warp.
- Keep speech only: removes what is not talking and keeps it on a second track.
- Background repair: optional MossFormer2 noise removal on NVIDIA GPUs.

### App
- Web workspace with waveform, spectrogram, fix list and A/B switching on the same word.
- Remaining-time estimate, a completion summary and an export dialog with a folder picker.
- Storage settings, model management and in-app GPU install.
- `afix` command line, Docker images, English and Traditional Chinese UI.
