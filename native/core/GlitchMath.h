#pragma once

// NumPy and SciPy calls the glitch repair needs on top of Numeric.h. Where the Python result
// feeds a comparison or a seed, the arithmetic order of the reference is kept.

#include <optional>
#include <stdexcept>
#include <vector>

#include "Numeric.h"

namespace afix::core::glitch {

using Index = long long;

// A condition on which the Python reference raises. Code that catches the exception there
// catches this here. Anywhere else it ends the repair, as it does in Python.
struct PyError : std::runtime_error {
    explicit PyError(const char* what) : std::runtime_error(what) {}
};

inline Index len(const Vec& x) { return static_cast<Index>(x.size()); }

// Python's // and % for a positive divisor.
inline Index floorDiv(Index a, Index b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }
inline Index floorMod(Index a, Index b) { return a - floorDiv(a, b) * b; }

// x[start:stop] with NumPy's rules: negative bounds count from the end, out-of-range bounds are cut.
Vec slice(const Vec& x, Index start, Index stop);
// x[index] for one element of an index array: negative wraps once, anything else out of range raises.
double at(const Vec& x, Index index);
// x[start:stop] = value and x[start:stop] = values under the same rules. A length mismatch raises.
void fillSlice(Vec& x, Index start, Index stop, double value);
void assignSlice(Vec& x, Index start, Index stop, const Vec& values);
Vec reversed(const Vec& x);
Vec concat(const Vec& a, const Vec& b);

// numpy.sum and numpy.mean of a contiguous array: pairwise summation, same order as NumPy.
double sum(const double* x, std::size_t n);
inline double sum(const Vec& x) { return sum(x.data(), x.size()); }
double mean(const Vec& x);
// numpy.mean(x ** 2).
double meanSquare(const Vec& x);
double dot(const double* a, const double* b, std::size_t n);
inline double dot(const Vec& a, const Vec& b) { return dot(a.data(), b.data(), a.size()); }

// numpy.max, numpy.max(numpy.abs()), numpy.argmax, numpy.argmin. An empty input raises.
double maxOf(const Vec& x);
double maxAbs(const Vec& x);
Index argmax(const Vec& x);
Index argmin(const Vec& x);
bool allFinite(const Vec& x);

// numpy.abs(x[2:] - 2 * x[1:-1] + x[:-2]).
Vec secondDifference(const Vec& x);
// numpy.correlate(a, v, "valid") for len(a) >= len(v).
Vec correlateValid(const Vec& a, const Vec& v);
// numpy.correlate(x, x, "full")[len(x) - 1:len(x) + order]: lags 0 to order.
Vec autocorrelation(const Vec& x, Index order);
// The FFT autocorrelation both AR candidates use: irfft(|rfft(x, nfft)|^2)[:lags + 1], nfft = 2^ceil(log2(2n)).
Vec autocorrelationFft(const Vec& x, Index lags);

// scipy.linalg.solve_toeplitz(c, b) for a symmetric matrix with first column c.
// Empty when SciPy raises: a non-finite input or a singular leading minor.
std::optional<Vec> solveToeplitz(const Vec& c, const Vec& b);

// scipy.signal.lfilter(b, [1.0], x) and scipy.signal.lfilter([1.0], a, x) with a[0] == 1.
Vec lfilterFir(const Vec& b, const Vec& x);
Vec lfilterAllPole(const Vec& a, const Vec& x);

// 0.5 - 0.5 * cos(pi * (arange(n) + 0.5) / n): the `_raised` helper of the Python modules.
Vec raised(Index n);
// numpy.hanning(m), with NumPy's own formula.
Vec hanningWindow(Index m);
// numpy.i0 for a non-negative argument.
double besselI0(double x);
// numpy.percentile(values, q), linear interpolation.
double percentile(Vec values, double q);
// numpy.linspace(first, last, count + 2)[1:-1].
Vec linspaceInside(double first, double last, Index count);
// numpy.argsort(values) of 64-bit integers with the default kind. The order of equal values is
// the one NumPy's introsort leaves, which the grid inference depends on.
std::vector<Index> argsort(const std::vector<Index>& values);

// Cholesky factor of a symmetric banded matrix: G[i][j] = band[|i - j|], plus `ridge` on the diagonal.
class BandedCholesky {
public:
    BandedCholesky(const Vec& band, Index size, double ridge);
    // False when the matrix is not positive definite, where LAPACK reports an error.
    bool ok() const { return valid; }
    // Solves G x = rhs.
    Vec solve(const Vec& rhs) const;
    // Solves L^T x = rhs for the lower factor L.
    Vec solveUpper(Vec rhs) const;

private:
    double& l(Index row, Index col) { return factor[static_cast<std::size_t>(row * (width + 1) + (row - col))]; }
    double l(Index row, Index col) const { return factor[static_cast<std::size_t>(row * (width + 1) + (row - col))]; }

    Index n = 0, width = 0;
    Vec factor;
    bool valid = true;
};

} // namespace afix::core::glitch
