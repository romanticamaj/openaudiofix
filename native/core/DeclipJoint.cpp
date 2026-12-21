// Port of declip_joint in openaudiofix/algorithms/declip.py: every clipped sample of a frame
// is an unknown bounded by its polarity, and the AR prediction error of the frame is minimised.
//
// Python builds the prediction-error matrix B as a sparse band and then works on the dense
// columns of the unknowns. Here everything stays in band form: two unknowns further apart
// than the AR order share no row of B, so B'B and its Cholesky factor are banded too.

#include <algorithm>
#include <cmath>

#include "DeclipDetail.h"

namespace afix::core::declip {

namespace {

const std::size_t order = 128;       // ORDER
const double maxGain = 8.0;          // MAX_GAIN
const long long frameLength = 8192;  // J_FRAME
const long long margin = 768;        // J_MARGIN

// _iters_for: fewer Janssen rounds as the clipped share of the frame grows.
int iterationsFor(double fraction) {
    if (fraction < 0.04)
        return 3;
    if (fraction < 0.08)
        return 2;
    return 1;
}

// numpy.add.reduce on a contiguous array: pairwise, with eight running sums per block.
double pairwiseSum(const double* a, std::size_t n) {
    if (n < 8) {
        double sum = 0.0;
        for (std::size_t i = 0; i < n; ++i)
            sum += a[i];
        return sum;
    }
    if (n <= 128) {
        double r[8];
        for (std::size_t j = 0; j < 8; ++j)
            r[j] = a[j];
        std::size_t i = 8;
        for (; i < n - n % 8; i += 8)
            for (std::size_t j = 0; j < 8; ++j)
                r[j] += a[i + j];
        double sum = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i)
            sum += a[i];
        return sum;
    }
    std::size_t half = n / 2;
    half -= half % 8;
    return pairwiseSum(a, half) + pairwiseSum(a + half, n - half);
}

// scipy.linalg.solve_toeplitz(r[:p], r[1:p + 1]): the Levinson recursion of
// scipy/linalg/_solve_toeplitz.pyx, in its order of operations, for a symmetric matrix.
bool levinson(const double* r, std::size_t p, Vec& x) {
    // SciPy's `a` holds the first column mirrored around index p - 1.
    auto a = [&](std::size_t index) { return r[index >= p - 1 ? index - (p - 1) : (p - 1) - index]; };
    const double* b = r + 1;
    x.assign(p, 0.0);
    Vec g(p, 0.0), h(p, 0.0);
    if (a(p - 1) == 0.0)
        return false;
    x[0] = b[0] / a(p - 1);
    if (p == 1)
        return true;
    g[0] = a(p - 2) / a(p - 1);
    h[0] = a(p) / a(p - 1);
    for (std::size_t m = 1; m < p; ++m) {
        double xNum = -b[m], xDen = -a(p - 1);
        for (std::size_t j = 0; j < m; ++j) {
            const std::size_t nmj = p + m - (j + 1);
            xNum = xNum + a(nmj) * x[j];
            xDen = xDen + a(nmj) * g[m - j - 1];
        }
        if (xDen == 0.0)
            return false;
        x[m] = xNum / xDen;
        for (std::size_t j = 0; j < m; ++j)
            x[j] = x[j] - x[m] * g[m - j - 1];
        if (m == p - 1)
            return true;
        double gNum = -a(p - m - 2), hNum = -a(p + m), gDen = -a(p - 1);
        for (std::size_t j = 0; j < m; ++j) {
            gNum = gNum + a(p + j - m - 1) * g[j];
            hNum = hNum + a(p + m - j - 1) * h[j];
            gDen = gDen + a(p + j - m - 1) * h[m - j - 1];
        }
        if (gDen == 0.0)
            return false;
        g[m] = gNum / gDen;
        h[m] = hNum / xDen;
        const double c1 = g[m], c2 = h[m];
        std::size_t k = m - 1;
        for (std::size_t j = 0; j < (m + 1) / 2; ++j, --k) {
            const double gj = g[j], gk = g[k], hj = h[j], hk = h[k];
            g[j] = gj - c1 * hk;
            g[k] = gk - c1 * hj;
            h[j] = hj - c2 * gk;
            h[k] = hk - c2 * gj;
        }
    }
    return true;
}

// _ar_fft: autocorrelation through the FFT, then Yule-Walker. The frame must be continuous.
bool arCoefficients(const Vec& frame, Vec& coefficients) {
    const std::size_t n = frame.size();
    const double mean = pairwiseSum(frame.data(), n) / static_cast<double>(n);
    Vec centred(n);
    for (std::size_t i = 0; i < n; ++i)
        centred[i] = frame[i] - mean;
    std::size_t nfft = 1; // 1 << (2 n - 1).bit_length()
    while (nfft <= 2 * n - 1)
        nfft <<= 1;
    CVec spectrum = rfft(centred, nfft);
    for (auto& bin : spectrum)
        bin = Complex(bin.real() * bin.real() + bin.imag() * bin.imag(), 0.0);
    Vec r = irfft(spectrum, nfft);
    if (!(r[0] > 0.0))
        return false;
    r[0] *= 1.0001;
    if (!levinson(r.data(), order, coefficients))
        return false;
    return std::all_of(coefficients.begin(), coefficients.end(), [](double v) { return std::isfinite(v); });
}

// reconstruct_frame. `frame` is the continuous current estimate and is updated in place with
// the last round that succeeded. Returns false when no round did.
bool reconstructFrame(Vec& frame, const std::vector<std::size_t>& unknown, const Vec& lb, const Vec& ub, double cap,
                      int rounds, const std::function<void()>& poll) {
    const std::size_t n = frame.size(), p = order, count = unknown.size(), rows = n - p;
    // Unknowns within p samples of each other share rows of B. That is the band of B'B.
    std::size_t band = 0;
    for (std::size_t i = 0, first = 0; i < count; ++i) {
        while (unknown[i] - unknown[first] > p)
            ++first;
        band = std::max(band, i - first);
    }

    bool solved = false;
    Vec coefficients, filter(p + 1), known(n), residual(rows), correlation(p + 1), target(count), y;
    for (int round = 0; round < std::max(1, rounds); ++round) {
        poll();
        if (!arCoefficients(frame, coefficients))
            break;
        // Row m of B holds filter[p - d] in column m + d: the prediction error at sample m + p.
        filter[0] = 1.0;
        for (std::size_t k = 0; k < p; ++k)
            filter[k + 1] = -coefficients[k];

        // rhs = -(B z), z being the frame with its unknowns set to zero.
        known = frame;
        for (std::size_t index : unknown)
            known[index] = 0.0;
        for (std::size_t m = 0; m < rows; ++m) {
            double sum = 0.0;
            for (std::size_t d = 0; d <= p; ++d)
                sum += filter[p - d] * known[m + d];
            residual[m] = -sum;
        }

        // M = Bu' Bu. Away from the frame edges an entry depends on the distance alone.
        for (std::size_t lag = 0; lag <= p; ++lag) {
            double sum = 0.0;
            for (std::size_t t = 0; t + lag <= p; ++t)
                sum += filter[t] * filter[t + lag];
            correlation[lag] = sum;
        }
        BandLower lower(count, band);
        double trace = 0.0;
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t ci = unknown[i];
            for (std::size_t j = i - std::min(i, band); j <= i; ++j) {
                const std::size_t cj = unknown[j];
                if (ci - cj > p)
                    continue;
                if (ci >= p && cj < rows) {
                    lower.at(i, j) = correlation[ci - cj];
                } else {
                    double sum = 0.0;
                    for (std::size_t m = ci >= p ? ci - p : 0; m <= std::min(rows - 1, cj); ++m)
                        sum += filter[p + m - ci] * filter[p + m - cj];
                    lower.at(i, j) = sum;
                }
            }
            trace += lower.at(i, i);
        }
        const double ridge = 1e-9 * std::max(trace / static_cast<double>(count), 1e-12);
        for (std::size_t i = 0; i < count; ++i)
            lower.at(i, i) += ridge;

        // Cholesky M = L L', in place.
        bool positive = true;
        for (std::size_t i = 0; i < count && positive; ++i) {
            for (std::size_t j = i - std::min(i, band); j <= i; ++j) {
                double sum = lower.at(i, j);
                for (std::size_t k = i - std::min(i, band); k < j; ++k)
                    if (j - k <= band)
                        sum -= lower.at(i, k) * lower.at(j, k);
                if (j < i) {
                    lower.at(i, j) = sum / lower.at(j, j);
                } else if (sum > 0.0) {
                    lower.at(i, i) = std::sqrt(sum);
                } else {
                    positive = false;
                }
            }
        }
        if (!positive)
            break;

        // bprime = L^-1 Bu' rhs, so that |Bu u - rhs|^2 = |L' u - bprime|^2 + const.
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t c = unknown[i];
            double sum = 0.0;
            for (std::size_t m = c >= p ? c - p : 0; m <= std::min(rows - 1, c); ++m)
                sum += filter[p + m - c] * residual[m];
            for (std::size_t k = i - std::min(i, band); k < i; ++k)
                sum -= lower.at(i, k) * target[k];
            target[i] = sum / lower.at(i, i);
        }

        if (!lsqLinear(lower, target, lb, ub, y, poll))
            break;
        bool sane = true;
        for (double value : y)
            sane = sane && std::isfinite(value) && std::abs(value) <= cap * 1.001;
        if (!sane)
            break;
        // Reliable samples never move. Only the unknowns are updated.
        for (std::size_t i = 0; i < count; ++i)
            frame[unknown[i]] = y[i];
        solved = true;
    }
    return solved;
}

} // namespace

Vec declipJoint(const Vec& x, const Threshold& threshold, const Tick& tick) {
    const auto length = static_cast<long long>(x.size());
    std::vector<char> mask(x.size());
    for (std::size_t i = 0; i < x.size(); ++i)
        mask[i] = x[i] >= threshold.pos || x[i] <= threshold.neg;
    const double cap = std::max(std::abs(threshold.pos), std::abs(threshold.neg)) * maxGain;

    Vec y = x;
    const long long core = frameLength - 2 * margin;
    double done = 0.0;
    const std::function<void()> poll = [&] { tick(done); };
    for (long long c0 = 0; c0 < length; c0 += core) {
        const long long c1 = std::min(length, c0 + core);
        if (std::none_of(mask.begin() + c0, mask.begin() + c1, [](char m) { return m != 0; }))
            continue;
        done = static_cast<double>(c0) / static_cast<double>(length);
        // The margins are solved for context but not written back.
        const long long f0 = std::max(0LL, c0 - margin), f1 = std::min(length, c1 + margin);
        std::vector<std::size_t> unknown;
        Vec lb, ub;
        for (long long i = f0; i < f1; ++i) {
            if (!mask[static_cast<std::size_t>(i)])
                continue;
            unknown.push_back(static_cast<std::size_t>(i - f0));
            const bool positive = x[static_cast<std::size_t>(i)] >= 0.0;
            lb.push_back(positive ? threshold.pos : -cap);
            ub.push_back(positive ? cap : threshold.neg);
        }
        Vec frame(y.begin() + f0, y.begin() + f1);
        if (frame.size() <= order * 2 + 8)
            continue;
        const double fraction = static_cast<double>(unknown.size()) / static_cast<double>(frame.size());
        if (!reconstructFrame(frame, unknown, lb, ub, cap, iterationsFor(fraction), poll))
            continue;
        for (long long i = c0; i < c1; ++i)
            if (mask[static_cast<std::size_t>(i)])
                y[static_cast<std::size_t>(i)] = frame[static_cast<std::size_t>(i - f0)];
    }
    return y;
}

} // namespace afix::core::declip
