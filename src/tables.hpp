// Symbol specification tables and layout helpers for QR Code and Micro QR Code.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <vector>

namespace qrscan {

struct ECBlockInfo {
    uint8_t ecPerBlock;
    uint8_t count1, data1;
    uint8_t count2, data2;
    int numBlocks() const { return count1 + count2; }
    int numData() const { return count1 * data1 + count2 * data2; }
    int numTotal() const { return numData() + numBlocks() * ecPerBlock; }
};

enum class SymbolType : uint8_t { QR = 0, MicroQR = 1 };

// ecLevel index: 0=L, 1=M, 2=Q, 3=H
const ECBlockInfo& qrEcBlocks(int version, int ecLevel);
// Misdecode-protection codewords p (ISO/IEC 18004 Table 9 footnote).
int qrMisdecodeProtection(int version, int ecLevel);
// Alignment pattern centre coordinates for a version (empty for version 1).
std::vector<int> qrAlignmentPositions(int version);

// Micro QR: mversion 1..4, ecLevel 0=L,1=M,2=Q (M1: 0 = detection only)
const ECBlockInfo& mqrEcBlocks(int mversion, int ecLevel);
int mqrDataBits(int mversion, int ecLevel);
int mqrMisdecodeProtection(int mversion, int ecLevel);

inline int qrDimension(int version) { return 17 + 4 * version; }
inline int mqrDimension(int mversion) { return 9 + 2 * mversion; }

// Function-pattern mask (1 = function module), row-major dim*dim.
const std::vector<uint8_t>& functionMask(SymbolType type, int version);
// Data module coordinates in placement order (packed as y * dim + x).
const std::vector<uint16_t>& dataModuleOrder(SymbolType type, int version);

// Known colours of function modules: +1 dark, -1 light, 0 = data / format / version.
const std::vector<int8_t>& referenceColors(SymbolType type, int version);
// Same information as a list of (y * dim + x, colour) for the reference modules only.
struct RefModule {
    uint16_t x, y;
    int8_t color;
};
const std::vector<RefModule>& referenceList(SymbolType type, int version);

// Data mask predicate (true -> module is inverted).  x = column, y = row.
bool qrMaskBit(int mask, int x, int y);
bool mqrMaskBit(int mask, int x, int y);

// Format / version information codewords (already XOR-masked).
uint32_t qrFormatCodeword(int data5);   // data5 = (ecBits << 3) | mask
uint32_t mqrFormatCodeword(int data5);  // data5 = (symbolNumber << 2) | mask
uint32_t qrVersionCodeword(int version);  // version 7..40

// Shift_JIS -> Unicode table lookup (0 if unmapped)
uint16_t sjisToUnicode(uint8_t lead, uint8_t trail);
// Single-byte code page lookup for bytes >= 0x80.  Returns 0 if unmapped or
// if the ECI is not a supported single-byte code page.
bool singleByteTable(int eci, const uint16_t*& table);

}  // namespace qrscan
