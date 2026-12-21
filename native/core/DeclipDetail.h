#pragma once

// Pieces of the declip port shared by the Declip*.cpp files. Each mirrors the Python
// function named in its comment (openaudiofix/algorithms/declip.py and aspade.py).

#include <cstddef>
#include <functional>
#include <vector>

#include "Core.h"

namespace afix::core::declip {

// estimate_threshold: the flat-top levels, and whether the histogram shows clipping at all.
struct Threshold {
    double pos = 1.0, neg = -1.0;
    bool detected = false;
};
Threshold estimateThreshold(const Vec& x);

// find_clip_runs: half-open flat tops, sign +1 or -1, sorted by start.
struct Run {
    long long start = 0, end = 0;
    int sign = 0;
};
std::vector<Run> findClipRuns(const Vec& x, const Threshold& threshold);

// Called with the share of the stage that is done. It throws Cancelled to stop.
using Tick = std::function<void(double)>;

// declip_joint: AR reconstruction, all clipped samples of a frame solved together.
Vec declipJoint(const Vec& x, const Threshold& threshold, const Tick& tick);

// declip_aspade: sparsity-based reconstruction, frame by frame.
Vec declipAspade(const Vec& x, const Threshold& threshold, const Tick& tick);

// Lower-triangular band matrix. Row i keeps columns i - band .. i.
struct BandLower {
    std::size_t n = 0, band = 0;
    Vec data;

    BandLower(std::size_t size, std::size_t width) : n(size), band(width), data(size * (width + 1), 0.0) {}
    double& at(std::size_t row, std::size_t column) { return data[row * (band + 1) + band + column - row]; }
    double at(std::size_t row, std::size_t column) const { return data[row * (band + 1) + band + column - row]; }
    const double* row(std::size_t index) const { return data.data() + index * (band + 1); }
};

// scipy.optimize.lsq_linear(L.T, b, bounds=(lb, ub), method="trf", max_iter=200, tol=1e-9)
// for a non-singular lower-triangular L. `poll` is called once per iteration.
// Returns false where SciPy raises.
bool lsqLinear(const BandLower& lower, const Vec& b, const Vec& lb, const Vec& ub, Vec& x,
               const std::function<void()>& poll);

} // namespace afix::core::declip
