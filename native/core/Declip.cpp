// Port of openaudiofix/modules/declip.py and declip_hybrid in openaudiofix/algorithms/declip.py:
// clipped samples become the average of the joint AR and the A-SPADE reconstruction.

#include <algorithm>
#include <cmath>

#include "DeclipDetail.h"

namespace afix::core {

namespace declip {

namespace {

const long long maxRun = 2048; // MAX_RUN: a longer flat top is not treated as clipping

} // namespace

Threshold estimateThreshold(const Vec& x) {
    double peak = 0.0;
    for (double v : x)
        peak = std::max(peak, std::abs(v));
    if (!(peak > 0.0))
        return {1.0, -1.0, false};
    // A non-finite sample has no place in a histogram: report the channel as not clipped.
    if (!std::isfinite(peak))
        return {peak, -peak, false};
    // The top 2% of the range in 40 bins: clipping piles samples into the last one.
    const double low = peak * 0.98;
    Vec top;
    for (double v : x)
        if (std::abs(v) >= low)
            top.push_back(std::abs(v));
    if (top.size() < 20 || !(peak - low > 0.0))
        return {peak, -peak, false};

    // numpy.histogram(top, bins=40, range=(low, peak)), with its correction at the bin edges.
    const int bins = 40;
    const double step = (peak - low) / bins;
    double edges[bins + 1];
    for (int i = 0; i < bins; ++i)
        edges[i] = static_cast<double>(i) * step + low;
    edges[bins] = peak;
    Vec counts(bins, 0.0);
    for (double v : top) {
        int index = static_cast<int>(((v - low) / (peak - low)) * bins);
        index = std::clamp(index, 0, bins - 1);
        if (v < edges[index] && index > 0)
            --index;
        else if (v >= edges[index + 1] && index != bins - 1)
            ++index;
        counts[static_cast<std::size_t>(index)] += 1.0;
    }
    const double neighbours = median(Vec(counts.end() - 12, counts.end() - 2));
    if (!(counts.back() > std::max(8.0 * std::max(neighbours, 1e-9), 8.0)))
        return {peak, -peak, false};

    // The lower edge of the last bin separates the pile. Each polarity gets its own level,
    // because some material is clipped on one side only.
    const double edge = edges[bins - 1];
    Threshold out{peak, -peak, true};
    bool positive = false, negative = false;
    for (double v : x) {
        if (v >= edge) {
            out.pos = positive ? std::min(out.pos, v) : v;
            positive = true;
        }
        if (v <= -edge) {
            out.neg = negative ? std::max(out.neg, v) : v;
            negative = true;
        }
    }
    return out;
}

std::vector<Run> findClipRuns(const Vec& x, const Threshold& threshold) {
    std::vector<Run> runs;
    const auto n = static_cast<long long>(x.size());
    for (int sign : {1, -1}) {
        auto clipped = [&](long long i) {
            const double v = x[static_cast<std::size_t>(i)];
            return sign > 0 ? v >= threshold.pos : v <= threshold.neg;
        };
        for (long long i = 0; i < n;) {
            if (!clipped(i)) {
                ++i;
                continue;
            }
            long long end = i + 1;
            while (end < n && clipped(end))
                ++end;
            if (end - i <= maxRun)
                runs.push_back({i, end, sign});
            i = end;
        }
    }
    std::sort(runs.begin(), runs.end(), [](const Run& a, const Run& b) {
        return a.start != b.start ? a.start < b.start : (a.end != b.end ? a.end < b.end : a.sign < b.sign);
    });
    return runs;
}

} // namespace declip

Result repairDeclip(const Audio& audio, int, const Progress& progress) {
    Result result;
    const auto channels = static_cast<double>(audio.size());
    for (std::size_t c = 0; c < audio.size(); ++c) {
        const Vec& x = audio[c];
        // The two reconstructions share a channel's progress range half and half.
        auto stage = [&](double offset) {
            return [&progress, offset, c, channels](double fraction) {
                report(progress, (static_cast<double>(c) + offset + 0.5 * fraction) / channels);
            };
        };
        const declip::Threshold threshold = declip::estimateThreshold(x);
        if (!threshold.detected) {
            result.audio.push_back(x);
            continue;
        }
        const Vec joint = declip::declipJoint(x, threshold, stage(0.0));
        const Vec sparse = declip::declipAspade(x, threshold, stage(0.5));
        // Their errors point in opposite directions: AR peaks come out low, A-SPADE overshoots.
        Vec y = x;
        for (std::size_t i = 0; i < x.size(); ++i) {
            if (x[i] >= threshold.pos || x[i] <= threshold.neg)
                y[i] = 0.5 * (joint[i] + sparse[i]);
            if (x[i] >= threshold.pos)
                y[i] = std::max(y[i], threshold.pos);
            if (x[i] <= threshold.neg)
                y[i] = std::min(y[i], threshold.neg);
        }
        result.audio.push_back(std::move(y));
        for (const auto& run : declip::findClipRuns(x, threshold))
            result.fixes.push_back({run.start, run.end, static_cast<int>(c), run.sign > 0 ? "clip+" : "clip-"});
    }
    std::stable_sort(result.fixes.begin(), result.fixes.end(), [](const Fix& a, const Fix& b) {
        return a.start != b.start ? a.start < b.start : a.channel < b.channel;
    });
    report(progress, 1.0);
    return result;
}

} // namespace afix::core
