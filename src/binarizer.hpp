// Local adaptive binarisation.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "common.hpp"

namespace qrscan {

struct BinarizerParams {
    int blockShift = 3;    // block size = 1 << blockShift
    int radius = 2;        // neighbourhood radius in blocks
    int minContrast = 18;  // below this local contrast a block inherits its neighbours' threshold
    int meanWeight = -1;   // threshold = (w * mean + (4 - w) * midrange) / 4, -1 = default
    bool adaptive = true;  // use the 3x3-block window where it has sufficient contrast
    int adaptiveMinContrast = 18;  // contrast the 3x3-block window needs to be used
};

struct BinarizeStats {
    // blocks whose small window holds low-contrast detail that the large window's
    // stronger contrast overrode (signature of a faint symbol next to bold surroundings)
    int lowContrastBlocks = 0;
};

// Mid-range threshold of a (2r+1)^2 block neighbourhood; low-contrast blocks
// take the threshold of the nearest block with sufficient contrast.
void binarize(const GrayView& img, const BinarizerParams& p, BitImage& out,
              BinarizeStats* stats = nullptr);

// Inverts a binary image in place.
void invertBits(BitImage& img);

// Robust estimate of the additive noise standard deviation (gray levels), from the
// median absolute difference of horizontally adjacent pixels on a subset of rows.
double estimateNoise(const GrayView& img);

// 3x3 binomial (Gaussian) smoothing.
void smooth3(const GrayView& in, GrayImage& out);

// out = 255 - in
void invertInto(const GrayView& in, GrayImage& out);

// 2x box downscale.
void downscale2(const GrayView& in, GrayImage& out);

// 2x bilinear upscale of the region [x0, x0+w) x [y0, y0+h).
// Output pixel (X, Y) corresponds to input coordinate (x0 + (X+0.5)/2, y0 + (Y+0.5)/2).
void upscale2(const GrayView& in, int x0, int y0, int w, int h, GrayImage& out);

}  // namespace qrscan
