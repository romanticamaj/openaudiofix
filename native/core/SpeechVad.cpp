// Silero VAD v5.1.2, 16 kHz branch, as a plain float32 forward pass. No inference library is used.
//
// Model: https://github.com/snakers4/silero-vad (MIT, see third_party/SILERO-LICENSE.txt).
// Weights: third_party/silero_vad_v5_16k.bin, written by native/tools/extract_silero.py, which also
// documents the file layout and the network. The Python engine runs the same model through ONNX Runtime
// (openaudiofix/speech.py, SileroVAD.probs). Summation order differs from ONNX Runtime, so probabilities
// agree to rounding error (about 1e-6), not bit for bit.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <stdexcept>

#include "Speech.h"

namespace afix::core {

namespace embedded {
// Generated at build time from silero_vad_v5_16k.bin: the file as little-endian 32-bit words.
extern const std::uint32_t sileroVad[];
extern const std::size_t sileroVadWords;
} // namespace embedded

namespace {

constexpr int chunk = 512;      // new samples per frame (32 ms)
constexpr int context = 64;     // samples of the previous frame in front of each chunk
constexpr int reflected = 64;   // reflect padding on the right
constexpr int window = 256;     // STFT kernel length
constexpr int stride = 128;     // STFT hop
constexpr int steps = 4;        // STFT frames per chunk: (64 + 512 + 64 - 256) / 128 + 1
constexpr int bins = 129;       // magnitude bins
constexpr int hidden = 128;     // LSTM state size

// acc[i] += w[i] * v. Each output keeps its own running sum, so the loop vectorises without reordering.
inline void addScaled(float* acc, const float* w, float v, int n) {
    for (int i = 0; i < n; ++i)
        acc[i] += w[i] * v;
}

inline float sigmoid(float x) { return 1.0f / (1.0f + std::exp(-x)); }

// conv1d with kernel 3 and padding 1. Weights are stored [tap][input][output] for addScaled.
struct Conv {
    int in = 0, out = 0, step = 1;
    std::vector<float> weight, bias;

    // x and y hold [time][channel]. Applies ReLU. Returns the output length.
    int run(const float* x, int length, float* y) const {
        const int count = (length - 1) / step + 1;
        for (int t = 0; t < count; ++t) {
            float* acc = y + static_cast<std::size_t>(t) * out;
            std::fill(acc, acc + out, 0.0f);
            for (int tap = 0; tap < 3; ++tap) {
                const int at = t * step + tap - 1;
                if (at < 0 || at >= length)
                    continue;
                const float* column = x + static_cast<std::size_t>(at) * in;
                const float* w = weight.data() + static_cast<std::size_t>(tap) * in * out;
                for (int i = 0; i < in; ++i)
                    if (column[i] != 0.0f) // inputs are magnitudes or ReLU outputs: many are exactly zero
                        addScaled(acc, w + static_cast<std::size_t>(i) * out, column[i], out);
            }
            for (int o = 0; o < out; ++o)
                acc[o] = std::max(acc[o] + bias[static_cast<std::size_t>(o)], 0.0f);
        }
        return count;
    }
};

struct Network {
    std::vector<float> basis; // [sample][2 * bins]: real rows, then imaginary rows
    Conv encoder[4];
    std::vector<float> inputWeight, stateWeight; // [input][4 * hidden], gates in PyTorch order i, f, g, o
    std::vector<float> gateBias;                 // bias_ih + bias_hh
    std::vector<float> outWeight;
    float outBias = 0;
};

class Reader {
public:
    Reader() : at_(embedded::sileroVad), end_(embedded::sileroVad + embedded::sileroVadWords) {}

    std::uint32_t word() {
        if (at_ == end_)
            throw std::runtime_error("the embedded speech model is truncated");
        return *at_++;
    }

    // The next tensor, which must have this shape.
    std::vector<float> tensor(std::initializer_list<std::uint32_t> shape) {
        if (word() != shape.size())
            throw std::runtime_error("the embedded speech model has an unexpected layout");
        std::size_t size = 1;
        for (const auto dim : shape) {
            if (word() != dim)
                throw std::runtime_error("the embedded speech model has an unexpected layout");
            size *= dim;
        }
        if (static_cast<std::size_t>(end_ - at_) < size)
            throw std::runtime_error("the embedded speech model is truncated");
        std::vector<float> values(size);
        std::memcpy(values.data(), at_, size * sizeof(float)); // the words hold IEEE float32 bit patterns
        at_ += size;
        return values;
    }

    bool done() const { return at_ == end_; }

private:
    const std::uint32_t* at_;
    const std::uint32_t* end_;
};

// [out][in][k] as stored -> [k][in][out].
std::vector<float> outputsLast(const std::vector<float>& w, int out, int in, int k) {
    std::vector<float> t(w.size());
    for (int o = 0; o < out; ++o)
        for (int i = 0; i < in; ++i)
            for (int j = 0; j < k; ++j)
                t[(static_cast<std::size_t>(j) * in + i) * out + o] = w[(static_cast<std::size_t>(o) * in + i) * k + j];
    return t;
}

Network load() {
    static_assert(sizeof(float) == 4, "the speech model needs 32-bit floats");
    Reader file;
    // "AFIXSVAD", layout version 1, 15 tensors.
    if (file.word() != 0x58494641u || file.word() != 0x44415653u || file.word() != 1u || file.word() != 15u)
        throw std::runtime_error("the embedded speech model has an unexpected header");
    Network net;
    net.basis = outputsLast(file.tensor({2 * bins, 1, window}), 2 * bins, 1, window);
    const int shapes[4][3] = {{hidden, bins, 1}, {64, hidden, 2}, {64, 64, 2}, {hidden, 64, 1}};
    for (int layer = 0; layer < 4; ++layer) {
        Conv& conv = net.encoder[layer];
        conv.out = shapes[layer][0], conv.in = shapes[layer][1], conv.step = shapes[layer][2];
        const auto out = static_cast<std::uint32_t>(conv.out), in = static_cast<std::uint32_t>(conv.in);
        conv.weight = outputsLast(file.tensor({out, in, 3}), conv.out, conv.in, 3);
        conv.bias = file.tensor({out});
    }
    net.inputWeight = outputsLast(file.tensor({4 * hidden, hidden}), 4 * hidden, hidden, 1);
    net.stateWeight = outputsLast(file.tensor({4 * hidden, hidden}), 4 * hidden, hidden, 1);
    net.gateBias = file.tensor({4 * hidden});
    const auto stateBias = file.tensor({4 * hidden});
    for (std::size_t i = 0; i < net.gateBias.size(); ++i)
        net.gateBias[i] += stateBias[i];
    net.outWeight = file.tensor({1, hidden, 1});
    net.outBias = file.tensor({1})[0];
    if (!file.done())
        throw std::runtime_error("the embedded speech model has an unexpected layout");
    return net;
}

const Network& network() {
    static const Network net = load();
    return net;
}

} // namespace

std::vector<float> sileroProbabilities(const std::vector<float>& x16, const Progress& progress) {
    const Network& net = network();
    const std::size_t count = x16.size() / chunk;
    std::vector<float> out(count);
    float h[hidden] = {}, c[hidden] = {};
    float frame[context + chunk + reflected] = {}; // the context starts as silence
    float spectrum[2 * bins], magnitude[steps * bins];
    float a[steps * hidden], b[steps * hidden], gates[4 * hidden];
    const std::size_t every = std::max<std::size_t>(count / 100, 1);

    for (std::size_t n = 0; n < count; ++n) {
        std::copy(x16.begin() + static_cast<std::ptrdiff_t>(n * chunk),
                  x16.begin() + static_cast<std::ptrdiff_t>((n + 1) * chunk), frame + context);
        for (int i = 0; i < reflected; ++i)
            frame[context + chunk + i] = frame[context + chunk - 2 - i];

        // STFT as a strided convolution with the stored kernels, then the magnitude.
        for (int t = 0; t < steps; ++t) {
            std::fill(spectrum, spectrum + 2 * bins, 0.0f);
            for (int j = 0; j < window; ++j)
                addScaled(spectrum, net.basis.data() + static_cast<std::size_t>(j) * 2 * bins, frame[t * stride + j],
                          2 * bins);
            for (int k = 0; k < bins; ++k)
                magnitude[t * bins + k] =
                    std::sqrt(spectrum[k] * spectrum[k] + spectrum[bins + k] * spectrum[bins + k]);
        }

        int length = net.encoder[0].run(magnitude, steps, a);
        length = net.encoder[1].run(a, length, b);
        length = net.encoder[2].run(b, length, a);
        net.encoder[3].run(a, length, b); // one step of 128 features

        // LSTM cell.
        std::copy(net.gateBias.begin(), net.gateBias.end(), gates);
        for (int i = 0; i < hidden; ++i) {
            if (b[i] != 0.0f)
                addScaled(gates, net.inputWeight.data() + static_cast<std::size_t>(i) * 4 * hidden, b[i], 4 * hidden);
            addScaled(gates, net.stateWeight.data() + static_cast<std::size_t>(i) * 4 * hidden, h[i], 4 * hidden);
        }
        float logit = net.outBias;
        for (int i = 0; i < hidden; ++i) {
            const float input = sigmoid(gates[i]), forget = sigmoid(gates[hidden + i]);
            const float cell = std::tanh(gates[2 * hidden + i]), output = sigmoid(gates[3 * hidden + i]);
            c[i] = forget * c[i] + input * cell;
            h[i] = output * std::tanh(c[i]);
            logit += net.outWeight[static_cast<std::size_t>(i)] * std::max(h[i], 0.0f);
        }
        out[n] = sigmoid(logit);

        std::copy(frame + chunk, frame + chunk + context, frame); // the last 64 samples lead the next frame
        if (n % every == 0)
            report(progress, static_cast<double>(n) / static_cast<double>(count));
    }
    return out;
}

} // namespace afix::core
