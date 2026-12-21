// Port of scipy.optimize.lsq_linear as declip calls it: the trust-region-reflective solver
// with exact steps (scipy/optimize/_lsq/lsq_linear.py, trf_linear.py and common.py, SciPy 1.15).
// The matrix is A = L' for a banded lower-triangular L.
//
// The solver stops on tolerances, not at the exact optimum, so the result is whatever point
// the iteration reaches. Matching SciPy means following the same path: same start, same step
// choice, same stopping tests, in the same order. Only the linear algebra inside a step uses
// the band, which changes its rounding and not its result.

#include <algorithm>
#include <cmath>
#include <limits>

#include "DeclipDetail.h"

namespace afix::core::declip {

namespace {

const double machineEps = std::numeric_limits<double>::epsilon();
const double infinity = std::numeric_limits<double>::infinity();
const double tolerance = 1e-9; // tol
const int maxIterations = 200; // max_iter

double dot(const Vec& a, const Vec& b) {
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i)
        sum += a[i] * b[i];
    return sum;
}

bool inBounds(const Vec& x, const Vec& lb, const Vec& ub) {
    for (std::size_t i = 0; i < x.size(); ++i)
        if (!(x[i] >= lb[i] && x[i] <= ub[i]))
            return false;
    return true;
}

// A x with A = L'.
void multiply(const BandLower& lower, const Vec& x, Vec& out) {
    out.assign(lower.n, 0.0);
    for (std::size_t j = 0; j < lower.n; ++j) {
        const double* row = lower.row(j) + lower.band - j;
        const double xj = x[j];
        for (std::size_t i = j - std::min(j, lower.band); i <= j; ++i)
            out[i] += row[i] * xj;
    }
}

// A' r = L r.
void multiplyTransposed(const BandLower& lower, const Vec& r, Vec& out) {
    out.resize(lower.n);
    for (std::size_t j = 0; j < lower.n; ++j) {
        const double* row = lower.row(j) + lower.band - j;
        double sum = 0.0;
        for (std::size_t i = j - std::min(j, lower.band); i <= j; ++i)
            sum += row[i] * r[i];
        out[j] = sum;
    }
}

// LAPACK dlartg: the rotation that turns (f, g) into (r, 0).
void rotation(double f, double g, double& c, double& s, double& r) {
    if (g == 0.0) {
        c = 1.0;
        s = 0.0;
        r = f;
    } else if (f == 0.0) {
        c = 0.0;
        s = std::copysign(1.0, g);
        r = std::abs(g);
    } else {
        const double d = std::hypot(f, g);
        c = std::abs(f) / d;
        r = std::copysign(d, f);
        s = g / r;
    }
}

class Solver {
public:
    Solver(const BandLower& matrix, const Vec& rhs, const Vec& lower, const Vec& upper)
        : a(matrix), b(rhs), lb(lower), ub(upper), n(matrix.n) {}

    // trf_linear with lsq_solver="exact". x holds the unbounded solution on entry.
    void run(Vec& x, const std::function<void()>& poll) {
        x = reflect(x);
        x = strictlyFeasible(x, 0.1);

        Vec r, g, v(n), dv(n), diagH(n), diagRoot(n), d(n), gH(n), pH, p(n), step, moved(n);
        auto refresh = [&] {
            multiply(a, x, r);
            for (std::size_t i = 0; i < n; ++i)
                r[i] -= b[i];
            multiplyTransposed(a, r, g);
            return 0.5 * dot(r, r);
        };
        double cost = refresh();
        bool finished = false;
        for (int iteration = 0; iteration < maxIterations; ++iteration) {
            poll();
            // CL_scaling_vector: distance to the bound the gradient points at.
            double gNorm = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                v[i] = 1.0;
                dv[i] = 0.0;
                if (g[i] < 0.0) {
                    v[i] = ub[i] - x[i];
                    dv[i] = -1.0;
                } else if (g[i] > 0.0) {
                    v[i] = x[i] - lb[i];
                    dv[i] = 1.0;
                }
                gNorm = std::max(gNorm, std::abs(g[i] * v[i]));
            }
            if (finished || gNorm < tolerance)
                break;

            for (std::size_t i = 0; i < n; ++i) {
                diagH[i] = g[i] * dv[i];
                diagRoot[i] = std::sqrt(diagH[i]);
                d[i] = std::sqrt(v[i]);
                gH[i] = d[i] * g[i];
            }
            regularizedSolve(d, r, diagRoot, pH);
            for (std::size_t i = 0; i < n; ++i) {
                pH[i] = -pH[i];
                p[i] = d[i] * pH[i];
            }
            const double pDotG = dot(p, g);
            if (pDotG > 0.0)
                finished = true;

            const double theta = 1.0 - std::min(0.005, gNorm);
            selectStep(x, gH, diagH, p, pH, d, theta, step);
            double costChange = -quadratic(g, step, nullptr, nullptr);
            if (costChange < 0.0) {
                // SciPy's backtracking returns the old x: the step is measured but not taken.
                costChange = backtrack(g, x, p, theta, pDotG, step);
            } else {
                for (std::size_t i = 0; i < n; ++i)
                    moved[i] = x[i] + step[i];
                x = strictlyFeasible(moved, 0.0);
            }
            const double previous = cost;
            cost = refresh();
            if (costChange < tolerance * previous)
                finished = true;
        }
    }

private:
    // reflective_transformation for finite bounds.
    Vec reflect(const Vec& y) const {
        if (inBounds(y, lb, ub))
            return y;
        Vec x(n);
        for (std::size_t i = 0; i < n; ++i) {
            const double width = ub[i] - lb[i];
            double t = std::fmod(y[i] - lb[i], 2.0 * width);
            if (t < 0.0)
                t += 2.0 * width;
            x[i] = lb[i] + std::min(t, 2.0 * width - t);
        }
        return x;
    }

    // make_strictly_feasible: move points on or near a bound to the inside.
    Vec strictlyFeasible(const Vec& x, double rstep) const {
        Vec out = x;
        for (std::size_t i = 0; i < n; ++i) {
            if (rstep == 0.0) {
                if (x[i] >= ub[i])
                    out[i] = std::nextafter(ub[i], lb[i]);
                else if (x[i] <= lb[i])
                    out[i] = std::nextafter(lb[i], ub[i]);
            } else {
                const double below = x[i] - lb[i], above = ub[i] - x[i];
                const double lowerStep = rstep * std::max(1.0, std::abs(lb[i]));
                const double upperStep = rstep * std::max(1.0, std::abs(ub[i]));
                if (above <= std::min(below, upperStep))
                    out[i] = ub[i] - upperStep;
                else if (below <= std::min(above, lowerStep))
                    out[i] = lb[i] + lowerStep;
            }
            if (out[i] < lb[i] || out[i] > ub[i])
                out[i] = 0.5 * (lb[i] + ub[i]);
        }
        return out;
    }

    // step_size_to_bound: how far x can move along s, and which variables stop it.
    double stepToBound(const Vec& x, const Vec& s, std::vector<char>* hits) const {
        Vec steps(n, infinity);
        double smallest = infinity;
        for (std::size_t i = 0; i < n; ++i) {
            if (s[i] != 0.0)
                steps[i] = std::max((lb[i] - x[i]) / s[i], (ub[i] - x[i]) / s[i]);
            smallest = std::min(smallest, steps[i]);
        }
        if (hits)
            for (std::size_t i = 0; i < n; ++i)
                (*hits)[i] = steps[i] == smallest && s[i] != 0.0;
        return smallest;
    }

    // evaluate_quadratic for J = A diag(scale): 0.5 s'(J'J + diag) s + g's.
    double quadratic(const Vec& g, const Vec& s, const Vec* scale, const Vec* diag) {
        product(s, scale, work1);
        double q = dot(work1, work1);
        if (diag)
            for (std::size_t i = 0; i < n; ++i)
                q += s[i] * (*diag)[i] * s[i];
        return 0.5 * q + dot(s, g);
    }

    void product(const Vec& s, const Vec* scale, Vec& out) {
        if (!scale) {
            multiply(a, s, out);
            return;
        }
        scaled.resize(n);
        for (std::size_t i = 0; i < n; ++i)
            scaled[i] = s[i] * (*scale)[i];
        multiply(a, scaled, out);
    }

    // minimize_quadratic_1d: a t^2 + b t + c on [low, high].
    static void minimize1d(double a2, double b1, double low, double high, double c0, double& at, double& value) {
        double candidates[3] = {low, high, 0.0};
        int count = 2;
        if (a2 != 0.0) {
            const double extremum = -0.5 * b1 / a2;
            if (low < extremum && extremum < high)
                candidates[count++] = extremum;
        }
        at = candidates[0];
        value = at * (a2 * at + b1) + c0;
        for (int i = 1; i < count; ++i) {
            const double y = candidates[i] * (a2 * candidates[i] + b1) + c0;
            if (y < value) {
                value = y;
                at = candidates[i];
            }
        }
    }

    // select_step: the full step, its reflection at the first bound, or the scaled gradient.
    // p and pH are shortened in place, as SciPy does, because backtracking reads p afterwards.
    void selectStep(const Vec& x, const Vec& gH, const Vec& diagH, Vec& p, Vec& pH, const Vec& d, double theta,
                    Vec& step) {
        Vec trial(n);
        for (std::size_t i = 0; i < n; ++i)
            trial[i] = x[i] + p[i];
        if (inBounds(trial, lb, ub)) {
            step = p;
            return;
        }
        std::vector<char> hits(n);
        const double pStride = stepToBound(x, p, &hits);
        Vec rH = pH, r(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (hits[i])
                rH[i] *= -1.0;
            r[i] = d[i] * rH[i];
            p[i] *= pStride;
            pH[i] *= pStride;
            trial[i] = x[i] + p[i];
        }
        double rStrideHigh = stepToBound(trial, r, nullptr);
        const double rStrideLow = (1.0 - theta) * rStrideHigh;
        rStrideHigh *= theta;
        double rValue = infinity;
        if (rStrideHigh > 0.0) {
            // build_quadratic_1d along rH, starting from pH.
            Vec along, start;
            product(rH, &d, along);
            product(pH, &d, start);
            double a2 = dot(along, along), b1 = dot(gH, rH) + dot(start, along);
            double c0 = 0.5 * dot(start, start) + dot(gH, pH);
            double cross = 0.0, own = 0.0;
            for (std::size_t i = 0; i < n; ++i) {
                a2 += rH[i] * diagH[i] * rH[i];
                cross += pH[i] * diagH[i] * rH[i];
                own += pH[i] * diagH[i] * pH[i];
            }
            a2 *= 0.5;
            b1 += cross;
            c0 += 0.5 * own;
            double rStride = 0.0;
            minimize1d(a2, b1, rStrideLow, rStrideHigh, c0, rStride, rValue);
            for (std::size_t i = 0; i < n; ++i) {
                rH[i] = pH[i] + rH[i] * rStride;
                r[i] = d[i] * rH[i];
            }
        }
        // Keep p strictly inside.
        for (std::size_t i = 0; i < n; ++i) {
            pH[i] *= theta;
            p[i] *= theta;
        }
        const double pValue = quadratic(gH, pH, &d, &diagH);

        Vec agH(n), ag(n);
        for (std::size_t i = 0; i < n; ++i) {
            agH[i] = -gH[i];
            ag[i] = d[i] * agH[i];
        }
        const double agStrideHigh = stepToBound(x, ag, nullptr) * theta;
        Vec along;
        product(agH, &d, along);
        double a2 = dot(along, along);
        for (std::size_t i = 0; i < n; ++i)
            a2 += agH[i] * diagH[i] * agH[i];
        a2 *= 0.5;
        double agStride = 0.0, agValue = 0.0;
        minimize1d(a2, dot(gH, agH), 0.0, agStrideHigh, 0.0, agStride, agValue);

        if (pValue < rValue && pValue < agValue) {
            step = p;
        } else if (rValue < pValue && rValue < agValue) {
            step = r;
        } else {
            for (std::size_t i = 0; i < n; ++i)
                ag[i] *= agStride;
            step = ag;
        }
    }

    // backtracking: halve the step until the cost drops enough. Returns the cost change.
    double backtrack(const Vec& g, const Vec& x, const Vec& p, double theta, double pDotG, Vec& step) {
        Vec trial(n);
        auto stepFor = [&](double length) {
            for (std::size_t i = 0; i < n; ++i)
                trial[i] = x[i] + length * p[i];
            return reflect(trial);
        };
        double alpha = 1.0, costChange = 0.0;
        Vec moved;
        // SciPy loops without a limit. alpha reaching zero means it would never leave.
        while (alpha > 0.0) {
            moved = stepFor(alpha);
            for (std::size_t i = 0; i < n; ++i)
                step[i] = moved[i] - x[i];
            costChange = -quadratic(g, step, nullptr, nullptr);
            if (costChange > -0.1 * alpha * pDotG)
                break;
            alpha *= 0.5;
        }
        if (onBound(moved)) {
            moved = strictlyFeasible(stepFor(theta * alpha), 0.0);
            for (std::size_t i = 0; i < n; ++i)
                step[i] = moved[i] - x[i];
            costChange = -quadratic(g, step, nullptr, nullptr);
        }
        return costChange;
    }

    // find_active_constraints with its default rtol of 1e-10: is any variable on a bound?
    bool onBound(const Vec& x) const {
        for (std::size_t i = 0; i < n; ++i) {
            const double below = x[i] - lb[i], above = ub[i] - x[i];
            if (below <= std::min(above, 1e-10 * std::max(1.0, std::abs(lb[i]))) ||
                above <= std::min(below, 1e-10 * std::max(1.0, std::abs(ub[i]))))
                return true;
        }
        return false;
    }

    // regularized_lsq_with_qr: least squares of [A diag(d); diag(diagRoot)] x = [r; 0].
    //
    // SciPy factors A once with column pivoting and then chases every diagonal entry through
    // the dense R with Givens rotations (givens_elimination), which is cubic in the unknowns
    // for each iteration. A is already triangular and banded here, so its rows and the diagonal
    // rows are merged in column order instead: a row can only meet rows that start within one
    // band width, and it is used up after that many rotations. The triangular factor is the
    // same up to row signs, and so is the solution.
    void regularizedSolve(const Vec& d, const Vec& r, const Vec& diagRoot, Vec& x) {
        const std::size_t width = a.band + 1;
        triangle.assign(n * width, 0.0); // row c holds columns c .. c + band
        Vec rhs(n, 0.0), row(width);
        std::vector<char> filled(n, 0);
        auto insert = [&](std::size_t first, std::size_t last, double value) {
            for (std::size_t c = first; c <= last; ++c) {
                const double entry = row[c - first];
                if (entry == 0.0)
                    continue;
                double* target = triangle.data() + c * width;
                if (!filled[c]) {
                    for (std::size_t col = c; col <= last; ++col)
                        target[col - c] = row[col - first];
                    rhs[c] = value;
                    filled[c] = 1;
                    return;
                }
                double cs, sn, radius;
                rotation(target[0], entry, cs, sn, radius);
                target[0] = radius;
                for (std::size_t col = c + 1; col <= last; ++col) {
                    const double upper = target[col - c], lower = row[col - first];
                    target[col - c] = cs * upper + sn * lower;
                    row[col - first] = cs * lower - sn * upper;
                }
                const double f = rhs[c];
                rhs[c] = cs * f + sn * value;
                value = -sn * f + cs * value;
            }
        };
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t last = std::min(n - 1, i + a.band);
            for (std::size_t j = i; j <= last; ++j)
                row[j - i] = a.at(j, i) * d[j];
            insert(i, last, r[i]);
            if (diagRoot[i] != 0.0) {
                std::fill(row.begin(), row.end(), 0.0);
                row[0] = diagRoot[i];
                insert(i, last, 0.0);
            }
        }
        // Columns below the rank threshold are left at zero.
        double largest = 0.0;
        for (std::size_t i = 0; i < n; ++i)
            largest = std::max(largest, std::abs(triangle[i * width]));
        const double threshold = machineEps * static_cast<double>(n) * largest;
        x.assign(n, 0.0);
        for (std::size_t i = n; i-- > 0;) {
            const double* target = triangle.data() + i * width;
            if (!(std::abs(target[0]) > threshold))
                continue;
            double sum = rhs[i];
            for (std::size_t j = i + 1; j < std::min(n, i + width); ++j)
                sum -= target[j - i] * x[j];
            x[i] = sum / target[0];
        }
    }

    const BandLower& a;
    const Vec& b;
    const Vec& lb;
    const Vec& ub;
    std::size_t n;
    Vec work1, scaled, triangle;
};

} // namespace

bool lsqLinear(const BandLower& lower, const Vec& b, const Vec& lb, const Vec& ub, Vec& x,
               const std::function<void()>& poll) {
    const std::size_t n = lower.n;
    for (std::size_t i = 0; i < n; ++i)
        if (lb[i] >= ub[i]) // SciPy raises ValueError
            return false;
    // numpy.linalg.lstsq of a non-singular triangular matrix: back substitution.
    x.assign(n, 0.0);
    for (std::size_t i = n; i-- > 0;) {
        double sum = b[i];
        for (std::size_t j = i + 1; j < std::min(n, i + lower.band + 1); ++j)
            sum -= lower.at(j, i) * x[j];
        x[i] = sum / lower.at(i, i);
    }
    if (inBounds(x, lb, ub))
        return true;
    Solver(lower, b, lb, ub).run(x, poll);
    return true;
}

} // namespace afix::core::declip
