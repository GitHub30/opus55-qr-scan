// QR / Micro QR data bit stream parsing and text conversion.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace qrscan {

struct DecodedContent {
    std::string text;            // UTF-8
    std::vector<uint8_t> bytes;  // raw payload
    int eci = -1;
    int saIndex = -1, saCount = 0, saParity = 0;
    bool gs1 = false;
};

// QR Code Model 2: data codewords (after RS correction), version 1..40.
bool parseQrBitstream(const uint8_t* data, int numBytes, int version, DecodedContent& out);

// Micro QR: data bits (numBits may end in a half codeword), mversion 1..4.
bool parseMqrBitstream(const uint8_t* data, int numBits, int mversion, DecodedContent& out);

// Character set helpers (exposed for tests).
void appendUtf8(std::string& s, uint32_t cp);
bool isValidUtf8(const uint8_t* p, size_t n);
// Converts bytes in the given ECI character set (-1 = unknown/guess) to UTF-8.
void bytesToUtf8(const uint8_t* p, size_t n, int eci, std::string& out);

}  // namespace qrscan
