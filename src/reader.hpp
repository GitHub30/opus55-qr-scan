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

// Geometry of a finder triple; corner[f][k] are the image positions of the outer
// corners of finder f (0 = A top-left, 1 = B top-right, 2 = C bottom-left) for the
// module-space offsets (0,0), (7,0), (7,7), (0,7).
struct TripleGeometry {
    PointF A, B, C;
    bool quads = false;
    PointF corner[3][4];
};

class SymbolReader {
public:
    SymbolReader(const GrayView& gray, const BitImage& bin, const ReaderConfig& cfg)
        : gray_(gray), bin_(bin), cfg_(cfg) {}

    // a = corner finder (top-left), b = top-right, c = bottom-left (non-mirrored orientation).
    // Optional outlines (corners in angular order) avoid recomputation per triple.
    bool readQr(const FinderPattern& a, const FinderPattern& b, const FinderPattern& c,
                SymbolResult& out, const PointF* quadA = nullptr, const PointF* quadB = nullptr,
                const PointF* quadC = nullptr);
    // Damaged symbols: only two finder patterns visible.  Tries the positions the
    // third one can take (pair forms a side or the diagonal).  Outlines optional.
    bool readQrTwoFinders(const FinderPattern& p, const FinderPattern& q, SymbolResult& out,
                          const PointF* quadP = nullptr, const PointF* quadQ = nullptr);
    // Outline of a finder pattern (4 corners, increasing angle); false if not found.
    bool finderOutline(const FinderPattern& f, PointF quad[4]) const;
    bool readMicroQr(const FinderPattern& f, SymbolResult& out);

private:
    bool readQrWithDimension(const TripleGeometry& tg, int dim, double moduleSize,
                             SymbolResult& out, int& versionHint);
    bool decodeSampled(const Homography& H, SymbolType type, int version, double moduleSize,
                       SymbolResult& out, int& versionHint, bool refine);

    const GrayView& gray_;
    const BitImage& bin_;
    ReaderConfig cfg_;
};

}  // namespace qrscan
