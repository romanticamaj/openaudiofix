#pragma once

// The "keep speech only" module: ports of openaudiofix/speech.py and openaudiofix/modules/speech.py.
// Core.h declares repairSpeech and its analysis. This header adds the detector on its own.

#include <vector>

#include "Core.h"

namespace afix::core {

// Silero VAD v5.1.2 at 16 kHz, as SileroVAD.probs runs it: the speech probability of every whole
// 512-sample frame of a 16 kHz mono signal. The network runs in float32 with the weights of
// third_party/silero_vad_v5_16k.bin, which the build embeds. It agrees with ONNX Runtime to about 1e-6.
std::vector<float> sileroProbabilities(const std::vector<float>& x16, const Progress& progress = {});

} // namespace afix::core
