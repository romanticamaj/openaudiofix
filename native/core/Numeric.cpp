#include "Numeric.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

#define POCKETFFT_NO_MULTITHREADING
#include "third_party/pocketfft_hdronly.hpp"

namespace afix::core {

namespace {

const double pi = 3.14159265358979323846264338327950288;

using pocketfft::shape_t;
using pocketfft::stride_t;

} // namespace

CVec rfft(const double* x, std::size_t length, std::size_t n) {
    if (n == 0)
        throw std::invalid_argument("rfft needs at least one point");
    Vec in(n, 0.0);
    std::copy(x, x + std::min(length, n), in.begin());
    CVec out(n / 2 + 1);
    pocketfft::r2c(shape_t{n}, stride_t{sizeof(double)}, stride_t{sizeof(Complex)}, 0, pocketfft::FORWARD,
                   in.data(), out.data(), 1.0);
    return out;
}

Vec irfft(const CVec& spectrum, std::size_t n) {
    if (n == 0)
        throw std::invalid_argument("irfft needs at least one point");
    CVec in(n / 2 + 1, Complex(0, 0));
    std::copy(spectrum.begin(), spectrum.begin() + static_cast<std::ptrdiff_t>(std::min(spectrum.size(), in.size())),
              in.begin());
    Vec out(n);
    pocketfft::c2r(shape_t{n}, stride_t{sizeof(Complex)}, stride_t{sizeof(double)}, 0, pocketfft::BACKWARD,
                   in.data(), out.data(), 1.0 / static_cast<double>(n));
    return out;
}

static CVec transform(const CVec& x, bool forward, bool ortho) {
    CVec out(x.size());
    if (x.empty())
        return out;
    const auto n = static_cast<double>(x.size());
    const double scale = ortho ? 1.0 / std::sqrt(n) : (forward ? 1.0 : 1.0 / n);
    pocketfft::c2c(shape_t{x.size()}, stride_t{sizeof(Complex)}, stride_t{sizeof(Complex)}, shape_t{0}, forward,
                   x.data(), out.data(), scale);
    return out;
}

CVec fft(const CVec& x, bool ortho) { return transform(x, true, ortho); }
CVec ifft(const CVec& x, bool ortho) { return transform(x, false, ortho); }

Vec hanning(std::size_t m) {
    Vec w(m);
    if (m == 1)
        w[0] = 1.0;
    for (std::size_t i = 0; m > 1 && i < m; ++i)
        w[i] = 0.5 - 0.5 * std::cos(2.0 * pi * static_cast<double>(i) / static_cast<double>(m - 1));
    return w;
}

double median(Vec values) {
    if (values.empty())
        return std::nan("");
    const auto mid = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), mid, values.end());
    if (values.size() % 2)
        return *mid;
    const double upper = *mid;
    return 0.5 * (*std::max_element(values.begin(), mid) + upper);
}

double rms(const double* x, std::size_t length) {
    if (length == 0)
        return 0.0;
    double sum = 0.0;
    for (std::size_t i = 0; i < length; ++i)
        sum += x[i] * x[i];
    return std::sqrt(sum / static_cast<double>(length));
}

// ---------------------------------------------------------------------------------------------
// Butterworth design: buttap -> lp2{lp,hp,bp}_zpk -> bilinear_zpk -> sections.
// ---------------------------------------------------------------------------------------------

Sos butter(int order, Band band, double low, double high, double sr) {
    if (order < 2 || order % 2)
        throw std::invalid_argument("butter supports even orders only");
    const double fs = 2.0; // SciPy designs with normalised frequency and fs = 2.
    auto warp = [&](double hz) { return 2.0 * fs * std::tan(pi * (2.0 * hz / sr) / fs); };

    CVec poles;
    for (int m = -order + 1; m < order; m += 2)
        poles.push_back(-std::exp(Complex(0, pi * m / (2.0 * order))));
    CVec zeros;
    double gain = 1.0;

    if (band == Band::lowpass) {
        const double wo = warp(low);
        for (auto& p : poles)
            p *= wo;
        gain *= std::pow(wo, order);
    } else if (band == Band::highpass) {
        const double wo = warp(low);
        Complex product(1, 0);
        for (auto& p : poles) {
            product *= -p;
            p = wo / p;
        }
        zeros.assign(static_cast<std::size_t>(order), Complex(0, 0));
        gain *= (Complex(1, 0) / product).real();
    } else {
        const double w0 = warp(low), w1 = warp(high);
        const double bw = w1 - w0, wo = std::sqrt(w0 * w1);
        CVec shifted;
        for (const auto& p : poles) {
            const Complex scaled = p * (bw / 2.0);
            const Complex root = std::sqrt(scaled * scaled - wo * wo);
            shifted.push_back(scaled + root);
        }
        for (const auto& p : poles) {
            const Complex scaled = p * (bw / 2.0);
            const Complex root = std::sqrt(scaled * scaled - wo * wo);
            shifted.push_back(scaled - root);
        }
        poles = shifted;
        zeros.assign(static_cast<std::size_t>(order), Complex(0, 0));
        gain *= std::pow(bw, order);
    }

    // bilinear_zpk with fs = 2. Zeros at infinity move to -1.
    const double fs2 = 2.0 * fs;
    Complex numerator(1, 0), denominator(1, 0);
    for (auto& z : zeros) {
        numerator *= fs2 - z;
        z = (fs2 + z) / (fs2 - z);
    }
    const std::size_t degree = poles.size() - zeros.size();
    for (auto& p : poles) {
        denominator *= fs2 - p;
        p = (fs2 + p) / (fs2 - p);
    }
    zeros.insert(zeros.end(), degree, Complex(-1, 0));
    gain *= (numerator / denominator).real();

    // Pair each pole in the upper half plane with its conjugate. Zeros are real at +1 or -1.
    CVec upper;
    for (const auto& p : poles)
        if (p.imag() > 0)
            upper.push_back(p);
    if (upper.size() * 2 != poles.size())
        throw std::runtime_error("butter expected complex conjugate poles");
    std::sort(upper.begin(), upper.end(), [](const Complex& a, const Complex& b) { return std::abs(a) < std::abs(b); });
    long long plus = 0, minus = 0;
    for (const auto& z : zeros)
        (z.real() > 0 ? plus : minus) += 1;

    Sos sos;
    for (const auto& p : upper) {
        Section s{1, 0, 0, -2.0 * p.real(), std::norm(p)};
        if (plus > 0 && minus > 0) { // (z - 1)(z + 1)
            s[1] = 0, s[2] = -1;
            --plus, --minus;
        } else if (minus >= 2) { // (z + 1)^2
            s[1] = 2, s[2] = 1;
            minus -= 2;
        } else if (plus >= 2) { // (z - 1)^2
            s[1] = -2, s[2] = 1;
            plus -= 2;
        } else {
            throw std::runtime_error("butter could not pair its zeros");
        }
        sos.push_back(s);
    }
    for (int i = 0; i < 3; ++i)
        sos.front()[static_cast<std::size_t>(i)] *= gain;
    return sos;
}

Section iirnotch(double hz, double q, double sr) {
    const double w0 = 2.0 * hz / sr;
    const double bw = w0 / q * pi;
    const double angle = w0 * pi;
    const double gb = 1.0 / std::sqrt(2.0);
    const double beta = std::sqrt(1.0 - gb * gb) / gb * std::tan(bw / 2.0);
    const double gain = 1.0 / (1.0 + beta);
    return Section{gain, -2.0 * gain * std::cos(angle), gain, -2.0 * gain * std::cos(angle), 2.0 * gain - 1.0};
}

namespace {

// scipy.signal.sosfilt_zi: the state of each section for a unit step input.
std::vector<std::array<double, 2>> steadyState(const Sos& sos) {
    std::vector<std::array<double, 2>> zi(sos.size());
    double scale = 1.0;
    for (std::size_t i = 0; i < sos.size(); ++i) {
        const auto& s = sos[i];
        const double b0 = s[0], b1 = s[1], b2 = s[2], a1 = s[3], a2 = s[4];
        // Solve [[1 + a1, -1], [a2, 1]] zi = [b1 - a1 b0, b2 - a2 b0].
        const double r0 = b1 - a1 * b0, r1 = b2 - a2 * b0;
        const double det = (1.0 + a1) + a2;
        const double z0 = (r0 + r1) / det;
        const double z1 = r1 - a2 * z0;
        zi[i] = {scale * z0, scale * z1};
        scale *= (b0 + b1 + b2) / (1.0 + a1 + a2);
    }
    return zi;
}

void run(const Sos& sos, Vec& x, std::vector<std::array<double, 2>> state) {
    for (auto& value : x) {
        double v = value;
        for (std::size_t i = 0; i < sos.size(); ++i) {
            const auto& s = sos[i];
            const double y = s[0] * v + state[i][0];
            state[i][0] = s[1] * v - s[3] * y + state[i][1];
            state[i][1] = s[2] * v - s[4] * y;
            v = y;
        }
        value = v;
    }
}

} // namespace

Vec sosfiltfilt(const Sos& sos, const double* x, std::size_t length, long long padlen) {
    if (sos.empty())
        return Vec(x, x + length);
    long long edge = padlen;
    if (edge < 0) {
        long long taps = 2 * static_cast<long long>(sos.size()) + 1;
        long long zeroB = 0, zeroA = 0;
        for (const auto& s : sos) {
            zeroB += s[2] == 0.0;
            zeroA += s[4] == 0.0;
        }
        taps -= std::min(zeroB, zeroA);
        edge = 3 * taps;
    }
    if (static_cast<long long>(length) <= edge)
        throw std::invalid_argument("sosfiltfilt input is shorter than its padding");

    const auto e = static_cast<std::size_t>(edge);
    Vec ext(length + 2 * e);
    for (std::size_t i = 0; i < e; ++i) {
        ext[i] = 2.0 * x[0] - x[e - i];
        ext[e + length + i] = 2.0 * x[length - 1] - x[length - 2 - i];
    }
    std::copy(x, x + length, ext.begin() + static_cast<std::ptrdiff_t>(e));

    const auto zi = steadyState(sos);
    auto scaled = [&](double first) {
        auto state = zi;
        for (auto& s : state)
            s = {s[0] * first, s[1] * first};
        return state;
    };
    run(sos, ext, scaled(ext.front()));
    std::reverse(ext.begin(), ext.end());
    run(sos, ext, scaled(ext.front()));
    std::reverse(ext.begin(), ext.end());
    return Vec(ext.begin() + static_cast<std::ptrdiff_t>(e), ext.begin() + static_cast<std::ptrdiff_t>(e + length));
}

namespace {

double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    const double q = x * x / 4.0;
    for (int k = 1; k < 200; ++k) {
        term *= q / (static_cast<double>(k) * k);
        sum += term;
        if (term < sum * 1e-17)
            break;
    }
    return sum;
}

double sinc(double x) {
    if (x == 0.0)
        return 1.0;
    return std::sin(pi * x) / (pi * x);
}

} // namespace

Vec decimate(const double* x, std::size_t length, int down) {
    if (down <= 1)
        return Vec(x, x + length);
    const long long nIn = static_cast<long long>(length);
    const long long nOut = nIn / down + (nIn % down != 0);
    const long long half = 10LL * down;
    const long long taps = 2 * half + 1;
    const double cutoff = 1.0 / down;

    // scipy.signal.firwin(taps, cutoff, window=("kaiser", 5.0)), unit gain at 0 Hz.
    Vec h(static_cast<std::size_t>(taps));
    const double alpha = 0.5 * static_cast<double>(taps - 1);
    const double norm = besselI0(5.0);
    double sum = 0.0;
    for (long long i = 0; i < taps; ++i) {
        const double m = static_cast<double>(i) - alpha;
        const double ratio = m / alpha;
        const double window = besselI0(5.0 * std::sqrt(std::max(0.0, 1.0 - ratio * ratio))) / norm;
        h[static_cast<std::size_t>(i)] = cutoff * sinc(cutoff * m) * window;
        sum += h[static_cast<std::size_t>(i)];
    }
    for (auto& v : h)
        v /= sum;

    const long long prePad = down - half % down;
    const long long preRemove = (half + prePad) / down;
    // Output sample k of upfirdn is sum_j hp[j] x[k * down - j], where hp is h shifted by prePad.
    Vec out(static_cast<std::size_t>(nOut));
    for (long long k = 0; k < nOut; ++k) {
        const long long centre = (k + preRemove) * down - prePad;
        const long long first = std::max(0LL, centre - (nIn - 1));
        const long long last = std::min(taps - 1, centre);
        double acc = 0.0;
        for (long long j = first; j <= last; ++j)
            acc += h[static_cast<std::size_t>(j)] * x[centre - j];
        out[static_cast<std::size_t>(k)] = acc;
    }
    return out;
}

} // namespace afix::core
