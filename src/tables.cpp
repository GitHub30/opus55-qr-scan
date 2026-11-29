// Symbol specification tables and layout helpers.
// SPDX-License-Identifier: Apache-2.0
#include "tables.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <mutex>

namespace qrscan {

#include "tables_generated.inc"

const ECBlockInfo& qrEcBlocks(int version, int ecLevel) {
    return kQrEcBlocks[version - 1][ecLevel];
}

int qrMisdecodeProtection(int version, int ecLevel) {
    // ISO/IEC 18004:2015 Table 9, note b
    if (version == 1) {
        static const int p[4] = {3, 2, 1, 1};
        return p[ecLevel];
    }
    if (version == 2 && ecLevel == 0) return 2;
    if (version == 3 && ecLevel == 0) return 1;
    return 0;
}

std::vector<int> qrAlignmentPositions(int version) {
    std::vector<int> r;
    for (int i = 0; i < 8 && kQrAlignment[version - 1][i]; ++i)
        r.push_back(kQrAlignment[version - 1][i]);
    return r;
}

const ECBlockInfo& mqrEcBlocks(int mversion, int ecLevel) {
    return kMqrEcBlocks[mversion - 1][ecLevel];
}

int mqrDataBits(int mversion, int ecLevel) { return kMqrDataBits[mversion - 1][ecLevel]; }

int mqrMisdecodeProtection(int mversion, int ecLevel) {
    // ISO/IEC 18004:2015 Table 9 (Micro QR rows)
    static const int p[4][3] = {{2, 0, 0}, {1, 0, 0}, {2, 0, 0}, {2, 0, 0}};
    return p[mversion - 1][ecLevel];
}

bool qrMaskBit(int mask, int x, int y) {
    int i = y, j = x;
    switch (mask) {
        case 0: return ((i + j) & 1) == 0;
        case 1: return (i & 1) == 0;
        case 2: return j % 3 == 0;
        case 3: return (i + j) % 3 == 0;
        case 4: return ((i / 2 + j / 3) & 1) == 0;
        case 5: return ((i * j) & 1) + (i * j) % 3 == 0;
        case 6: return ((((i * j) & 1) + (i * j) % 3) & 1) == 0;
        case 7: return ((((i + j) & 1) + (i * j) % 3) & 1) == 0;
    }
    return false;
}

bool mqrMaskBit(int mask, int x, int y) {
    static const int map[4] = {1, 4, 6, 7};
    return qrMaskBit(map[mask & 3], x, y);
}

namespace {

uint32_t bchRemainder(uint32_t value, uint32_t poly) {
    int polyBits = 0;
    for (uint32_t p = poly; p; p >>= 1) ++polyBits;
    for (int bit = 31; bit >= polyBits - 1; --bit)
        if (value & (1u << bit)) value ^= poly << (bit - (polyBits - 1));
    return value;
}

std::vector<uint8_t> buildQrFunctionMask(int version) {
    int d = qrDimension(version);
    std::vector<uint8_t> m((size_t)d * d, 0);
    auto set = [&](int x0, int y0, int w, int h) {
        for (int y = y0; y < y0 + h; ++y)
            for (int x = x0; x < x0 + w; ++x)
                if (x >= 0 && y >= 0 && x < d && y < d) m[(size_t)y * d + x] = 1;
    };
    set(0, 0, 9, 9);      // finder + separator + format info
    set(d - 8, 0, 8, 9);  // top-right finder + format
    set(0, d - 8, 9, 8);  // bottom-left finder + format + dark module
    set(6, 0, 1, d);      // timing
    set(0, 6, d, 1);
    auto ap = qrAlignmentPositions(version);
    int last = ap.empty() ? 0 : ap.back();
    for (int cy : ap)
        for (int cx : ap) {
            if ((cx == 6 && cy == 6) || (cx == 6 && cy == last) || (cx == last && cy == 6)) continue;
            set(cx - 2, cy - 2, 5, 5);
        }
    if (version >= 7) {
        set(d - 11, 0, 3, 6);
        set(0, d - 11, 6, 3);
    }
    return m;
}

std::vector<uint8_t> buildMqrFunctionMask(int mversion) {
    int d = mqrDimension(mversion);
    std::vector<uint8_t> m((size_t)d * d, 0);
    for (int y = 0; y < 9; ++y)
        for (int x = 0; x < 9; ++x) m[(size_t)y * d + x] = 1;  // finder, separator, format
    for (int i = 0; i < d; ++i) {
        m[i] = 1;               // row 0 timing
        m[(size_t)i * d] = 1;   // column 0 timing
    }
    return m;
}

std::vector<uint16_t> buildOrder(const std::vector<uint8_t>& fm, int d, bool skipCol6) {
    std::vector<uint16_t> order;
    bool up = true;
    for (int j = d - 1; j > 0; j -= 2) {
        if (skipCol6 && j == 6) --j;
        for (int c = 0; c < d; ++c) {
            int y = up ? d - 1 - c : c;
            for (int k = 0; k < 2; ++k) {
                int x = j - k;
                if (!fm[(size_t)y * d + x]) order.push_back((uint16_t)(y * d + x));
            }
        }
        up = !up;
    }
    return order;
}

std::vector<int8_t> buildQrRefColors(int version) {
    int d = qrDimension(version);
    std::vector<int8_t> r((size_t)d * d, 0);
    auto put = [&](int x, int y, int c) {
        if (x >= 0 && y >= 0 && x < d && y < d) r[(size_t)y * d + x] = (int8_t)c;
    };
    auto finder = [&](int x0, int y0) {
        for (int y = 0; y < 7; ++y)
            for (int x = 0; x < 7; ++x) {
                int ring = std::max(std::abs(x - 3), std::abs(y - 3));
                put(x0 + x, y0 + y, ring == 2 ? -1 : 1);
            }
    };
    finder(0, 0);
    finder(d - 7, 0);
    finder(0, d - 7);
    for (int i = 0; i < 8; ++i) {
        put(i, 7, -1);
        put(7, i, -1);
        put(d - 8 + i, 7, -1);
        put(d - 8, i, -1);
        put(i, d - 8, -1);
        put(7, d - 8 + i, -1);
    }
    for (int i = 8; i <= d - 9; ++i) {
        put(i, 6, (i & 1) ? -1 : 1);
        put(6, i, (i & 1) ? -1 : 1);
    }
    auto ap = qrAlignmentPositions(version);
    int last = ap.empty() ? 0 : ap.back();
    for (int cy : ap)
        for (int cx : ap) {
            if ((cx == 6 && cy == 6) || (cx == 6 && cy == last) || (cx == last && cy == 6)) continue;
            for (int y = -2; y <= 2; ++y)
                for (int x = -2; x <= 2; ++x) {
                    int ring = std::max(std::abs(x), std::abs(y));
                    put(cx + x, cy + y, ring == 1 ? -1 : 1);
                }
        }
    put(8, d - 8, 1);  // dark module
    return r;
}

std::vector<int8_t> buildMqrRefColors(int mversion) {
    int d = mqrDimension(mversion);
    std::vector<int8_t> r((size_t)d * d, 0);
    for (int y = 0; y < 7; ++y)
        for (int x = 0; x < 7; ++x) {
            int ring = std::max(std::abs(x - 3), std::abs(y - 3));
            r[(size_t)y * d + x] = ring == 2 ? -1 : 1;
        }
    for (int i = 0; i < 8; ++i) {
        r[(size_t)7 * d + i] = -1;
        r[(size_t)i * d + 7] = -1;
    }
    for (int i = 8; i < d; ++i) {
        r[i] = (i & 1) ? -1 : 1;
        r[(size_t)i * d] = (i & 1) ? -1 : 1;
    }
    return r;
}

std::vector<RefModule> toList(const std::vector<int8_t>& ref, int d) {
    std::vector<RefModule> l;
    for (int y = 0; y < d; ++y)
        for (int x = 0; x < d; ++x)
            if (ref[(size_t)y * d + x]) l.push_back({(uint16_t)x, (uint16_t)y, ref[(size_t)y * d + x]});
    return l;
}

// Layout data is built lazily, once per symbol version (thread-safe).
struct LayoutEntry {
    std::once_flag once;
    std::vector<uint8_t> mask;
    std::vector<uint16_t> order;
    std::vector<int8_t> ref;
    std::vector<RefModule> refList;
};

LayoutEntry gQr[40];
LayoutEntry gMqr[4];

const LayoutEntry& entry(SymbolType type, int version) {
    if (type == SymbolType::QR)
        version = std::clamp(version, 1, 40);
    else
        version = std::clamp(version, 1, 4);
    LayoutEntry& e = type == SymbolType::QR ? gQr[version - 1] : gMqr[version - 1];
    std::call_once(e.once, [&] {
        if (type == SymbolType::QR) {
            int d = qrDimension(version);
            e.mask = buildQrFunctionMask(version);
            e.order = buildOrder(e.mask, d, true);
            e.ref = buildQrRefColors(version);
            e.refList = toList(e.ref, d);
        } else {
            int d = mqrDimension(version);
            e.mask = buildMqrFunctionMask(version);
            e.order = buildOrder(e.mask, d, false);
            e.ref = buildMqrRefColors(version);
            e.refList = toList(e.ref, d);
        }
    });
    return e;
}

}  // namespace

const std::vector<uint8_t>& functionMask(SymbolType type, int version) {
    return entry(type, version).mask;
}

const std::vector<uint16_t>& dataModuleOrder(SymbolType type, int version) {
    return entry(type, version).order;
}

const std::vector<int8_t>& referenceColors(SymbolType type, int version) {
    return entry(type, version).ref;
}

const std::vector<RefModule>& referenceList(SymbolType type, int version) {
    return entry(type, version).refList;
}

uint32_t qrFormatCodeword(int data5) {
    uint32_t v = (uint32_t)data5 << 10;
    return (v | bchRemainder(v, 0x537)) ^ 0x5412;
}

uint32_t mqrFormatCodeword(int data5) {
    uint32_t v = (uint32_t)data5 << 10;
    return (v | bchRemainder(v, 0x537)) ^ 0x4445;
}

uint32_t qrVersionCodeword(int version) {
    uint32_t v = (uint32_t)version << 12;
    return v | bchRemainder(v, 0x1F25);
}

uint16_t sjisToUnicode(uint8_t lead, uint8_t trail) {
    int li;
    if (lead >= 0x81 && lead <= 0x9F)
        li = lead - 0x81;
    else if (lead >= 0xE0 && lead <= 0xFC)
        li = lead - 0xE0 + 31;
    else
        return 0;
    int ti;
    if (trail >= 0x40 && trail <= 0x7E)
        ti = trail - 0x40;
    else if (trail >= 0x80 && trail <= 0xFC)
        ti = trail - 0x80 + 63;
    else
        return 0;
    return kSjisToUnicode[li * 188 + ti];
}

bool singleByteTable(int eci, const uint16_t*& table) {
    switch (eci) {
        case 0:
        case 2: table = kCp437; return true;
        case 4: table = kIso8859_2; return true;
        case 5: table = kIso8859_3; return true;
        case 6: table = kIso8859_4; return true;
        case 7: table = kIso8859_5; return true;
        case 8: table = kIso8859_6; return true;
        case 9: table = kIso8859_7; return true;
        case 10: table = kIso8859_8; return true;
        case 11: table = kIso8859_9; return true;
        case 12: table = kIso8859_10; return true;
        case 13: table = kIso8859_11; return true;
        case 15: table = kIso8859_13; return true;
        case 16: table = kIso8859_14; return true;
        case 17: table = kIso8859_15; return true;
        case 18: table = kIso8859_16; return true;
        case 21: table = kCp1250; return true;
        case 22: table = kCp1251; return true;
        case 23: table = kCp1252; return true;
        case 24: table = kCp1256; return true;
    }
    return false;
}

}  // namespace qrscan
