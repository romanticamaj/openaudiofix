#pragma once

// Pieces of the Background repair module (id denoise) that Denoise.cpp puts together. The module is a port
// of openaudiofix/modules/denoise.py and of the ClearVoice code that module runs: MossFormer2_SE_48K.
//
//   DenoiseFeatures.cpp  what ClearVoice computes around the network, in float32 like torch
//   DenoiseModel.cpp     the network itself, run by an ONNX Runtime library loaded at run time

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <vector>

#include "Core.h"
#include "GlitchRandom.h"

namespace afix::core::denoise {

// config/inference/MossFormer2_SE_48K.yaml of ClearVoice.
constexpr int modelRate = 48000;
constexpr std::size_t frameLength = 1920; // win_len and fft_len
constexpr std::size_t frameHop = 384;     // win_inc
constexpr std::size_t melBins = 60;       // num_mels
constexpr std::size_t featureWidth = 3 * melBins;
constexpr std::size_t maskBins = frameLength / 2 + 1;

// Whole frames in `samples`, as Kaldi counts them with snip_edges. `samples` must hold one frame at least.
inline std::size_t frameCount(std::size_t samples) { return 1 + (samples - frameLength) / frameHop; }

// The network input for a signal at 16-bit scale: torchaudio.compliance.kaldi.fbank (60 log mel energies,
// hamming window, the given dither) followed by its first and second torchaudio compute_deltas. One row of
// featureWidth values per frame. The dither noise is one draw per sample of every frame, frame by frame.
std::vector<float> features(const float* x, std::size_t length, double dither, glitch::NumpyGenerator& random);

// torch.stft of the signal, each frame scaled by the network's mask (maskBins values per frame), and
// torch.istft of the result at the signal's length.
std::vector<float> applyMask(const float* x, std::size_t length, const std::vector<float>& mask);

// The network could not get the memory it asked for. The module then tries again with shorter parts.
struct OutOfMemory : std::runtime_error {
    explicit OutOfMemory(const std::string& message) : std::runtime_error(message) {}
};

// One ONNX Runtime session on the model, on the CPU. Building it loads the library when the process has not
// loaded it yet; the library then stays loaded, the session ends with this object.
class Network {
public:
    explicit Network(const DenoiseRuntime& runtime);
    ~Network();
    Network(const Network&) = delete;
    Network& operator=(const Network&) = delete;

    // `input` holds featureWidth values per frame. Returns maskBins values per frame.
    std::vector<float> run(const std::vector<float>& input);

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace afix::core::denoise
