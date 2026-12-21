#include "VoiceProcessor.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <limits>
#include <new>
#include <utility>
#include <vector>

// This executable is single-threaded. Count allocation calls only inside
// process(), leaving the signal generator and reporting outside the probe.
namespace {
bool measuring = false;
unsigned allocations = 0;
}

void* operator new(std::size_t n) {
    if (measuring) ++allocations;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }

namespace {
using afix::VoiceProcessor;
using afix::VoiceSettings;
using Track = std::vector<float>;
using Audio = std::vector<Track>;
constexpr double tau = 6.28318530717958647692;

void check(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "Failure: %s\n", message);
        std::exit(1);
    }
}

double tone(double hz, double seconds) {
    return std::sin(tau * hz * seconds);
}

double amplitude(const Track& audio, int rate, double hz) {
    // Measure one full second, after the high-Q filters have settled.
    double sine = 0, cosine = 0;
    for (int i = rate; i < 2 * rate; ++i) {
        const auto phase = tau * hz * i / rate;
        sine += audio[i] * std::sin(phase);
        cosine += audio[i] * std::cos(phase);
    }
    return 2 * std::hypot(sine, cosine) / rate;
}

Audio run(Audio audio, int rate, const VoiceSettings& settings, bool fragmented = false) {
    VoiceProcessor processor;
    processor.prepare(rate);
    const int count = static_cast<int>(audio.front().size());
    const int channels = static_cast<int>(audio.size());
    constexpr int blocks[] = {1, 37, 128, 3, 529, 2049, 17, 64, 23};
    int block = 0, pos = 0;
    while (pos < count) {
        const int size = fragmented ? std::min(count - pos, blocks[block++ % 9]) : count;
        float* data[] = {audio[0].data() + pos, channels == 2 ? audio[1].data() + pos : nullptr};
        measuring = true;
        const auto meters = processor.process(data, channels, size, settings);
        measuring = false;
        check(std::isfinite(meters.inputPeak) && std::isfinite(meters.outputPeak)
              && std::isfinite(meters.reductionDb) && meters.reductionDb >= 0,
              "finite block meters");
        pos += size;
    }
    return audio;
}

void testHum(int rate, int hz) {
    Audio input(2, Track(rate * 2));
    for (int i = 0; i < rate * 2; ++i) {
        const auto t = double(i) / rate;
        input[0][i] = static_cast<float>(0.05 * tone(hz, t) + 0.021 * tone(hz * 2, t)
                      + 0.03 * tone(hz * 3, t) + 0.08 * tone(173, t));
    }
    VoiceSettings s;
    s.humHz = hz;
    s.harmonics = 2;
    const auto full = run(input, rate, s, true);
    check(amplitude(full[0], rate, hz) < 0.005, "mains rejection over 20 dB");
    check(amplitude(full[0], rate, 2 * hz) < 0.0021, "harmonic rejection over 20 dB");
    check(std::abs(amplitude(full[0], rate, 3 * hz) - 0.03) < 0.001, "unselected harmonic");
    check(std::abs(amplitude(full[0], rate, 173) - 0.08) < 0.001, "retain nearby voice tone");
    check(full[1] == input[1], "no channel crosstalk");
    s.humAmount = 0.5f;
    const auto half = run(input, rate, s);
    for (int i = 0; i < rate * 2; ++i)
        check(std::abs(half[0][i] - 0.5 * (full[0][i] + input[0][i])) < 1e-7, "hum depth");
    s.humAmount = 0;
    check(run(input, rate, s) == input, "zero hum depth is transparent");
}

// Recreate the vowel bed and event durations from tests/test_voice_repairs.py.
// A deterministic group of inharmonic sinusoids supplies the high-band noise.
enum class Event { clean, plosive, sibilance, shortS, whistle, kick, snare };
Track voiceScene(int rate, Event event) {
    Track audio(rate / 2);
    std::uint32_t random = 0x2198f400;
    const auto duration = event == Event::shortS ? 0.022 : 0.145;
    for (int i = 0; i < static_cast<int>(audio.size()); ++i) {
        const auto t = double(i) / rate;
        double value = 0.045 * tone(201, t) + 0.024 * tone(397, t) + 0.01 * tone(1190, t);
        const auto u = t - 0.2;
        if (u >= 0 && u < duration) {
            const auto window = 0.5 - 0.5 * std::cos(tau * u / duration);
            if (event == Event::plosive) {
                value += window * (0.24 * tone(58, u) + 0.16 * tone(32, u) + 0.12 * tone(87, u));
            } else if (event == Event::kick) {
                value += 0.58 * std::sin(tau * u * (115 - 220 * u)) * std::exp(-25 * u);
            } else if (event == Event::snare) {
                random = 1664525u * random + 1013904223u;
                const auto noise = double(random) / 2147483648.0 - 1.0;
                value += 0.35 * noise * std::exp(-26 * u);
            } else if (event == Event::whistle) {
                value += window * 0.18 * tone(5800, u);
            } else if (event != Event::clean) {
                const auto top = std::min(10100.0, rate * 0.46);
                for (int j = 0; j < 31; ++j) {
                    const auto hz = 4800 + (top - 4800) * std::fmod(j * 0.754877666, 1.0);
                    value += window * 0.032 * std::sin(tau * hz * u + j * j * 0.784);
                }
            }
        }
        audio[i] = static_cast<float>(value);
    }
    return audio;
}

void testVoice(int rate, Event event) {
    const auto clean = voiceScene(rate, Event::clean);
    const auto dirty = voiceScene(rate, event);
    VoiceSettings settings;
    settings.plosive = event == Event::plosive ? 1.0f : 0.0f;
    settings.sibilance = 1 - settings.plosive;
    const auto result = run({dirty}, rate, settings, true).front();
    double before = 0, after = 0;
    for (int i = 0; i < rate / 2; ++i) {
        if (i < rate / 5 || i > int(rate * 0.40))
            check(result[i] == dirty[i], "no early edits or long tails on a clean vowel");
        before += std::pow(dirty[i] - clean[i], 2);
        after += std::pow(result[i] - clean[i], 2);
    }
    const auto residual = std::sqrt(after / before);
    std::printf("%6d Hz  %-10s  error ratio %.4f\n", rate,
                event == Event::plosive ? "plosive" : "sibilance", residual);
    check(residual < 0.67, "dynamic band reduction");
    if (event == Event::sibilance)
        check(residual > 0.15, "retain frication");

    auto right = dirty;
    for (auto& sample : right) sample *= -0.25f;
    const auto paired = run({dirty, right}, rate, settings);
    for (int i = 0; i < rate / 2; ++i)
        check(paired[1][i] == paired[0][i] * -0.25f, "linked attenuation preserves stereo image");
    check(paired[0] == result, "mono and panned stereo agree");
}

void testRouting() {
    constexpr int rate = 48000;
    Audio input{voiceScene(rate, Event::plosive), voiceScene(rate, Event::sibilance)};
    input[0][0] = -0.0f;
    input[1][1] = 1.5f;
    auto output = run(input, rate, {});
    for (int ch = 0; ch < 2; ++ch)
        check(std::memcmp(input[ch].data(), output[ch].data(), sizeof(float) * input[ch].size()) == 0,
              "default bit-transparent output, including signed zero and overs");

    VoiceSettings settings;
    settings.humHz = 60;
    settings.harmonics = 8;
    settings.plosive = settings.sibilance = 1;
    const auto wet = run(input, rate, settings);
    check(wet != input, "active chain");
    check(wet == run(input, rate, settings, true), "invariance to arbitrary host block sizes");
    settings.mix = 0;
    check(run(input, rate, settings) == input, "dry mix");
    settings.mix = 0.4f;
    const auto mixed = run(input, rate, settings);
    settings.difference = true;
    const auto difference = run(input, rate, settings);
    for (int ch = 0; ch < 2; ++ch) {
        for (int i = 0; i < rate / 2; ++i) {
            check(std::abs(0.6 * input[ch][i] + 0.4 * wet[ch][i] - mixed[ch][i]) < 2e-7, "dry/wet blend");
            check(std::abs(input[ch][i] - mixed[ch][i] - difference[ch][i]) < 2e-7, "difference reconstruction");
        }
    }
    settings.bypass = true;
    check(run(input, rate, settings) == input, "bypass overrides difference");
    settings = {};
    settings.difference = true;
    check(run(input, rate, settings) == Audio(2, Track(rate / 2, 0)), "transparent chain difference");

}

void testFalsePositives() {
    VoiceSettings settings;
    settings.plosive = settings.sibilance = 1;
    for (const int rate : {16000, 22050, 24000, 44100, 48000, 96000}) {
        for (auto event : {Event::clean, Event::shortS, Event::whistle, Event::kick, Event::snare}) {
            const Audio reference{voiceScene(rate, event)};
            const auto result = run(reference, rate, settings);
            if (result != reference)
                std::fprintf(stderr, "Rate %d, event %d\n", rate, static_cast<int>(event));
            check(result == reference, "preserve speech, short consonants, whistles and percussion");
        }
    }
    for (const int hz : {22, 40, 50, 60, 88, 112}) {
        Audio reference(1, Track(24000));
        for (int i = 0; i < 24000; ++i)
            reference[0][i] = static_cast<float>(0.20 * tone(hz, double(i) / 48000));
        check(run(reference, 48000, settings) == reference, "sustained bass without manual hum controls");
    }
}

void testLifecycle() {
    VoiceProcessor p;
    VoiceSettings s;
    s.humHz = 50;
    s.plosive = s.sibilance = 1;
    auto sample = 1.0f;
    float* one[] = {&sample};
    p.prepare(48000);
    check(p.process(nullptr, 0, 0, s).inputPeak == 0, "empty block");
    check(p.process(one, 1, 0, s).inputPeak == 0, "zero frames");
    check(p.process(one, 3, 1, s).inputPeak == 0, "unsupported channel count");
    const auto meters = p.process(one, 1, 1, s);
    check(meters.inputPeak == 1 && meters.outputPeak == std::abs(sample), "linear meters");
    check(sample > 0.99f && sample < 1.0f, "impulse at sample zero, no added latency");
    p.reset();
    Track block(2048, 0);
    float* mono[] = {block.data()};
    p.process(mono, 1, 2048, s);
    check(block == Track(2048, 0), "reset clears filter and detector history");

    s.sibilance = std::numeric_limits<float>::infinity();
    s.mix = s.plosive = std::numeric_limits<float>::quiet_NaN();
    s.harmonics = std::numeric_limits<int>::max();
    block[0] = std::numeric_limits<float>::infinity();
    block[1] = std::numeric_limits<float>::quiet_NaN();
    block[2] = -std::numeric_limits<float>::infinity();
    block[3] = 0.5f;
    p.process(mono, 1, 2048, s);
    check(block[3] > 0.49f, "state recovers after non-finite host samples");
    for (auto v : block) check(std::isfinite(v), "finite sample guards");
    p.prepare(0);
    sample = 0.125f;
    p.process(one, 1, 1, s);
    check(sample == 0.125f, "invalid rate leaves host buffer alone");
    s = {};
    s.sibilance = 1;
    const Audio lowRate{voiceScene(8000, Event::sibilance)};
    check(run(lowRate, 8000, s) == lowRate, "de-essing is unavailable below 12 kHz");
}

void testHumSilence() {
    // An abrupt end to a tone leaves energy in the high-Q filters. Flush it
    // naturally, without a transport reset or a gate on the source.
    for (const int rate : {44100, 48000, 96000, 192000}) {
        const int hz = rate == 44100 ? 50 : 60;
        VoiceSettings s;
        s.humHz = hz;
        s.humAmount = 0.85f;
        s.plosive = 0.55f;
        s.sibilance = 0.45f;
        Audio input(1, Track(rate * 21));
        for (int i = 0; i < rate; ++i) {
            const auto t = double(i) / rate;
            input[0][i] = static_cast<float>(0.19 * tone(hz, t) + 0.05 * tone(2 * hz, t));
        }
        const auto result = run(std::move(input), rate, s, true);
        const auto& out = result.front();
        check(std::any_of(out.begin() + rate, out.begin() + 2 * rate,
                          [](float x) { return std::abs(x) > 0.01f; }), "retain the natural filter tail");
        check(std::all_of(out.end() - rate, out.end(), [](float x) { return x == 0.0f; }),
              "hum filters settle to digital silence after the tone stops");
    }
}

void testAutomation() {
    VoiceProcessor p;
    p.prepare(48000);
    VoiceSettings s;
    float sample = 0.25f;
    float* mono[] = {&sample};
    p.process(mono, 1, 1, s);
    s.difference = true;
    for (int step = 0; step < 2; ++step) {
        const float target = step == 0 ? 0.0f : 0.25f;
        s.bypass = step != 0;
        for (int i = 0; i < 480; ++i) {
            const auto previous = sample;
            sample = 0.25f;
            p.process(mono, 1, 1, s);
            check(std::abs(previous - sample) < 0.001f, "no discontinuity on monitor/bypass");
        }
        check(sample == target, "finish parameter ramp across short blocks");
    }
}

void testMeterAndChannelSwitch() {
    constexpr int rate = 48000;
    VoiceProcessor p;
    p.prepare(rate);
    VoiceSettings s;
    s.humHz = 50;
    s.harmonics = 1;
    Track toneAndSilence(2 * rate);
    for (int i = 0; i < 2 * rate; ++i)
        toneAndSilence[i] = static_cast<float>(0.25 * tone(50, double(i) / rate));
    float* mono[] = {toneAndSilence.data()};
    p.process(mono, 1, rate, s);
    mono[0] += rate;
    s.difference = true;
    const auto meters = p.process(mono, 1, rate, s);
    check(meters.inputPeak == 0.25f && meters.outputPeak > 0.24f, "accurate difference monitor peaks");
    check(meters.reductionDb > 20, "reduction meter excludes the monitor");
    std::fill(toneAndSilence.begin(), toneAndSilence.end(), 0.0f);
    float* stereo[] = {toneAndSilence.data(), toneAndSilence.data() + rate};
    p.process(stereo, 2, rate, s);
    check(toneAndSilence == Track(2 * rate, 0.0f), "layout change clears both channels");
}

void measurePerformance() {
    VoiceProcessor p;
    p.prepare(48000);
    VoiceSettings s;
    s.humHz = 60;
    s.harmonics = 8;
    s.sibilance = s.plosive = 1;
    const auto left = voiceScene(48000, Event::plosive);
    const auto right = voiceScene(48000, Event::sibilance);
    constexpr int length = 128, blocks = 3000;
    std::array<float, length> a{}, b{};
    float* stereo[] = {a.data(), b.data()};
    const auto start = std::chrono::steady_clock::now();
    double checksum = 0;
    for (int i = 0; i < blocks; ++i) {
        const auto k = (i % (24000 / length)) * length;
        std::copy_n(left.data() + k, length, a.data());
        std::copy_n(right.data() + k, length, b.data());
        checksum += p.process(stereo, 2, length, s).outputPeak;
    }
    check(checksum > 0, "non-empty timing run");
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("48 kHz stereo, 128 frames, all controls: %.1fx realtime (%.2f us/block)\n",
                blocks * length / 48000.0 / seconds, 1.0e6 * seconds / blocks);
}
} // namespace

int main() {
    for (const int rate : {16000, 44100, 48000, 96000, 192000}) {
        for (const int hz : {50, 60}) testHum(rate, hz);
        testVoice(rate, Event::plosive);
        testVoice(rate, Event::sibilance);
    }
    testRouting();
    testFalsePositives();
    testLifecycle();
    testMeterAndChannelSwitch();
    testHumSilence();
    testAutomation();
    check(allocations == 0, "no C++ allocation in process()");
    measurePerformance();
    std::puts("All voice DSP checks passed.");
    return 0;
}
