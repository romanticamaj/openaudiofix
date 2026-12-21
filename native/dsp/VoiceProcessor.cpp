#include "VoiceProcessor.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace afix {
namespace {
constexpr double pi = 3.14159265358979323846;

double control(float value, double fallback = 0.0) noexcept {
    return std::isfinite(value) ? std::clamp<double>(value, 0.0, 1.0) : fallback;
}

// Clamp inaudible filter memories so a long silence cannot leave denormals
// in the feedback paths, even when the calling host does not enable FTZ.
constexpr double silenceFloor = 1.0e-24;

double onePole(double input, double gain, double& state) noexcept {
    const auto v = gain * (input - state);
    const auto output = state + v;
    state = std::abs(output + v) < silenceFloor ? 0.0 : output + v;
    return output;
}
} // namespace

double VoiceProcessor::Biquad::apply(double input, const Coefficients& c) noexcept {
    const auto output = c.b0 * input + z1;
    z1 = c.b1 * input + z2 - c.a1 * output;
    z2 = c.b2 * input - c.a2 * output;
    // Clear the pair together. Rounding just one near a zero crossing can
    // continually inject energy into a high-Q notch during digital silence.
    if (std::abs(z1) < silenceFloor && std::abs(z2) < silenceFloor)
        z1 = z2 = 0.0;
    return output;
}

void VoiceProcessor::Ramp::set(double next, int samples) noexcept {
    if (samples <= 0) {
        value = target = next;
        remaining = 0;
    } else if (target != next) {
        target = next;
        remaining = samples;
        step = (target - value) / samples;
    }
}

double VoiceProcessor::Ramp::advance() noexcept {
    if (remaining > 0)
        value = --remaining == 0 ? target : value + step;
    return value;
}

void VoiceProcessor::prepare(double sampleRate) noexcept {
    reset();
    frameLength = 0;
    if (!(sampleRate >= 8000 && sampleRate <= 384000))
        return;

    frameLength = static_cast<int>(std::lround(sampleRate * 0.005));
    rampLength = frameLength * 2;
    allowHigh = sampleRate >= 12000;
    // Measure pitch correlation with a lag long enough to distinguish
    // adjacent treble frequencies, including near Nyquist at 12 kHz.
    stride = sampleRate < 14500 ? 2 : static_cast<int>(std::lround(sampleRate / 24000));

    // Fixed manual mains centres, 1.3 Hz bandwidth per stage. Keep both
    // cascades running to avoid retuning a high-Q filter during automation.
    const auto width = std::tan(pi * 1.3 / sampleRate);
    const auto b0 = 1.0 / (1.0 + width);
    for (int bank = 0; bank < 2; ++bank) {
        for (int h = 0; h < 8; ++h) {
            const auto frequency = (bank == 0 ? 50 : 60) * (h + 1);
            const auto b1 = -2.0 * b0 * std::cos(2.0 * pi * frequency / sampleRate);
            notch[bank][h] = {b0, b1, b0, b1, (1.0 - width) * b0};
        }
    }

    // The steep fourth-order filters are confined to the detector. The
    // audible path uses complementary one-poles so reducing one band does
    // not subtract a phase-inverted copy near a crossover.
    const auto butterworth = [sampleRate](Coefficients* coefficients, double hz, bool hp) {
        const auto angle = 2.0 * pi * hz / sampleRate;
        const auto cosine = std::cos(angle);
        const auto sign = hp ? -1.0 : 1.0;
        for (int i = 0; i < 2; ++i) {
            const auto alpha = std::sin(angle) * std::cos((2 * i + 1) * pi / 8.0);
            const auto gain = 1.0 / (1.0 + alpha);
            const auto b = (1.0 - sign * cosine) * gain * 0.5;
            coefficients[i] = {b, 2.0 * sign * b, b, -2.0 * cosine * gain, (1.0 - alpha) * gain};
        }
    };
    butterworth(low, 112.0, false);
    butterworth(rest, 112.0, true);
    if (allowHigh) {
        butterworth(high, 4100.0, true);
        butterworth(upper, std::min(0.475 * sampleRate, 11500.0), false);
    }
    const auto pole = [sampleRate](double hz) {
        const auto g = std::tan(pi * hz / sampleRate);
        return g / (1.0 + g);
    };
    lowPole = pole(145);
    highPole = allowHigh ? pole(3200) : 0.0;
}

void VoiceProcessor::reset() noexcept {
    state[0] = {};
    state[1] = {};
    detector = {};
    lowActivity = {};
    highActivity = {};
    lastChannels = 0;
    fresh = true;
}

void VoiceProcessor::updateDetector() noexcept {
    auto& d = detector;
    // Estimate band dominance in 5 ms frames. A matched high-pass measures
    // non-bass energy with the same delay as the low-pass.
    // Use the same decision and envelope for both channels to preserve pan.
    const auto samples = d.frames * lastChannels;
    const bool lowBurst = d.lowPower > samples * 0.002 * 0.002
                          && d.lowPower > 1.4 * d.otherPower;
    if (lowBurst) {
        if (d.lowFrames < 2)
            d.onset = std::max(d.onset, d.lowPower);
        // A slowly oscillating pure bass tone can also rise between
        // frames. Require some non-bass energy alongside the burst.
        else if (d.lowPower > 1.5 * d.onset && d.otherPower > 0.01 * d.lowPower)
            d.rising = true;
        d.lowFrames = std::min(56, d.lowFrames + 1);
        d.lowGaps = 0;
    } else if (++d.lowGaps >= 3) {
        d.lowFrames = d.lowGaps = 0;
        d.rising = false;
        d.onset = 0;
    }
    // A drum attack followed by a decay should not open the low shelf.
    const bool cutLow = d.rising && d.lowFrames <= 55;
    lowActivity.set(cutLow ? 1.0 : 0.0, frameLength * (cutLow ? 1 : 3));

    // A pitched sine obeys x[n]+x[n-2] = 2*cos(w)*x[n-1]. Reject close
    // fits and the special case cos(w)=0 to avoid de-essing a whistle.
    const bool noisy = d.prediction > 0.005 * d.reference
                       && d.correlation * d.correlation < 0.98 * d.prediction * d.reference;
    // Two frames smooth frication, while comparison with the first two
    // frames rejects high-band percussion with a fast decay.
    const auto hiss = d.highPower + d.previousHiss;
    const auto total = d.inputPower + d.previousPower;
    const bool highBurst = noisy && d.highPower > samples * 0.001 * 0.001
                           && hiss > 0.65 * (total - hiss);
    if (highBurst) {
        if (d.highFrames < 2)
            d.highOnset = std::max(d.highOnset, hiss);
        d.highFrames = std::min(76, d.highFrames + 1);
        if (d.highFrames >= 5 && hiss >= 0.7 * d.highOnset)
            d.highSustained = true;
        d.highGaps = 0;
    } else if (++d.highGaps >= 2) {
        d.highFrames = d.highGaps = 0;
        d.highOnset = 0;
        d.highSustained = false;
    }
    const bool cutHigh = d.highSustained && d.highFrames <= 75;
    highActivity.set(cutHigh ? 1.0 : 0.0, frameLength * (cutHigh ? 1 : 3));

    d.previousHiss = d.highPower;
    d.previousPower = d.inputPower;
    d.inputPower = d.lowPower = d.otherPower = d.highPower = 0;
    d.correlation = d.prediction = d.reference = 0;
    d.frames = 0;
}

VoiceMeters VoiceProcessor::process(float* const* audio, int channels, int count,
                                    const VoiceSettings& settings) noexcept {
    VoiceMeters meters;
    if (!audio || channels < 1 || channels > 2 || count <= 0 || frameLength == 0)
        return meters;
    if (!audio[0] || (channels == 2 && !audio[1]))
        return meters;
    if (lastChannels != channels)
        reset();
    lastChannels = channels;
    const int ramp = fresh ? 0 : rampLength;
    const bool mains = settings.humHz == 50 || settings.humHz == 60;
    humDepth.set(mains ? control(settings.humAmount) : 0.0, ramp);
    const auto tuneRamp = humDepth.value == 0.0 ? 0 : ramp;
    if (mains)
        select60.set(settings.humHz == 60 ? 1.0 : 0.0, tuneRamp);
    orders.set(std::clamp(settings.harmonics, 1, 8), tuneRamp);
    plosive.set(control(settings.plosive), ramp);
    sibilance.set(allowHigh ? control(settings.sibilance) : 0.0, ramp);
    mix.set(control(settings.mix, 1.0), ramp);
    difference.set(settings.difference ? 1.0 : 0.0, ramp);
    bypass.set(settings.bypass ? 1.0 : 0.0, ramp);
    fresh = false;

    auto& d = detector;
    double inputEnergy = 0, resultEnergy = 0;
    for (int i = 0; i < count; ++i) {
        const auto amount = humDepth.advance();
        const auto bankMix = select60.advance();
        const auto number = orders.advance();
        const auto stage = static_cast<int>(number) - 1;
        const auto fraction = number - (stage + 1);
        const auto lowCut = 0.86 * plosive.advance() * lowActivity.advance();
        const auto highCut = 0.72 * sibilance.advance() * highActivity.advance();
        const auto wet = mix.advance();
        const auto monitor = difference.advance();
        const auto on = 1.0 - bypass.advance();

        for (int ch = 0; ch < channels; ++ch) {
            auto& s = state[ch];
            auto& sample = audio[ch][i];
            const auto in = std::isfinite(sample) ? sample : 0.0f;
            const double dry = in;
            double banks[2]{};
            for (int bank = 0; bank < 2; ++bank) {
                double x = dry;
                for (int k = 0; k < 8; ++k) {
                    x = s.hum[bank][k].apply(x, notch[bank][k]);
                    if (k == stage)
                        banks[bank] = x;
                    if (k == stage + 1)
                        banks[bank] += fraction * (x - banks[bank]);
                }
            }
            const auto hum = banks[0] + bankMix * (banks[1] - banks[0]);
            const auto clean = dry + amount * (hum - dry);
            double bass = clean, restBand = clean, hiss = 0;
            for (int k = 0; k < 2; ++k) {
                bass = s.lowBand[k].apply(bass, low[k]);
                restBand = s.lowRest[k].apply(restBand, rest[k]);
            }
            if (allowHigh) {
                hiss = clean;
                for (int k = 0; k < 2; ++k) {
                    hiss = s.highBand[k].apply(hiss, high[k]);
                    hiss = s.upperBand[k].apply(hiss, upper[k]);
                }
                if (d.phase == 0) {
                    const auto sum = hiss + s.olderHigh;
                    d.prediction += sum * sum;
                    d.correlation += sum * s.previousHigh;
                    d.reference += s.previousHigh * s.previousHigh;
                    s.olderHigh = s.previousHigh;
                    s.previousHigh = hiss;
                }
            }
            d.inputPower += clean * clean;
            d.lowPower += bass * bass;
            d.otherPower += restBand * restBand;
            d.highPower += hiss * hiss;

            const auto lowPart = onePole(clean, lowPole, s.lowState);
            const auto highPart = clean - onePole(clean, highPole, s.highState);
            const auto processed = clean - lowCut * lowPart - highCut * highPart;
            const auto delta = wet * (processed - dry);
            const auto result = dry + on * delta;
            const auto mixed = dry + delta;
            const auto removed = -delta;
            const auto output = result + on * monitor * (removed - mixed);
            // Preserve signed zero on a transparent path. Guard the float
            // conversion against an out-of-range host signal.
            sample = output == dry ? in : (std::abs(output) <= std::numeric_limits<float>::max()
                                               ? static_cast<float>(output) : 0.0f);
            meters.inputPeak = std::max(meters.inputPeak, std::abs(in));
            meters.outputPeak = std::max(meters.outputPeak, std::abs(sample));
            inputEnergy += dry * dry;
            resultEnergy += result * result;
        }
        if (++d.phase >= stride)
            d.phase = 0;
        if (++d.frames == frameLength)
            updateDetector();
    }
    if (inputEnergy > resultEnergy)
        meters.reductionDb = static_cast<float>(10 * std::log10(
            inputEnergy / std::max(resultEnergy, inputEnergy * 1.0e-9)));
    return meters;
}

} // namespace afix
