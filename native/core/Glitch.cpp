// Port of openaudiofix/modules/glitch.py with algorithms/declick_detect.py, declick.py and
// phase_warp.py: repair of the phase jumps a buffer dropout leaves in a recording.
//
// A seam is a splice: the audio on both sides is intact, but the right side runs ahead by the
// dropped samples. The repair time-warps both sides by a fraction of a pitch period until they
// meet in phase, and falls back to interpolating a short hole where that is not possible.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "Core.h"
#include "GlitchFill.h"

namespace afix::core {

namespace {

using namespace glitch;

const double pi = 3.14159265358979323846264338327950288;

std::size_t at(Index i) { return static_cast<std::size_t>(i); }

double clip(double value, double low, double high) { return std::min(std::max(value, low), high); }

// ---------------------------------------------------------------------------------------------
// declick_detect: second-difference events, the buffer grid, the seam list.
// ---------------------------------------------------------------------------------------------

const Index block = 2048;              // block length of the local scale
const double threshold = 12.0;         // second difference over local median that makes a candidate
const Index mergeDistance = 64;        // candidates this close are one event, the strongest wins
const Index tolerance = 4;             // "simultaneous" across channels, in samples
const Index gapDefault = 96, gapBig = 160;
const double bigStep = 40.0;           // first-difference step over local median that widens the gap
const double singleMinStrength = 40.0; // an event on one channel needs this strength and the grid
const double gridConfidenceMin = 4.0;
const double gridStrengthMin = 24.0;   // mono grid inference uses only candidates this strong

struct Events {
    std::vector<Index> position;
    Vec strength;
};

// detect(): positions where the second difference stands out of its local median.
Events detect(const Vec& x) {
    Events events;
    const Vec d2 = secondDifference(x);
    const Index blocks = len(d2) / block;
    if (blocks == 0)
        return events;
    Vec med(at(blocks));
    for (Index i = 0; i < blocks; ++i)
        med[at(i)] = std::max(median(Vec(d2.begin() + i * block, d2.begin() + (i + 1) * block)), 1e-9);
    // scipy.ndimage.maximum_filter1d(med, 3): the edges reflect, so they see themselves.
    Vec scale(at(blocks));
    for (Index i = 0; i < blocks; ++i)
        scale[at(i)] = std::max({med[at(std::max<Index>(i - 1, 0))], med[at(i)], med[at(std::min(i + 1, blocks - 1))]});

    bool open = false;
    Index peak = 0, last = 0;
    double peakValue = 0.0;
    for (Index i = 0; i < len(d2); ++i) {
        const double r = d2[at(i)] / scale[at(std::min(i / block, blocks - 1))];
        if (!(r > threshold))
            continue;
        const Index c = i + 1; // d2[i] belongs to sample i + 1
        if (!open) {
            open = true, peak = c, peakValue = r;
        } else if (c - last <= mergeDistance) {
            if (r > peakValue)
                peak = c, peakValue = r;
        } else {
            events.position.push_back(peak);
            events.strength.push_back(peakValue);
            peak = c, peakValue = r;
        }
        last = c;
    }
    if (open) {
        events.position.push_back(peak);
        events.strength.push_back(peakValue);
    }
    return events;
}

// Index of the event nearest to p, the earlier one on a tie. The list must not be empty.
Index nearest(const std::vector<Index>& sorted, Index p) {
    const Index j = static_cast<Index>(std::lower_bound(sorted.begin(), sorted.end(), p) - sorted.begin());
    if (j == 0)
        return 0;
    if (j == static_cast<Index>(sorted.size()))
        return j - 1;
    return p - sorted[at(j - 1)] <= sorted[at(j)] - p ? j - 1 : j;
}

// coincident_all(): events of the first channel that every channel has within the tolerance.
std::vector<Index> coincident(const std::vector<Events>& events) {
    std::vector<Index> out;
    for (Index p : events[0].position) {
        bool everywhere = true;
        for (std::size_t c = 1; c < events.size() && everywhere; ++c) {
            const auto& other = events[c].position;
            everywhere = !other.empty() && std::llabs(other[at(nearest(other, p))] - p) <= tolerance;
        }
        if (everywhere)
            out.push_back(p);
    }
    return out;
}

struct Grid {
    Index L = 32;                // buffer length
    std::vector<Index> residues; // the two fullest bins of position % L, sorted
    double confidence = 0.0;     // their share relative to a uniform spread

    bool onGrid(Index p) const { return std::find(residues.begin(), residues.end(), p % L) != residues.end(); }
};

// infer_grid(): the buffer length whose two fullest residue bins hold the largest share of events.
Grid inferGrid(const std::vector<Index>& positions) {
    Grid best;
    if (positions.empty())
        return best;
    double fmax = 0.0;
    std::vector<Grid> grids;
    std::vector<double> shares;
    for (Index L : {32, 64, 128, 256, 512}) {
        std::vector<Index> histogram(at(L), 0);
        for (Index p : positions)
            ++histogram[at(p % L)];
        // Equal counts are common, so which bins come out on top depends on NumPy's sort order.
        const std::vector<Index> order = argsort(histogram);
        const Index first = order[at(L - 1)], second = order[at(L - 2)];
        const double share = static_cast<double>(histogram[at(first)] + histogram[at(second)]) /
                             static_cast<double>(positions.size());
        grids.push_back(Grid{L, {std::min(first, second), std::max(first, second)}, share / (2.0 / static_cast<double>(L))});
        shares.push_back(share);
        fmax = std::max(fmax, share);
    }
    for (std::size_t i = 0; i < grids.size(); ++i)
        if (shares[i] >= 0.8 * fmax) // the largest such L wins
            best = grids[i];
    return best;
}

// build_seam_list(): clusters of events seen on two channels at once, or on one channel, on the
// grid and strong enough.
std::vector<Index> seamPositions(const std::vector<Events>& events, const Grid& grid) {
    std::vector<Index> all;
    for (const Events& e : events)
        all.insert(all.end(), e.position.begin(), e.position.end());
    std::sort(all.begin(), all.end());
    std::vector<Index> rows;
    for (std::size_t i = 0; i < all.size();) {
        const Index p = all[i];
        for (++i; i < all.size() && all[i] - all[i - 1] <= tolerance; ++i) {
        }
        int tracks = 0;
        double strongest = 0.0;
        for (const Events& e : events) {
            if (e.position.empty())
                continue;
            const Index j = nearest(e.position, p);
            if (std::llabs(e.position[at(j)] - p) <= tolerance) {
                ++tracks;
                strongest = std::max(strongest, e.strength[at(j)]);
            }
        }
        if (tracks >= 2 || (grid.onGrid(p) && strongest > singleMinStrength))
            rows.push_back(p);
    }
    return rows;
}

// step_ratio(): the sample-to-sample step at p over the local median step.
double stepRatio(const Vec& x, Index p) {
    if (!(0 < p && p < len(x)))
        return 0.0;
    const Index lo = std::max<Index>(0, p - 1024), hi = std::min(len(x), p + 1024);
    Vec d1(at(hi - lo - 1));
    for (Index i = lo; i + 1 < hi; ++i)
        d1[at(i - lo)] = std::fabs(x[at(i + 1)] - x[at(i)]);
    return std::fabs(x[at(p)] - x[at(p - 1)]) / (median(std::move(d1)) + 1e-12);
}

struct Seam {
    Index gap = gapDefault; // samples to replace when the warp is not possible
    Index za = 0, zb = 0;   // discard zone, za == zb for a clean splice
    bool force = false;     // skip the warp and interpolate
};
using Seams = std::map<Index, Seam>;

// Python's round(value, 2): the reference keeps the grid confidence rounded between passes.
double roundTwoDecimals(double value) {
    char text[64];
    std::snprintf(text, sizeof text, "%.2f", value);
    return std::strtod(text, nullptr);
}

// detect_seams(). On return grid.confidence is rounded, as the later passes compare it.
Seams detectSeams(const Audio& channels, Grid& grid) {
    std::vector<Events> events;
    for (const Vec& x : channels)
        events.push_back(detect(x));
    if (channels.size() > 1) {
        // Simultaneous events across channels are strong evidence on their own.
        grid = inferGrid(coincident(events));
    } else {
        // Mono: ordinary transients dilute the residues, so only strong candidates vote. A grid
        // that still is not concentrated is dropped rather than guessed.
        std::vector<Index> strong;
        for (std::size_t i = 0; i < events[0].position.size(); ++i)
            if (events[0].strength[i] >= gridStrengthMin)
                strong.push_back(events[0].position[i]);
        grid = inferGrid(strong);
        if (grid.confidence < gridConfidenceMin) {
            grid.residues.clear();
            grid.confidence = 0.0;
        }
    }
    const bool confident = grid.confidence >= gridConfidenceMin;
    Seams seams;
    for (Index p : seamPositions(events, grid)) {
        Seam seam;
        for (const Vec& x : channels)
            if (stepRatio(x, p) > bigStep)
                seam.gap = gapBig;
        // cut_of(): on a trusted grid the detector fires one sample before the first sample of
        // the right side. Without one, a small gap is left instead of assuming a clean splice.
        Index cut = p;
        if (confident && grid.residues.size() >= 2 && p % grid.L == grid.residues.front())
            cut = p + 1;
        const Index margin = confident ? 0 : 2;
        seam.za = cut - margin;
        seam.zb = cut + margin;
        seams[p] = seam;
    }
    grid.confidence = roundTwoDecimals(grid.confidence);
    return seams;
}

// ---------------------------------------------------------------------------------------------
// phase_warp: phase-aligned patching of one seam.
// ---------------------------------------------------------------------------------------------

namespace warp {

const double voicedThreshold = 0.60, periodTolerance = 0.15;
const double rhoMin = 0.45;       // lower bound of the two-way correlation at the chosen shift
const double matchPeriods = 0.75; // length of the phase-matching window, in periods
const double rateMax = 0.03;      // target bound on the warp's rate deviation
const double rateHard = 0.05;     // above this the seam is not warped
const Index widthMin = 720, widthMax = 6000, widthAvailableMin = 360;
const Index crossfadeMin = 48, crossfadeMax = 160, crossfadeMargin = 24;
const Index extensionFade = 64, minHole = 32;
const double shiftMaxPeriods = 0.80;
const Index shiftAbsMax = 380;
const Index oneSidedRoom = 500;    // clean samples a one-sided warp needs on the side that stays
const double followShift = 4;      // a track this close to the dominant shift adopts it
const double followLevelDb = 10.0; // an unvoiced track this far below the dominant one follows it
const double guardAbsolute = 15.0, guardRelative = 2.5;
const Index sincHalf = 16;
const Index fillContext = 4096; // unwarped context on each side of a small hole
const Index need = 1024 + static_cast<Index>(12.5 * 48) + 8;
const double periodSafety = 1.5;

// sinc_interp(): x at the real positions t, by a 32-tap Kaiser-windowed sinc.
Vec sincInterp(const Vec& x, const Vec& t) {
    static const double i0Nine = besselI0(9.0);
    Vec out(t.size());
    double h[2 * sincHalf], taps[2 * sincHalf];
    for (std::size_t n = 0; n < t.size(); ++n) {
        const double floorT = std::floor(t[n]);
        const auto i = static_cast<Index>(floorT);
        const double f = t[n] - floorT;
        for (Index j = 0; j < 2 * sincHalf; ++j) {
            const double arg = static_cast<double>(j - sincHalf + 1) - f;
            const double ratio = arg / static_cast<double>(sincHalf);
            const double w = besselI0(9.0 * std::sqrt(clip(1 - ratio * ratio, 0, 1))) / i0Nine;
            const double y = pi * (arg == 0 ? 1.0e-20 : arg);
            h[j] = std::sin(y) / y * w;
            taps[j] = glitch::at(x, i + j - sincHalf + 1);
        }
        const double total = sum(h, 2 * sincHalf);
        for (double& value : h)
            value /= total;
        // The summation order of numpy.einsum("ij,ij->i") on two-lane SIMD: far from the seam
        // the result is the input sample or one ulp off it, and that decides where a fix starts.
        double lane[2] = {0.0, 0.0};
        for (int base = 0; base < 2 * sincHalf; base += 8)
            for (int pair = 3; pair >= 0; --pair)
                for (int k = 0; k < 2; ++k)
                    lane[k] = taps[base + 2 * pair + k] * h[base + 2 * pair + k] + lane[k];
        out[n] = 0.0 + (lane[0] + lane[1]);
    }
    return out;
}

// _ar_extrap(): n samples predicted past the end of seg, so the sinc taps at the seam never
// read across to the other side.
Vec arExtrapolate(const Vec& seg, Index n) {
    const Index order = 32;
    const Vec flat(at(n), glitch::at(seg, -1));
    if (len(seg) <= order)
        return flat;
    const double m = mean(seg);
    Vec v = seg;
    for (auto& value : v)
        value -= m;
    Vec r = autocorrelation(v, order);
    if (r[0] <= 0)
        return flat;
    r[0] *= 1.0001;
    const auto a = solveToeplitz(Vec(r.begin(), r.end() - 1), Vec(r.begin() + 1, r.end()));
    if (!a)
        return flat;
    Vec buf(v.end() - order, v.end());
    for (Index i = 0; i < n; ++i) {
        double acc = 0.0;
        for (Index k = 0; k < order; ++k)
            acc += (*a)[at(k)] * buf[buf.size() - 1 - at(k)];
        buf.push_back(acc);
    }
    Vec out(buf.begin() + order, buf.end());
    for (auto& value : out)
        value += m;
    const bool ok = allFinite(out) && maxAbs(out) < 4 * (maxAbs(slice(seg, -256, len(seg))) + 1e-9);
    return ok ? out : flat;
}

struct Analysis {
    bool confident = false; // both sides voiced with matching periods, and a clear phase offset
    Index PL = 0, PR = 0;
    double rL = 0, rR = 0, level = -99.0, shift = 0;
};

// estimate_shift() and choose_shift(): the delay of the right side that puts it in phase with
// the left. Each side is extended periodically across the seam and correlated with the other.
void chooseShift(const Vec& x, Index za, Index zb, Analysis& an) {
    const Index PL = an.PL, PR = an.PR;
    const Index P = pyround(static_cast<double>(PL + PR) / 2);
    const Index h = pyround(matchPeriods * static_cast<double>(P));
    const Index smax = static_cast<Index>(std::min(std::max(shiftMaxPeriods * static_cast<double>(P),
                                                            static_cast<double>(zb - za) + 0.6 * static_cast<double>(P)),
                                                   static_cast<double>(shiftAbsMax))) + 2;
    const Vec segR = slice(x, zb, zb + h), segL = slice(x, za - h, za);
    if (len(segR) != h || len(segL) != h)
        throw PyError("matching window outside the signal");
    // The left side continued past za with period PL, over every position the right window can
    // reach, and the right side continued back from zb with period PR likewise.
    const Index span = h + 2 * smax;
    Vec fromLeft(at(span)), fromRight(at(span));
    for (Index i = 0; i < span; ++i) {
        const Index uL = zb - smax + i, uR = za - h - smax + i;
        fromLeft[at(i)] = uL < za ? glitch::at(x, std::min(uL, za - 1)) : glitch::at(x, za - PL + floorMod(uL - za, PL));
        fromRight[at(i)] = uR >= zb ? glitch::at(x, std::max(uR, zb)) : glitch::at(x, zb + floorMod(uR - zb, PR));
    }
    const double energyR = dot(segR, segR), energyL = dot(segL, segL);
    auto ncc = [&](const Vec& seg, double energy, const double* other) {
        return dot(seg.data(), other, at(h)) / std::sqrt(energy * dot(other, other, at(h)) + 1e-30);
    };
    Vec rho(at(2 * smax + 1));
    for (Index s = -smax; s <= smax; ++s)
        rho[at(s + smax)] = 0.5 * (ncc(segR, energyR, fromLeft.data() + (s + smax)) + ncc(segL, energyL, fromRight.data() + (smax - s)));

    // Among the local maxima within 0.03 of the best, the one that costs the least hole plus warp.
    const Index count = len(rho), kmax = argmax(rho), dead = zb - za;
    Index best = -1;
    double bestCost = 0.0;
    for (Index k = 0; k < count; ++k) {
        if (!(rho[at(k)] >= rho[at(kmax)] - 0.03))
            continue;
        if (!((k == 0 || rho[at(k)] >= rho[at(k - 1)]) && (k == count - 1 || rho[at(k)] >= rho[at(k + 1)])))
            continue;
        const Index s = k - smax;
        const double cost = static_cast<double>(std::max<Index>(0, dead + s)) + 1.0 * static_cast<double>(std::llabs(s));
        if (best < 0 || cost < bestCost)
            best = k, bestCost = cost;
    }
    if (best < 0)
        best = kmax;
    double s = static_cast<double>(best - smax);
    if (0 < best && best < count - 1) {
        const double y0 = rho[at(best - 1)], y1 = rho[at(best)], y2 = rho[at(best + 1)];
        const double den = y0 - 2 * y1 + y2;
        if (den < 0)
            s += clip(0.5 * (y0 - y2) / den, -0.5, 0.5);
    }
    an.shift = s;
    an.confident = rho[at(best)] >= rhoMin;
}

// analyse_track().
Analysis analyseTrack(const Vec& x, Index za, Index zb, int sr) {
    const Index lmin = pyround(2.5 * 1e-3 * sr), lmax = pyround(12.5 * 1e-3 * sr);
    const PitchSide left = analysePitch(slice(x, za - need, za), lmin, lmax);
    const PitchSide right = analysePitch(reversed(slice(x, zb, zb + need)), lmin, lmax);
    Analysis an;
    an.PL = left.period, an.PR = right.period;
    an.rL = left.rmax, an.rR = right.rmax;
    an.level = 10 * std::log10(meanSquare(concat(slice(x, za - 1024, za), slice(x, zb, zb + 1024))) + 1e-14);
    if (an.rL < voicedThreshold || an.rR < voicedThreshold ||
        static_cast<double>(std::llabs(an.PL - an.PR)) / static_cast<double>(std::min(an.PL, an.PR)) > periodTolerance)
        return an;
    chooseShift(x, za, zb, an);
    return an;
}

struct Side {
    Index start = 0; // output position of y[0]
    Vec y;
};

// _warp_side(): the W known samples next to `edge` shifted smoothly by D, nothing beyond W.
// Left: the data is x[:edge] and y ends at the end of the shifted data.
// Right: the data is x[edge:] and y starts at the start of the shifted data.
Side warpSide(const Vec& x, Index edge, Index W, double D, bool left) {
    if (W <= 0) { // not warped: the original samples
        const Index K = 2048;
        return left ? Side{edge - K, slice(x, edge - K, edge)} : Side{edge, slice(x, edge, edge + K + 1)};
    }
    if (left) {
        const double u1 = static_cast<double>(edge - 1) + std::min(D, 0.0);
        const auto u0 = static_cast<Index>(std::floor(u1 - static_cast<double>(W)));
        const auto end = static_cast<Index>(std::floor(static_cast<double>(edge - 1) + D));
        const Index base = u0 - sincHalf - 2;
        Vec t(at(std::max<Index>(end + 1 - u0, 0)));
        for (Index u = u0; u <= end; ++u) {
            double r = clip((static_cast<double>(u) - static_cast<double>(u0)) / (u1 - static_cast<double>(u0)), 0, 1);
            r = 0.5 - 0.5 * std::cos(pi * r);
            t[at(u - u0)] = std::min(static_cast<double>(u) - D * r, static_cast<double>(edge) - 1.0) - static_cast<double>(base);
        }
        const Vec pad = concat(slice(x, base, edge), arExtrapolate(slice(x, edge - 1024, edge), sincHalf + 1));
        return {u0, sincInterp(pad, t)};
    }
    const double u1 = static_cast<double>(edge) + std::max(D, 0.0);
    const auto beg = static_cast<Index>(std::ceil(static_cast<double>(edge) + D));
    const auto uend = static_cast<Index>(std::ceil(u1 + static_cast<double>(W)));
    const Index off = edge - sincHalf - 1;
    Vec t(at(std::max<Index>(uend + 1 - beg, 0)));
    for (Index u = beg; u <= uend; ++u) {
        double r = clip((static_cast<double>(uend) - static_cast<double>(u)) / (static_cast<double>(uend) - u1), 0, 1);
        r = 0.5 - 0.5 * std::cos(pi * r);
        t[at(u - beg)] = std::max(static_cast<double>(u) - D * r, static_cast<double>(edge)) - static_cast<double>(off);
    }
    const Vec pad = concat(reversed(arExtrapolate(reversed(slice(x, edge, edge + 1024)), sincHalf + 1)),
                           slice(x, edge, uend + sincHalf + 4));
    return {beg, sincInterp(pad, t)};
}

struct Plan {
    Index WL = 0, WR = 0;  // warp width on each side, 0 leaves that side alone
    double DL = 0, DR = 0; // shift of the left and right content at the seam
};

// plan_warp(): how the shift s is spread over the two sides. Nothing when there is too little
// room, the rate would be audible, or a warped side is narrower than its pitch period allows:
// the periodic extension in render() needs a warp clearly wider than one period, or none.
std::optional<Plan> planWarp(double s, Index availableL, Index availableR, Index PL, Index PR, Index roomL, Index roomR) {
    const bool okL = availableL >= widthAvailableMin, okR = availableR >= widthAvailableMin;
    if (!okL && !okR)
        return std::nullopt;
    if ((!okL && roomL < oneSidedRoom) || (!okR && roomR < oneSidedRoom))
        return std::nullopt;
    Plan plan;
    if (okL && okR) {
        const auto Wn = static_cast<Index>(clip(std::fabs(s) / 2 * (pi / 2) / rateMax, widthMin, widthMax));
        plan.WL = std::min(Wn, availableL);
        plan.WR = std::min(Wn, availableR);
        // A limited side hands its share to the other one.
        if (plan.WL < Wn && availableR > plan.WR)
            plan.WR = std::min({2 * Wn - plan.WL, availableR, widthMax});
        if (plan.WR < Wn && availableL > plan.WL)
            plan.WL = std::min({2 * Wn - plan.WR, availableL, widthMax});
    } else {
        const auto Wn = static_cast<Index>(clip(std::fabs(s) * (pi / 2) / rateMax, widthMin, widthMax));
        plan.WL = okL ? std::min(Wn, availableL) : 0;
        plan.WR = okR ? std::min(Wn, availableR) : 0;
    }
    if (0 < plan.WL && static_cast<double>(plan.WL) < static_cast<double>(PL) * periodSafety + 32)
        return std::nullopt;
    if (0 < plan.WR && static_cast<double>(plan.WR) < static_cast<double>(PR) * periodSafety + 32)
        return std::nullopt;
    const double rate = std::fabs(s) * (pi / 2) / static_cast<double>(plan.WL + plan.WR);
    if (rate > rateHard)
        return std::nullopt;
    const double share = static_cast<double>(plan.WL) / static_cast<double>(plan.WL + plan.WR);
    plan.DL = -share * s;
    plan.DR = (1 - share) * s;
    return plan;
}

struct Patch {
    Index lo = 0; // position of y[0]
    Vec y;
    Index junctionLo = 0, junctionHi = 0;
};

// numpy.polyfit(x0 + arange(8), e, 1): slope and intercept of the line through eight points.
void fitLine(double x0, const double* e, double& slope, double& intercept) {
    double meanX = 0.0, meanE = 0.0;
    for (int i = 0; i < 8; ++i)
        meanX += x0 + i, meanE += e[i];
    meanX /= 8, meanE /= 8;
    double sxx = 0.0, sxe = 0.0;
    for (int i = 0; i < 8; ++i) {
        const double dx = x0 + i - meanX;
        sxx += dx * dx;
        sxe += dx * (e[i] - meanE);
    }
    slope = sxe / sxx;
    intercept = meanE - slope * meanX;
}

// render(): warps both sides and joins them. After the warp the sides are in phase: where they
// overlap they are crossfaded at the best position, where a small hole remains the selector fills it.
Patch render(const Vec& x, Index za, Index zb, int sr, Index PL, Index PR, const Plan& plan) {
    const double P = 0.5 * static_cast<double>(PL + PR);
    const Side L = warpSide(x, za, plan.WL, plan.DL, true), R = warpSide(x, zb, plan.WR, plan.DR, false);
    const Vec& yL = L.y;
    const Vec& yR = R.y;
    const Index u0L = L.start, bR = R.start;
    const Index eL = u0L + len(yL) - 1, uendR = bR + len(yR) - 1;
    const auto Wx0 = static_cast<Index>(clip(0.35 * P, crossfadeMin, crossfadeMax));
    const Index m = crossfadeMargin;
    const Index hole = bR - (eL + 1); // > 0: a small hole, < 0: both sides have data
    Index Wx, g0, g1;
    bool search = false;
    if (hole >= 0) {
        Wx = hole + 2 * m, g0 = eL + 1 - m, g1 = bR + m;
    } else if (-hole >= Wx0) {
        Wx = Wx0, g0 = bR, g1 = eL + 1, search = true;
    } else {
        Wx = std::max(-hole + 2 * m, crossfadeMin);
        g0 = bR - (Wx + hole) / 2, g1 = g0 + Wx;
    }
    const Index n = g1 - g0;

    // Each side continued periodically across the junction, with a value and slope correction at
    // the start of the extension so one period to the next does not step.
    auto fade = [](double d) {
        return d < extensionFade ? 0.5 + 0.5 * std::cos(pi * clip(d, 0, extensionFade) / extensionFade) : 0.0;
    };
    Vec A(at(std::max<Index>(n, 0))), B(A.size());
    bool extendsL = false, extendsR = false;
    for (Index i = 0; i < n; ++i) {
        const Index u = g0 + i;
        A[at(i)] = glitch::at(yL, u - PL * ((std::max<Index>(u - eL, 0) + PL - 1) / PL) - u0L);
        B[at(i)] = glitch::at(yR, u + PR * ((std::max<Index>(bR - u, 0) + PR - 1) / PR) - bR);
        extendsL = extendsL || u > eL;
        extendsR = extendsR || u < bR;
    }
    if (extendsL) {
        if (len(yL) < 8 + PL)
            throw PyError("warped side shorter than its pitch period");
        double e[8], slope, intercept;
        for (Index i = 0; i < 8; ++i)
            e[i] = yL[at(len(yL) - 8 + i)] - yL[at(len(yL) - 8 - PL + i)];
        fitLine(-7, e, slope, intercept);
        const double bound = std::fabs(intercept) / 8;
        for (Index i = 0; i < n; ++i) {
            const auto d = static_cast<double>(g0 + i - eL);
            if (d > 0)
                A[at(i)] += (intercept + clip(slope, -bound, bound) * d) * fade(d);
        }
    }
    if (extendsR) {
        if (len(yR) < 8 + PR)
            throw PyError("warped side shorter than its pitch period");
        double e[8], slope, intercept;
        for (Index i = 0; i < 8; ++i)
            e[i] = yR[at(i)] - yR[at(PR + i)];
        fitLine(0, e, slope, intercept);
        const double bound = std::fabs(intercept) / 8;
        for (Index i = 0; i < n; ++i) {
            const auto d = static_cast<double>(bR - (g0 + i));
            if (d > 0)
                B[at(i)] += (intercept - clip(slope, -bound, bound) * d) * fade(d);
        }
    }

    const Vec wr = raised(Wx);
    Index st = 0;
    if (search) {
        // Within the overlap: where the two sides differ least, with a pull towards the middle.
        Vec ww(at(Wx)), diff(at(n));
        for (Index i = 0; i < Wx; ++i)
            ww[at(i)] = wr[at(i)] * (1 - wr[at(i)]);
        for (Index i = 0; i < n; ++i)
            diff[at(i)] = (A[at(i)] - B[at(i)]) * (A[at(i)] - B[at(i)]);
        Vec cost = correlateValid(diff, ww);
        const double mid = static_cast<double>(n - Wx) / 2;
        for (Index k = 0; k < len(cost); ++k) {
            const double q = std::fabs(static_cast<double>(k) - mid) / std::max(P, 1.0);
            cost[at(k)] = cost[at(k)] * (1 + 0.5 * (q * q));
        }
        st = argmin(cost);
    }
    if (n < 0 || st + Wx > n)
        throw PyError("crossfade longer than the junction");

    Patch patch;
    patch.lo = u0L;
    const Index lo = u0L, hi = uendR + 1;
    Vec& y = patch.y;
    y.assign(at(std::max<Index>(hi - lo, 0)), 0.0);
    Vec junction(at(n));
    for (Index i = 0; i < n; ++i) {
        const double w = i < st ? 0.0 : (i < st + Wx ? wr[at(i - st)] : 1.0);
        junction[at(i)] = (1 - w) * A[at(i)] + w * B[at(i)];
    }
    assignSlice(y, 0, g0 - lo, slice(yL, 0, g0 - u0L));
    assignSlice(y, g0 - lo, g1 - lo, junction);
    assignSlice(y, g1 - lo, len(y), slice(yR, g1 - bR, len(yR)));
    patch.junctionLo = g0 + st;
    patch.junctionHi = g0 + st + Wx;

    if (hole >= 0) {
        // The selector fills the hole, with the crossfade above as one more candidate.
        Index ha = eL + 1, hb = bR;
        if (hb - ha < minHole) {
            const Index extra = minHole - (hb - ha);
            ha -= extra / 2;
            hb += extra - extra / 2;
        }
        const Index CT = fillContext;
        Vec z = slice(x, lo - CT, hi + CT);
        const Vec keptL = slice(yL, 0, ha - u0L), keptR = slice(yR, hb - bR, len(yR));
        assignSlice(z, CT, CT + (ha - lo), keptL);
        assignSlice(z, CT + (hb - lo), CT + len(y), keptR);
        fillSlice(z, CT + (ha - lo), CT + (hb - lo), std::nan(""));
        const Vec crossfade = slice(y, ha - lo, hb - lo);
        const Vec filled = ensembleFill(z, CT + ha - lo, CT + hb - lo, sr, &crossfade);
        assignSlice(y, 0, ha - lo, keptL);
        assignSlice(y, hb - lo, len(y), keptR);
        assignSlice(y, ha - lo, hb - lo, filled);
        patch.junctionLo = ha;
        patch.junctionHi = hb;
    }
    return patch;
}

// _guard_ok(): the second difference at the junction must not clearly exceed its natural level
// farther out in the same warp zone.
bool guardOk(const Patch& patch) {
    const Vec d2 = secondDifference(patch.y);
    const double middle = median(d2);
    const double scale = 1e-12 > middle ? 1e-12 : middle;
    const Index j0 = std::max<Index>(patch.junctionLo - patch.lo - 12, 1);
    const Index j1 = std::min(patch.junctionHi - patch.lo + 12, len(d2) - 1);
    const double junction = maxOf(slice(d2, j0, j1)) / scale;
    const Vec far = concat(slice(d2, 0, std::max<Index>(j0 - 200, 1)), slice(d2, j1 + 200, len(d2)));
    const double reference = len(far) > 500 ? glitch::percentile(far, 99.9) / scale : 8.0;
    return junction <= std::max(guardAbsolute, guardRelative * reference);
}

// fallback_fill() over the windows of a group, each on the result of the one before.
Patch fallback(const Vec& x, const std::vector<std::pair<Index, Index>>& subs, int sr) {
    const Index lo0 = subs.front().first, hi0 = subs.back().second;
    const Index o = std::max<Index>(lo0 - 20000, 0);
    Vec xx = slice(x, o, hi0 + 20000);
    for (const auto& [a, b] : subs) {
        const Index la = a - o, lb = b - o;
        const Index o2 = std::max<Index>(la - 16384, 0);
        Vec ctx = slice(xx, o2, lb + 16384);
        fillSlice(ctx, la - o2, lb - o2, std::nan(""));
        assignSlice(xx, la, lb, ensembleFill(ctx, la - o2, lb - o2, sr));
    }
    return {lo0, slice(xx, lo0 - o, hi0 - o), 0, 0};
}

// repair_joint(): one patch per track. Tracks of the same source share one time map, so their
// phase relationship survives: a track follows the dominant track's shift when its own is close,
// or when it is unvoiced and far below it.
std::vector<Patch> repairJoint(const Audio& X, Index za, Index zb, const std::vector<std::pair<Index, Index>>& subs, int sr,
                               Index availableL, Index availableR, Index roomL, Index roomR, bool forceFallback) {
    std::vector<Analysis> analyses(X.size());
    if (!forceFallback)
        for (std::size_t t = 0; t < X.size(); ++t)
            analyses[t] = analyseTrack(X[t], za, zb, sr);
    const Analysis* dominant = nullptr;
    for (const Analysis& an : analyses)
        if (an.confident && (!dominant || an.level > dominant->level))
            dominant = &an;

    std::vector<Patch> out;
    for (std::size_t t = 0; t < X.size(); ++t) {
        const Vec& x = X[t];
        const Analysis& an = analyses[t];
        bool warped = false;
        double s = 0;
        Index PL = 0, PR = 0;
        if (dominant) {
            if (an.confident) {
                warped = true;
                s = (&an != dominant && std::fabs(an.shift - dominant->shift) <= followShift) ? dominant->shift : an.shift;
                PL = an.PL, PR = an.PR;
            } else if (an.level <= dominant->level - followLevelDb && std::min(an.rL, an.rR) < voicedThreshold) {
                warped = true;
                s = dominant->shift, PL = dominant->PL, PR = dominant->PR;
            }
        }
        std::optional<Patch> patch;
        if (warped) {
            if (const auto plan = planWarp(s, availableL, availableR, PL, PR, roomL, roomR)) {
                Patch rendered = render(x, za, zb, sr, PL, PR, *plan);
                if (allFinite(rendered.y) && guardOk(rendered)) {
                    // An unwarped side reports only the range that changed.
                    if (plan->WL == 0) {
                        const Index cut = std::max<Index>(rendered.junctionLo - 16 - rendered.lo, 0);
                        rendered.y = slice(rendered.y, cut, len(rendered.y));
                        rendered.lo += cut;
                    }
                    if (plan->WR == 0) {
                        const Index cut = std::max<Index>(rendered.lo + len(rendered.y) - (rendered.junctionHi + 16), 0);
                        rendered.y = slice(rendered.y, 0, len(rendered.y) - cut);
                    }
                    patch = std::move(rendered);
                }
            }
        }
        out.push_back(patch ? std::move(*patch) : fallback(x, subs, sr));
    }
    return out;
}

} // namespace warp

// ---------------------------------------------------------------------------------------------
// declick: groups of seams, the repair passes and the residual check.
// ---------------------------------------------------------------------------------------------

const int maxPass = 4;
const Index clusterMargin = 330; // seams closer than this are one discard zone, solved at once
const Index residualNear = 200;  // a residual event this close to a group belongs to it
const Index maxGap = 960;

struct Group {
    Index za = 0, zb = 0, a = 0, b = 0;
    std::vector<std::pair<Index, Index>> subs; // windows the fallback interpolates, in order
    std::vector<Index> positions;
    bool force = false;
};

// merge_groups(): nearby or overlapping windows [za - gap / 2, zb + gap / 2) become one group.
std::vector<Group> mergeGroups(const Seams& seams) {
    std::vector<Group> groups;
    for (const auto& [p, s] : seams) {
        const Index half = s.gap / 2;
        const Index a = std::min(s.za - half, s.za - 1);
        Index b = std::max(s.zb + half, s.zb + 1);
        if (b - a < s.gap)
            b = a + s.gap;
        if (!groups.empty() && a <= groups.back().zb + clusterMargin) {
            Group& g = groups.back();
            g.zb = std::max(g.zb, s.zb);
            g.b = std::max(g.b, b);
        } else {
            groups.push_back(Group{s.za, s.zb, a, b, {}, {}, false});
        }
        groups.back().subs.emplace_back(a, b);
        groups.back().positions.push_back(p);
        groups.back().force = groups.back().force || s.force;
    }
    return groups;
}

// run_pass(): every group repaired in turn on a copy of the input. Later groups see earlier repairs.
Audio runPass(const Audio& X, const std::vector<Group>& groups, int sr, const std::function<void(double)>& onGroup) {
    Audio Y = X;
    const Index length = len(Y[0]);
    const Index never = -1000000000LL;
    Index previousEnd = never;
    for (std::size_t gi = 0; gi < groups.size(); ++gi) {
        onGroup(static_cast<double>(gi) / static_cast<double>(groups.size()));
        const Group& g = groups[gi];
        const Index roomL = g.za - std::max(previousEnd, gi ? groups[gi - 1].zb : never);
        const Index roomR = (gi + 1 < groups.size() ? groups[gi + 1].za : 1000000000000LL) - g.zb;
        Index availableL = roomL - 32, availableR = floorDiv(roomR, 2) - 32;
        // Too little room means no warp on that side at all: a warp window shorter than the pitch
        // period would make the periodic extension read out of bounds.
        const Index tight = 2 * (warp::widthAvailableMin + 32) + 64;
        if (roomR < tight)
            availableR = 0;
        if (roomL < tight)
            availableL = 0;
        Index end = g.b;
        if (g.za - warp::need - warp::widthMax < 0 || g.zb + warp::need + warp::widthMax > length) {
            // Too close to the start or end of the file to analyse: interpolate the window.
            for (Vec& y : Y) {
                const Index o = std::max<Index>(g.a - 16384, 0);
                Vec ctx = slice(y, o, g.b + 16384);
                fillSlice(ctx, g.a - o, g.b - o, std::nan(""));
                assignSlice(y, g.a, g.b, ensembleFill(ctx, g.a - o, g.b - o, sr));
            }
        } else {
            const std::vector<warp::Patch> patches =
                warp::repairJoint(Y, g.za, g.zb, g.subs, sr, std::max<Index>(availableL, 0), std::max<Index>(availableR, 0),
                                  std::max<Index>(roomL, 0), std::max<Index>(roomR, 0), g.force);
            for (std::size_t t = 0; t < Y.size(); ++t) {
                assignSlice(Y[t], patches[t].lo, patches[t].lo + len(patches[t].y), patches[t].y);
                end = std::max(end, patches[t].lo + len(patches[t].y));
            }
        }
        previousEnd = end;
    }
    return Y;
}

// repair_file(): up to four passes, each from the original audio with the seam list the pass
// before left. A residual at a warped group sends it to the fallback, a residual at a fallback
// group widens its window, and a new event on a trusted grid becomes a seam of its own.
Audio repairFile(const Audio& channels, int sr, Seams seams, const Grid& grid, const Progress& progress) {
    Audio Y = channels;
    for (int pass = 1; pass <= maxPass; ++pass) {
        const std::vector<Group> groups = mergeGroups(seams);
        Y = runPass(channels, groups, sr,
                    [&](double done) { report(progress, (5 + 94 * ((pass - 1 + done) / maxPass)) / 100); });

        std::vector<Events> events;
        for (const Vec& y : Y)
            events.push_back(detect(y));
        const std::vector<Index> residual = Y.size() > 1 ? coincident(events) : seamPositions(events, grid);
        int changed = 0;
        for (Index t : residual) {
            const Group* hit = nullptr;
            Index hitDistance = 0;
            for (const Group& g : groups) {
                if (!(g.za - residualNear <= t && t <= g.zb + residualNear))
                    continue;
                const Index distance = std::min(std::llabs(g.za - t), std::llabs(g.zb - t));
                if (!hit || distance < hitDistance)
                    hit = &g, hitDistance = distance;
            }
            if (hit && !hit->force) {
                // Warped last time and still audible: the safe path is more reliable than widening.
                for (Index p : hit->positions)
                    seams[p].force = true;
                ++changed;
            } else if (hit) {
                Index key = hit->positions.front();
                for (Index p : hit->positions)
                    if (std::llabs(p - t) < std::llabs(key - t))
                        key = p;
                Seam& s = seams[key];
                if (s.gap < maxGap) {
                    const Index extra = std::min(s.gap / 2, (maxGap - s.gap) / 2);
                    s.gap += 2 * extra;
                    s.za -= extra;
                    s.zb += extra;
                    ++changed;
                }
            } else if (grid.onGrid(t) && grid.confidence >= gridConfidenceMin) {
                seams[t] = Seam{gapDefault, t, t, false};
                ++changed;
            }
        }
        if (changed == 0)
            break;
    }
    return Y;
}

// changed_regions(): every sample that differs on any channel, gaps of up to 64 samples joined.
std::vector<Fix> changedRegions(const Audio& before, const Audio& after) {
    std::vector<Fix> fixes;
    const Index length = len(before[0]);
    Index first = -1, last = -1;
    for (Index i = 0; i < length; ++i) {
        bool differs = false;
        for (std::size_t c = 0; c < before.size() && !differs; ++c)
            differs = before[c][at(i)] != after[c][at(i)];
        if (!differs)
            continue;
        if (first >= 0 && i - last > 64) {
            fixes.push_back(Fix{first, last + 1, -1, "seam"});
            first = i;
        } else if (first < 0) {
            first = i;
        }
        last = i;
    }
    if (first >= 0)
        fixes.push_back(Fix{first, last + 1, -1, "seam"});
    return fixes;
}

} // namespace

Result repairGlitch(const Audio& audio, int sr, const Audio& source, const Progress& progress) {
    Result result;
    result.audio = audio;
    if (audio.empty())
        return result;
    report(progress, 0.0);
    // Declip can smooth the step the detector looks for, so the seams come from the chain input.
    Grid grid;
    const Seams seams = detectSeams(source.empty() ? audio : source, grid);
    report(progress, 0.05);
    result.audio = repairFile(audio, sr, seams, grid, progress);
    result.fixes = changedRegions(audio, result.audio);
    report(progress, 1.0);
    return result;
}

} // namespace afix::core
