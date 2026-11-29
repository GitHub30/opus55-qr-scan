// qrscan - fast, accurate QR Code / Micro QR Code reader (C++ API)
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace qrscan {

enum Format : int { QR = 1, MicroQR = 2, AllFormats = 3 };

enum class Effort : int { Fast = 0, Normal = 1, Thorough = 2 };

struct Options {
    int formats = AllFormats;
    Effort effort = Effort::Normal;
    bool tryInvert = true;
    int maxSymbols = 0;  // 0 = unlimited
};

struct Point {
    float x = 0, y = 0;
};

struct Result {
    Format format = QR;
    int version = 0;      // 1..40 for QR, 1..4 for Micro QR (M1..M4)
    char ecLevel = 0;     // 'L','M','Q','H' ('D' = M1 error detection only)
    int mask = 0;
    bool mirrored = false;
    bool inverted = false;
    std::array<Point, 4> corners{};  // TL, TR, BR, BL (symbol orientation)
    std::string text;                // UTF-8
    std::vector<uint8_t> bytes;      // raw payload bytes
    int eci = -1;
    int saIndex = -1, saCount = 0, saParity = 0;  // structured append
    int errorsCorrected = 0;
    float moduleSize = 0;
};

// Decode every symbol found in an 8-bit grayscale image.
std::vector<Result> decode(const uint8_t* gray, int width, int height, int stride,
                           const Options& options = {});

const char* versionString();

}  // namespace qrscan
