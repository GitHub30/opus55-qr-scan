// Symbol localisation, geometry refinement and sampling.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <vector>

#include "common.hpp"
#include "finder.hpp"
#include "gridcodec.hpp"

namespace qrscan {

struct ReaderConfig {
    int effort = 1;  // 0 fast, 1 normal, 2 thorough
};

struct SymbolResult {
    GridResult grid;
    PointF corners[4];  // TL, TR, BR, BL in symbol orientation
    double moduleSize = 0;
};

class SymbolReader {
public:
    SymbolReader(const GrayView& gray, const BitImage& bin, const ReaderConfig& cfg)
        : gray_(gray), bin_(bin), cfg_(cfg) {}

    // a = corner finder (top-left), b = top-right, c = bottom-left (non-mirrored orientation)
    bool readQr(const FinderPattern& a, const FinderPattern& b, const FinderPattern& c,
                SymbolResult& out);
    bool readMicroQr(const FinderPattern& f, SymbolResult& out);

private:
    bool readQrWithDimension(PointF A, PointF B, PointF C, int dim, double moduleSize,
                             SymbolResult& out, int& versionHint);
    bool decodeSampled(const Homography& H, SymbolType type, int version, double moduleSize,
                       SymbolResult& out, int& versionHint, bool refine);

    const GrayView& gray_;
    const BitImage& bin_;
    ReaderConfig cfg_;
};

}  // namespace qrscan
