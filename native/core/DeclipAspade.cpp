// Port of openaudiofix/algorithms/aspade.py: A-SPADE declipping.
//
// The hard threshold keeps the k largest magnitudes and k is odd, so it regularly cuts a
// conjugate pair in two. Which half survives depends on the last bit of the transform, and
// the iteration amplifies that choice into an audible difference. The frame solver therefore
// repeats NumPy bit for bit: its FFT (NumPy 1.26 uses the C edition of PocketFFT, whose
// twiddle factors differ from the C++ edition in Numeric.cpp), its complex magnitude and
// its order of operations.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <system_error>
#include <thread>

#include "DeclipDetail.h"

namespace afix::core::declip {

namespace {

const double pi = 3.14159265358979323846264338327950288;
const std::size_t frameLength = 2048; // W
const std::size_t hop = 512;          // HOP
const std::size_t redundancy = 2;     // REDUND
const std::size_t sparsityStep = 1;   // S, with R = 1: relax once per iteration
const double stopResidual = 0.1;      // EPS
const int maxIterations = 1000;       // MAX_IT
const std::size_t framesPerWorker = 4; // frames solved between two progress reports, per thread

struct Cplx {
    double r, i;
};

// The complex transform of PocketFFT's C edition (numpy/fft/_pocketfft.c, BSD-3-Clause,
// Martin Reinecke) for lengths that are a power of 4, where every pass is radix 4.
class Radix4Fft {
public:
    explicit Radix4Fft(std::size_t length) : n(length), scratch(length) {
        std::size_t rest = length;
        while (rest > 1) {
            if (rest % 4)
                throw std::invalid_argument("Radix4Fft needs a power of 4");
            rest /= 4;
        }
        const Vec table = sincos2PiByN(n);
        std::size_t l1 = 1;
        while (l1 < n) {
            const std::size_t ido = n / (l1 * 4);
            std::vector<Cplx> factors(3 * (ido - 1));
            for (std::size_t j = 1; j < 4; ++j)
                for (std::size_t i = 1; i < ido; ++i)
                    factors[(j - 1) * (ido - 1) + i - 1] = {table[2 * j * l1 * i], table[2 * j * l1 * i + 1]};
            twiddles.push_back(std::move(factors));
            l1 *= 4;
        }
    }

    // In place, scaled by `factor`. `backward` selects the inverse transform's sign.
    void run(Cplx* c, bool backward, double factor) {
        Cplx* from = c;
        Cplx* to = scratch.data();
        std::size_t l1 = 1;
        for (const auto& factors : twiddles) {
            pass(n / (l1 * 4), l1, from, to, factors.data(), backward);
            std::swap(from, to);
            l1 *= 4;
        }
        if (from != c)
            std::memcpy(c, from, n * sizeof(Cplx));
        if (factor != 1.0)
            for (std::size_t i = 0; i < n; ++i) {
                c[i].r *= factor;
                c[i].i *= factor;
            }
    }

private:
    // my_sincosm1pi: cos(pi a) - 1 and sin(pi a) for |a| <= 0.25.
    static void sinCosM1Pi(double a, double* out) {
        double s = a * a;
        double r = -1.0369917389758117e-4;
        r = std::fma(r, s, 1.9294935641298806e-3);
        r = std::fma(r, s, -2.5806887942825395e-2);
        r = std::fma(r, s, 2.3533063028328211e-1);
        r = std::fma(r, s, -1.3352627688538006e+0);
        r = std::fma(r, s, 4.0587121264167623e+0);
        r = std::fma(r, s, -4.9348022005446790e+0);
        const double c = r * s;
        r = 4.6151442520157035e-4;
        r = std::fma(r, s, -7.3700183130883555e-3);
        r = std::fma(r, s, 8.2145868949323936e-2);
        r = std::fma(r, s, -5.9926452893214921e-1);
        r = std::fma(r, s, 2.5501640398732688e+0);
        r = std::fma(r, s, -5.1677127800499516e+0);
        s = s * a;
        r = r * s;
        out[0] = c;
        out[1] = std::fma(a, 3.1415926535897931e+0, r);
    }

    // sincos_2pibyn for a length divisible by 8: interleaved cos and sin of 2 pi k / length.
    static Vec sincos2PiByN(std::size_t length) {
        Vec res(2 * length);
        // calc_first_octant
        const std::size_t count = (length + 4) >> 3;
        res[0] = 1.0;
        res[1] = 0.0;
        const auto l1 = static_cast<std::size_t>(std::sqrt(static_cast<double>(count)));
        for (std::size_t i = 1; i < l1; ++i)
            sinCosM1Pi((2.0 * static_cast<double>(i)) / static_cast<double>(length), &res[2 * i]);
        for (std::size_t start = l1; start < count; start += l1) {
            double cs[2];
            sinCosM1Pi((2.0 * static_cast<double>(start)) / static_cast<double>(length), cs);
            res[2 * start] = cs[0] + 1.0;
            res[2 * start + 1] = cs[1];
            const std::size_t end = start + l1 > count ? count - start : l1;
            for (std::size_t i = 1; i < end; ++i) {
                const double csx[2] = {res[2 * i], res[2 * i + 1]};
                res[2 * (start + i)] = ((cs[0] * csx[0] - cs[1] * csx[1] + cs[0]) + csx[0]) + 1.0;
                res[2 * (start + i) + 1] = (cs[0] * csx[1] + cs[1] * csx[0]) + cs[1] + csx[1];
            }
        }
        for (std::size_t i = 1; i < l1; ++i)
            res[2 * i] += 1.0;
        // fill_first_quadrant
        const std::size_t quarter = length >> 2;
        res[quarter] = res[quarter + 1] = 0.707106781186547524400844362104849;
        for (std::size_t i = 2, j = 2 * quarter - 2; i < quarter; i += 2, j -= 2) {
            res[j] = res[i + 1];
            res[j + 1] = res[i];
        }
        // fill_first_half
        const std::size_t half = length >> 1;
        for (std::size_t i = 0; i < half; i += 2) {
            res[i + half] = -res[i + 1];
            res[i + half + 1] = res[i];
        }
        // fill_second_half
        for (std::size_t i = 0; i < length; ++i)
            res[i + length] = -res[i];
        return res;
    }

    // pass4b and pass4f. They differ in the quarter turn of t4 and the conjugated twiddles.
    static void pass(std::size_t ido, std::size_t l1, const Cplx* cc, Cplx* ch, const Cplx* wa, bool backward) {
        auto in = [&](std::size_t a, std::size_t b, std::size_t c) -> const Cplx& { return cc[a + ido * (b + 4 * c)]; };
        auto out = [&](std::size_t a, std::size_t b, std::size_t c) -> Cplx& { return ch[a + ido * (b + l1 * c)]; };
        auto sum = [](const Cplx& a, const Cplx& b) { return Cplx{a.r + b.r, a.i + b.i}; };
        auto difference = [](const Cplx& a, const Cplx& b) { return Cplx{a.r - b.r, a.i - b.i}; };
        auto turn = [backward](const Cplx& a) { return backward ? Cplx{-a.i, a.r} : Cplx{a.i, -a.r}; };
        auto twist = [backward](const Cplx& w, const Cplx& a) {
            return backward ? Cplx{w.r * a.r - w.i * a.i, w.r * a.i + w.i * a.r}
                            : Cplx{w.r * a.r + w.i * a.i, w.r * a.i - w.i * a.r};
        };
        for (std::size_t k = 0; k < l1; ++k) {
            {
                const Cplx t2 = sum(in(0, 0, k), in(0, 2, k)), t1 = difference(in(0, 0, k), in(0, 2, k));
                const Cplx t3 = sum(in(0, 1, k), in(0, 3, k)), t4 = turn(difference(in(0, 1, k), in(0, 3, k)));
                out(0, k, 0) = sum(t2, t3);
                out(0, k, 2) = difference(t2, t3);
                out(0, k, 1) = sum(t1, t4);
                out(0, k, 3) = difference(t1, t4);
            }
            for (std::size_t i = 1; i < ido; ++i) {
                const Cplx t2 = sum(in(i, 0, k), in(i, 2, k)), t1 = difference(in(i, 0, k), in(i, 2, k));
                const Cplx t3 = sum(in(i, 1, k), in(i, 3, k)), t4 = turn(difference(in(i, 1, k), in(i, 3, k)));
                out(i, k, 0) = sum(t2, t3);
                out(i, k, 1) = twist(wa[i - 1], sum(t1, t4));
                out(i, k, 2) = twist(wa[i - 1 + (ido - 1)], difference(t2, t3));
                out(i, k, 3) = twist(wa[i - 1 + 2 * (ido - 1)], difference(t1, t4));
            }
        }
    }

    std::size_t n;
    std::vector<Cplx> scratch;
    std::vector<std::vector<Cplx>> twiddles;
};

// numpy.absolute on a complex array, as its SIMD loop computes it on every CPU with fused
// multiply-add: larger * sqrt(1 + (smaller / larger)^2). It is not hypot: the two differ in
// the last bit, and so do the ties between conjugate bins.
inline double magnitude(const Cplx& value) {
    const double re = std::abs(value.r), im = std::abs(value.i);
    const double larger = std::max(re, im), smaller = std::min(im, re);
    const double ratio = larger == 0.0 ? 0.0 : smaller / larger;
    return std::sqrt(std::fma(ratio, ratio, 1.0)) * larger;
}

// Work arrays of one frame solve, kept between frames.
struct Workspace {
    explicit Workspace(std::size_t n) : fft(n), ax(n), u(n), z(n), spectrum(n), size(n), sorted(n) {}

    Radix4Fft fft;
    std::vector<Cplx> ax, u, z, spectrum;
    Vec size, sorted;
};

// aspade_frame. y is the windowed frame, `kind` is 0 for reliable samples, +1 and -1 for
// samples clipped at the positive and negative threshold. Returns the reconstruction.
Vec solveFrame(const Vec& y, const std::vector<signed char>& kind, Workspace& work) {
    const std::size_t w = y.size(), n = redundancy * w;
    const double scale = 1.0 / std::sqrt(static_cast<double>(n)); // norm="ortho"
    auto analyse = [&](const Vec& x) {
        for (std::size_t i = 0; i < w; ++i)
            work.ax[i] = {x[i], 0.0};
        std::fill(work.ax.begin() + static_cast<std::ptrdiff_t>(w), work.ax.end(), Cplx{0.0, 0.0});
        work.fft.run(work.ax.data(), false, scale);
    };

    Vec x = y;
    std::fill(work.u.begin(), work.u.end(), Cplx{0.0, 0.0});
    std::size_t k = sparsityStep;
    analyse(x);
    for (int iteration = 1; iteration <= maxIterations; ++iteration) {
        // z = H_k(A x + u): keep the k largest magnitudes.
        for (std::size_t i = 0; i < n; ++i) {
            work.z[i] = {work.ax[i].r + work.u[i].r, work.ax[i].i + work.u[i].i};
            work.size[i] = magnitude(work.z[i]);
        }
        if (k < n) {
            work.sorted = work.size;
            const auto kth = work.sorted.begin() + static_cast<std::ptrdiff_t>(n - k);
            std::nth_element(work.sorted.begin(), kth, work.sorted.end());
            const double threshold = *kth;
            for (std::size_t i = 0; i < n; ++i)
                if (!(work.size[i] >= threshold))
                    work.z[i] = {0.0, 0.0};
        }
        // x = P(A^H (z - u)): back to the signal, then onto the clipping-consistent set.
        for (std::size_t i = 0; i < n; ++i)
            work.spectrum[i] = {work.z[i].r - work.u[i].r, work.z[i].i - work.u[i].i};
        work.fft.run(work.spectrum.data(), true, scale);
        for (std::size_t i = 0; i < w; ++i) {
            const double v = work.spectrum[i].r;
            if (kind[i] == 0)
                x[i] = y[i];
            else if (kind[i] > 0)
                x[i] = std::max(v, y[i]);
            else
                x[i] = std::min(v, y[i]);
        }
        analyse(x);
        double real = 0.0, imaginary = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            const double dr = work.ax[i].r - work.z[i].r, di = work.ax[i].i - work.z[i].i;
            real += dr * dr;
            imaginary += di * di;
        }
        if (std::sqrt(real + imaginary) <= stopResidual)
            break;
        for (std::size_t i = 0; i < n; ++i) {
            work.u[i].r = work.u[i].r + work.ax[i].r - work.z[i].r;
            work.u[i].i = work.u[i].i + work.ax[i].i - work.z[i].i;
        }
        k += 2 * sparsityStep; // a conjugate pair per step
    }
    return x;
}

// One frame that contains clipping: its place in the signal, input and result.
struct Job {
    long long start;
    Vec windowed;
    std::vector<signed char> kind;
    Vec solved;
};

void solveAll(std::vector<Job>& jobs, std::vector<Workspace>& spaces) {
    std::atomic<std::size_t> next{0};
    auto work = [&](Workspace& space) {
        for (std::size_t i = next.fetch_add(1); i < jobs.size(); i = next.fetch_add(1))
            jobs[i].solved = solveFrame(jobs[i].windowed, jobs[i].kind, space);
    };
    std::vector<std::thread> threads;
    for (std::size_t i = 1; i < spaces.size() && i < jobs.size(); ++i) {
        try {
            threads.emplace_back(work, std::ref(spaces[i]));
        } catch (const std::system_error&) {
            break; // no more threads to be had: the remaining frames run on the ones we have
        }
    }
    work(spaces[0]);
    for (auto& thread : threads)
        thread.join();
}

} // namespace

Vec declipAspade(const Vec& x, const Threshold& threshold, const Tick& tick) {
    const auto length = static_cast<long long>(x.size());
    const auto w = static_cast<long long>(frameLength);
    std::vector<signed char> clip(x.size(), 0);
    for (std::size_t i = 0; i < x.size(); ++i)
        clip[i] = x[i] <= threshold.neg ? -1 : (x[i] >= threshold.pos ? 1 : 0);

    // numpy.hanning(w + 2)[1:-1], with NumPy's argument so the window has the same bits.
    Vec window(frameLength);
    for (std::size_t i = 0; i < frameLength; ++i) {
        const double m = static_cast<double>(frameLength + 2);
        const double k = 1.0 - m + 2.0 * static_cast<double>(i + 1);
        window[i] = 0.5 + 0.5 * std::cos(pi * k / (m - 1.0));
    }

    // Frames do not depend on each other, so a batch is solved on all cores. The overlap-add
    // below still runs in frame order, which keeps the sums identical to the serial loop.
    std::vector<Workspace> spaces;
    const std::size_t workers = std::max(1u, std::thread::hardware_concurrency());
    for (std::size_t i = 0; i < workers; ++i)
        spaces.emplace_back(redundancy * frameLength);
    std::vector<Job> jobs;
    Vec numerator(x.size(), 0.0), denominator(x.size(), 0.0);
    auto flush = [&] {
        if (jobs.empty())
            return;
        tick(static_cast<double>(std::max(jobs.front().start, 0LL)) / static_cast<double>(length));
        solveAll(jobs, spaces);
        for (const Job& job : jobs) {
            const long long a = std::max(job.start, 0LL), b = std::min(job.start + w, length);
            for (long long i = a; i < b; ++i) {
                const auto at = static_cast<std::size_t>(i - job.start);
                numerator[static_cast<std::size_t>(i)] += job.solved[at] * window[at];
                denominator[static_cast<std::size_t>(i)] += window[at] * window[at];
            }
        }
        jobs.clear();
    };
    for (long long start = -w + static_cast<long long>(hop); start < length; start += static_cast<long long>(hop)) {
        const long long a = std::max(start, 0LL), b = std::min(start + w, length);
        if (std::none_of(clip.begin() + a, clip.begin() + b, [](signed char c) { return c != 0; }))
            continue;
        Job job{start, Vec(frameLength, 0.0), std::vector<signed char>(frameLength, 0), {}};
        for (long long i = a; i < b; ++i) {
            const auto at = static_cast<std::size_t>(i - start);
            job.windowed[at] = x[static_cast<std::size_t>(i)] * window[at];
            job.kind[at] = clip[static_cast<std::size_t>(i)];
        }
        jobs.push_back(std::move(job));
        if (jobs.size() == workers * framesPerWorker)
            flush();
    }
    flush();

    Vec y = x;
    for (std::size_t i = 0; i < x.size(); ++i) {
        if (clip[i] != 0 && denominator[i] > 1e-9)
            y[i] = numerator[i] / denominator[i];
        // Window edges can leave a value a hair inside the threshold.
        if (x[i] >= threshold.pos)
            y[i] = std::max(y[i], threshold.pos);
        if (x[i] <= threshold.neg)
            y[i] = std::min(y[i], threshold.neg);
    }
    return y;
}

} // namespace afix::core::declip
