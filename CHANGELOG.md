# Changelog

This project follows [Semantic Versioning](https://semver.org/).

## 0.5.0

- Start with a disposable 10-second example, jump to known dropouts, and use the browser language until you select one in Settings. Expand file details on desktop or use the compact mobile header.
- Group export links by use, distinguish working files from saved copies, retain partial saves and avoid overwriting files on concurrent saves.
- Serialize first-run schema upgrades across workers. Exercise a real project through all five versions from 0.2.0.
- Show progress and the suggested repair first on phones and tablets.
- Keep the active project or group in view during imports. Ignore late inventory responses after renaming or deleting projects.
- Serve the spectrogram even if a simultaneous viewer, cleanup or a full disk prevents caching the PNG.
- Report blocked or failed playback and slow starts. Retry a broken preview without running the repair again.
- Identify deferred and unsupported checks, show the correct difference gain and reserve local byte-preservation claims for local repairs.
- Reject CLI output names that could overwrite a recording, preset, model or another result in the same run.
- Check microphone timing against the first track. Inspect shared sound matches, offset, clock drift and polarity before applying estimates. Use manual controls when evidence is insufficient.
- Compare original or repaired tracks on a shared waveform with mute, solo, gain, polarity and optional bleed reduction. Save the controls, audition up to 30 seconds and render a separate stereo mix, aligned stems and manifest.
- Opt into mains hum, mouth click, plosive and sibilance repairs. Try suggested voice edits locally, set strength and keep individual edits you prefer untreated.
- Check the phase relationship of hum harmonics over time to distinguish interference under speech from independently sustained bass notes.
- Fix Glitch repair on low-rate speech recordings, include mix exports in project storage and release Windows source files after rejected requests. Discard unfinished mix files even when a cancellation arrives during the last write.
- Add cross-version preset, review and export tests, six-width browser workflows, controlled defects on the public recording, an optional two-hour mix test and a real NVIDIA browser test.

## 0.4.0

- Choose independent files on import to batch unrelated recordings. Retry failures, process new files, and download completed results with a per-file summary.
- Save named presets, import and export versioned JSON, and use the same settings with `afix repair --preset`.
- Try up to 30 seconds with context and original-file analysis, then compare before committing to a full run. Trials use the existing CPU and GPU queues.
- Measure loudness, true and sample peaks, and silence. Save an optional fixed-gain PCM24 delivery copy with a checked true-peak ceiling.
- Restore the repaired track to a new MP4 or MOV, copying compatible video, subtitle and other audio streams.

## 0.3.0

- Loop a section with adjustable context (L), or compare Original and Processed on alternating passes (Shift+L).
- Prioritize long speech gaps, high-energy edits and examples of each issue. Mark rows for review or as heard.
- Keep the input to an individual edit, recalculate later steps and inspect the new version. Each completed version has its own previews, exports and settings. Restore or delete earlier versions explicitly.
- Check available disk space without crediting retained results and sources. Preserve per-track history on interrupted group repairs.

## 0.2.1

- Keep the input to speech isolation during cleanup so re-export works after restarting. Older incomplete projects give a recovery hint before any track is written.
- Match the module cards to execution order, distinguish individual fixes from listening segments, and navigate filtered and early segments.
- Put playback first on narrow results pages. Show source size, project disk use and reclaimable data separately.
- Show difference preview gain, export format, sample rate, channels, gain and byte preservation. Warn on overload even if the gain is zero or rounds to zero.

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
