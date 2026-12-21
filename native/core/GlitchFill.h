#pragma once

// Port of openaudiofix/algorithms/v3methods: the candidate fills for one hole and the
// selector that scores them against the audio around the hole.
//
// In every function `ctx` is an excerpt with the hole [a, b) set to NaN, and the result is
// the b - a samples that go into the hole.

#include "GlitchMath.h"

namespace afix::core::glitch {

// Pitch analysis of one side of a hole, shared by pitch_wsola and phase_warp.
struct PitchSide {
    Vec seg;         // mean-removed context, the hole edge last
    Vec r;           // normalised correlation for lags lmin to lmax
    double rmax = 0; // voicing strength
    Index period = 0;
    Index lmin = 0, lmax = 0;
};
PitchSide analysePitch(Vec seg, Index lmin, Index lmax);
// The copy lag: the short-template correlation peak within 15 % of `coarse`.
Index refineLag(const PitchSide& side, Index coarse);

Vec fillPitchWsola(const Vec& ctx, Index a, Index b, int sr);
Vec fillArLsExcite(const Vec& ctx, Index a, Index b, int sr);
Vec fillArBidirXfade(const Vec& ctx, Index a, Index b, int sr);
Vec fillAr48(const Vec& ctx, Index a, Index b, int sr);

// join_smooth.smooth_joins: re-interpolates the first and last samples of a fill.
Vec smoothJoins(const Vec& ctx, Index a, Index b, const Vec& y);

// ensemble_select.fill: the candidate with the lowest continuity cost.
// `warpCrossfade` is the extra candidate phase_warp adds for the small hole left by a warp.
Vec ensembleFill(const Vec& ctx, Index a, Index b, int sr, const Vec* warpCrossfade = nullptr);

} // namespace afix::core::glitch
