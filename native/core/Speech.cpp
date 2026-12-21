// Port of openaudiofix/speech.py (one track) and openaudiofix/modules/speech.py: keep only the speech.
// A level gate finds islands of sound, the VAD and the island rules decide which of them are speech,
// and everything else fades to silence. Function names follow the Python ones they mirror.

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

#include "Speech.h"

namespace afix::core {

namespace {

const double pi = 3.14159265358979323846264338327950288;
const int vadRate = 16000;
const double vadHopSeconds = 512.0 / 16000.0; // one VAD frame
const double frameSeconds = 0.01;             // analysis frame of the level gate

using Span = std::pair<long long, long long>; // frames or samples, half-open

struct Settings {
    double openDb = 18.0, closeDb = 10.0, highPassHz = 100.0, smooth = 0.03;
    bool calibrate = true;
    double threshold = 0.5, sure = 0.85, minOn = 0.10, islandMin = 0.20, voicedMin = 0.30;
    double thudCrestDb = 20.0, thudCentroid = 300.0, thudVoiced = 0.10;
    double clickLength = 0.08, clickCentroid = 2500.0, activeDb = 20.0;
    bool music = true;
    double musicLength = 5.0, musicVad = 0.10, musicActive = 0.80;
    double minGap = 0.3, padBefore = 0.05, padAfter = 0.10, fade = 0.020;
};

// settings_from_params and Settings.for_sensitivity.
Settings settingsFrom(const SpeechParams& params) {
    Settings s;
    if (params.sensitivity == "high")
        s.openDb = 14.0, s.closeDb = 6.0;
    else if (params.sensitivity == "mid")
        s.openDb = 18.0, s.closeDb = 10.0;
    else if (params.sensitivity == "low")
        s.openDb = 22.0, s.closeDb = 14.0;
    else
        throw std::invalid_argument("speech setting sensitivity must be one of low, mid, high");
    auto whole = [](int value, int most, const char* name) {
        if (value < 0 || value > most)
            throw std::invalid_argument(std::string("speech setting ") + name + " must be a whole number from 0 to "
                                        + std::to_string(most));
        return value / 1000.0;
    };
    s.padBefore = whole(params.padBeforeMs, 1000, "pad_before_ms");
    s.padAfter = whole(params.padAfterMs, 1000, "pad_after_ms");
    s.minGap = whole(params.minGapMs, 2000, "min_gap_ms");
    return s;
}

// Per-10 ms features of the track. Frame i covers samples [i * hop, (i + 1) * hop).
// The Python arrays centroid, f0, per and vad are float32, and so are these.
struct Frames {
    int sr = 0;
    long long hop = 1, samples = 0;
    Vec level;
    std::vector<float> centroid, f0, periodicity, vad;

    long long count() const { return static_cast<long long>(level.size()); }
    double seconds(long long i) const { return static_cast<double>(i * hop) / static_cast<double>(sr); }
};

// numpy.mean over the channels of every sample.
Vec mono(const Audio& audio) {
    const std::size_t channels = audio.size(), n = audio.empty() ? 0 : audio[0].size();
    Vec out(n), row(channels);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t c = 0; c < channels; ++c)
            row[c] = audio[c][i];
        out[i] = pairwiseSum(row.data(), channels) / static_cast<double>(channels);
    }
    return out;
}

long long frameHop(int sr) { return std::max(pyround(sr * frameSeconds), 1LL); }

Vec frameLevel(const Vec& x, int sr, double highPassHz) {
    const long long hop = frameHop(sr);
    const Vec filtered = highPassHz != 0.0 && highPassHz < sr / 2.0
                             ? sosfilt(butter(4, Band::highpass, highPassHz, 0.0, sr), x)
                             : x;
    const long long n = static_cast<long long>(filtered.size()) / hop;
    Vec level(static_cast<std::size_t>(n)), squares(static_cast<std::size_t>(hop));
    for (long long i = 0; i < n; ++i) {
        const double* frame = filtered.data() + i * hop;
        for (long long j = 0; j < hop; ++j)
            squares[static_cast<std::size_t>(j)] = frame[j] * frame[j];
        const double mean = pairwiseSum(squares.data(), squares.size()) / static_cast<double>(hop);
        level[static_cast<std::size_t>(i)] = 20.0 * std::log10(std::sqrt(mean) + 1e-12);
    }
    return level;
}

std::vector<float> frameCentroid(const Vec& x, int sr, long long n) {
    const long long hop = frameHop(sr), win = 2 * hop;
    std::vector<float> out(static_cast<std::size_t>(n), 0.0f);
    const long long length = static_cast<long long>(x.size());
    const long long frames = length < win ? 0 : std::min((length - win) / hop + 1, n);
    if (frames <= 0)
        return out;
    const Vec w = hanning(static_cast<std::size_t>(win));
    // numpy.fft.rfftfreq(win, 1 / sr)
    const double step = 1.0 / (static_cast<double>(win) * (1.0 / sr));
    const std::size_t bins = static_cast<std::size_t>(win / 2 + 1);
    Vec windowed(static_cast<std::size_t>(win)), power(bins), weighted(bins);
    for (long long i = 0; i < frames; ++i) {
        const double* frame = x.data() + i * hop;
        for (long long j = 0; j < win; ++j)
            windowed[static_cast<std::size_t>(j)] = frame[j] * w[static_cast<std::size_t>(j)];
        const CVec spectrum = rfft(windowed);
        for (std::size_t k = 0; k < bins; ++k) {
            const double magnitude = std::hypot(spectrum[k].real(), spectrum[k].imag());
            power[k] = magnitude * magnitude + 1e-20;
            weighted[k] = power[k] * (static_cast<double>(k) * step);
        }
        out[static_cast<std::size_t>(i)] =
            static_cast<float>(pairwiseSum(weighted.data(), bins) / pairwiseSum(power.data(), bins));
    }
    return out;
}

// (f0, periodicity) per frame from the 16 kHz signal: normalised autocorrelation peak, 60 to 1000 Hz.
void framePeriodicity(const Vec& x16, long long n, std::vector<float>& f0, std::vector<float>& periodicity) {
    const long long window = 640, hop = 160, lagMin = 16, lagMax = 267;
    f0.assign(static_cast<std::size_t>(n), 0.0f);
    periodicity.assign(static_cast<std::size_t>(n), 0.0f);
    const long long length = static_cast<long long>(x16.size());
    const long long frames = length < window ? 0 : std::min((length - window) / hop + 1, n);
    Vec segment(static_cast<std::size_t>(window));
    for (long long i = 0; i < frames; ++i) {
        const double* frame = x16.data() + i * hop;
        const double mean = pairwiseSum(frame, static_cast<std::size_t>(window)) / static_cast<double>(window);
        for (long long j = 0; j < window; ++j)
            segment[static_cast<std::size_t>(j)] = frame[j] - mean;
        CVec spectrum = rfft(segment, static_cast<std::size_t>(2 * window));
        for (auto& bin : spectrum) // F * conj(F)
            bin = Complex(bin.real() * bin.real() + bin.imag() * bin.imag(), 0.0);
        const Vec correlation = irfft(spectrum, static_cast<std::size_t>(2 * window));
        const double scale = correlation[0] + 1e-20;
        long long best = lagMin;
        double peak = correlation[static_cast<std::size_t>(lagMin)] / scale;
        for (long long lag = lagMin + 1; lag < lagMax; ++lag) {
            const double value = correlation[static_cast<std::size_t>(lag)] / scale;
            if (value > peak)
                peak = value, best = lag;
        }
        periodicity[static_cast<std::size_t>(i)] = static_cast<float>(peak);
        f0[static_cast<std::size_t>(i)] = static_cast<float>(static_cast<double>(vadRate) / static_cast<double>(best));
    }
}

// VAD probabilities (32 ms frames) looked up for every 10 ms frame.
std::vector<float> vadOnGrid(const std::vector<float>& vad32, long long n, long long hop, int sr) {
    std::vector<float> out(static_cast<std::size_t>(n), 0.0f);
    if (vad32.empty())
        return out;
    const long long last = static_cast<long long>(vad32.size()) - 1;
    for (long long i = 0; i < n; ++i) {
        const double t = static_cast<double>(i * hop) / static_cast<double>(sr);
        const long long frame = std::min(static_cast<long long>(t / vadHopSeconds), last);
        out[static_cast<std::size_t>(i)] = vad32[static_cast<std::size_t>(frame)];
    }
    return out;
}

Frames features(const Audio& audio, int sr, const Settings& s, const Progress& progress) {
    report(progress, 0.0);
    const Vec x = mono(audio);
    Frames fr;
    fr.sr = sr;
    fr.hop = frameHop(sr);
    fr.samples = static_cast<long long>(x.size());
    fr.level = frameLevel(x, sr, s.highPassHz);
    report(progress, 0.05);
    const int common = std::gcd(sr, vadRate);
    const Vec x16 = sr != vadRate ? resamplePoly(x, vadRate / common, sr / common) : x;
    std::vector<float> x16f(x16.size());
    std::transform(x16.begin(), x16.end(), x16f.begin(), [](double v) { return static_cast<float>(v); });
    const auto vad32 = sileroProbabilities(x16f, [&](double f) { return !progress || progress(0.05 + 0.85 * f); });
    fr.vad = vadOnGrid(vad32, fr.count(), fr.hop, sr);
    report(progress, 0.9);
    fr.centroid = frameCentroid(x, sr, fr.count());
    framePeriodicity(x16, fr.count(), fr.f0, fr.periodicity);
    return fr;
}

// The room's level: the lowest prominent peak of the level histogram (1 dB bins) in its lower half.
double noiseFloor(const Vec& level, double prominence = 0.25) {
    Vec audible;
    for (const double v : level)
        if (v > -110.0)
            audible.push_back(v);
    if (audible.empty())
        return -110.0;
    // numpy.histogram with the edges -110, -109, ..., 0: the last bin includes 0 dB.
    const int bins = 110;
    std::vector<long long> h(bins, 0);
    for (const double v : audible)
        if (v <= 0.0)
            ++h[static_cast<std::size_t>(std::min(static_cast<int>(std::floor(v)) + 110, bins - 1))];
    const double middle = percentile(audible, 50.0);
    std::vector<char> low(bins);
    bool any = false;
    for (int i = 0; i < bins; ++i)
        any |= static_cast<bool>(low[static_cast<std::size_t>(i)] = (-110.0 + i) < middle);
    const auto first = [&](int a, int b) { // argmax of h[a:b], first of equals
        return static_cast<int>(std::max_element(h.begin() + a, h.begin() + b) - h.begin());
    };
    if (!any)
        std::fill(low.begin(), low.begin() + first(0, bins) + 1, char(1));
    // numpy.convolve(h, ones(3) / 3, "same"). The order of the sums is NumPy's: inside, left to right; at
    // the two ends its dot product of two terms, which the reference machine's BLAS fuses (x86-64 with FMA).
    const double third = 1.0 / 3.0;
    Vec smooth(bins);
    for (int i = 1; i + 1 < bins; ++i)
        smooth[static_cast<std::size_t>(i)] = (third * static_cast<double>(h[static_cast<std::size_t>(i) - 1])
                                               + third * static_cast<double>(h[static_cast<std::size_t>(i)]))
                                              + third * static_cast<double>(h[static_cast<std::size_t>(i) + 1]);
    smooth[0] = std::fma(third, static_cast<double>(h[1]), third * static_cast<double>(h[0]));
    smooth[bins - 1] = std::fma(third, static_cast<double>(h[bins - 1]), third * static_cast<double>(h[bins - 2]));

    double top = -std::numeric_limits<double>::infinity();
    for (int i = 0; i < bins; ++i)
        if (low[static_cast<std::size_t>(i)])
            top = std::max(top, smooth[static_cast<std::size_t>(i)]);
    for (int i = 0; i < bins; ++i) {
        if (!low[static_cast<std::size_t>(i)])
            continue;
        const int before = std::max(i - 1, 0), after = std::min(i + 1, bins - 1);
        const double here = smooth[static_cast<std::size_t>(i)];
        if (here >= prominence * top && here >= smooth[static_cast<std::size_t>(before)]
            && here >= smooth[static_cast<std::size_t>(after)])
            return (-110.0 + first(before, std::min(i + 2, bins))) + 0.5; // the raw mode next to the smoothed peak
    }
    int mode = -1;
    for (int i = 0; i < bins; ++i)
        if (low[static_cast<std::size_t>(i)]
            && (mode < 0 || h[static_cast<std::size_t>(i)] > h[static_cast<std::size_t>(mode)]))
            mode = i;
    return (-110.0 + mode) + 0.5;
}

// True from where the level reaches openAt until it falls below closeAt.
std::vector<char> hysteresis(const Vec& level, double openAt, double closeAt) {
    std::vector<char> on(level.size());
    bool state = false;
    for (std::size_t i = 0; i < level.size(); ++i) {
        if (!state && level[i] >= openAt)
            state = true;
        else if (state && level[i] < closeAt)
            state = false;
        on[i] = state;
    }
    return on;
}

// Runs of frames where the mask equals `value`.
std::vector<Span> spansOf(const std::vector<char>& mask, bool value = true) {
    std::vector<Span> out;
    long long start = -1;
    const long long n = static_cast<long long>(mask.size());
    for (long long i = 0; i <= n; ++i) {
        const bool here = i < n && static_cast<bool>(mask[static_cast<std::size_t>(i)]) == value;
        if (here && start < 0)
            start = i;
        else if (!here && start >= 0) {
            out.emplace_back(start, i);
            start = -1;
        }
    }
    return out;
}

// numpy.median of float32 values, in float32 as NumPy computes it.
float medianFloat(std::vector<float> values) {
    const auto mid = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), mid, values.end());
    if (values.size() % 2)
        return *mid;
    const float upper = *mid, lower = *std::max_element(values.begin(), mid);
    return (lower + upper) / 2.0f;
}

// Class of the island of frames [a, b).
const char* classify(const Frames& fr, long long a, long long b, const Settings& s) {
    const double hopSeconds = static_cast<double>(fr.hop) / static_cast<double>(fr.sr);
    const double duration = static_cast<double>(b - a) * hopSeconds;
    const auto count = static_cast<std::size_t>(b - a);
    const float* vad = fr.vad.data() + a;
    const double vadMax = *std::max_element(vad, vad + count);
    const Vec level(fr.level.begin() + a, fr.level.begin() + b);
    const double loud = percentile(level, 95.0) - s.activeDb;
    long long active = 0, voicedFrames = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (!(level[i] > loud))
            continue;
        ++active;
        const float f0 = fr.f0[static_cast<std::size_t>(a) + i];
        voicedFrames += fr.periodicity[static_cast<std::size_t>(a) + i] > 0.75f && f0 > 120.0f && f0 < 900.0f;
    }
    // The mean of an empty selection is NaN in NumPy too, and every comparison with it is false.
    const double voiced = active ? static_cast<double>(voicedFrames) / static_cast<double>(active)
                                 : std::numeric_limits<double>::quiet_NaN();
    const double crest = *std::max_element(level.begin(), level.end()) - median(level);
    const double centroid = medianFloat(std::vector<float>(fr.centroid.begin() + a, fr.centroid.begin() + b));
    const double vadMean = pairwiseSum(vad, count) / static_cast<float>(count);
    const double activeShare = static_cast<double>(active) / static_cast<double>(count);

    if (s.music && duration > s.musicLength && vadMean < s.musicVad && vadMax < s.threshold
        && activeShare >= s.musicActive)
        return "music";
    if (vadMax < s.threshold) {
        if (voiced < s.thudVoiced && crest > s.thudCrestDb && centroid < s.thudCentroid)
            return "thud";
        if (duration < s.clickLength && centroid > s.clickCentroid)
            return "click";
        if (duration < s.islandMin || voiced < s.voicedMin)
            return duration >= s.minOn ? "noise" : "short";
        return "voiced"; // the VAD missed it, but it is a voice: character voices, laughs, singing
    }
    if (duration < s.minOn && vadMax < s.sure)
        return "short";
    return "speech";
}

bool isSpeech(const std::string& kind) { return kind == "speech" || kind == "voiced"; }

// Frames to keep: speech islands plus their margins, with pauses shorter than minGap filled in.
std::vector<char> keepMask(long long n, const std::vector<Span>& speech, const Settings& s, double hopSeconds) {
    std::vector<char> keep(static_cast<std::size_t>(n), 0);
    const long long before = pyround(s.padBefore / hopSeconds), after = pyround(s.padAfter / hopSeconds);
    for (const auto& [a, b] : speech)
        for (long long i = std::max(0LL, a - before); i < std::min(n, b + after); ++i)
            keep[static_cast<std::size_t>(i)] = 1;
    for (const auto& [a, b] : spansOf(keep, false))
        if (static_cast<double>(b - a) * hopSeconds < s.minGap && a > 0 && b < n)
            std::fill(keep.begin() + a, keep.begin() + b, char(1));
    return keep;
}

// Frame features -> gate, islands and kept spans (floor_db is None in the chain).
SpeechAnalysis decide(const Frames& fr, const Settings& s) {
    SpeechAnalysis out;
    const double hopSeconds = static_cast<double>(fr.hop) / static_cast<double>(fr.sr);
    const double floor = noiseFloor(fr.level);
    Vec spoken;
    for (std::size_t i = 0; i < fr.level.size(); ++i)
        if (fr.vad[i] >= static_cast<float>(s.threshold))
            spoken.push_back(fr.level[i]);
    out.hasSpeechFloor = !spoken.empty();
    if (out.hasSpeechFloor)
        out.speechFloorDb = percentile(spoken, 5.0);
    double openDb = s.openDb, closeDb = s.closeDb;
    if (s.calibrate && out.hasSpeechFloor && floor + openDb > out.speechFloorDb + 3.0) {
        openDb = std::min(openDb, std::max(12.0, out.speechFloorDb - floor)); // lowered, never raised
        closeDb = std::min(closeDb, openDb - 2.0);
        out.calibrated = openDb < s.openDb;
    }
    const long long k = std::max(pyround(s.smooth / hopSeconds), 1LL);
    const Vec smoothed = k > 1 ? uniformFilter1d(fr.level, static_cast<int>(k)) : fr.level;
    const auto on = hysteresis(smoothed, floor + openDb, floor + closeDb);

    const long long n = fr.count();
    const double duration = static_cast<double>(fr.samples) / static_cast<double>(fr.sr);
    const auto seconds = [&](long long i) { return i >= n ? duration : fr.seconds(i); };
    std::vector<Span> speech;
    for (const auto& [a, b] : spansOf(on)) {
        const char* kind = classify(fr, a, b, s);
        out.islands.push_back(SpeechIsland{seconds(a), seconds(b), kind});
        if (isSpeech(kind))
            speech.emplace_back(a, b);
    }
    for (const auto& [a, b] : spansOf(keepMask(n, speech, s, hopSeconds)))
        out.spans.emplace_back(seconds(a), seconds(b));
    out.floorDb = floor;
    out.openDb = openDb;
    out.closeDb = closeDb;
    return out;
}

// Label for a removed gap: the class of the loudest thing in it by length, or "removed" when only quiet.
std::string labelOf(double a, double b, const std::vector<SpeechIsland>& islands) {
    // Python keeps the totals in a dict and takes the first largest in insertion order.
    std::vector<std::pair<std::string, double>> totals;
    for (const auto& island : islands) {
        if (isSpeech(island.kind))
            continue;
        const double overlap = std::min(b, island.end) - std::max(a, island.start);
        if (!(overlap > 0))
            continue;
        auto it = std::find_if(totals.begin(), totals.end(), [&](const auto& t) { return t.first == island.kind; });
        if (it == totals.end())
            totals.emplace_back(island.kind, 0.0 + overlap);
        else
            it->second += overlap;
    }
    if (totals.empty())
        return "removed";
    auto best = totals.begin();
    for (auto it = totals.begin(); it != totals.end(); ++it)
        if (it->second > best->second)
            best = it;
    return best->first;
}

} // namespace

Result repairSpeech(const Audio& audio, int sr, const SpeechParams& params, SpeechAnalysis& analysis,
                    const Progress& progress) {
    const Settings s = settingsFrom(params);
    const long long n = audio.empty() ? 0 : static_cast<long long>(audio[0].size());
    const Progress inner = [&](double fraction) { return !progress || progress(std::min(fraction, 0.99) * 0.95); };
    analysis = decide(features(audio, sr, s, inner), s);

    // split(): inside a kept span the speech is the input sample for sample, outside it is silent, and a
    // raised-cosine fade inside the span joins the two.
    const long long fade = std::max(pyround(s.fade * sr), 1LL);
    Vec up(static_cast<std::size_t>(fade));
    for (long long i = 0; i < fade; ++i) {
        const double sine = std::sin((static_cast<double>(i) + 0.5) / static_cast<double>(fade) * pi / 2.0);
        up[static_cast<std::size_t>(i)] = sine * sine;
    }
    Vec gain(static_cast<std::size_t>(n), 0.0);
    std::vector<Span> kept;
    for (const auto& [start, end] : analysis.spans) {
        const long long a = std::max(pyround(start * sr), 0LL), b = std::min(pyround(end * sr), n);
        if (b - a <= 2 * fade)
            continue;
        kept.emplace_back(a, b);
        std::fill(gain.begin() + a, gain.begin() + b, 1.0);
        if (a > 0)
            std::copy(up.begin(), up.end(), gain.begin() + a);
        if (b < n)
            std::copy(up.rbegin(), up.rend(), gain.begin() + (b - fade));
    }
    Result out;
    out.audio.assign(audio.size(), Vec(static_cast<std::size_t>(n)));
    for (std::size_t c = 0; c < audio.size(); ++c)
        for (std::size_t i = 0; i < gain.size(); ++i)
            out.audio[c][i] = audio[c][i] * gain[i];

    // A removed gap plus the fades inside its neighbours is one fix.
    analysis.labels.clear();
    kept.emplace_back(n, n);
    long long previous = 0;
    for (const auto& [a, b] : kept) {
        if (a > previous) {
            out.fixes.push_back(Fix{previous ? previous - fade : 0, a < n ? a + fade : n, -1, "removed"});
            analysis.labels.push_back(labelOf(static_cast<double>(previous) / sr, static_cast<double>(a) / sr,
                                              analysis.islands));
        }
        previous = b;
    }
    report(progress, 1.0);
    return out;
}

Result repairSpeech(const Audio& audio, int sr, const SpeechParams& params, const Progress& progress) {
    SpeechAnalysis analysis;
    return repairSpeech(audio, sr, params, analysis, progress);
}

} // namespace afix::core
