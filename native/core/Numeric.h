#pragma once

// Double-precision numerics that mirror the NumPy and SciPy calls used by the
// offline Python engine. Each function names the call it reproduces. Results
// agree with the reference to rounding error, which the parity gate checks.

#include <array>
#include <complex>
#include <cstddef>
#include <vector>

namespace afix::core {

using Vec = std::vector<double>;
using Complex = std::complex<double>;
using CVec = std::vector<Complex>;

// One second-order section, a0 normalised to 1: {b0, b1, b2, a1, a2}.
using Section = std::array<double, 5>;
using Sos = std::vector<Section>;

// numpy.fft.rfft(x, n) and numpy.fft.irfft(X, n). Input is zero-padded or cut to n.
CVec rfft(const double* x, std::size_t length, std::size_t n);
inline CVec rfft(const Vec& x, std::size_t n) { return rfft(x.data(), x.size(), n); }
inline CVec rfft(const Vec& x) { return rfft(x.data(), x.size(), x.size()); }
Vec irfft(const CVec& spectrum, std::size_t n);

// numpy.fft.fft / ifft. `ortho` selects norm="ortho".
CVec fft(const CVec& x, bool ortho = false);
CVec ifft(const CVec& x, bool ortho = false);

// numpy.hanning(m).
Vec hanning(std::size_t m);

// numpy.median. Takes a copy because selection reorders its input.
double median(Vec values);

// scipy.signal.butter(order, cut, btype, fs=sr, output="sos"). `high` is used by the band-pass only.
enum class Band { lowpass, highpass, bandpass };
Sos butter(int order, Band band, double low, double high, double sr);

// scipy.signal.iirnotch(hz, q, fs=sr) as a single section.
Section iirnotch(double hz, double q, double sr);

// scipy.signal.sosfiltfilt(sos, x). padlen < 0 selects SciPy's default.
Vec sosfiltfilt(const Sos& sos, const double* x, std::size_t length, long long padlen = -1);
inline Vec sosfiltfilt(const Sos& sos, const Vec& x, long long padlen = -1) {
    return sosfiltfilt(sos, x.data(), x.size(), padlen);
}

// scipy.signal.sosfilt(sos, x): one causal pass from rest.
Vec sosfilt(const Sos& sos, const double* x, std::size_t length);
inline Vec sosfilt(const Sos& sos, const Vec& x) { return sosfilt(sos, x.data(), x.size()); }

// scipy.signal.resample_poly(x, 1, down) with the default Kaiser (beta 5) design.
Vec decimate(const double* x, std::size_t length, int down);

// scipy.signal.resample_poly(x, up, down) with the default Kaiser (beta 5) design and zero padding.
// Each output sample adds its products in the order SciPy's upfirdn does: oldest input sample first.
Vec resamplePoly(const double* x, std::size_t length, int up, int down);
inline Vec resamplePoly(const Vec& x, int up, int down) { return resamplePoly(x.data(), x.size(), up, down); }
// The same call on a float32 array: SciPy casts the filter to float32 and filters in float32.
std::vector<float> resamplePoly(const float* x, std::size_t length, int up, int down);

// scipy.ndimage.uniform_filter1d(x, size) with the default mode "reflect" and origin 0.
Vec uniformFilter1d(const Vec& x, int size);

// numpy.percentile(values, percent) with the default linear interpolation. NaN for an empty input.
double percentile(Vec values, double percent);

// The sum numpy.add.reduce gives for a contiguous run: pairwise in blocks of up to 128, eight partial
// sums per block. numpy.sum and numpy.mean over a 1-D array or over the last axis use it.
double pairwiseSum(const double* x, std::size_t length);
float pairwiseSum(const float* x, std::size_t length);

// Root mean square, 0 for an empty range: the Python helper `rms`.
double rms(const double* x, std::size_t length);

} // namespace afix::core
