#include "GlitchFill.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "Core.h"
#include "GlitchRandom.h"

namespace afix::core::glitch {

namespace {

const double pi = 3.14159265358979323846264338327950288;

std::size_t at(Index i) { return static_cast<std::size_t>(i); }

// numpy.clip(value, low, high): the upper bound wins when the bounds cross.
double clip(double value, double low, double high) { return std::min(std::max(value, low), high); }

// float(np.sqrt(np.mean(v * v)) + 1e-12), the `_rms` helper of the candidates.
double rmsFloor(const Vec& v) { return std::sqrt(meanSquare(v)) + 1e-12; }

Vec removeMean(Vec v) {
    const double m = mean(v);
    for (auto& value : v)
        value -= m;
    return v;
}

// np.concatenate([[1.0], -coef]): the prediction error filter A(z).
Vec errorFilter(const Vec& coef) {
    Vec filter(coef.size() + 1);
    filter[0] = 1.0;
    for (std::size_t i = 0; i < coef.size(); ++i)
        filter[i + 1] = -coef[i];
    return filter;
}

Vec cumulativeSquares(const Vec& x) {
    Vec cs(x.size() + 1);
    cs[0] = 0.0;
    for (std::size_t i = 0; i < x.size(); ++i)
        cs[i + 1] = cs[i] + x[i] * x[i];
    return cs;
}

// ---------------------------------------------------------------------------------------------
// LS-AR interpolation, the baseline every candidate falls back to or blends into.
// ---------------------------------------------------------------------------------------------

// Autocorrelation-method AR fit of the mean-removed segment, as `_ar_coefs` in ar48_ls,
// pitch_wsola and join_smooth. Empty when the segment is silent.
std::optional<Vec> arCoefs(Vec seg, Index order) {
    seg = removeMean(std::move(seg));
    Vec r = autocorrelation(seg, order);
    if (r[0] <= 0)
        return std::nullopt;
    r[0] *= 1.0001;
    auto coef = solveToeplitz(Vec(r.begin(), r.end() - 1), Vec(r.begin() + 1, r.end()));
    if (!coef)
        throw PyError("solve_toeplitz failed");
    return coef;
}

// The Janssen normal equations. The rows of B are the error filter shifted along x[a - P:b + P],
// Bu its columns for the unknown samples [a, b).
struct LsSystem {
    Vec filter; // A, P + 1 taps
    Vec band;   // Bu' Bu is a symmetric band matrix with band[d] on diagonal d
    Vec rhs;    // -B[:, known] @ x[known], one value per row

    // Bu' v for one value per row.
    Vec project(const Vec& rows) const {
        const Index order = len(filter) - 1, gap = len(rhs) - order;
        if (len(rows) != len(rhs))
            throw PyError("shapes not aligned");
        Vec out(at(gap));
        for (Index u = 0; u < gap; ++u)
            out[at(u)] = dot(filter.data(), rows.data() + u, filter.size());
        return out;
    }
};

LsSystem buildSystem(const Vec& x, Index a, Index b, const Vec& filter) {
    const Index order = len(filter) - 1, gap = b - a;
    const Vec seg = slice(x, a - order, b + order);
    if (len(seg) != gap + 2 * order)
        throw PyError("not enough context for the LS-AR system");
    LsSystem system;
    system.filter = filter;
    system.band.resize(at(order + 1));
    for (Index d = 0; d <= order; ++d)
        system.band[at(d)] = dot(filter.data(), filter.data() + d, at(order + 1 - d));
    system.rhs.resize(at(gap + order));
    for (Index i = 0; i < gap + order; ++i) {
        double acc = 0.0;
        for (Index k = 0; k <= order; ++k) {
            const Index column = i + order - k;
            if (column < order || column >= order + gap)
                acc += filter[at(k)] * seg[at(column)];
        }
        system.rhs[at(i)] = -acc;
    }
    return system;
}

Vec linearFill(const Vec& x, Index a, Index b) { return linspaceInside(glitch::at(x, a - 1), glitch::at(x, b), b - a); }

// ar48_ls.fill, and ar_bidir_xfade_ls.ls_fill when `guardFinite` is set.
Vec lsArFill(const Vec& ctx, Index a, Index b, bool guardFinite) {
    Vec x = ctx;
    fillSlice(x, a, b, 0.0);
    const auto coef = arCoefs(concat(slice(x, a - 1536, a), slice(x, b, b + 1536)), 48);
    if (!coef)
        return linearFill(x, a, b);
    const LsSystem system = buildSystem(x, a, b, errorFilter(*coef));
    const BandedCholesky cholesky(system.band, b - a, 1e-9);
    if (!cholesky.ok())
        throw PyError("normal matrix is not positive definite");
    Vec y = cholesky.solve(system.project(system.rhs));
    if (guardFinite && !allFinite(y))
        return linearFill(x, a, b);
    return y;
}

// join_smooth._ls: LS-AR(24) for the unknown samples [a, b) of x, everything else known.
Vec joinFill(const Vec& x, Index a, Index b) {
    const Index order = 24, context = 768;
    const auto coef = arCoefs(concat(slice(x, a - context, a), slice(x, b, b + context)), order);
    if (!coef)
        return slice(x, a, b);
    const LsSystem system = buildSystem(x, a, b, errorFilter(*coef));
    const BandedCholesky cholesky(system.band, b - a, 1e-9);
    if (!cholesky.ok())
        throw PyError("normal matrix is not positive definite");
    return cholesky.solve(system.project(system.rhs));
}

// ---------------------------------------------------------------------------------------------
// Pitch analysis.
// ---------------------------------------------------------------------------------------------

// r[i]: normalised correlation between the last `tpl` samples of seg and the window lmin + i earlier.
Vec lagCorrelation(const Vec& seg, Index tpl, Index lmin, Index lmax) {
    const Index n = len(seg);
    if (n < tpl + lmax)
        throw PyError("context shorter than the template plus the longest lag");
    const Vec t = slice(seg, n - tpl, n);
    const double et = dot(t, t);
    const Vec s = slice(seg, n - tpl - lmax, n);
    const Vec c = correlateValid(s, t); // index j is lag lmax - j
    const Vec cs = cumulativeSquares(s);
    Vec r(at(lmax - lmin + 1));
    for (Index lag = lmin; lag <= lmax; ++lag) {
        const Index j = lmax - lag;
        const double e = cs[at(tpl + j)] - cs[at(j)];
        r[at(lag - lmin)] = c[at(j)] / std::sqrt(et * e + 1e-30);
    }
    return r;
}

// The shortest local maximum within 90 % of the peak, which guards against octave errors.
Index pickLag(const Vec& r, Index lmin, double& rmax) {
    const Index imax = argmax(r);
    rmax = r[at(imax)];
    for (Index i = 1; i + 1 < len(r); ++i)
        if (r[at(i)] >= r[at(i - 1)] && r[at(i)] >= r[at(i + 1)] && r[at(i)] >= 0.90 * rmax)
            return lmin + i;
    return lmin + imax;
}

// Long-template correlation near lag P: the maximum within 6 %.
double correlationAt(const PitchSide& side, Index P) {
    const Index lo = std::max(side.lmin, static_cast<Index>(static_cast<double>(P) * 0.94));
    const Index hi = std::min(side.lmax, static_cast<Index>(static_cast<double>(P) * 1.06) + 1);
    if (hi <= lo)
        return -1.0;
    return maxOf(slice(side.r, lo - side.lmin, hi - side.lmin));
}

} // namespace

PitchSide analysePitch(Vec seg, Index lmin, Index lmax) {
    PitchSide side;
    side.seg = removeMean(std::move(seg));
    side.lmin = lmin;
    side.lmax = lmax;
    side.r = lagCorrelation(side.seg, 1024, lmin, lmax);
    const Index coarse = pickLag(side.r, lmin, side.rmax);
    side.period = refineLag(side, coarse);
    return side;
}

Index refineLag(const PitchSide& side, Index coarse) {
    const auto p0 = static_cast<double>(coarse);
    const auto tpl = static_cast<Index>(clip(1.5 * p0, 160, 1024));
    const Index lo = std::max(side.lmin, static_cast<Index>(p0 * 0.85));
    const Index hi = std::min(side.lmax, static_cast<Index>(p0 * 1.15) + 1);
    if (hi - lo < 2)
        return std::clamp(coarse, side.lmin, side.lmax);
    return lo + argmax(lagCorrelation(side.seg, tpl, lo, hi - 1));
}

namespace {

// ---------------------------------------------------------------------------------------------
// pitch_wsola: pitch-synchronous two-sided waveform substitution.
// ---------------------------------------------------------------------------------------------

// Continues `ctxs` by repeating its last `period` samples. The tail of each copy is overlap-added
// with the tail of the cycle before it, so the copies join without a seam.
Vec periodicExtend(const Vec& ctxs, Index period, Index count, Index overlap) {
    const Index m = len(ctxs);
    Vec y(at(count));
    overlap = std::min(overlap, period / 2);
    const bool blend = overlap > 1 && m >= 2 * period;
    for (Index i = 0; i < count; ++i) {
        const Index j = i % period;
        double value = glitch::at(ctxs, m - period + j);
        if (blend && j >= period - overlap) {
            const double w = 0.5 - 0.5 * std::cos(pi * (static_cast<double>(j - (period - overlap)) + 0.5) /
                                                   static_cast<double>(overlap));
            value = (1.0 - w) * value + w * glitch::at(ctxs, m - 2 * period + j);
        }
        y[at(i)] = value;
    }
    return y;
}

// pitch_wsola._ls_ar: the LS-AR(48) conditional mean, and on request a posterior sample around it.
struct LsArBaseline {
    Vec x; // context with the hole zeroed
    Index a = 0, b = 0;
    Vec left, right, filter;
    std::optional<BandedCholesky> cholesky;
    Vec mean;

    LsArBaseline(const Vec& ctx, Index a_, Index b_) : x(ctx), a(a_), b(b_) {
        fillSlice(x, a, b, 0.0);
        left = slice(x, a - 1536, a);
        right = slice(x, b, b + 1536);
        const auto coef = arCoefs(concat(left, right), 48);
        if (!coef) {
            mean = linearFill(x, a, b);
            return;
        }
        filter = errorFilter(*coef);
        const LsSystem system = buildSystem(x, a, b, filter);
        cholesky.emplace(system.band, b - a, 1e-9);
        if (!cholesky->ok())
            throw PyError("normal matrix is not positive definite");
        mean = cholesky->solve(system.project(system.rhs));
    }

    // The mean plus a draw from the model's posterior, tapered to nothing at the joins.
    Vec sample(NumpyGenerator& rng) const {
        if (!cholesky)
            return mean;
        const Index gap = b - a, order = len(filter) - 1;
        const Vec eL = lfilterFir(filter, removeMean(left)), eR = lfilterFir(filter, removeMean(right));
        const double sig2 = 0.5 * (meanSquare(slice(eL, order, len(eL))) + meanSquare(slice(eR, order, len(eR))));
        Vec z(at(gap));
        for (auto& value : z)
            value = rng.standardNormal();
        Vec samp = cholesky->solveUpper(std::move(z));
        const Index e = std::max<Index>(1, std::min<Index>(24, gap / 4));
        const Vec ramp = raised(e);
        Vec taper(at(gap), 1.0);
        assignSlice(taper, 0, e, ramp);
        for (Index i = 0; i < e; ++i) {
            const Index index = gap - e + i;
            if (index >= 0)
                taper[at(index)] = std::min(taper[at(index)], ramp[at(e - 1 - i)]);
        }
        Vec out(at(gap));
        for (Index i = 0; i < gap; ++i)
            out[at(i)] = mean[at(i)] + samp[at(i)] * std::sqrt(sig2) * taper[at(i)];
        return out;
    }
};

Vec finiteOrZero(Vec v) {
    for (auto& value : v)
        if (!std::isfinite(value))
            value = 0.0;
    return v;
}

} // namespace

Vec fillPitchWsola(const Vec& ctx, Index a, Index b, int sr) {
    const Index gap = b - a;
    const Index lmin = pyround(2.5 * 1e-3 * sr), lmax = pyround(12.5 * 1e-3 * sr);
    const LsArBaseline baseline(ctx, a, b);
    const Vec& x = baseline.x;

    const double rmsL = rmsFloor(slice(x, a - 1024, a)), rmsR = rmsFloor(slice(x, b, b + 1024));
    if (std::isnan(rmsL) || std::isnan(rmsR))
        throw PyError("cannot convert NaN to an integer seed");
    const Vec lsMean = finiteOrZero(baseline.mean);

    const Index need = 1024 + lmax;
    if (a - need - 2 * lmax < 0 || b + need + 2 * lmax > len(x)) {
        // Too little context for the pitch analysis: the LS-AR fill plus a posterior sample.
        const auto seed = static_cast<std::uint64_t>(
            (a * 1000003 + b * 7919 + static_cast<Index>(std::min(rmsL, 1.0) * 1e7) +
             static_cast<Index>(std::min(rmsR, 1.0) * 1e7) * 31) % 2147483648LL);
        NumpyGenerator rng({seed});
        return finiteOrZero(baseline.sample(rng));
    }

    PitchSide SL = analysePitch(slice(x, a - need, a), lmin, lmax);
    PitchSide SR = analysePitch(reversed(slice(x, b, b + need)), lmin, lmax);
    bool voicedL = SL.rmax >= 0.60, voicedR = SR.rmax >= 0.60;
    Index PL = SL.period, PR = SR.period;
    char kindL = voicedL ? 'V' : 'U', kindR = voicedR ? 'V' : 'U';

    // A marginal side counts as voiced when the other side is strongly voiced and this side
    // correlates reasonably at the strong side's period.
    if (voicedL != voicedR) {
        const PitchSide& strong = voicedL ? SL : SR;
        const PitchSide& weak = voicedL ? SR : SL;
        if (strong.rmax >= 0.80 && correlationAt(weak, strong.period) >= 0.35) {
            const Index period = refineLag(weak, strong.period);
            if (voicedL) {
                voicedR = true, PR = period, kindR = 'W';
            } else {
                voicedL = true, PL = period, kindL = 'W';
            }
        }
    }

    // An unvoiced side is copied too, at its best-correlated lag of 5 ms or more, so noise is
    // not repeated at a short period. From here on both sides have a period.
    const Index ulo = pyround(5.0 * 1e-3 * sr);
    if (!voicedL)
        PL = ulo + argmax(slice(SL.r, ulo - lmin, len(SL.r)));
    if (!voicedR)
        PR = ulo + argmax(slice(SR.r, ulo - lmin, len(SR.r)));

    // Octave errors: halve or double the side whose alternative correlates well.
    if (kindL != 'U' && kindR != 'U') {
        const double ratio = static_cast<double>(PL) / static_cast<double>(PR);
        if (!(0.8 < ratio && ratio < 1.25)) {
            const Index candidates[5][2] = {{PL / 2, PR}, {PL, PR * 2}, {PL * 2, PR}, {PL, PR / 2}, {PL, PR}};
            bool found = false;
            double bestScore = 0.0;
            Index bestL = 0, bestR = 0;
            for (const auto& candidate : candidates) {
                const Index cL = candidate[0], cR = candidate[1];
                if (!(lmin <= cL && cL <= lmax && lmin <= cR && cR <= lmax))
                    continue;
                const double r = static_cast<double>(cL) / static_cast<double>(cR);
                if (!(0.8 < r && r < 1.25))
                    continue;
                const double score = std::min(correlationAt(SL, cL), correlationAt(SR, cR));
                if (!found || score > bestScore)
                    found = true, bestScore = score, bestL = cL, bestR = cR;
            }
            if (found && bestScore >= 0.35) {
                PL = refineLag(SL, bestL);
                PR = refineLag(SR, bestR);
            }
        }
    }
    PL = std::clamp(PL, lmin, lmax);
    PR = std::clamp(PR, lmin, lmax);
    const Index Ps = std::min(PL, PR);
    const Index edge = std::max<Index>(1, std::min<Index>(24, gap / 4));

    // Envelope targets: the RMS of the source cycles. A copied noise segment is never amplified.
    const double RL = rmsFloor(slice(x, a - PL, a)), RR = rmsFloor(slice(x, b, b + PR));
    const double att = std::pow(10.0, 18.0 / 20), amp = std::pow(10.0, 6.0 / 20), amp1 = std::pow(10.0, 0.0 / 20);
    const double gA = clip(RR / RL, 1 / att, kindL != 'U' ? amp : amp1);
    const double gB = clip(RL / RR, 1 / att, kindR != 'U' ? amp : amp1);

    const Index margin = lmax + 8, extend = gap + margin;
    const Vec extL = periodicExtend(slice(x, 0, a), PL, extend, pyround(0.25 * static_cast<double>(PL)));
    const Vec extR = reversed(periodicExtend(reversed(slice(x, b, len(x))), PR, extend,
                                             pyround(0.25 * static_cast<double>(PR))));
    // Both cover [a - margin, b + margin). The reference also measures the phase offset between
    // them, but only for its time warp, which is switched off.
    const Vec YL = concat(slice(x, a - margin, a), extL);
    const Vec YR = concat(extR, slice(x, b, b + margin));

    Vec A(at(gap)), B(at(gap));
    for (Index i = 0; i < gap; ++i) {
        const double u = (static_cast<double>(i) + 0.5) / static_cast<double>(gap);
        A[at(i)] = glitch::at(YL, margin + i) * std::pow(gA, u);
        B[at(i)] = glitch::at(YR, margin + i) * std::pow(gB, 1.0 - u);
    }

    // The splice goes where the two extensions differ least under the crossfade weights.
    auto Wx = static_cast<Index>(clip(0.5 * static_cast<double>(Ps), 32, static_cast<double>(std::max<Index>(2, gap - 2 * edge))));
    Wx = std::min(Wx, gap);
    const Vec wr = raised(Wx);
    Index lo = edge + Wx / 2, hi = gap - edge - (Wx - Wx / 2);
    if (hi < lo)
        lo = hi = gap / 2;
    Index centre = lo;
    if (hi > lo) {
        double best = 0.0;
        for (Index candidate = lo; candidate <= hi; ++candidate) {
            const Index k = candidate - Wx / 2;
            double cost = 0.0;
            for (Index i = 0; i < Wx; ++i) {
                const double d = A[at(k + i)] - B[at(k + i)];
                cost += d * d * (wr[at(i)] * (1.0 - wr[at(i)]));
            }
            if (candidate == lo || cost < best)
                best = cost, centre = candidate;
        }
    }
    const Index start = centre - Wx / 2;
    if (start < 0 || start + Wx > gap)
        throw PyError("crossfade does not fit the gap");
    Vec y(at(gap));
    for (Index i = 0; i < gap; ++i) {
        const double w = i < start ? 0.0 : (i < start + Wx ? wr[at(i - start)] : 1.0);
        y[at(i)] = (1.0 - w) * A[at(i)] + w * B[at(i)];
    }
    if (Wx > 4) {
        // Keeps the crossfade energy-neutral when the two signals are not fully coherent.
        const Vec za = slice(A, start, start + Wx), zb = slice(B, start, start + Wx);
        const double ea = dot(za, za), eb = dot(zb, zb);
        double r = ea > 0 && eb > 0 ? dot(za, zb) / std::sqrt(ea * eb + 1e-30) : 1.0;
        r = std::max(r, -0.5);
        const double limit = std::pow(10.0, 4.0 / 20);
        for (Index i = 0; i < Wx; ++i) {
            const double wl = 1.0 - wr[at(i)];
            const double gain = 1.0 / std::sqrt(wl * wl + wr[at(i)] * wr[at(i)] + 2.0 * r * wl * wr[at(i)]);
            y[at(start + i)] *= std::min(gain, limit);
        }
    }

    // The first and last samples blend into the LS-AR fill, so the joins are as clean as its joins.
    const Vec ramp = raised(edge);
    Vec we(at(gap), 0.0);
    for (Index i = 0; i < edge && i < gap; ++i)
        we[at(i)] = 1.0 - ramp[at(i)];
    for (Index i = 0; i < edge; ++i) {
        const Index index = gap - edge + i;
        if (index >= 0)
            we[at(index)] = std::max(we[at(index)], ramp[at(i)]);
    }
    for (Index i = 0; i < gap; ++i)
        y[at(i)] = we[at(i)] * lsMean[at(i)] + (1.0 - we[at(i)]) * y[at(i)];
    return allFinite(y) ? y : lsMean;
}

namespace {

// ---------------------------------------------------------------------------------------------
// ar_ls_excite: LS-AR interpolation with the excitation put back.
// ---------------------------------------------------------------------------------------------

namespace excite {

const Index order = 64, context = 2048, residualLength = 1536, levelLength = 480;
const Index pitchMin = 190, pitchMax = 470;
const double voicedNac = 0.55;

// AR fit on the Hann-windowed, mean-removed segment. Empty when it cannot be estimated.
std::optional<Vec> windowedArCoefs(Vec seg, Index p) {
    if (seg.empty())
        throw PyError("correlate of an empty array");
    seg = removeMean(std::move(seg));
    const Vec window = hanningWindow(len(seg));
    for (std::size_t i = 0; i < seg.size(); ++i)
        seg[i] *= window[i];
    if (len(seg) <= p)
        return std::nullopt;
    Vec r = autocorrelation(seg, p);
    if (r[0] <= 0 || !allFinite(r))
        return std::nullopt;
    r[0] *= 1.0 + 1e-4;
    return solveToeplitz(Vec(r.begin(), r.end() - 1), Vec(r.begin() + 1, r.end()));
}

struct Pitch {
    Index lag = 0;
    double nac = 0.0;
};

// Normalised autocorrelation pitch estimate with an octave check.
Pitch pitch(const Vec& sig) {
    const Vec s = removeMean(sig);
    const Index n = len(s);
    if (n < 2 * pitchMax || rmsFloor(s) < 1e-7)
        return {};
    const Vec ac = autocorrelationFft(s, pitchMax);
    const Vec c = cumulativeSquares(s);
    Vec nac(at(pitchMax - pitchMin + 1));
    for (Index lag = pitchMin; lag <= pitchMax; ++lag) {
        const double e1 = c[at(n - lag)], e2 = c[at(n)] - c[at(lag)];
        nac[at(lag - pitchMin)] = ac[at(lag)] / (std::sqrt(e1 * e2) + 1e-18);
    }
    const Index j = argmax(nac);
    Pitch out{pitchMin + j, nac[at(j)]};
    // Prefer the shorter period when it is nearly as good.
    const Index half = out.lag / 2;
    if (half >= pitchMin) {
        const Index jh = half - pitchMin, lo = std::max<Index>(jh - 3, 0);
        const Vec cand = slice(nac, lo, jh + 4);
        if (!cand.empty() && maxOf(cand) > 0.85 * out.nac) {
            out.lag = pitchMin + argmax(cand) + lo;
            out.nac = std::max(out.nac, maxOf(cand));
        }
    }
    return out;
}

// The excitation for the rows of the hole: each side's residual continued into the hole,
// pitch-synchronously where that side is voiced, and cross-faded left to right.
Vec targetExcitation(const Vec& eL, const Vec& eR, Index rows, const Pitch& left, const Pitch& right) {
    Vec etL, etR;
    if (left.nac >= voicedNac) {
        etL.resize(at(rows));
        for (Index pos = 0; pos < rows; ++pos)
            etL[at(pos)] = glitch::at(eL, residualLength + pos - (pos / left.lag + 1) * left.lag);
    } else {
        etL = slice(eL, residualLength - rows, len(eL));
    }
    if (right.nac >= voicedNac) {
        etR.resize(at(rows));
        for (Index pos = 0; pos < rows; ++pos)
            etR[at(pos)] = glitch::at(eR, pos + ((rows - 1 - pos) / right.lag + 1) * right.lag - rows);
    } else {
        etR = slice(eR, 0, rows);
    }
    if (len(etL) != rows || len(etR) != rows)
        throw PyError("residual shorter than the hole");
    Vec et(at(rows));
    for (Index i = 0; i < rows; ++i) {
        const double t = (static_cast<double>(i) + 0.5) / static_cast<double>(rows);
        const double w = 0.5 * (1.0 + std::cos(pi * t));
        et[at(i)] = std::sqrt(w) * etL[at(i)] + std::sqrt(1.0 - w) * etR[at(i)];
    }
    return et;
}

// y_ls plus the conditional response to the excitation, level-matched to the neighbours.
// Empty when a value is not finite.
std::optional<Vec> excited(const Vec& x, Index a, Index b, const LsSystem& system, const BandedCholesky& cholesky,
                           const Vec& yLs) {
    const Index gap = b - a;
    // The residual on both contexts: positions a - 1536 to a - 1, and b + P onwards.
    const Vec filteredL = lfilterFir(system.filter, slice(x, a - residualLength - order, a));
    const Vec filteredR = lfilterFir(system.filter, slice(x, b, b + residualLength + order));
    const Vec eL = slice(filteredL, order, len(filteredL)), eR = slice(filteredR, order, len(filteredR));
    const double sigL = rmsFloor(slice(eL, -levelLength, len(eL))), sigR = rmsFloor(slice(eR, 0, levelLength));
    if (!(std::isfinite(sigL) && std::isfinite(sigR)))
        return std::nullopt;

    const Pitch left = pitch(slice(x, a - residualLength, a));
    const Pitch right = pitch(slice(x, b + order, b + order + residualLength));
    const Vec et = targetExcitation(eL, eR, gap + order, left, right);
    const Vec d = cholesky.solve(system.project(et));
    if (!allFinite(d))
        return std::nullopt;

    // Energy target: the neighbour RMS, for a voiced side taken at the same pitch phase one or
    // more periods away, so a short hole between two pulses is not pumped up to the average level.
    const Index L = std::max<Index>(gap, 384);
    double rL = rmsFloor(slice(x, a - L, a)), rR = rmsFloor(slice(x, b, b + L));
    if (left.nac >= voicedNac && left.lag > 0) {
        const Index k = (gap + left.lag - 1) / left.lag;
        rL = rmsFloor(slice(x, a - k * left.lag, b - k * left.lag));
    }
    if (right.nac >= voicedNac && right.lag > 0) {
        const Index k = (gap + right.lag - 1) / right.lag;
        rR = rmsFloor(slice(x, a + k * right.lag, b + k * right.lag));
    }
    const double target = 0.5 * (rL + rR);
    const double targetEnergy = static_cast<double>(gap) * target * target;
    const double c0 = dot(yLs, yLs), c1 = dot(yLs, d), c2 = dot(d, d) + 1e-30;
    const double disc = c1 * c1 - c2 * (c0 - targetEnergy);
    double raw = 0.7;
    if (disc >= 0) {
        raw = (-c1 + std::sqrt(disc)) / c2;
        if (0.0 > raw)
            raw = 0.0;
    }
    double g = clip(raw > 0 ? std::pow(raw, 0.7) : 0.0, 0.7, 1.5);

    auto mixed = [&](double gain) {
        Vec y(at(gap));
        for (Index i = 0; i < gap; ++i)
            y[at(i)] = yLs[at(i)] + gain * d[at(i)];
        return y;
    };
    // Peak guard: never above the neighbours' peak.
    const double peak = std::max(maxAbs(slice(x, a - L, a)), maxAbs(slice(x, b, b + L)));
    Vec y = mixed(g);
    if (maxAbs(y) > peak && peak > 0) {
        double lo = 0.0, hi = g;
        for (int i = 0; i < 12; ++i) {
            const double mid = 0.5 * (lo + hi);
            if (maxAbs(mixed(mid)) > peak)
                hi = mid;
            else
                lo = mid;
        }
        g = lo;
        y = mixed(g);
    }
    return y;
}

// Not enough context for the excitation model: LS-AR(48) with whatever context there is.
Vec shortContext(const Vec& x, Index a, Index b) {
    const Index p = 48;
    const Index c = std::min({context, a - p - 1, len(x) - b - p - 1});
    if (c < 4 * p)
        return linearFill(x, a, b);
    const auto coef = windowedArCoefs(concat(slice(x, a - c, a), slice(x, b, b + c)), p);
    if (!coef || !allFinite(*coef))
        return linearFill(x, a, b);
    const LsSystem system = buildSystem(x, a, b, errorFilter(*coef));
    const BandedCholesky cholesky(system.band, b - a, 1e-9 * (system.band[0] + 1e-30));
    if (!cholesky.ok())
        return linearFill(x, a, b);
    const Vec y = cholesky.solve(system.project(system.rhs));
    return allFinite(y) ? y : linearFill(x, a, b);
}

} // namespace excite

// ---------------------------------------------------------------------------------------------
// ar_bidir_xfade: AR(512) extrapolation from both sides, joined by a raised-cosine crossfade.
// ---------------------------------------------------------------------------------------------

namespace bidir {

const Index order = 512, fitContext = 8192, residualSamples = 1536, colourOrder = 16, fftSize = 4096;
const Index envelopeWindow = 384, pitchLow = 180, pitchHigh = 520;
const double unstable = 3.0;

// Autocorrelation-method AR fit with a half-Hann rise over the far `taper` fraction of seg.
std::optional<Vec> fitAr(const Vec& seg, Index p, double taper, double reg) {
    const Index n = len(seg);
    Vec windowed = seg;
    const auto nt = static_cast<Index>(taper * static_cast<double>(n));
    if (nt > 1)
        for (Index i = 0; i < nt; ++i)
            windowed[at(i)] *= 0.5 * (1 - std::cos(pi * static_cast<double>(i) / static_cast<double>(nt)));
    Vec r = autocorrelationFft(windowed, p);
    if (!std::isfinite(r[0]) || r[0] <= 0)
        return std::nullopt;
    const double r0 = r[0];
    for (auto& value : r)
        value = value / r0;
    r[0] = 1.0 + reg;
    if (len(r) != p + 1)
        return std::nullopt;
    auto a = solveToeplitz(Vec(r.begin(), r.end() - 1), Vec(r.begin() + 1, r.end()));
    if (!a || !allFinite(*a))
        return std::nullopt;
    return a;
}

// Zero-input continuation of the AR recursion for n samples after `past`.
Vec extrapolate(const Vec& past, const Vec& a, Index n) {
    const Index p = len(a);
    if (len(past) < p)
        throw PyError("context shorter than the AR order");
    Vec buf(at(p + n));
    std::copy(past.end() - p, past.end(), buf.begin());
    const Vec ar = reversed(a);
    for (Index i = 0; i < n; ++i)
        buf[at(p + i)] = dot(buf.data() + i, ar.data(), at(p));
    return Vec(buf.begin() + p, buf.end());
}

// numpy.convolve(x, w, "same")[first:first + count] for len(x) >= len(w).
Vec convolveSame(const Vec& x, const Vec& w, Index first, Index count) {
    const Index n = len(x), m = len(w), shift = (m - 1) / 2;
    Vec out(at(count));
    for (Index i = 0; i < count; ++i) {
        const Index centre = first + i + shift;
        double acc = 0.0;
        for (Index j = std::max<Index>(0, centre - (n - 1)); j <= std::min(m - 1, centre); ++j)
            acc += x[at(centre - j)] * w[at(j)];
        out[at(i)] = acc;
    }
    return out;
}

Vec unitSum(Vec w) {
    const double total = sum(w);
    for (auto& value : w)
        value /= total;
    return w;
}

Vec squared(const Vec& x) {
    Vec out(x.size());
    for (std::size_t i = 0; i < x.size(); ++i)
        out[i] = x[i] * x[i];
    return out;
}

// Normalised-autocorrelation pitch period of `tail` and its voicing strength. Period 0 when silent.
Index pitch(const Vec& tail, double& strength) {
    const Index n = len(tail);
    const Vec r = autocorrelationFft(tail, pitchHigh);
    strength = 0.0;
    if (r[0] <= 0)
        return 0;
    if (n < pitchHigh || len(r) <= pitchHigh)
        throw PyError("residual shorter than the longest pitch period");
    const Vec c2 = cumulativeSquares(tail);
    Vec nr(at(pitchHigh - pitchLow + 1));
    for (Index lag = pitchLow; lag <= pitchHigh; ++lag) {
        const double e0 = c2[at(n - lag)] - c2[0], e1 = c2[at(n)] - c2[at(lag)];
        nr[at(lag - pitchLow)] = r[at(lag)] / (std::sqrt(e0 * e1) + 1e-30);
    }
    const Index k = argmax(nr);
    strength = nr[at(k)];
    return pitchLow + k;
}

// Deterministic excitation with the residual's level, spectral colour and, if voiced, its
// pitch-synchronous temporal envelope. `res` is the residual next to the hole, hole end last.
Vec excitation(const Vec& res, Index count, NumpyGenerator& rng) {
    double sig = std::sqrt(meanSquare(res)) + 1e-30;
    Vec e(at(count));
    for (auto& value : e)
        value = rng.standardNormal();

    double strength = 0.0;
    const Index T = pitch(len(res) >= 2048 ? slice(res, -2048, len(res)) : res, strength);
    const double vs = T > 0 ? clip((strength - 0.35) / 0.35, 0.0, 1.0) : 0.0;
    if (vs > 0 && len(res) >= 2 * T) {
        Vec env = convolveSame(squared(res), unitSum(hanningWindow(49)), 0, len(res));
        for (auto& value : env)
            value = std::sqrt(value + 1e-30);
        // Fold the last two periods into one and continue it periodically from the join.
        Vec shape(at(T));
        for (Index i = 0; i < T; ++i)
            shape[at(i)] = 0.5 * (env[at(len(env) - T + i)] + env[at(len(env) - 2 * T + i)]);
        double scale = std::sqrt(meanSquare(shape)) + 1e-30;
        for (auto& value : shape)
            value = std::pow(value / scale, vs);
        scale = std::sqrt(meanSquare(shape)) + 1e-30;
        for (auto& value : shape)
            value = value / scale;
        for (Index i = 0; i < count; ++i)
            e[at(i)] = e[at(i)] * shape[at(i % T)];
    }
    if (const auto c = fitAr(res, colourOrder, 0.0, 1e-6)) {
        const Vec filter = errorFilter(*c);
        e = lfilterAllPole(filter, e);
        // The whitened residual sets the gain.
        sig = std::sqrt(meanSquare(slice(lfilterFir(filter, res), colourOrder, len(res)))) + 1e-30;
    }
    for (auto& value : e)
        value = value * (1.0 * sig);
    const Index ramp = std::min<Index>(16, count);
    for (Index i = 0; i < ramp; ++i)
        e[at(i)] *= 0.5 * (1 - std::cos(pi * (static_cast<double>(i) + 0.5) / static_cast<double>(ramp)));
    return e;
}

// Per-sample power of x * win inside the 1.5 to 12 kHz bins of a 4096-point FFT.
double bandPower(const Vec& x, const Vec& win, int sr) {
    Vec windowed(win.size());
    for (std::size_t i = 0; i < win.size(); ++i)
        windowed[i] = x[i] * win[i];
    const CVec spectrum = rfft(windowed, static_cast<std::size_t>(fftSize));
    const double bin = 1.0 / (static_cast<double>(fftSize) * (1.0 / sr));
    Vec selected;
    for (std::size_t k = 0; k < spectrum.size(); ++k) {
        const double f = static_cast<double>(k) * bin;
        if (f >= 1500.0 && f < 12000.0) {
            const double magnitude = std::abs(spectrum[k]);
            selected.push_back(magnitude * magnitude);
        }
    }
    return sum(selected) / (sum(squared(win)) + 1e-30);
}

Vec crossfadeWeights(Index gap) {
    Vec w(at(gap));
    for (Index i = 0; i < gap; ++i)
        w[at(i)] = 0.5 * (1 + std::cos(pi * static_cast<double>(i + 1) / static_cast<double>(gap + 1)));
    return w;
}

// Scale for the excitation so that, over the crossfade-weighted span of the hole,
// band power(ZIR) + g^2 band power(ZSR) equals the band power of the context tail times the trend.
double complementaryGain(const Vec& zir, const Vec& zsr, const Vec& seg, Index gap, double trend, int sr) {
    const Vec w = crossfadeWeights(gap);
    const double Z = bandPower(zir, w, sr), S = bandPower(zsr, w, sr);
    const Index nt = std::min<Index>(1024, len(seg));
    const double T = bandPower(slice(seg, -nt, len(seg)), hanningWindow(nt), sr) * trend * std::pow(10.0, 3.0 / 10);
    return std::sqrt(clip((T - Z) / (S + 1e-30), 0.0, 1.0));
}

// seg: mean-removed context with the hole end last. Returns `count` samples of continuation,
// zero-input plus excited zero-state, or nothing when the fit fails or the continuation is unstable.
std::optional<Vec> oneSide(const Vec& seg, Index count, NumpyGenerator& rng, Index gap, double trend, int sr) {
    const auto a = fitAr(seg, order, 0.5, 1e-5);
    if (!a)
        return std::nullopt;
    Vec cont = extrapolate(seg, *a, count);
    const double tailMax = maxAbs(slice(seg, -2048, len(seg))) + 1e-12;
    if (!allFinite(cont) || maxAbs(cont) > unstable * tailMax)
        return std::nullopt;
    const Vec filter = errorFilter(*a);
    const Vec filtered = lfilterFir(filter, slice(seg, -(residualSamples + order), len(seg)));
    const Vec res = slice(filtered, order, len(filtered)); // the residual next to the hole
    Vec zsr = lfilterAllPole(filter, excitation(res, count, rng));
    if (allFinite(zsr)) {
        const double gain = complementaryGain(cont, zsr, seg, gap, trend, sr);
        for (auto& value : zsr)
            value = value * gain;
    }
    // An over-large excited part is dropped: the pure extrapolation is still a smooth fill.
    if (allFinite(zsr) && maxAbs(zsr) <= unstable * tailMax)
        for (Index i = 0; i < count; ++i)
            cont[at(i)] = cont[at(i)] + zsr[at(i)];
    return cont;
}

// Scales `cont` so its short-time RMS follows `target`. The gain is clamped and starts at 1 at the join.
Vec steerEnvelope(const Vec& cont, const Vec& past, const Vec& target) {
    const Index gap = len(target);
    const Vec seq = concat(slice(past, -envelopeWindow, len(past)), cont);
    const Vec power = convolveSame(squared(seq), unitSum(hanningWindow(envelopeWindow)), envelopeWindow, gap);
    const Index ramp = std::min<Index>(64, gap);
    Vec out(at(gap));
    for (Index i = 0; i < gap; ++i) {
        const double env = std::sqrt(power[at(i)] + 1e-30);
        double g = clip(target[at(i)] / env, 1.0 / 4.0, 4.0);
        const double r = i < ramp ? 0.5 * (1 - std::cos(pi * static_cast<double>(i) / static_cast<double>(ramp))) : 1.0;
        g = 1.0 + (g - 1.0) * r;
        out[at(i)] = cont[at(i)] * g;
    }
    return out;
}

// One smooth gain so the fill RMS matches the geometric mean of its neighbours' RMS.
// The gain is 1 at both joins and stays within 3 dB.
Vec postMatch(const Vec& y, const Vec& left0, const Vec& right0, Index gap) {
    const Index n = std::max<Index>(gap, 96);
    const double rl = std::sqrt(meanSquare(slice(left0, -n, len(left0))));
    const double rr = std::sqrt(meanSquare(slice(right0, 0, n)));
    double tgt = std::sqrt(rl * rr) + 1e-12;
    const double cur = std::sqrt(meanSquare(y)) + 1e-12;
    const double wantDb = clip(1.0 * 20 * std::log10(tgt / cur), -3.0, 3.0);
    if (std::fabs(wantDb) < 0.05)
        return y;
    tgt = cur * std::pow(10.0, wantDb / 20);
    const Index nr = std::max<Index>(1, std::min<Index>(32, gap / 4));
    Vec sh(at(gap), 1.0);
    for (Index i = 0; i < nr; ++i)
        sh[at(i)] = 0.5 * (1 - std::cos(pi * static_cast<double>(i + 1) / static_cast<double>(nr + 1)));
    for (Index i = 0; i < nr; ++i)
        sh[at(gap - nr + i)] = 0.5 * (1 - std::cos(pi * static_cast<double>(nr - i) / static_cast<double>(nr + 1)));
    Vec ta(at(gap)), tb(at(gap)), tc(at(gap));
    for (Index i = 0; i < gap; ++i) {
        const double y2 = y[at(i)] * y[at(i)], s = sh[at(i)];
        ta[at(i)] = y2 * s * s;
        tb[at(i)] = y2 * s * (1 - s);
        tc[at(i)] = y2 * ((1 - s) * (1 - s));
    }
    const double A = mean(ta), B = mean(tb), C = mean(tc);
    // Solve A G^2 + 2 B G + C = tgt^2 for G > 0.
    const double disc = B * B - A * (C - tgt * tgt);
    if (A <= 0 || disc < 0)
        return y;
    const double G = clip((-B + std::sqrt(disc)) / A, std::pow(10.0, -3.0 / 20), std::pow(10.0, 3.0 / 20));
    Vec out(at(gap));
    for (Index i = 0; i < gap; ++i)
        out[at(i)] = y[at(i)] * (1.0 + (G - 1.0) * sh[at(i)]);
    return out;
}

// ar_bidir_xfade._fill. Empty where the reference returns None.
std::optional<Vec> fill(const Vec& ctx, Index a, Index b, int sr) {
    const Index gap = b - a;
    const Index nL = std::min(fitContext, a), nR = std::min(fitContext, len(ctx) - b);
    if (nL < 2 * order || nR < 2 * order)
        return std::nullopt;
    const Vec left = slice(ctx, a - nL, a), right = slice(ctx, b, b + nR);
    if (!(allFinite(left) && allFinite(right)))
        return std::nullopt;
    const double mL = mean(left), mR = mean(right);
    const Vec left0 = removeMean(left), right0 = removeMean(right);

    // The seed comes from the hole position and a simple context statistic.
    auto absSum = [](const Vec& v) {
        Vec magnitude(v.size());
        for (std::size_t i = 0; i < v.size(); ++i)
            magnitude[i] = std::fabs(v[i]);
        return sum(magnitude);
    };
    const double statistic = absSum(slice(left0, -1024, len(left0))) + absSum(slice(right0, 0, 1024));
    const std::uint64_t stat = static_cast<std::uint64_t>(std::min(statistic, 1e9) * 1e6) & 0xFFFFFFFFULL;
    NumpyGenerator rng({static_cast<std::uint64_t>(a), static_cast<std::uint64_t>(b), stat, static_cast<std::uint64_t>(gap)});

    // Target envelope: log-linear between the RMS of the last and the first 384 samples of the two sides.
    const double rL = std::sqrt(meanSquare(slice(left0, -envelopeWindow, len(left0)))) + 1e-9;
    const double rR = std::sqrt(meanSquare(slice(right0, 0, envelopeWindow))) + 1e-9;
    const Vec w = crossfadeWeights(gap); // weight of the left side
    Vec target(at(gap)), termL(at(gap)), termR(at(gap)), rest(at(gap));
    for (Index i = 0; i < gap; ++i) {
        const double tpos = (static_cast<double>(i) + 0.5 + static_cast<double>(envelopeWindow) / 2) /
                            static_cast<double>(gap + envelopeWindow);
        target[at(i)] = std::exp(std::log(rL) + (std::log(rR) - std::log(rL)) * tpos);
        const double qL = target[at(i)] / rL, qR = target[at(i)] / rR;
        rest[at(i)] = 1 - w[at(i)];
        termL[at(i)] = w[at(i)] * (qL * qL);
        termR[at(i)] = rest[at(i)] * (qR * qR);
    }
    // Expected power change over the span each side serves.
    const double trendL = sum(termL) / sum(w), trendR = sum(termR) / sum(rest);

    const Index count = gap + envelopeWindow; // a bit past the hole, for the envelope
    const auto cL = oneSide(left0, count, rng, gap, trendL, sr);
    const auto cR = oneSide(reversed(right0), count, rng, gap, trendR, sr);
    if (!cL || !cR)
        return std::nullopt;
    const Vec fL = steerEnvelope(*cL, left0, target);
    const Vec fR = reversed(steerEnvelope(*cR, reversed(right0), reversed(target)));

    Vec y(at(gap)), num(at(gap)), denL(at(gap)), denR(at(gap));
    for (Index i = 0; i < gap; ++i) {
        const double wt = w[at(i)] * rest[at(i)];
        y[at(i)] = w[at(i)] * fL[at(i)] + rest[at(i)] * fR[at(i)];
        num[at(i)] = wt * fL[at(i)] * fR[at(i)];
        denL[at(i)] = wt * fL[at(i)] * fL[at(i)];
        denR[at(i)] = wt * fR[at(i)] * fR[at(i)];
    }
    // Two partly correlated signals lose power in the middle of a crossfade: compensate.
    const double rho = clip(sum(num) / (std::sqrt(sum(denL) * sum(denR)) + 1e-30), -1.0, 1.0);
    for (Index i = 0; i < gap; ++i) {
        const double wi = w[at(i)], ri = rest[at(i)];
        const double s = 1.0 / std::sqrt(std::max(wi * wi + ri * ri + 2 * rho * wi * ri, 1e-6));
        y[at(i)] = y[at(i)] * clip(s, 1.0, 2.0);
    }
    y = postMatch(y, left0, right0, gap);
    for (Index i = 0; i < gap; ++i)
        y[at(i)] = y[at(i)] + (w[at(i)] * mL + rest[at(i)] * mR);
    return y;
}

} // namespace bidir

Vec smoothed(const Vec& ctx, Index a, Index b, const Vec& y) {
    if (len(y) != b - a)
        throw PyError("fill has the wrong length");
    return smoothJoins(ctx, a, b, y);
}

} // namespace

Vec fillAr48(const Vec& ctx, Index a, Index b, int) { return lsArFill(ctx, a, b, false); }

Vec fillArLsExcite(const Vec& ctx, Index a, Index b, int) {
    using namespace excite;
    Vec x = ctx;
    const Index gap = b - a;
    fillSlice(x, a, b, 0.0);
    auto base = [&]() -> Vec {
        const Index need = std::max(context, residualLength + 2 * pitchMax) + order + 8;
        if (a < need || len(x) - b < need)
            return shortContext(x, a, b);
        const auto coef = windowedArCoefs(concat(slice(x, a - context, a), slice(x, b, b + context)), order);
        if (!coef || !allFinite(*coef))
            return linearFill(x, a, b);
        const LsSystem system = buildSystem(x, a, b, errorFilter(*coef));
        const BandedCholesky cholesky(system.band, gap, 1e-9 * (system.band[0] + 1e-30));
        if (!cholesky.ok())
            return linearFill(x, a, b);
        const Vec yLs = cholesky.solve(system.project(system.rhs));
        if (!allFinite(yLs))
            return linearFill(x, a, b);
        try {
            const auto y = excited(x, a, b, system, cholesky, yLs);
            if (y && allFinite(*y))
                return *y;
        } catch (const PyError&) {
        }
        return yLs;
    };
    return smoothed(ctx, a, b, base());
}

Vec fillArBidirXfade(const Vec& ctx, Index a, Index b, int sr) {
    auto base = [&]() -> Vec {
        try {
            const auto y = bidir::fill(ctx, a, b, sr);
            if (y && allFinite(*y))
                return *y;
        } catch (const PyError&) {
        }
        return lsArFill(ctx, a, b, true);
    };
    return smoothed(ctx, a, b, base());
}

Vec smoothJoins(const Vec& ctx, Index a, Index b, const Vec& y) {
    const Index gap = b - a, n = std::min<Index>(12, gap / 3);
    if (n < 4)
        return y;
    Vec x = ctx;
    assignSlice(x, a, b, y);
    Vec y2 = y;
    assignSlice(y2, 0, n, joinFill(x, a, a + n));
    assignSlice(x, a, b, y2);
    assignSlice(y2, gap - n, gap, joinFill(x, b - n, b));
    return y2;
}

// ---------------------------------------------------------------------------------------------
// ensemble_select: every candidate is scored on how well it continues the audio around the hole.
// ---------------------------------------------------------------------------------------------

namespace {

const Index frameLength = 128, frameHop = 32;

// |scipy.signal.stft(seg, nperseg=128, noverlap=96, boundary=None, padded=False)|, one Vec per frame.
std::vector<Vec> spectrogram(const Vec& seg) {
    if (seg.empty())
        return {};
    if (len(seg) < frameLength)
        throw PyError("excerpt shorter than one analysis frame");
    // get_window("hann", 128): the periodic window, general_cosine over linspace(-pi, pi, 129).
    Vec window(at(frameLength));
    const double step = (pi - -pi) / static_cast<double>(frameLength);
    for (Index i = 0; i < frameLength; ++i)
        window[at(i)] = 0.5 + 0.5 * std::cos(static_cast<double>(i) * step + -pi);
    const double total = sum(window);
    const double scale = std::sqrt(1.0 / (total * total));

    const Index count = (len(seg) - (frameLength - frameHop)) / frameHop;
    std::vector<Vec> frames(at(count));
    Vec windowed(at(frameLength));
    for (Index f = 0; f < count; ++f) {
        for (Index i = 0; i < frameLength; ++i)
            windowed[at(i)] = window[at(i)] * seg[at(f * frameHop + i)];
        const CVec spectrum = rfft(windowed);
        Vec& magnitude = frames[at(f)];
        magnitude.resize(spectrum.size());
        for (std::size_t k = 0; k < spectrum.size(); ++k)
            magnitude[k] = std::abs(Complex(spectrum[k].real() * scale, spectrum[k].imag() * scale));
    }
    return frames;
}

double largest(const std::vector<Vec>& frames) {
    if (frames.empty())
        throw PyError("max of an empty array");
    double best = maxOf(frames[0]);
    for (const Vec& frame : frames)
        best = std::max(best, maxOf(frame));
    return best;
}

// The mean over the frames of 20 log10(|Z| + floor), per frequency.
Vec meanLogMagnitude(const std::vector<Vec>& frames, double floor) {
    Vec out(at(frameLength / 2 + 1)), column(frames.size());
    for (std::size_t k = 0; k < out.size(); ++k) {
        for (std::size_t f = 0; f < frames.size(); ++f)
            column[f] = 20 * std::log10(frames[f][k] + floor);
        out[k] = mean(column);
    }
    return out;
}

// Energy of the Hann-windowed segment in the band of `sos`.
double bandEnergy(const Vec& seg, const Sos& sos) {
    const Vec window = hanningWindow(len(seg));
    Vec padded(seg.size() + 2048, 0.0);
    for (std::size_t i = 0; i < seg.size(); ++i)
        padded[1024 + i] = seg[i] * window[i];
    const Vec filtered = sosfiltfilt(sos, padded);
    Vec energy(filtered.size());
    for (std::size_t i = 0; i < filtered.size(); ++i)
        energy[i] = filtered[i] * filtered[i];
    return sum(energy) + 1e-18;
}

// max(d2[first - 5 .. first + 3], d2[second - 5 .. second + 3]).
double roughnessAt(const Vec& d2, Index first, Index second) {
    Vec values;
    for (Index centre : {first, second})
        for (Index i = centre - 5; i < centre + 4; ++i)
            values.push_back(glitch::at(d2, i));
    return maxOf(values);
}

} // namespace

Vec ensembleFill(const Vec& ctx, Index a, Index b, int sr, const Vec* warpCrossfade) {
    const Index L = b - a, Ln = std::max<Index>(L, 96), Ls = std::max<Index>(L, 512);
    Vec x = ctx;
    fillSlice(x, a, b, 0.0);
    const Vec left = slice(x, a - Ln, a), right = slice(x, b, b + Ln);
    auto level = [](const Vec& v) { return std::sqrt(meanSquare(v)) + 1e-12; };
    const double nbRms = (level(left) + level(right)) / 2;
    // The scoring bands stay below Nyquist at phone and speech rates.
    const double split = std::min(2000.0, sr * .25);
    const Sos sosMid = butter(4, Band::bandpass, std::min(300.0, split / 2), split, sr);
    const Sos sosHf = butter(4, Band::bandpass, split, sr > 16000 ? 8000.0 : sr * .475, sr);
    const double nbMid = (bandEnergy(left, sosMid) + bandEnergy(right, sosMid)) / 2;
    const double nbHf = (bandEnergy(left, sosHf) + bandEnergy(right, sosHf)) / 2;
    const double nbPeak = std::max(maxAbs(left), maxAbs(right)) + 1e-12;
    const std::vector<Vec> ZL = spectrogram(slice(x, a - Ls, a)), ZR = spectrogram(slice(x, b, b + Ls));
    const double sideMax = std::max(largest(ZL), largest(ZR));

    // Reference roughness of a join and of the inside, taken from the neighbours.
    const Vec d2c = secondDifference(x);
    const double middle = median(concat(slice(d2c, a - 2048, a - 8), slice(d2c, b + 8, b + 2048)));
    const double scale = 1e-9 > middle ? 1e-9 : middle;
    const double edgeRef = roughnessAt(d2c, a - Ln, b + Ln) / scale;
    const double insideRef = Ln > 12 ? (maxOf(slice(d2c, a - Ln + 4, a - 5)) + maxOf(slice(d2c, b + 4, b + Ln - 5))) / 2 / scale : 0.0;

    bool found = false;
    double bestCost = 0.0;
    Vec best;
    const int candidates = warpCrossfade ? 5 : 4;
    for (int index = 0; index < candidates; ++index) {
        Vec y;
        try {
            switch (index) {
            case 0: y = fillPitchWsola(ctx, a, b, sr); break;
            case 1: y = fillArLsExcite(ctx, a, b, sr); break;
            case 2: y = fillArBidirXfade(ctx, a, b, sr); break;
            case 3: y = fillAr48(ctx, a, b, sr); break;
            default: y = *warpCrossfade; break;
            }
        } catch (const PyError&) {
            continue;
        }
        if (len(y) != L || !allFinite(y))
            continue;

        Vec filled = x;
        assignSlice(filled, a, b, y);
        const double energyDb = 20 * std::log10(level(y) / nbRms);
        const double mid = 10 * std::log10(bandEnergy(y, sosMid) / nbMid);
        const double hf = 10 * std::log10(bandEnergy(y, sosHf) / nbHf);
        const double peak = 20 * std::log10((maxAbs(y) + 1e-12) / nbPeak);

        // Frames that overlap the hole.
        const Index pad = frameLength - frameHop;
        std::vector<Vec> A = spectrogram(slice(filled, a - pad, b + pad));
        std::vector<Vec> kept;
        for (Index i = 0; i < static_cast<Index>(A.size()); ++i)
            if (i * frameHop + frameLength > pad && i * frameHop < pad + L)
                kept.push_back(std::move(A[at(i)]));
        double floor = std::max(largest(kept), sideMax) * 1e-4;
        if (floor == 0.0)
            floor = std::numeric_limits<double>::min();
        const Vec refL = meanLogMagnitude(ZL, floor), refR = meanLogMagnitude(ZR, floor);
        const Vec own = meanLogMagnitude(kept, floor);
        Vec deviation(own.size());
        for (std::size_t k = 0; k < own.size(); ++k) {
            const double d = own[k] - (refL[k] + refR[k]) / 2;
            deviation[k] = d * d;
        }
        const double spec = std::sqrt(mean(deviation));

        const Vec d2 = secondDifference(filled);
        const double edge = roughnessAt(d2, a, b) / scale;
        const double inside = L > 12 ? maxOf(slice(d2, a + 4, b - 5)) / scale : 0.0;
        const double insideDev = std::log2((inside + 0.5) / (insideRef + 0.5));
        // Louder than the neighbours, a rougher join and spikes inside weigh most.
        const double cost = 1.0 * std::fabs(energyDb) + 0.8 * std::max(0.0, energyDb) + 0.5 * std::fabs(mid) +
                            0.5 * std::fabs(hf) + 0.6 * spec + 1.5 * std::max(0.0, edge - edgeRef) +
                            2.0 * std::max(0.0, peak - 1.0) + 3.0 * std::max(0.0, insideDev) +
                            1.0 * std::max(0.0, -insideDev - 0.5);
        if (!found || cost < bestCost) {
            found = true;
            bestCost = cost;
            best = std::move(y);
        }
    }
    if (!found)
        throw PyError("no candidate filled the hole");
    return best;
}

} // namespace afix::core::glitch
