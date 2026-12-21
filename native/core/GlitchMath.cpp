#include "GlitchMath.h"

#include <algorithm>
#include <cmath>

namespace afix::core::glitch {

namespace {

const double pi = 3.14159265358979323846264338327950288;

} // namespace

namespace {

// Resolves the bounds of x[start:stop] to 0 <= start <= stop <= n.
void resolve(Index n, Index& start, Index& stop) {
    auto bound = [n](Index i) { return std::clamp(i < 0 ? i + n : i, 0LL, n); };
    start = bound(start);
    stop = std::max(start, bound(stop));
}

} // namespace

Vec slice(const Vec& x, Index start, Index stop) {
    resolve(len(x), start, stop);
    return Vec(x.begin() + start, x.begin() + stop);
}

void fillSlice(Vec& x, Index start, Index stop, double value) {
    resolve(len(x), start, stop);
    std::fill(x.begin() + start, x.begin() + stop, value);
}

void assignSlice(Vec& x, Index start, Index stop, const Vec& values) {
    resolve(len(x), start, stop);
    if (stop - start != len(values))
        throw PyError("slice assignment with a different length");
    std::copy(values.begin(), values.end(), x.begin() + start);
}

double at(const Vec& x, Index index) {
    const Index n = len(x);
    if (index < 0)
        index += n;
    if (index < 0 || index >= n)
        throw PyError("index out of bounds");
    return x[static_cast<std::size_t>(index)];
}

Vec reversed(const Vec& x) { return Vec(x.rbegin(), x.rend()); }

Vec concat(const Vec& a, const Vec& b) {
    Vec out;
    out.reserve(a.size() + b.size());
    out.insert(out.end(), a.begin(), a.end());
    out.insert(out.end(), b.begin(), b.end());
    return out;
}

// DOUBLE_pairwise_sum in numpy/core/src/umath/loops_utils.h.src.
double sum(const double* a, std::size_t n) {
    if (n < 8) {
        double res = -0.0;
        for (std::size_t i = 0; i < n; ++i)
            res += a[i];
        return res;
    }
    if (n <= 128) {
        double r[8];
        for (int j = 0; j < 8; ++j)
            r[j] = a[j];
        std::size_t i = 8;
        for (; i < n - (n % 8); i += 8)
            for (int j = 0; j < 8; ++j)
                r[j] += a[i + static_cast<std::size_t>(j)];
        double res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i)
            res += a[i];
        return res;
    }
    std::size_t half = n / 2;
    half -= half % 8;
    return sum(a, half) + sum(a + half, n - half);
}

double mean(const Vec& x) {
    if (x.empty())
        return std::nan("");
    return sum(x) / static_cast<double>(x.size());
}

double meanSquare(const Vec& x) {
    Vec squared(x.size());
    for (std::size_t i = 0; i < x.size(); ++i)
        squared[i] = x[i] * x[i];
    return mean(squared);
}

// Eight running sums that do not wait on each other. The order is written out, so every
// compiler gives the same result.
double dot(const double* a, const double* b, std::size_t n) {
    double acc[8] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    std::size_t i = 0;
    for (; i + 8 <= n; i += 8)
        for (std::size_t k = 0; k < 8; ++k)
            acc[k] += a[i + k] * b[i + k];
    double total = ((acc[0] + acc[1]) + (acc[2] + acc[3])) + ((acc[4] + acc[5]) + (acc[6] + acc[7]));
    for (; i < n; ++i)
        total += a[i] * b[i];
    return total;
}

double maxOf(const Vec& x) {
    if (x.empty())
        throw PyError("max of an empty array");
    double best = x[0];
    for (double v : x) {
        if (std::isnan(v))
            return v;
        best = std::max(best, v);
    }
    return best;
}

double maxAbs(const Vec& x) {
    if (x.empty())
        throw PyError("max of an empty array");
    double best = 0.0;
    for (double v : x) {
        if (std::isnan(v))
            return v;
        best = std::max(best, std::fabs(v));
    }
    return best;
}

Index argmax(const Vec& x) {
    if (x.empty())
        throw PyError("argmax of an empty array");
    std::size_t best = 0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        if (std::isnan(x[i]))
            return static_cast<Index>(i);
        if (x[i] > x[best])
            best = i;
    }
    return static_cast<Index>(best);
}

Index argmin(const Vec& x) {
    if (x.empty())
        throw PyError("argmin of an empty array");
    std::size_t best = 0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        if (std::isnan(x[i]))
            return static_cast<Index>(i);
        if (x[i] < x[best])
            best = i;
    }
    return static_cast<Index>(best);
}

bool allFinite(const Vec& x) {
    for (double v : x)
        if (!std::isfinite(v))
            return false;
    return true;
}

Vec secondDifference(const Vec& x) {
    if (x.size() < 3)
        return {};
    Vec out(x.size() - 2);
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = std::fabs(x[i + 2] - 2 * x[i + 1] + x[i]);
    return out;
}

Vec correlateValid(const Vec& a, const Vec& v) {
    if (a.size() < v.size() || v.empty())
        throw PyError("correlate needs the longer array first");
    Vec out(a.size() - v.size() + 1);
    for (std::size_t j = 0; j < out.size(); ++j)
        out[j] = dot(a.data() + j, v.data(), v.size());
    return out;
}

Vec autocorrelation(const Vec& x, Index order) {
    if (len(x) <= order)
        throw PyError("too few samples for the autocorrelation");
    Vec r(static_cast<std::size_t>(order + 1));
    for (Index k = 0; k <= order; ++k)
        r[static_cast<std::size_t>(k)] = dot(x.data(), x.data() + k, x.size() - static_cast<std::size_t>(k));
    return r;
}

Vec autocorrelationFft(const Vec& x, Index lags) {
    if (x.empty())
        throw PyError("autocorrelation of an empty array");
    const auto nfft = static_cast<std::size_t>(1) << static_cast<int>(std::ceil(std::log2(2.0 * static_cast<double>(x.size()))));
    CVec spectrum = rfft(x, nfft);
    for (auto& value : spectrum)
        value = Complex(value.real() * value.real() + value.imag() * value.imag(), 0.0);
    Vec r = irfft(spectrum, nfft);
    r.resize(static_cast<std::size_t>(std::min<Index>(lags + 1, static_cast<Index>(nfft))));
    return r;
}

// levinson() in scipy/linalg/_solve_toeplitz.pyx, for a real symmetric matrix.
std::optional<Vec> solveToeplitz(const Vec& c, const Vec& b) {
    const Index n = len(b);
    if (n == 0 || len(c) != n)
        throw PyError("solve_toeplitz: incompatible dimensions");
    if (!allFinite(c) || !allFinite(b))
        return std::nullopt;
    // The first column reversed, then the first row: both are c for a symmetric matrix.
    Vec line(static_cast<std::size_t>(2 * n - 1));
    for (Index k = 0; k < n; ++k)
        line[static_cast<std::size_t>(n - 1 + k)] = line[static_cast<std::size_t>(n - 1 - k)] = c[static_cast<std::size_t>(k)];
    auto a = [&](Index i) { return line[static_cast<std::size_t>(i)]; };
    Vec x(static_cast<std::size_t>(n), 0.0), g(x), h(x);
    if (a(n - 1) == 0)
        return std::nullopt;
    x[0] = b[0] / a(n - 1);
    if (n == 1)
        return x;
    g[0] = a(n - 2) / a(n - 1);
    h[0] = a(n) / a(n - 1);
    for (Index m = 1; m < n; ++m) {
        double xNum = -b[static_cast<std::size_t>(m)], xDen = -a(n - 1);
        for (Index j = 0; j < m; ++j) {
            const Index nmj = n + m - (j + 1);
            xNum = xNum + a(nmj) * x[static_cast<std::size_t>(j)];
            xDen = xDen + a(nmj) * g[static_cast<std::size_t>(m - j - 1)];
        }
        if (xDen == 0)
            return std::nullopt;
        const double xm = xNum / xDen;
        x[static_cast<std::size_t>(m)] = xm;
        for (Index j = 0; j < m; ++j)
            x[static_cast<std::size_t>(j)] = x[static_cast<std::size_t>(j)] - xm * g[static_cast<std::size_t>(m - j - 1)];
        if (m == n - 1)
            return x;

        double gNum = -a(n - m - 2), hNum = -a(n + m), gDen = -a(n - 1);
        for (Index j = 0; j < m; ++j) {
            gNum = gNum + a(n + j - m - 1) * g[static_cast<std::size_t>(j)];
            hNum = hNum + a(n + m - j - 1) * h[static_cast<std::size_t>(j)];
            gDen = gDen + a(n + j - m - 1) * h[static_cast<std::size_t>(m - j - 1)];
        }
        if (gDen == 0.0)
            return std::nullopt;
        g[static_cast<std::size_t>(m)] = gNum / gDen;
        h[static_cast<std::size_t>(m)] = hNum / xDen;
        Index k = m - 1;
        const Index half = (m + 1) >> 1;
        const double c1 = g[static_cast<std::size_t>(m)], c2 = h[static_cast<std::size_t>(m)];
        for (Index j = 0; j < half; ++j) {
            const double gj = g[static_cast<std::size_t>(j)], gk = g[static_cast<std::size_t>(k)];
            const double hj = h[static_cast<std::size_t>(j)], hk = h[static_cast<std::size_t>(k)];
            g[static_cast<std::size_t>(j)] = gj - (c1 * hk);
            g[static_cast<std::size_t>(k)] = gk - (c1 * hj);
            h[static_cast<std::size_t>(j)] = hj - (c2 * gk);
            h[static_cast<std::size_t>(k)] = hk - (c2 * gj);
            --k;
        }
    }
    return x;
}

// SciPy takes the numpy.convolve route for a filter without feedback: convolve(b, x)[:len(x)].
Vec lfilterFir(const Vec& b, const Vec& x) {
    const Vec taps = reversed(b);
    Vec y(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) {
        const std::size_t used = std::min(b.size(), i + 1);
        y[i] = dot(taps.data() + (b.size() - used), x.data() + (i + 1 - used), used);
    }
    return y;
}

// The transposed direct form II loop of scipy/signal/_lfilter.c.in with b = [1, 0, ...].
Vec lfilterAllPole(const Vec& a, const Vec& x) {
    const std::size_t order = a.size() - 1;
    Vec y(x.size());
    if (order == 0)
        return x;
    Vec z(order, 0.0);
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double out = z[0] + x[i];
        for (std::size_t k = 0; k + 1 < order; ++k)
            z[k] = z[k + 1] - out * a[k + 1];
        z[order - 1] = -out * a[order];
        y[i] = out;
    }
    return y;
}

Vec raised(Index n) {
    Vec w(static_cast<std::size_t>(std::max<Index>(n, 0)));
    for (Index i = 0; i < n; ++i)
        w[static_cast<std::size_t>(i)] = 0.5 - 0.5 * std::cos(pi * (static_cast<double>(i) + 0.5) / static_cast<double>(n));
    return w;
}

Vec hanningWindow(Index m) {
    if (m < 1)
        return {};
    if (m == 1)
        return Vec(1, 1.0);
    Vec w(static_cast<std::size_t>(m));
    for (Index i = 0; i < m; ++i)
        w[static_cast<std::size_t>(i)] = 0.5 + 0.5 * std::cos(pi * static_cast<double>(1 - m + 2 * i) / static_cast<double>(m - 1));
    return w;
}

double besselI0(double x) {
    const double q = x * x / 4.0;
    double total = 1.0, term = 1.0;
    for (int k = 1; k < 500; ++k) {
        term *= q / (static_cast<double>(k) * k);
        total += term;
        if (term < total * 1e-17)
            break;
    }
    return total;
}

// numpy.percentile, method "linear": the virtual index and _lerp of numpy/lib/function_base.py.
double percentile(Vec values, double q) {
    if (values.empty())
        throw PyError("percentile of an empty array");
    std::sort(values.begin(), values.end());
    const auto n = static_cast<double>(values.size());
    const double position = (n - 1) * (q / 100.0);
    Index below = static_cast<Index>(std::floor(position));
    Index above = below + 1;
    const double gamma = position - static_cast<double>(below);
    if (position >= n - 1)
        below = above = len(values) - 1;
    if (position < 0)
        below = above = 0;
    const double lower = values[static_cast<std::size_t>(below)], upper = values[static_cast<std::size_t>(above)];
    const double span = upper - lower;
    return gamma >= 0.5 ? upper - span * (1 - gamma) : lower + span * gamma;
}

Vec linspaceInside(double first, double last, Index count) {
    Vec out(static_cast<std::size_t>(std::max<Index>(count, 0)));
    const double step = (last - first) / static_cast<double>(count + 1);
    for (Index i = 0; i < count; ++i)
        out[static_cast<std::size_t>(i)] = static_cast<double>(i + 1) * step + first;
    return out;
}

// aquicksort_ in numpy/core/src/npysort/quicksort.cpp, with aheapsort_ when the recursion runs deep.
std::vector<Index> argsort(const std::vector<Index>& v) {
    const Index num = static_cast<Index>(v.size());
    std::vector<Index> order(v.size());
    for (Index i = 0; i < num; ++i)
        order[static_cast<std::size_t>(i)] = i;
    if (num < 2)
        return order;
    auto value = [&](Index position) { return v[static_cast<std::size_t>(order[static_cast<std::size_t>(position)])]; };
    auto swap = [&](Index i, Index j) { std::swap(order[static_cast<std::size_t>(i)], order[static_cast<std::size_t>(j)]); };
    auto heapsort = [&](Index first, Index n) {
        // One-based heap over order[first .. first + n).
        auto slot = [&](Index i) -> Index& { return order[static_cast<std::size_t>(first + i - 1)]; };
        auto sift = [&](Index i, Index tmp, Index size) {
            for (Index j = i << 1; j <= size;) {
                if (j < size && v[static_cast<std::size_t>(slot(j))] < v[static_cast<std::size_t>(slot(j + 1))])
                    ++j;
                if (v[static_cast<std::size_t>(tmp)] < v[static_cast<std::size_t>(slot(j))]) {
                    slot(i) = slot(j);
                    i = j;
                    j += j;
                } else {
                    break;
                }
            }
            slot(i) = tmp;
        };
        for (Index l = n >> 1; l > 0; --l)
            sift(l, slot(l), n);
        for (; n > 1;) {
            const Index tmp = slot(n);
            slot(n) = slot(1);
            n -= 1;
            sift(1, tmp, n);
        }
    };

    std::vector<Index> stack;
    std::vector<int> depths;
    Index pl = 0, pr = num - 1;
    int depth = 0;
    for (Index rest = num; rest >>= 1;)
        ++depth;
    depth *= 2;
    for (;;) {
        if (depth < 0) {
            heapsort(pl, pr - pl + 1);
        } else {
            while (pr - pl > 15) {
                const Index pm = pl + ((pr - pl) >> 1);
                if (value(pm) < value(pl))
                    swap(pm, pl);
                if (value(pr) < value(pm))
                    swap(pr, pm);
                if (value(pm) < value(pl))
                    swap(pm, pl);
                const Index pivot = value(pm);
                Index up = pl, down = pr - 1;
                swap(pm, down);
                for (;;) {
                    do
                        ++up;
                    while (value(up) < pivot);
                    do
                        --down;
                    while (pivot < value(down));
                    if (up >= down)
                        break;
                    swap(up, down);
                }
                swap(up, pr - 1);
                // The larger part waits on the stack.
                if (up - pl < pr - up) {
                    stack.push_back(up + 1);
                    stack.push_back(pr);
                    pr = up - 1;
                } else {
                    stack.push_back(pl);
                    stack.push_back(up - 1);
                    pl = up + 1;
                }
                depths.push_back(--depth);
            }
            for (Index up = pl + 1; up <= pr; ++up) {
                const Index moved = order[static_cast<std::size_t>(up)];
                const Index key = v[static_cast<std::size_t>(moved)];
                Index down = up;
                while (down > pl && key < value(down - 1)) {
                    order[static_cast<std::size_t>(down)] = order[static_cast<std::size_t>(down - 1)];
                    --down;
                }
                order[static_cast<std::size_t>(down)] = moved;
            }
        }
        if (stack.empty())
            break;
        pr = stack.back();
        stack.pop_back();
        pl = stack.back();
        stack.pop_back();
        depth = depths.back();
        depths.pop_back();
    }
    return order;
}

BandedCholesky::BandedCholesky(const Vec& band, Index size, double ridge)
    : n(size), width(std::min<Index>(len(band) - 1, std::max<Index>(size - 1, 0))),
      factor(static_cast<std::size_t>(size * (width + 1)), 0.0) {
    for (Index j = 0; j < n && valid; ++j) {
        for (Index i = j; i <= std::min(n - 1, j + width); ++i) {
            double acc = band[static_cast<std::size_t>(i - j)] + (i == j ? ridge : 0.0);
            for (Index k = std::max<Index>(0, i - width); k < j; ++k)
                acc -= l(i, k) * l(j, k);
            if (i == j) {
                if (!(acc > 0.0)) {
                    valid = false;
                    break;
                }
                l(j, j) = std::sqrt(acc);
            } else {
                l(i, j) = acc / l(j, j);
            }
        }
    }
}

Vec BandedCholesky::solveUpper(Vec rhs) const {
    for (Index i = n - 1; i >= 0; --i) {
        double acc = rhs[static_cast<std::size_t>(i)];
        for (Index k = i + 1; k <= std::min(n - 1, i + width); ++k)
            acc -= l(k, i) * rhs[static_cast<std::size_t>(k)];
        rhs[static_cast<std::size_t>(i)] = acc / l(i, i);
    }
    return rhs;
}

Vec BandedCholesky::solve(const Vec& rhs) const {
    Vec y(rhs);
    for (Index i = 0; i < n; ++i) {
        double acc = y[static_cast<std::size_t>(i)];
        for (Index k = std::max<Index>(0, i - width); k < i; ++k)
            acc -= l(i, k) * y[static_cast<std::size_t>(k)];
        y[static_cast<std::size_t>(i)] = acc / l(i, i);
    }
    return solveUpper(std::move(y));
}

} // namespace afix::core::glitch
