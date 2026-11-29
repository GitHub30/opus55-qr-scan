// Decoding of a sampled module grid (QR Code / Micro QR Code).
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <vector>

#include "bitstream.hpp"
#include "tables.hpp"

namespace qrscan {

// Gray samples at module centres, with a one-module border around the symbol.
struct ModuleGrid {
    int dim = 0;
    std::vector<float> v;
    void reset(int d) {
        dim = d;
        v.assign((size_t)(d + 2) * (d + 2), 0.f);
    }
    inline float& at(int x, int y) { return v[(size_t)(y + 1) * (dim + 2) + (x + 1)]; }
    inline float at(int x, int y) const { return v[(size_t)(y + 1) * (dim + 2) + (x + 1)]; }
};

enum class GridStatus {
    Ok,
    NoContrast,   // function patterns do not look like a symbol
    BadFormat,    // format information unreadable
    WrongVersion, // version information disagrees with the sampled dimension
    BadData       // Reed-Solomon / bit stream failure
};

struct GridResult {
    SymbolType type = SymbolType::QR;
    int version = 0;
    int ecLevel = 0;  // 0=L 1=M 2=Q 3=H (Micro QR: 0=L/detect 1=M 2=Q)
    int mask = 0;
    bool mirrored = false;
    int versionFromInfo = 0;  // decoded version information (QR v >= 7)
    int errorsCorrected = 0;
    double patternScore = 0;  // separation of function modules (quality indicator)
    DecodedContent content;
};

// Threshold strategies tried in turn by the caller.
enum ThresholdVariant : int {
    kThrEqualizedPlanar = 0,  // inter-symbol-interference compensation + planar threshold
    kThrPlanar = 1,           // planar threshold without equalisation
    kThrLocalMean = 2,        // local mean of neighbouring modules
    kNumThrVariants = 3
};

// Function-pattern quality: Fisher separation of known dark/light modules.
double functionPatternScore(const ModuleGrid& g, SymbolType type, int version, bool mirrored);

GridStatus decodeQrGrid(const ModuleGrid& g, int version, int variant, GridResult& out);
GridStatus decodeMqrGrid(const ModuleGrid& g, int mversion, int variant, GridResult& out);

}  // namespace qrscan
