#pragma once

namespace afix {

// Normalised controls. humHz accepts 0 (off), 50 or 60. Harmonics includes
// the fundamental, so a setting of 1 only attenuates the mains frequency.
struct VoiceSettings {
    int humHz = 0;
    int harmonics = 4;
    float humAmount = 1.0f;
    float plosive = 0;
    float sibilance = 0;
    float mix = 1;
    bool difference = false;
    bool bypass = false;
};

// Linear block peaks. Positive RMS level reduction in dB excludes the
// monitor switch, so auditioning the difference cannot inflate the meter.
struct VoiceMeters {
    float inputPeak = 0, outputPeak = 0, reductionDb = 0;
};

// Single audio-thread owner. In-place mono or stereo, no allocation,
// no lookahead and no dependence on the host's choice of block size.
class VoiceProcessor {
public:
    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    VoiceMeters process(float* const* audio, int channels, int count,
                        const VoiceSettings& settings) noexcept;

private:
    struct Coefficients {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    };

    struct Biquad {
        double z1 = 0, z2 = 0;
        double apply(double input, const Coefficients& coeff) noexcept;
    };

    struct Channel {
        Biquad hum[2][8], lowBand[2], lowRest[2], highBand[2], upperBand[2];
        double lowState = 0, highState = 0;
        double previousHigh = 0, olderHigh = 0;
    };

    struct Ramp {
        double value = 0, target = 0, step = 0;
        int remaining = 0;
        void set(double next, int samples) noexcept;
        double advance() noexcept;
    };

    struct Detector {
        double inputPower = 0, lowPower = 0, otherPower = 0, highPower = 0;
        double correlation = 0, prediction = 0, reference = 0;
        double onset = 0, highOnset = 0, previousPower = 0, previousHiss = 0;
        int frames = 0, lowFrames = 0, highFrames = 0;
        int lowGaps = 0, highGaps = 0, phase = 0;
        bool rising = false, highSustained = false;
    };

    Coefficients notch[2][8], low[2], rest[2], high[2], upper[2];
    Channel state[2];
    Detector detector;
    Ramp humDepth, select60, orders, plosive, sibilance, mix, difference, bypass;
    Ramp lowActivity, highActivity;
    double lowPole = 0, highPole = 0;
    int frameLength = 0, rampLength = 0, stride = 1, lastChannels = 0;
    bool allowHigh = false, fresh = true;

    void updateDetector() noexcept;
};

} // namespace afix
