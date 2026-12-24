# Third-party components

## Used by the core

| Component | Used for | Licence |
|---|---|---|
| NumPy, SciPy | signal processing | BSD-3-Clause |
| python-soundfile / libsndfile | WAV and FLAC I/O | BSD-3-Clause / LGPL-2.1 |
| ONNX Runtime | runs Silero VAD | MIT |
| Silero VAD v5 | speech detection model, downloaded and checksummed on first use | MIT |
| FastAPI, Starlette, Pydantic | HTTP API | MIT |
| Uvicorn | HTTP server | BSD-3-Clause |
| React | web UI | MIT |
| Inter, JetBrains Mono, Noto Sans TC | web UI fonts | SIL OFL 1.1 |
| FFmpeg (Debian package in the images) | decoding, preview encoding | LGPL-2.1+ / GPL-2.0+ |

## Used by Background repair (optional)

Installed only when you choose it, or included in the GPU image. The complete list of pinned packages is in
[openaudiofix/gpu-requirements.txt](openaudiofix/gpu-requirements.txt).

| Component | Used for | Licence |
|---|---|---|
| ClearerVoice-Studio / MossFormer2_SE_48K | background repair model | Apache-2.0 |
| PyTorch | GPU inference | BSD-3-Clause |

## Optional native voice plug-in

The Python packages and web application do not bundle JUCE. The native build pins
[JUCE 9.0.7](https://github.com/juce-framework/JUCE/releases/tag/9.0.7) by archive checksum.
[JUCE modules](https://github.com/juce-framework/JUCE/blob/9.0.7/LICENSE.md) are available under
[AGPLv3](https://www.gnu.org/licenses/agpl-3.0.en.html) or the [JUCE licence](https://juce.com/legal/juce-9-licence/).
The released plug-in archives use the AGPLv3 option. They include the upstream archive, build sources,
JUCE licence and SPDX notices, AGPLv3 text, the repository MIT licence and the bundled
[Steinberg VST3 SDK](https://steinbergmedia.github.io/vst3_dev_portal/pages/VST%2B3%2BLicensing/Index.html)
MIT notice. The repository licence alone does not cover the combined plug-in.

The repair core in [native/core](native/core/) carries code from other projects. Their licence texts are in
[native/core/third_party](native/core/third_party/) and in the `Licences` folder of each plug-in archive.

| Component | Used for | Licence |
|---|---|---|
| [PocketFFT](https://gitlab.mpcdf.mpg.de/mtr/pocketfft) (C++ header, and a port of part of the C edition that NumPy 1.26 uses) | Fourier transforms | BSD-3-Clause |
| [NumPy](https://github.com/numpy/numpy) 1.26.4 (ported: seeding, the PCG64 generator, the normal sampler and its tables, sorting and summation order) | Glitch repair gives the same samples as the app | BSD-3-Clause. PCG64 itself: MIT or Apache-2.0 |
| [SciPy](https://github.com/scipy/scipy) 1.15.3 (ported: filter design and filtering, the Levinson recursion, bounded least squares) | Every repair gives the same samples as the app | BSD-3-Clause |
| [Silero VAD](https://github.com/snakers4/silero-vad) v5.1.2 (the 16 kHz network's weights, compiled in; the forward pass is our own code) | Keep speech only | MIT |
| [ONNX Runtime](https://github.com/microsoft/onnxruntime) 1.20.1 (the official library, unmodified, inside each plug-in) | Runs the Background repair network | MIT |
| [MossFormer2_SE_48K](https://huggingface.co/alibabasglab/MossFormer2_SE_48K) weights, converted to ONNX (inside the installers and a separate download, not inside the plug-in archive) | Background repair | Apache-2.0 |
| [Inno Setup](https://jrsoftware.org/isinfo.php) 7.1.1 (its setup and uninstall programs are part of the Windows installer) | Installs and removes the plug-in on Windows | [Inno Setup License](https://jrsoftware.org/files/is/license.txt) |
| [ClearerVoice-Studio](https://github.com/modelscope/ClearerVoice-Studio) and [torchaudio](https://github.com/pytorch/audio) (ported: the decoding steps around the network, Kaldi filter banks and deltas) | Background repair gives the app's result | Apache-2.0, BSD-2-Clause |

[pluginval](https://github.com/Tracktion/pluginval), [Pedalboard](https://github.com/spotify/pedalboard)
and [REAPER](https://www.reaper.fm/) were used as external validation tools. Their executables and
libraries are excluded from the package. The [optional REAPER preset writer](native/tools/export_presets.py)
uses the observed format for this plug-in and references [ProjectConverter's format description](https://github.com/git-moss/ProjectConverter/blob/main/src/main/java/de/mossgrabers/projectconverter/format/reaper/model/VstChunkHandler.java).

## Algorithms

The declipper averages a frame-joint constrained AR solve with A-SPADE (Kitić, Bertin, Gribonval, "Sparsity and
cosparsity for audio declipping", LVA/ICA 2015).
