// Port of openaudiofix/modules/voice.py, mouth.py, plosive.py and sibilance.py:
// bounded, per-channel edits near speech.

#include <algorithm>
#include <cmath>
#include <utility>

#include "Core.h"

namespace afix::core {

long long pyround(double value) { return static_cast<long long>(std::nearbyint(value)); }

void report(const Progress& progress, double fraction) {
    if (progress && !progress(fraction))
        throw Cancelled();
}

namespace {

const double pi = 3.14159265358979323846264338327950288;

// One event at maximum strength: [start, end) and its replacement samples.
struct Event {
    long long start = 0, end = 0;
    Vec repaired;
};

using Range = std::pair<long long, long long>;

// regions(): join holes of up to `gap` in a Boolean mask into half-open intervals.
std::vector<Range> regions(const std::vector<char>& mask, long long gap) {
    std::vector<Range> out;
    long long first = -1, last = -1;
    for (long long i = 0; i < static_cast<long long>(mask.size()); ++i) {
        if (!mask[static_cast<std::size_t>(i)])
            continue;
        if (first >= 0 && i - last > gap + 1) {
            out.emplace_back(first, last + 1);
            first = i;
        } else if (first < 0) {
            first = i;
        }
        last = i;
    }
    if (first >= 0)
        out.emplace_back(first, last + 1);
    return out;
}

double rmsOf(const Vec& x, long long a, long long b) {
    const long long n = static_cast<long long>(x.size());
    a = std::clamp(a, 0LL, n);
    b = std::clamp(b, a, n);
    return rms(x.data() + a, static_cast<std::size_t>(b - a));
}

double peakOf(const Vec& x, long long a, long long b) {
    const long long n = static_cast<long long>(x.size());
    a = std::clamp(a, 0LL, n);
    b = std::clamp(b, a, n);
    double peak = 0.0;
    for (long long i = a; i < b; ++i)
        peak = std::max(peak, std::abs(x[static_cast<std::size_t>(i)]));
    return peak;
}

// powers(): mean square of consecutive blocks, dropping a short tail.
Vec powers(const Vec& x, long long block) {
    const long long n = static_cast<long long>(x.size()) / block;
    Vec out(static_cast<std::size_t>(n));
    for (long long i = 0; i < n; ++i) {
        double sum = 0.0;
        for (long long j = i * block; j < (i + 1) * block; ++j)
            sum += x[static_cast<std::size_t>(j)] * x[static_cast<std::size_t>(j)];
        out[static_cast<std::size_t>(i)] = sum / static_cast<double>(block);
    }
    return out;
}

struct Module {
    const char* id;
    int minRate;
    double minDuration;
    std::function<std::vector<Event>(const Vec&, int)> events;
};

// LocalVoiceRepair.analyze: bounded overlapping windows. An event belongs to the window that
// contains its centre. Analysis always reads the input, never an earlier edit.
Result analyze(const Module& module, const Audio& audio, int sr, double strength, const Progress& progress) {
    Result result{audio, {}};
    if (audio.empty() || strength == 0.0)
        return result;
    const long long n = static_cast<long long>(audio.front().size());
    if (sr < module.minRate || n < pyround(module.minDuration * sr))
        return result;
    const long long span = 12LL * sr;
    const auto channels = static_cast<double>(audio.size());
    for (std::size_t c = 0; c < audio.size(); ++c) {
        const Vec& channel = audio[c];
        long long previous = 0;
        for (long long start = 0; start < n; start += span) {
            report(progress, (static_cast<double>(c) + static_cast<double>(start) / static_cast<double>(n)) / channels);
            const long long end = std::min(n, start + span);
            const long long left = std::max(0LL, start - sr);
            const Vec x(channel.begin() + left, channel.begin() + std::min(n, end + sr));
            if (peakOf(x, 0, static_cast<long long>(x.size())) < 1e-5)
                continue;
            for (const auto& event : module.events(x, sr)) {
                const long long i = event.start + left, j = event.end + left;
                const long long centre = (i + j) / 2;
                if (centre < start || centre >= end || i < previous)
                    continue;
                for (long long k = i; k < j; ++k) {
                    const double section = channel[static_cast<std::size_t>(k)];
                    result.audio[c][static_cast<std::size_t>(k)] =
                        section + strength * (event.repaired[static_cast<std::size_t>(k - i)] - section);
                }
                result.fixes.push_back(Fix{i, j, static_cast<int>(c), module.id});
                previous = j;
            }
        }
    }
    std::stable_sort(result.fixes.begin(), result.fixes.end(),
                     [](const Fix& a, const Fix& b) { return a.start < b.start; });
    return result;
}

struct BandSpec {
    long long minBlocks, maxBlocks;
    double maxCut;
    std::function<Vec(const Vec&, int)> band;
    std::function<bool(double power, double rest)> candidate;
    // band, a, b and the block powers of the candidate interval
    std::function<bool(const Vec& band, long long a, long long b, const Vec& power)> accept;
};

// BandRepair.events: attenuate only the offending band, with a raised-cosine transition.
std::vector<Event> bandEvents(const BandSpec& spec, const Vec& x, int sr) {
    const long long block = pyround(.005 * sr);
    const long long length = static_cast<long long>(x.size());
    const Vec band = spec.band(x, sr);
    const Vec power = powers(band, block);
    Vec remainder(x.size());
    for (std::size_t i = 0; i < x.size(); ++i)
        remainder[i] = x[i] - band[i];
    const Vec rest = powers(remainder, block);
    std::vector<char> active(power.size());
    for (std::size_t i = 0; i < power.size(); ++i)
        active[i] = spec.candidate(power[i], rest[i]);
    const Vec voice = sosfiltfilt(butter(4, Band::bandpass, 180, std::min(3400.0, .4 * sr), sr), x);

    std::vector<Range> accepted;
    for (const auto& [i, j] : regions(active, 3)) {
        if (j - i < spec.minBlocks || j - i > spec.maxBlocks)
            continue;
        const long long a = i * block, b = j * block;
        const long long around = pyround(.125 * sr);
        const double context = std::max(rmsOf(voice, std::max(0LL, a - around), a), rmsOf(voice, b, b + around));
        // No reliable speech context. A bass hit or hiss by itself does not justify an edit.
        if (context < std::max(.0004, rmsOf(band, a, b) * .008))
            continue;
        const Vec section(power.begin() + i, power.begin() + j);
        if (!spec.accept(band, a, b, section))
            continue;
        accepted.emplace_back(a, b);
    }

    // Divide a short gap at its midpoint so overlapping fades never edit a sample twice.
    std::vector<Event> events;
    for (std::size_t k = 0; k < accepted.size(); ++k) {
        const auto [a, b] = accepted[k];
        const long long left = k ? (accepted[k - 1].second + a) / 2 : 0;
        const long long right = k + 1 < accepted.size() ? (b + accepted[k + 1].first) / 2 : length;
        const long long start = std::max(left, a - 3 * block), end = std::min(right, b + 3 * block);
        Vec envelope(static_cast<std::size_t>(end - start), 1.0);
        if (start < a) {
            const long long width = a - start;
            for (long long i = 0; i < width; ++i)
                envelope[static_cast<std::size_t>(i)] =
                    .5 - .5 * std::cos(pi * static_cast<double>(i) / static_cast<double>(width));
        }
        if (end > b) {
            const long long width = end - b;
            for (long long i = 0; i < width; ++i)
                envelope[envelope.size() - static_cast<std::size_t>(width) + static_cast<std::size_t>(i)] =
                    .5 - .5 * std::cos(pi * static_cast<double>(width - 1 - i) / static_cast<double>(width));
        }
        Event event{start, end, Vec(static_cast<std::size_t>(end - start))};
        for (long long i = start; i < end; ++i)
            event.repaired[static_cast<std::size_t>(i - start)] =
                x[static_cast<std::size_t>(i)] -
                spec.maxCut * envelope[static_cast<std::size_t>(i - start)] * band[static_cast<std::size_t>(i)];
        events.push_back(std::move(event));
    }
    return events;
}

std::vector<Event> plosiveEvents(const Vec& x, int sr) {
    BandSpec spec{6, 55, .86,
                  [](const Vec& v, int rate) { return sosfiltfilt(butter(4, Band::lowpass, 112, 0, rate), v); },
                  [](double power, double rest) { return power > .002 * .002 && power > 1.4 * rest; },
                  [](const Vec&, long long, long long, const Vec& power) {
                      // A single leading bass attack followed by a decaying sinusoid is more
                      // likely to be a kick drum. A blast rises from the vowel.
                      const auto peak = static_cast<long long>(std::max_element(power.begin(), power.end()) - power.begin());
                      const long long n = static_cast<long long>(power.size());
                      if (peak < 2 || peak >= n - 1)
                          return false;
                      const double top = power[static_cast<std::size_t>(peak)];
                      const double first = (power[0] + power[1]) / 2;
                      const double last = (power[power.size() - 2] + power[power.size() - 1]) / 2;
                      return first < .65 * top && last < .72 * top;
                  }};
    return bandEvents(spec, x, sr);
}

std::vector<Event> sibilanceEvents(const Vec& x, int sr) {
    BandSpec spec{8, 75, .72,
                  [](const Vec& v, int rate) {
                      return sosfiltfilt(butter(4, Band::bandpass, 4100, std::min(.475 * rate, 11500.0), rate), v);
                  },
                  [](double power, double rest) { return power > .001 * .001 && power > .80 * rest; },
                  [](const Vec& band, long long a, long long b, const Vec&) {
                      // A pitched whistle or a high note has its energy in a handful of bins.
                      const auto width = static_cast<std::size_t>(b - a);
                      const Vec taper = hanning(width);
                      Vec windowed(width);
                      for (std::size_t i = 0; i < width; ++i)
                          windowed[i] = band[static_cast<std::size_t>(a) + i] * taper[i];
                      double top = 0.0, total = 0.0;
                      for (const auto& bin : rfft(windowed)) {
                          const double energy = std::norm(bin);
                          top = std::max(top, energy);
                          total += energy;
                      }
                      return top < .16 * total;
                  }};
    return bandEvents(spec, x, sr);
}

// MouthModule.events: very short, isolated impulses.
std::vector<Event> mouthEvents(const Vec& x, int sr) {
    const long long length = static_cast<long long>(x.size());
    // |second difference| with the first and last samples repeated at the edges.
    Vec d(x.size());
    for (long long i = 0; i < length; ++i) {
        const double before = x[static_cast<std::size_t>(std::max(0LL, i - 1))];
        const double after = x[static_cast<std::size_t>(std::min(length - 1, i + 1))];
        d[static_cast<std::size_t>(i)] = std::abs((after - x[static_cast<std::size_t>(i)]) -
                                                  (x[static_cast<std::size_t>(i)] - before));
    }
    const long long outer = pyround(.014 * sr), inner = pyround(.003 * sr), step = pyround(.002 * sr);
    const long long n = length / step;
    Vec p(x.size() + 1, 0.0);
    for (std::size_t i = 0; i < x.size(); ++i)
        p[i + 1] = p[i] + d[i] * d[i];

    std::vector<char> peaks(static_cast<std::size_t>(n * step), 0);
    for (long long k = 0; k < n; ++k) {
        const long long start = k * step;
        const long long a = std::max(0LL, start - outer), b = std::max(0LL, start - inner);
        const long long c = std::min(length, start + step + inner), e = std::min(length, start + step + outer);
        const double before = (p[static_cast<std::size_t>(b)] - p[static_cast<std::size_t>(a)]) /
                              static_cast<double>(std::max(1LL, b - a));
        const double after = (p[static_cast<std::size_t>(e)] - p[static_cast<std::size_t>(c)]) /
                             static_cast<double>(std::max(1LL, e - c));
        const double threshold = std::max(.012, 10 * std::sqrt(std::max(before, after)));
        for (long long i = start; i < start + step; ++i)
            peaks[static_cast<std::size_t>(i)] = d[static_cast<std::size_t>(i)] > threshold;
    }

    std::vector<Event> events;
    for (auto [a, b] : regions(peaks, inner)) {
        if (a < outer || b > length - outer || b - a > pyround(.0025 * sr))
            continue;
        if (peakOf(d, a, b) < std::max({.025, 12 * rmsOf(d, a - outer, a - inner), 12 * rmsOf(d, b + inner, b + outer)}))
            continue;
        // A sharp drum or an initial consonant usually leaves an audible tail.
        const double tail = rmsOf(x, b + inner, b + outer), lead = rmsOf(x, a - outer, a - inner);
        if (std::max(tail, lead) > std::max(.008, peakOf(x, a, b) * .72))
            continue;
        if (tail > 2.2 * std::max(.002, lead))
            continue;
        a = std::max(2LL, a - pyround(.00004 * sr));
        b = std::min(length - 2, b + pyround(.00018 * sr));
        // Cubic Hermite interpolation. Bound the slopes by the surrounding level so an
        // impulse cannot introduce a new overshoot.
        const double left = x[static_cast<std::size_t>(a - 1)], right = x[static_cast<std::size_t>(b)];
        const long long width = b - a + 1;
        const double limit = 2 * std::max({.001, peakOf(x, a - inner, a), peakOf(x, b, b + inner)});
        const double s0 = std::clamp(static_cast<double>(width) * (left - x[static_cast<std::size_t>(a - 2)]), -limit, limit);
        const double s1 = std::clamp(static_cast<double>(width) * (x[static_cast<std::size_t>(b + 1)] - right), -limit, limit);
        Event event{a, b, Vec(static_cast<std::size_t>(b - a))};
        for (long long i = 1; i < width; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(width), u = 1 - t;
            event.repaired[static_cast<std::size_t>(i - 1)] =
                (1 + 2 * t) * u * u * left + (1 + 2 * u) * t * t * right + t * u * (u * s0 - t * s1);
        }
        events.push_back(std::move(event));
    }
    return events;
}

} // namespace

Result repairMouth(const Audio& audio, int sr, int strength, const Progress& progress) {
    return analyze(Module{"mouth", 8000, .08, mouthEvents}, audio, sr, strength / 100.0, progress);
}

Result repairPlosive(const Audio& audio, int sr, int strength, const Progress& progress) {
    return analyze(Module{"plosive", 8000, .08, plosiveEvents}, audio, sr, strength / 100.0, progress);
}

Result repairSibilance(const Audio& audio, int sr, int strength, const Progress& progress) {
    return analyze(Module{"sibilance", 12000, .08, sibilanceEvents}, audio, sr, strength / 100.0, progress);
}

} // namespace afix::core
