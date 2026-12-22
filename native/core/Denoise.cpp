// Port of openaudiofix/modules/denoise.py (Background repair) and of the ClearVoice code it calls:
// clearvoice/dataloader/dataloader.py (audioread) and clearvoice/utils/decode.py
// (decode_one_audio_mossformer2_se_48k). DenoiseDetail.h lists the other pieces.
//
// The reference adds fresh random dither to the network's input on every run, so two reference runs differ.
// This port draws the dither from a seeded generator instead: it is repeatable, and equal to the reference
// only in the statistical sense that tests/parity/test_denoise_parity.py checks. With dither 0 on both
// sides the two engines agree to the accuracy of the network arithmetic.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <new>
#include <numeric>

#include "Core.h"
#include "DenoiseDetail.h"

namespace afix::core {

namespace {

using denoise::modelRate;

// Constants of denoise.py.
const double inputPeak = 0.98;           // INPUT_PEAK
const double chunkSeconds = 300.0;       // CHUNK_S
const double minChunkSeconds = 15.0;     // MIN_CHUNK_S
const double marginSeconds = 2.0;        // MARGIN_S
const double fadeSeconds = 0.25;         // FADE_S
const double silentPeak = 1.0 / 32768.0; // SILENT_PEAK
// Constants of ClearVoice.
const double wavScale16 = 32768.0, wavScale32 = 2147483648.0; // MAX_WAV_VALUE_16B and _32B
const std::size_t oneTimeDecode = 20 * modelRate;             // one_time_decode_length
const std::size_t decodeWindow = 4 * modelRate;               // decode_window
// align.py
const long long maxLag = 4096;

using Step = std::function<void(double)>;

double peak(const double* x, std::size_t length) {
    double top = 0.0;
    for (std::size_t i = 0; i < length; ++i)
        top = std::max(top, std::abs(x[i]));
    return top;
}

// decode_one_audio_mossformer2_se_48k for one channel at 16-bit scale. Up to 20 s go through the network in
// one pass. Longer input runs in 4 s windows 3 s apart, and half a second at each window edge is dropped.
Vec decode(denoise::Network& network, const std::vector<float>& x, double dither, glitch::NumpyGenerator& random,
           const Step& step) {
    if (x.size() < denoise::frameLength)
        throw std::runtime_error("denoise: the audio is shorter than one frame of the model (40 ms)");
    auto pass = [&](const float* from, std::size_t length) {
        const std::vector<float> mask = network.run(denoise::features(from, length, dither, random));
        return denoise::applyMask(from, length, mask);
    };
    Vec out(x.size());
    if (x.size() <= oneTimeDecode) {
        const std::vector<float> y = pass(x.data(), x.size());
        for (std::size_t i = 0; i < y.size(); ++i)
            out[i] = static_cast<double>(y[i] / static_cast<float>(wavScale16));
        step(1.0);
        return out;
    }
    const std::size_t window = decodeWindow, stride = window / 4 * 3, giveUp = (window - stride) / 2;
    // The input is longer than a window and a stride here. ClearVoice then pads it with zeros like this
    // whenever the windows do not end exactly at the end.
    std::vector<float> padded = x;
    if ((padded.size() - window) % stride != 0)
        padded.resize(2 * padded.size() - (padded.size() - window) / stride * stride, 0.0f);
    const std::size_t total = padded.size(), windows = (total - window) / stride + 1;
    std::vector<float> joined(total, 0.0f);
    for (std::size_t at = 0, done = 0; at + window <= total; at += stride) {
        const std::vector<float> y = pass(padded.data() + at, window);
        const std::size_t first = at == 0 ? 0 : giveUp;
        std::copy(y.begin() + static_cast<std::ptrdiff_t>(first), y.end() - static_cast<std::ptrdiff_t>(giveUp),
                  joined.begin() + static_cast<std::ptrdiff_t>(at + first));
        step(static_cast<double>(++done) / static_cast<double>(windows));
    }
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = static_cast<double>(joined[i]) / wavScale16;
    return out;
}

// MossFormerBackend.__call__: the 48 kHz signal as ClearVoice hears it, and its answer.
// The module writes a 32-bit PCM file under full scale (write_model_input). ClearVoice reads the integers
// back and divides them by 2^31, or by 2^15 when no sample is above 32768: it takes such a file for a 16-bit
// one. That reading is kept, wrong as it is for a signal whose positive side is that quiet.
Vec enhance(denoise::Network& network, const std::vector<float>& x48, double dither, glitch::NumpyGenerator& random,
            const Step& step) {
    double top = 0.0;
    for (float v : x48)
        top = std::max(top, std::abs(static_cast<double>(v)));
    const double gain = top > inputPeak ? inputPeak / top : 1.0;
    std::vector<std::int32_t> pcm(x48.size());
    std::int32_t highest = std::numeric_limits<std::int32_t>::min();
    for (std::size_t i = 0; i < x48.size(); ++i) {
        // libsndfile with clipping on, as soundfile opens it: round to nearest, halves to even.
        const double scaled = static_cast<double>(x48[i]) * gain * wavScale32;
        if (scaled >= 2147483647.0)
            pcm[i] = std::numeric_limits<std::int32_t>::max();
        else if (scaled <= -wavScale32)
            pcm[i] = std::numeric_limits<std::int32_t>::min();
        else
            pcm[i] = static_cast<std::int32_t>(std::nearbyint(scaled));
        highest = std::max(highest, pcm[i]);
    }
    const double scale = static_cast<double>(highest) > wavScale16 ? wavScale32 : wavScale16;
    std::vector<float> heard(x48.size());
    for (std::size_t i = 0; i < heard.size(); ++i)
        heard[i] = static_cast<float>(static_cast<double>(pcm[i]) / scale) * static_cast<float>(wavScale16);
    pcm = std::vector<std::int32_t>();
    Vec y = decode(network, heard, dither, random, step);
    for (auto& v : y)
        v /= gain;
    return y;
}

// align_to of align.py, the lag only: where the cross-correlation of the two signals peaks within
// +-4096 samples, or 0 when that peak does not stand out. A positive lag means y is late.
long long alignLag(const Vec& ref, const Vec& y) {
    const std::size_t n = std::min(ref.size(), y.size());
    std::size_t length = 1;
    while (length < 2 * n)
        length *= 2;
    const CVec a = rfft(ref.data(), n, length);
    CVec b = rfft(y.data(), n, length);
    for (std::size_t i = 0; i < b.size(); ++i)
        b[i] = std::conj(a[i]) * b[i];
    const Vec c = irfft(b, length);
    const long long size = static_cast<long long>(length);
    Vec candidates(c.begin(), c.begin() + static_cast<std::ptrdiff_t>(std::min(size, maxLag + 1)));
    candidates.insert(candidates.end(), c.end() - static_cast<std::ptrdiff_t>(std::min(size, maxLag)), c.end());
    std::size_t best = 0;
    for (std::size_t i = 1; i < candidates.size(); ++i)
        if (candidates[i] > candidates[best])
            best = i;
    Vec magnitudes(candidates.size());
    for (std::size_t i = 0; i < candidates.size(); ++i)
        magnitudes[i] = std::abs(candidates[i]);
    if (candidates[best] < 3.0 * median(std::move(magnitudes)))
        return 0;
    const long long index = static_cast<long long>(best);
    return index <= maxLag ? index : index - (2 * maxLag + 1);
}

// _excerpt_lag: the model's delay, measured on the loudest ten seconds of a part.
long long excerptLag(const double* ref, const Vec& y, std::size_t length, int sr) {
    const std::size_t n = std::min(length, y.size());
    const std::size_t width = static_cast<std::size_t>(10.0 * sr);
    std::size_t start = 0;
    if (n > width) {
        const std::size_t hop = static_cast<std::size_t>(std::max(1, sr / 10));
        const std::size_t frames = n / hop;
        Vec squares(hop), cumulative(frames + 1, 0.0);
        for (std::size_t f = 0; f < frames; ++f) {
            for (std::size_t j = 0; j < hop; ++j)
                squares[j] = ref[f * hop + j] * ref[f * hop + j];
            cumulative[f + 1] = cumulative[f] + pairwiseSum(squares.data(), hop);
        }
        const std::size_t k = std::max<std::size_t>(1, width / hop);
        std::size_t best = 0;
        double most = -std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i + k <= frames; ++i) {
            const double energy = cumulative[i + k] - cumulative[i];
            if (energy > most) {
                most = energy;
                best = i;
            }
        }
        start = std::min(best * hop, n - width);
    }
    // Both excerpts go through float32, like the reference.
    auto excerpt = [&](const double* from, std::size_t size) {
        const std::size_t first = std::min(start, size), last = std::min(start + width, size);
        Vec out(last - first);
        for (std::size_t i = first; i < last; ++i)
            out[i - first] = static_cast<double>(static_cast<float>(from[i]));
        return out;
    };
    return alignLag(excerpt(ref, length), excerpt(y.data(), y.size()));
}

std::vector<float> toFloat(const Vec& x, double gain = 1.0) {
    std::vector<float> out(x.size());
    for (std::size_t i = 0; i < x.size(); ++i)
        out[i] = static_cast<float>(x[i] * gain);
    return out;
}

// DenoiseModule._part: one part through the model at 48 kHz and back, the same length as it came.
// A part that is nearly silent is returned as it is, and `ran` is false.
Vec part(denoise::Network& network, const double* segment, std::size_t length, int sr, double gain, double dither,
         glitch::NumpyGenerator& random, bool& ran, const Step& step) {
    ran = false;
    if (length == 0 || peak(segment, length) * gain < silentPeak)
        return Vec(segment, segment + length);
    const int common = std::gcd(sr, modelRate);
    const int up = modelRate / common, down = sr / common;
    std::vector<float> x(length);
    for (std::size_t i = 0; i < length; ++i)
        x[i] = static_cast<float>(segment[i] * gain);
    x = resamplePoly(x.data(), x.size(), up, down);
    Vec y = enhance(network, x, dither, random, step);
    x = toFloat(y);
    x = resamplePoly(x.data(), x.size(), down, up);
    y.assign(length, 0.0);
    for (std::size_t i = 0; i < std::min(length, x.size()); ++i)
        y[i] = static_cast<double>(x[i]) / gain;
    ran = true;
    return y;
}

} // namespace

Result repairDenoise(const Audio& audio, int sr, const DenoiseRuntime& runtime, const Progress& progress) {
    if (sr <= 0)
        throw std::invalid_argument("denoise needs a positive sample rate");
    report(progress, 0.0);
    denoise::Network network(runtime); // the session lives as long as this repair
    glitch::NumpyGenerator random({runtime.seed});

    const long long n = audio.empty() ? 0 : static_cast<long long>(audio[0].size());
    const long long margin = static_cast<long long>(marginSeconds * sr), fade = static_cast<long long>(fadeSeconds * sr);
    double chunk = runtime.chunkSeconds > 0.0 ? runtime.chunkSeconds : chunkSeconds;
    const double total = static_cast<double>(n) * static_cast<double>(audio.size());
    double finished = 0.0;
    Result out;
    out.audio.assign(audio.size(), Vec(static_cast<std::size_t>(n)));
    for (std::size_t channel = 0; channel < audio.size(); ++channel) {
        const Vec& x = audio[channel];
        const double top = peak(x.data(), x.size());
        const double gain = top > inputPeak ? inputPeak / top : 1.0; // once per channel: the model hears levels
        long long lag = 0;
        bool locked = false, hasTail = false;
        Vec tail; // the previous part's output just past its end, for the crossfade
        long long pos = 0;
        while (pos < n) {
            const long long size = static_cast<long long>(chunk * sr);
            const long long end = std::min(n, pos + size);
            const long long lo = std::max(0LL, pos - margin), hi = std::min(n, end + margin);
            const Step step = [&](double fraction) {
                report(progress, (finished + fraction * static_cast<double>(end - pos)) / total);
            };
            Vec y;
            bool ran = false;
            try {
                y = part(network, x.data() + lo, static_cast<std::size_t>(hi - lo), sr, gain, runtime.dither, random,
                         ran, step);
            } catch (const std::bad_alloc&) {
                ran = false;
                y.clear();
            } catch (const denoise::OutOfMemory&) {
                ran = false;
                y.clear();
            }
            if (y.empty() && hi > lo) {
                // Out of memory: halve the part and try this position again.
                if (chunk / 2.0 < minChunkSeconds)
                    throw std::runtime_error("Background repair ran out of memory even in short parts.");
                chunk /= 2.0;
                continue;
            }
            if (!locked && ran) {
                lag = excerptLag(x.data() + lo, y, static_cast<std::size_t>(hi - lo), sr);
                locked = lag != 0;
            }
            if (lag > 0) {
                const long long shift = std::min(lag, static_cast<long long>(y.size()));
                y.erase(y.begin(), y.begin() + static_cast<std::ptrdiff_t>(shift));
                y.insert(y.end(), static_cast<std::size_t>(lag), 0.0);
            } else if (lag < 0) {
                // numpy: zeros(-lag) followed by y[:lag].
                y.resize(static_cast<std::size_t>(std::max(0LL, static_cast<long long>(y.size()) + lag)));
                y.insert(y.begin(), static_cast<std::size_t>(-lag), 0.0);
            }
            const long long length = static_cast<long long>(y.size());
            const long long coreStart = std::min(pos - lo, length), coreEnd = std::min(end - lo, length);
            Vec& target = out.audio[channel];
            std::copy(y.begin() + static_cast<std::ptrdiff_t>(coreStart), y.begin() + static_cast<std::ptrdiff_t>(coreEnd),
                      target.begin() + static_cast<std::ptrdiff_t>(pos));
            if (hasTail) {
                // Equal-gain crossfade: both sides are the same signal, so they are correlated.
                const long long k = std::min({fade, static_cast<long long>(tail.size()), coreEnd - coreStart});
                for (long long i = 0; i < k; ++i) {
                    const double ramp = (static_cast<double>(i) + 0.5) / static_cast<double>(k);
                    const std::size_t at = static_cast<std::size_t>(pos + i);
                    target[at] = tail[static_cast<std::size_t>(i)] * (1.0 - ramp) + target[at] * ramp;
                }
            }
            const long long tailEnd = std::min(end - lo + fade, length);
            tail.assign(y.begin() + static_cast<std::ptrdiff_t>(coreEnd),
                        y.begin() + static_cast<std::ptrdiff_t>(std::max(coreEnd, tailEnd)));
            hasTail = true;
            finished += static_cast<double>(end - pos);
            pos = end;
            report(progress, finished / total);
        }
    }
    out.fixes.push_back(Fix{0, n, -1, "denoise"});
    report(progress, 1.0);
    return out;
}

} // namespace afix::core
