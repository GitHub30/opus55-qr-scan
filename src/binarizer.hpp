// Local adaptive binarisation.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "common.hpp"

namespace qrscan {

struct BinarizerParams {
    int blockShift = 3;    // block size = 1 << blockShift
    int radius = 2;        // neighbourhood radius in blocks
    int minContrast = 18;  // below this local contrast a block inherits its neighbours' threshold
};

// Mid-range threshold of a (2r+1)^2 block neighbourhood; low-contrast blocks
// take the threshold of the nearest block with sufficient contrast.
void binarize(const GrayView& img, const BinarizerParams& p, BitImage& out);

// Inverts a binary image in place.
void invertBits(BitImage& img);

// 2x box downscale.
void downscale2(const GrayView& in, GrayImage& out);

// 2x Catmull-Rom upscale of the region [x0, x0+w) x [y0, y0+h).
// Output pixel (X, Y) corresponds to input coordinate (x0 + (X+0.5)/2, y0 + (Y+0.5)/2).
void upscale2(const GrayView& in, int x0, int y0, int w, int h, GrayImage& out);

}  // namespace qrscan
