// Finder pattern detection (1:1:3:1:1 scan-line search with cross checks).
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <vector>

#include "common.hpp"

namespace qrscan {

struct FinderPattern {
    double x = 0, y = 0;     // centre, continuous image coordinates
    double moduleSize = 0;   // module size estimate (pixels)
    int count = 0;           // number of supporting scan lines
};

struct FinderParams {
    int rowStep = 1;
    double weakMaxModule = 0;  // collect weak (partially verified) candidates below this size
};

// Returns confirmed finder patterns; if `weak` is non-null and p.weakMaxModule > 0,
// small candidates that passed only part of the cross checks are appended to it.
std::vector<FinderPattern> findFinderPatterns(const BitImage& bin, const FinderParams& p,
                                              std::vector<FinderPattern>* weak = nullptr);

// Distance from c along unit direction dir to the outer edge of the finder
// pattern (third dark->light transition).  Returns < 0 on failure.
double finderEdgeDistance(const BitImage& bin, PointF c, PointF dir, double maxDist);

}  // namespace qrscan
