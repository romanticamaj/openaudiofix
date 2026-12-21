// Port of openaudiofix/modules/hum.py: narrow notches for stable mains interference.

#include <algorithm>
#include <cmath>
#include <limits>

#include "Core.h"

namespace afix::core {

namespace {

const double pi = 3.14159265358979323846264338327950288;
const int minRate = 2000;
const double minDuration = 1.5;

struct Spectrum {
    Vec freq;                 // rfftfreq
    std::vector<Vec> spectra; // one magnitude spectrum per clip
    std::vector<Vec> clips;   // decimated clips
    double rate = 0;
};

// _spectrum: up to eight independent sections, including the start and end.
bool spectrum(const Vec& x, int sr, Spectrum& out) {
    const long long n = static_cast<long long>(x.size());
    const long long length = std::min<long long>(n, 2LL * sr);
    if (length < pyround(minDuration * sr) || sr < minRate)
        return false;
    const long long count = std::min<long long>(8, 1 + (n - length) / (sr / 2));
    std::vector<long long> starts(static_cast<std::size_t>(count));
    // numpy.linspace(0, stop, count, dtype=int): multiply by the step, pin the last point, truncate.
    const double stop = static_cast<double>(n - length);
    const double step = count > 1 ? stop / static_cast<double>(count - 1) : 0.0;
    for (long long i = 0; i < count; ++i)
        starts[static_cast<std::size_t>(i)] = static_cast<long long>(static_cast<double>(i) * step);
    if (count > 1)
        starts.back() = static_cast<long long>(stop);

    const int stride = std::max(1, sr / 2000);
    out.rate = static_cast<double>(sr) / stride;
    out.clips.clear();
    for (long long start : starts)
        out.clips.push_back(decimate(x.data() + start, static_cast<std::size_t>(length), stride));
    const std::size_t width = out.clips.front().size();
    const Vec taper = hanning(width);
    double taperSum = 0.0;
    for (double v : taper)
        taperSum += v;
    const auto nfft = static_cast<std::size_t>(std::pow(2.0, std::ceil(std::log2(out.rate * 8.0))));
    out.spectra.clear();
    for (const auto& clip : out.clips) {
        double mean = 0.0;
        for (double v : clip)
            mean += v;
        mean /= static_cast<double>(width);
        Vec windowed(width);
        for (std::size_t i = 0; i < width; ++i)
            windowed[i] = (clip[i] - mean) * taper[i];
        const CVec bins = rfft(windowed, nfft);
        Vec magnitude(bins.size());
        for (std::size_t i = 0; i < bins.size(); ++i)
            magnitude[i] = 2.0 * std::abs(bins[i]) / taperSum;
        out.spectra.push_back(std::move(magnitude));
    }
    out.freq.resize(nfft / 2 + 1);
    for (std::size_t i = 0; i < out.freq.size(); ++i)
        out.freq[i] = static_cast<double>(i) * out.rate / static_cast<double>(nfft);
    return true;
}

// _harmonic_coherence: an electrical overtone follows k times the fundamental's phase.
double coherence(const Spectrum& data, double hz, int k) {
    const std::size_t width = data.clips.front().size();
    const Vec taper = hanning(width);
    auto phase = [&](const Vec& clip, int order) {
        Complex sum(0, 0);
        for (std::size_t i = 0; i < width; ++i) {
            const double angle = -2.0 * pi * hz / data.rate * static_cast<double>(i) * order;
            sum += clip[i] * taper[i] * Complex(std::cos(angle), std::sin(angle));
        }
        return std::arg(sum);
    };
    Complex mean(0, 0);
    for (const auto& clip : data.clips) {
        const double difference = phase(clip, k) - k * phase(clip, 1);
        mean += Complex(std::cos(difference), std::sin(difference));
    }
    return std::abs(mean / static_cast<double>(data.clips.size()));
}

// _lines: require a stable fundamental. Auto mode also needs at least one overtone.
Vec lines(const Spectrum& data, int nominal, int harmonics, bool strict) {
    const std::size_t bins = data.freq.size();
    Vec level(bins);
    {
        Vec column(data.spectra.size());
        for (std::size_t i = 0; i < bins; ++i) {
            for (std::size_t c = 0; c < column.size(); ++c)
                column[c] = data.spectra[c][i];
            level[i] = median(column);
        }
    }
    const double threshold = std::max(2e-5, .015 * *std::max_element(level.begin(), level.end()));
    auto strongest = [&](const Vec& dist, double limit, bool& any) {
        std::size_t best = 0;
        any = false;
        for (std::size_t i = 0; i < bins; ++i)
            if (dist[i] <= limit && (!any || level[i] > level[best])) {
                best = i;
                any = true;
            }
        return best;
    };

    Vec dist(bins);
    for (std::size_t i = 0; i < bins; ++i)
        dist[i] = std::abs(data.freq[i] - nominal);
    bool any = false;
    const double hz = data.freq[strongest(dist, .55, any)];
    if (!any)
        return {};

    Vec found;
    for (int k = 1; k <= harmonics; ++k) {
        for (std::size_t i = 0; i < bins; ++i)
            dist[i] = std::abs(data.freq[i] - k * hz);
        const std::size_t i = strongest(dist, .15 + .04 * k, any);
        if (!any)
            return found;
        const double amp = level[i];
        Vec nearby;
        for (std::size_t j = 0; j < bins; ++j)
            if (dist[j] >= 2 && dist[j] <= 9)
                nearby.push_back(level[j]);
        const double floor = median(nearby); // NaN when empty, which fails every comparison below
        std::size_t above = 0;
        for (const auto& s : data.spectra)
            above += s[i] > amp * .50;
        const double share = static_cast<double>(above) / static_cast<double>(data.spectra.size());
        if (amp < std::max(threshold, (k == 1 ? 10 : 4) * floor) || share < .75) {
            if (k == 1)
                return {};
            continue;
        }
        if (k > 1) {
            // Speech can mask a real harmonic. Only accept a lower contrast with consistent
            // phase across several windows. In auto mode also veto a drifting second note.
            const bool measured = data.clips.size() >= 4;
            const double c = measured ? coherence(data, hz, k) : 0.0;
            if (amp < 10 * floor && (!measured || c < .95))
                continue;
            if (strict && measured && c < .8)
                continue;
        }
        if (k == 1 && strict) {
            // A vibrato or a played bass note produces sidebands or a changing envelope.
            double side = -std::numeric_limits<double>::infinity();
            for (std::size_t j = 0; j < bins; ++j)
                if (dist[j] >= 1.75 && dist[j] <= 3.5)
                    side = std::max(side, level[j]);
            if (side > amp * .27)
                return {};
            const auto width = static_cast<std::size_t>(pyround(data.rate / 4));
            const Vec taper = hanning(width);
            Vec envelope;
            for (const auto& clip : data.clips)
                for (std::size_t start = 0; start + width <= clip.size(); start += width) {
                    Complex sum(0, 0);
                    for (std::size_t j = 0; j < width; ++j) {
                        const double angle = 2.0 * pi * hz * static_cast<double>(j) / data.rate;
                        sum += clip[start + j] * taper[j] * Complex(std::cos(angle), std::sin(angle));
                    }
                    envelope.push_back(std::abs(sum / static_cast<double>(width)));
                }
            double mean = 0.0;
            for (double v : envelope)
                mean += v;
            mean /= static_cast<double>(envelope.size());
            double variance = 0.0;
            for (double v : envelope)
                variance += (v - mean) * (v - mean);
            if (std::sqrt(variance / static_cast<double>(envelope.size())) > .28 * mean)
                return {};
        }
        found.push_back(data.freq[i]);
    }
    if (strict && found.size() < 2)
        return {};
    return found;
}

Vec detect(const Vec& x, int sr, const std::string& frequency, int harmonics) {
    Spectrum data;
    if (!spectrum(x, sr, data))
        return {};
    if (frequency != "auto")
        return lines(data, frequency == "60" ? 60 : 50, harmonics, false);
    const Vec fifty = lines(data, 50, std::max(harmonics, 3), true);
    const Vec sixty = lines(data, 60, std::max(harmonics, 3), true);
    const Vec& best = sixty.size() > fifty.size() ? sixty : fifty;
    Vec kept;
    for (double h : best)
        if (h < (harmonics + .5) * best.front())
            kept.push_back(h);
    return kept;
}

// _filter: each biquad has a 1.3 Hz bandwidth. Zero-phase, in overlapping spans.
Vec filter(const Vec& x, int sr, const Vec& found, double strength, const std::function<void(double)>& progress) {
    Sos sos;
    for (double f : found)
        sos.push_back(iirnotch(f, f / 1.3, sr));
    const long long n = static_cast<long long>(x.size());
    Vec result(x.size());
    const long long span = 20LL * sr;
    for (long long start = 0; start < n; start += span) {
        const long long end = std::min(n, start + span);
        const long long a = std::max(0LL, start - 3LL * sr), b = std::min(n, end + 3LL * sr);
        const Vec y = sosfiltfilt(sos, x.data() + a, static_cast<std::size_t>(b - a),
                                  std::min<long long>(sr, b - a - 1));
        for (long long i = start; i < end; ++i) {
            const double raw = x[static_cast<std::size_t>(i)];
            result[static_cast<std::size_t>(i)] = raw + strength * (y[static_cast<std::size_t>(i - a)] - raw);
        }
        progress(static_cast<double>(end) / static_cast<double>(n));
    }
    return result;
}

} // namespace

std::vector<Vec> detectHum(const Audio& audio, int sr, const std::string& frequency, int harmonics) {
    std::vector<Vec> hits;
    for (const auto& channel : audio)
        hits.push_back(detect(channel, sr, frequency, harmonics));
    return hits;
}

Result repairHum(const Audio& audio, int sr, const HumParams& params, const Progress& progress) {
    Result result{audio, {}};
    const double strength = params.strength / 100.0;
    const auto channels = static_cast<double>(audio.size());
    for (std::size_t c = 0; c < audio.size(); ++c) {
        report(progress, static_cast<double>(c) / channels);
        const Vec hits = strength != 0.0 ? detect(audio[c], sr, params.frequency, params.harmonics) : Vec{};
        if (hits.empty())
            continue;
        result.audio[c] = filter(audio[c], sr, hits, strength, [&](double fraction) {
            report(progress, (static_cast<double>(c) + fraction) / channels);
        });
        result.fixes.push_back(Fix{0, static_cast<long long>(audio[c].size()), static_cast<int>(c), "hum"});
    }
    return result;
}

} // namespace afix::core
