# Changelog

This project follows [Semantic Versioning](https://semver.org/).

## 0.2.0

### New
- **Multitrack projects.** A podcast recorded one mic per person is one project: one set of repairs for every
  track; start, cancel and retry them together; switch tracks at the same playback position; export every
  track into one folder or a zip, each at its own level and the same length.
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
