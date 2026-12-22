// What ClearVoice computes around MossFormer2_SE_48K (clearvoice/utils/misc.py and decode.py): the Kaldi
// filter bank with its deltas going in, and the masked STFT coming out. torch does all of it in float32,
// so this file does too. Sums that torch hands to a BLAS are added in double and rounded once.

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <complex>

#include "DenoiseDetail.h"

#define POCKETFFT_NO_MULTITHREADING
#include "third_party/pocketfft_hdronly.hpp"

namespace afix::core::denoise {

namespace {

const double pi = 3.14159265358979323846264338327950288;
constexpr std::size_t paddedLength = 2048; // Kaldi rounds the frame up to a power of two
constexpr std::size_t melInputs = paddedLength / 2;

using Spectrum = std::vector<std::complex<float>>;
using pocketfft::shape_t;
using pocketfft::stride_t;

// torch.hamming_window(frameLength, periodic=False).
const std::vector<float>& hamming() {
    static const std::vector<float> window = [] {
        std::vector<float> w(frameLength);
        for (std::size_t i = 0; i < frameLength; ++i)
            w[i] = static_cast<float>(0.54 - 0.46 * std::cos(2.0 * pi * static_cast<double>(i) /
                                                             static_cast<double>(frameLength - 1)));
        return w;
    }();
    return window;
}

// torchaudio.compliance.kaldi.get_mel_banks(60, 2048, 48000, low_freq=20, high_freq=0): triangles on the mel
// scale. Each row keeps only the bins where it is not zero.
struct MelBank {
    struct Row {
        std::size_t first = 0;
        std::vector<float> weights;
    };
    std::vector<Row> rows;
};

const MelBank& melBank() {
    static const MelBank bank = [] {
        const double nyquist = 0.5 * modelRate;
        const float low = static_cast<float>(1127.0 * std::log(1.0 + 20.0 / 700.0));
        const float delta = static_cast<float>((1127.0 * std::log(1.0 + nyquist / 700.0) -
                                                1127.0 * std::log(1.0 + 20.0 / 700.0)) /
                                               static_cast<double>(melBins + 1));
        const float binWidth = static_cast<float>(modelRate) / static_cast<float>(paddedLength);
        std::vector<float> mel(melInputs);
        for (std::size_t k = 0; k < melInputs; ++k)
            mel[k] = 1127.0f * std::log(1.0f + binWidth * static_cast<float>(k) / 700.0f);
        MelBank out;
        out.rows.resize(melBins);
        for (std::size_t b = 0; b < melBins; ++b) {
            const float index = static_cast<float>(b);
            const float left = low + index * delta;
            const float centre = low + (index + 1.0f) * delta;
            const float right = low + (index + 2.0f) * delta;
            std::vector<float> full(melInputs);
            std::size_t first = melInputs, last = 0;
            for (std::size_t k = 0; k < melInputs; ++k) {
                const float up = (mel[k] - left) / (centre - left);
                const float down = (right - mel[k]) / (right - centre);
                full[k] = std::max(0.0f, std::min(up, down));
                if (full[k] != 0.0f) {
                    first = std::min(first, k);
                    last = k + 1;
                }
            }
            if (first < last) {
                out.rows[b].first = first;
                out.rows[b].weights.assign(full.begin() + static_cast<std::ptrdiff_t>(first),
                                           full.begin() + static_cast<std::ptrdiff_t>(last));
            }
        }
        return out;
    }();
    return bank;
}

// torchaudio.functional.compute_deltas over time (win_length 5, replicate padding) for column `from` of the
// feature rows, written to column `to`.
void deltas(std::vector<float>& rows, std::size_t frames, std::size_t from, std::size_t to) {
    const long long count = static_cast<long long>(frames);
    auto at = [&](long long frame, std::size_t bin) {
        frame = std::min(std::max(frame, 0LL), count - 1);
        return rows[static_cast<std::size_t>(frame) * featureWidth + from + bin];
    };
    for (long long t = 0; t < count; ++t)
        for (std::size_t bin = 0; bin < melBins; ++bin) {
            float sum = -2.0f * at(t - 2, bin);
            sum += -1.0f * at(t - 1, bin);
            sum += 0.0f * at(t, bin);
            sum += at(t + 1, bin);
            sum += 2.0f * at(t + 2, bin);
            rows[static_cast<std::size_t>(t) * featureWidth + to + bin] = sum / 10.0f;
        }
}

} // namespace

std::vector<float> features(const float* x, std::size_t length, double dither, glitch::NumpyGenerator& random) {
    const std::size_t frames = frameCount(length);
    const auto& window = hamming();
    const float noise = static_cast<float>(dither);
    std::vector<float> framed(frames * paddedLength, 0.0f);
    for (std::size_t f = 0; f < frames; ++f) {
        float* row = framed.data() + f * paddedLength;
        const float* from = x + f * frameHop;
        if (dither != 0.0)
            for (std::size_t j = 0; j < frameLength; ++j)
                row[j] = from[j] + static_cast<float>(random.standardNormal()) * noise;
        else
            std::copy(from, from + frameLength, row);
        const float mean = pairwiseSum(row, frameLength) / static_cast<float>(frameLength); // remove_dc_offset
        for (std::size_t j = 0; j < frameLength; ++j)
            row[j] -= mean;
        for (std::size_t j = frameLength - 1; j > 0; --j) // pre-emphasis 0.97, the first sample against itself
            row[j] -= 0.97f * row[j - 1];
        row[0] -= 0.97f * row[0];
        for (std::size_t j = 0; j < frameLength; ++j)
            row[j] *= window[j];
    }
    Spectrum spectrum(frames * (melInputs + 1));
    pocketfft::r2c(shape_t{frames, paddedLength},
                   stride_t{static_cast<std::ptrdiff_t>(paddedLength * sizeof(float)), sizeof(float)},
                   stride_t{static_cast<std::ptrdiff_t>((melInputs + 1) * sizeof(std::complex<float>)),
                            sizeof(std::complex<float>)},
                   1, pocketfft::FORWARD, framed.data(), spectrum.data(), 1.0f);
    framed = std::vector<float>();

    const auto& bank = melBank();
    std::vector<float> rows(frames * featureWidth);
    std::vector<float> power(melInputs);
    for (std::size_t f = 0; f < frames; ++f) {
        const std::complex<float>* bins = spectrum.data() + f * (melInputs + 1);
        for (std::size_t k = 0; k < melInputs; ++k) {
            const float magnitude = std::abs(bins[k]);
            power[k] = magnitude * magnitude;
        }
        for (std::size_t b = 0; b < melBins; ++b) {
            const auto& row = bank.rows[b];
            double energy = 0.0;
            for (std::size_t k = 0; k < row.weights.size(); ++k)
                energy += static_cast<double>(power[row.first + k]) * static_cast<double>(row.weights[k]);
            rows[f * featureWidth + b] = std::log(std::max(static_cast<float>(energy), FLT_EPSILON));
        }
    }
    deltas(rows, frames, 0, melBins);
    deltas(rows, frames, melBins, 2 * melBins);
    return rows;
}

std::vector<float> applyMask(const float* x, std::size_t length, const std::vector<float>& mask) {
    const std::size_t frames = frameCount(length);
    const auto& window = hamming();
    const stride_t realStride{static_cast<std::ptrdiff_t>(frameLength * sizeof(float)), sizeof(float)};
    const stride_t complexStride{static_cast<std::ptrdiff_t>(maskBins * sizeof(std::complex<float>)),
                                 sizeof(std::complex<float>)};
    std::vector<float> framed(frames * frameLength);
    for (std::size_t f = 0; f < frames; ++f)
        for (std::size_t j = 0; j < frameLength; ++j)
            framed[f * frameLength + j] = x[f * frameHop + j] * window[j];
    Spectrum spectrum(frames * maskBins);
    pocketfft::r2c(shape_t{frames, frameLength}, realStride, complexStride, 1, pocketfft::FORWARD, framed.data(),
                   spectrum.data(), 1.0f);
    for (std::size_t i = 0; i < spectrum.size(); ++i)
        spectrum[i] = std::complex<float>(spectrum[i].real() * mask[i], spectrum[i].imag() * mask[i]);
    pocketfft::c2r(shape_t{frames, frameLength}, complexStride, realStride, 1, pocketfft::BACKWARD, spectrum.data(),
                   framed.data(), 1.0f / static_cast<float>(frameLength));

    // torch.istft: overlap-add of the windowed frames over the overlap-add of the squared window. Samples
    // after the last whole frame stay zero.
    const std::size_t covered = frameLength + frameHop * (frames - 1);
    std::vector<float> sum(covered, 0.0f), envelope(covered, 0.0f);
    for (std::size_t f = 0; f < frames; ++f)
        for (std::size_t j = 0; j < frameLength; ++j) {
            sum[f * frameHop + j] += framed[f * frameLength + j] * window[j];
            envelope[f * frameHop + j] += window[j] * window[j];
        }
    std::vector<float> out(length, 0.0f);
    for (std::size_t i = 0; i < covered; ++i)
        out[i] = sum[i] / envelope[i];
    return out;
}

} // namespace afix::core::denoise
