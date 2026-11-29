// QR / Micro QR data bit stream parsing and character set conversion.
// SPDX-License-Identifier: Apache-2.0
#include "bitstream.hpp"

#include "tables.hpp"

namespace qrscan {

namespace {

class BitReader {
public:
    BitReader(const uint8_t* d, int nbits) : d_(d), n_(nbits) {}
    int available() const { return n_ - pos_; }
    int read(int n) {
        int v = 0;
        for (int i = 0; i < n; ++i, ++pos_) v = (v << 1) | ((d_[pos_ >> 3] >> (7 - (pos_ & 7))) & 1);
        return v;
    }
    int peek(int n) const {
        int v = 0;
        for (int i = 0, p = pos_; i < n; ++i, ++p) v = (v << 1) | ((d_[p >> 3] >> (7 - (p & 7))) & 1);
        return v;
    }

private:
    const uint8_t* d_;
    int n_, pos_ = 0;
};

const char kAlnum[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

constexpr int kEciAscii = -3;  // numeric / alphanumeric segments
constexpr int kEciKanji = -2;  // Kanji mode (always Shift_JIS)
constexpr int kEciUnknown = -1;

struct Run {
    int eci;
    std::vector<uint8_t> b;
};

struct Builder {
    std::vector<Run> runs;
    std::vector<uint8_t> all;
    void add(int eci, const uint8_t* p, size_t n) {
        if (runs.empty() || runs.back().eci != eci) runs.push_back({eci, {}});
        runs.back().b.insert(runs.back().b.end(), p, p + n);
        all.insert(all.end(), p, p + n);
    }
};

// Heuristic used when no ECI is present (mirrors the well-established ZXing heuristic).
int guessEncoding(const std::vector<uint8_t>& bytes) {
    size_t length = bytes.size();
    bool canBeISO88591 = true, canBeShiftJIS = true, canBeUTF8 = true;
    int utf8BytesLeft = 0, utfMulti = 0;
    int sjisBytesLeft = 0, sjisKatakanaChars = 0, sjisCurKatakana = 0, sjisCurDouble = 0;
    int sjisMaxKatakana = 0, sjisMaxDouble = 0, isoHighOther = 0;
    bool utf8bom = length > 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF;
    for (size_t i = 0; i < length && (canBeISO88591 || canBeShiftJIS || canBeUTF8); ++i) {
        int value = bytes[i];
        if (canBeUTF8) {
            if (utf8BytesLeft > 0) {
                if ((value & 0x80) == 0 || (value & 0x40) != 0)
                    canBeUTF8 = false;
                else
                    --utf8BytesLeft;
            } else if (value & 0x80) {
                if ((value & 0x40) == 0) {
                    canBeUTF8 = false;
                } else {
                    ++utf8BytesLeft;
                    if (value & 0x20) {
                        ++utf8BytesLeft;
                        if (value & 0x10) {
                            ++utf8BytesLeft;
                            if (value & 0x08) canBeUTF8 = false;
                        }
                    }
                    ++utfMulti;
                }
            }
        }
        if (canBeISO88591) {
            if (value > 0x7F && value < 0xA0)
                canBeISO88591 = false;
            else if (value > 0x9F && (value < 0xC0 || value == 0xD7 || value == 0xF7))
                ++isoHighOther;
        }
        if (canBeShiftJIS) {
            if (sjisBytesLeft > 0) {
                if (value < 0x40 || value == 0x7F || value > 0xFC)
                    canBeShiftJIS = false;
                else
                    --sjisBytesLeft;
            } else if (value == 0x80 || value == 0xA0 || value > 0xEF) {
                canBeShiftJIS = false;
            } else if (value > 0xA0 && value < 0xE0) {
                ++sjisKatakanaChars;
                sjisCurDouble = 0;
                sjisMaxKatakana = std::max(sjisMaxKatakana, ++sjisCurKatakana);
            } else if (value > 0x7F) {
                ++sjisBytesLeft;
                sjisCurKatakana = 0;
                sjisMaxDouble = std::max(sjisMaxDouble, ++sjisCurDouble);
            } else {
                sjisCurKatakana = 0;
                sjisCurDouble = 0;
            }
        }
    }
    if (canBeUTF8 && utf8BytesLeft > 0) canBeUTF8 = false;
    if (canBeShiftJIS && sjisBytesLeft > 0) canBeShiftJIS = false;
    if (canBeUTF8 && (utf8bom || utfMulti > 0)) return 26;
    if (canBeShiftJIS && (sjisMaxKatakana >= 3 || sjisMaxDouble >= 3)) return 20;
    if (canBeISO88591 && canBeShiftJIS)
        return ((sjisMaxKatakana == 2 && sjisKatakanaChars == 2) || isoHighOther * 10 >= (int)length)
                   ? 20
                   : 3;
    if (canBeISO88591) return 3;
    if (canBeShiftJIS) return 20;
    if (canBeUTF8) return 26;
    return 3;
}

void sjisToUtf8(const uint8_t* p, size_t n, std::string& out) {
    for (size_t i = 0; i < n; ++i) {
        uint8_t b = p[i];
        if (b < 0x80) {
            out.push_back((char)b);
        } else if (b >= 0xA1 && b <= 0xDF) {
            appendUtf8(out, 0xFF61 + (b - 0xA1));
        } else if (i + 1 < n) {
            uint16_t u = sjisToUnicode(b, p[i + 1]);
            if (u) {
                appendUtf8(out, u);
                ++i;
            } else {
                appendUtf8(out, 0xFFFD);
            }
        } else {
            appendUtf8(out, 0xFFFD);
        }
    }
}

void utf8Copy(const uint8_t* p, size_t n, std::string& out) {
    size_t i = 0;
    if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) i = 3;  // drop BOM
    while (i < n) {
        uint8_t b = p[i];
        int len = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 0;
        bool ok = len > 0 && i + len <= n;
        for (int k = 1; ok && k < len; ++k) ok = (p[i + k] & 0xC0) == 0x80;
        if (ok) {
            out.append((const char*)p + i, len);
            i += len;
        } else {
            appendUtf8(out, 0xFFFD);
            ++i;
        }
    }
}

void utf16beToUtf8(const uint8_t* p, size_t n, std::string& out) {
    for (size_t i = 0; i + 1 < n; i += 2) {
        uint32_t u = (p[i] << 8) | p[i + 1];
        if (u >= 0xD800 && u < 0xDC00 && i + 3 < n) {
            uint32_t l = (p[i + 2] << 8) | p[i + 3];
            if (l >= 0xDC00 && l < 0xE000) {
                appendUtf8(out, 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00));
                i += 2;
                continue;
            }
        }
        appendUtf8(out, u);
    }
}

}  // namespace

void appendUtf8(std::string& s, uint32_t cp) {
    if (cp < 0x80) {
        s.push_back((char)cp);
    } else if (cp < 0x800) {
        s.push_back((char)(0xC0 | (cp >> 6)));
        s.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        s.push_back((char)(0xE0 | (cp >> 12)));
        s.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        s.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        s.push_back((char)(0xF0 | (cp >> 18)));
        s.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        s.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        s.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

bool isValidUtf8(const uint8_t* p, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t b = p[i];
        int len = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 0;
        if (!len || i + len > n) return false;
        for (int k = 1; k < len; ++k)
            if ((p[i + k] & 0xC0) != 0x80) return false;
        i += len;
    }
    return true;
}

void bytesToUtf8(const uint8_t* p, size_t n, int eci, std::string& out) {
    const uint16_t* table = nullptr;
    if (eci == 26) {
        utf8Copy(p, n, out);
    } else if (eci == 20 || eci == kEciKanji) {
        sjisToUtf8(p, n, out);
    } else if (eci == 25) {
        utf16beToUtf8(p, n, out);
    } else if (singleByteTable(eci, table)) {
        for (size_t i = 0; i < n; ++i) {
            if (p[i] < 0x80)
                out.push_back((char)p[i]);
            else
                appendUtf8(out, table[p[i] - 0x80] ? table[p[i] - 0x80] : 0xFFFD);
        }
    } else {
        // ISO-8859-1, US-ASCII and unsupported multi-byte sets: Latin-1 mapping
        for (size_t i = 0; i < n; ++i) appendUtf8(out, p[i]);
    }
}

namespace {

int qrCharCountBits(int mode, int version) {
    static const int kNum[3] = {10, 12, 14}, kAln[3] = {9, 11, 13}, kByte[3] = {8, 16, 16},
                     kKanji[3] = {8, 10, 12};
    int r = version <= 9 ? 0 : version <= 26 ? 1 : 2;
    switch (mode) {
        case 1: return kNum[r];
        case 2: return kAln[r];
        case 4: return kByte[r];
        case 8:
        case 13: return kKanji[r];
    }
    return 0;
}

bool readNumeric(BitReader& br, int count, std::string& seg) {
    while (count >= 3) {
        if (br.available() < 10) return false;
        int v = br.read(10);
        if (v >= 1000) return false;
        seg.push_back(char('0' + v / 100));
        seg.push_back(char('0' + (v / 10) % 10));
        seg.push_back(char('0' + v % 10));
        count -= 3;
    }
    if (count == 2) {
        if (br.available() < 7) return false;
        int v = br.read(7);
        if (v >= 100) return false;
        seg.push_back(char('0' + v / 10));
        seg.push_back(char('0' + v % 10));
    } else if (count == 1) {
        if (br.available() < 4) return false;
        int v = br.read(4);
        if (v >= 10) return false;
        seg.push_back(char('0' + v));
    }
    return true;
}

bool readAlnum(BitReader& br, int count, bool gs1, std::string& seg) {
    size_t start = seg.size();
    while (count >= 2) {
        if (br.available() < 11) return false;
        int v = br.read(11);
        if (v >= 45 * 45) return false;
        seg.push_back(kAlnum[v / 45]);
        seg.push_back(kAlnum[v % 45]);
        count -= 2;
    }
    if (count == 1) {
        if (br.available() < 6) return false;
        int v = br.read(6);
        if (v >= 45) return false;
        seg.push_back(kAlnum[v]);
    }
    if (gs1) {
        std::string t;
        for (size_t i = start; i < seg.size(); ++i) {
            if (seg[i] == '%') {
                if (i + 1 < seg.size() && seg[i + 1] == '%') {
                    t.push_back('%');
                    ++i;
                } else {
                    t.push_back('\x1d');
                }
            } else {
                t.push_back(seg[i]);
            }
        }
        seg.resize(start);
        seg += t;
    }
    return true;
}

bool readKanji(BitReader& br, int count, std::vector<uint8_t>& sjis) {
    for (int i = 0; i < count; ++i) {
        if (br.available() < 13) return false;
        int v = br.read(13);
        int a = ((v / 0xC0) << 8) | (v % 0xC0);
        a += a < 0x1F00 ? 0x8140 : 0xC140;
        sjis.push_back((uint8_t)(a >> 8));
        sjis.push_back((uint8_t)(a & 0xFF));
    }
    return true;
}

bool readBytes(BitReader& br, int count, std::vector<uint8_t>& out) {
    if (br.available() < 8 * count) return false;
    for (int i = 0; i < count; ++i) out.push_back((uint8_t)br.read(8));
    return true;
}

void finish(Builder& b, DecodedContent& out) {
    std::vector<uint8_t> unknown;
    for (auto& r : b.runs)
        if (r.eci == kEciUnknown) unknown.insert(unknown.end(), r.b.begin(), r.b.end());
    int guessed = unknown.empty() ? 3 : guessEncoding(unknown);
    out.text.clear();
    for (auto& r : b.runs) {
        int eci = r.eci == kEciUnknown ? guessed : r.eci;
        if (r.eci == kEciAscii) {
            out.text.append((const char*)r.b.data(), r.b.size());
        } else {
            bytesToUtf8(r.b.data(), r.b.size(), eci, out.text);
        }
    }
    out.bytes = std::move(b.all);
}

}  // namespace

bool parseQrBitstream(const uint8_t* data, int numBytes, int version, DecodedContent& out) {
    BitReader br(data, numBytes * 8);
    Builder b;
    int curEci = kEciUnknown;
    bool any = false;
    out = DecodedContent{};
    while (br.available() >= 4) {
        int mode = br.read(4);
        if (mode == 0) break;
        switch (mode) {
            case 1: {
                int cc = qrCharCountBits(1, version);
                if (br.available() < cc) return false;
                std::string seg;
                if (!readNumeric(br, br.read(cc), seg)) return false;
                b.add(kEciAscii, (const uint8_t*)seg.data(), seg.size());
                any = true;
                break;
            }
            case 2: {
                int cc = qrCharCountBits(2, version);
                if (br.available() < cc) return false;
                std::string seg;
                if (!readAlnum(br, br.read(cc), out.gs1, seg)) return false;
                b.add(kEciAscii, (const uint8_t*)seg.data(), seg.size());
                any = true;
                break;
            }
            case 4: {
                int cc = qrCharCountBits(4, version);
                if (br.available() < cc) return false;
                std::vector<uint8_t> seg;
                if (!readBytes(br, br.read(cc), seg)) return false;
                b.add(curEci, seg.data(), seg.size());
                any = true;
                break;
            }
            case 8: {
                int cc = qrCharCountBits(8, version);
                if (br.available() < cc) return false;
                std::vector<uint8_t> seg;
                if (!readKanji(br, br.read(cc), seg)) return false;
                b.add(kEciKanji, seg.data(), seg.size());
                any = true;
                break;
            }
            case 7: {  // ECI
                if (br.available() < 8) return false;
                int first = br.read(8), v;
                if ((first & 0x80) == 0) {
                    v = first & 0x7F;
                } else if ((first & 0xC0) == 0x80) {
                    if (br.available() < 8) return false;
                    v = ((first & 0x3F) << 8) | br.read(8);
                } else if ((first & 0xE0) == 0xC0) {
                    if (br.available() < 16) return false;
                    v = ((first & 0x1F) << 16) | br.read(16);
                } else {
                    return false;
                }
                if (out.eci < 0) out.eci = v;
                curEci = v;
                break;
            }
            case 3: {  // structured append
                if (br.available() < 16) return false;
                out.saIndex = br.read(4);
                out.saCount = br.read(4) + 1;
                out.saParity = br.read(8);
                break;
            }
            case 5:  // FNC1 first position (GS1)
                out.gs1 = true;
                break;
            case 9:  // FNC1 second position
                if (br.available() < 8) return false;
                br.read(8);
                break;
            case 13: {  // Hanzi (GB/T 18284) -- payload bytes only
                if (br.available() < 4) return false;
                int subset = br.read(4);
                int cc = qrCharCountBits(13, version);
                if (br.available() < cc) return false;
                int count = br.read(cc);
                if (subset != 1 || br.available() < 13 * count) return false;
                std::vector<uint8_t> seg;
                for (int i = 0; i < count; ++i) {
                    int v = br.read(13);
                    int a = ((v / 0x60) << 8) | (v % 0x60);
                    a += a < 0x00A00 ? 0x0A1A1 : 0x0A6A1;
                    seg.push_back((uint8_t)(a >> 8));
                    seg.push_back((uint8_t)(a & 0xFF));
                }
                b.add(29, seg.data(), seg.size());
                any = true;
                break;
            }
            default:
                return false;
        }
    }
    if (!any && out.saIndex < 0) return false;
    finish(b, out);
    return true;
}

bool parseMqrBitstream(const uint8_t* data, int numBits, int mversion, DecodedContent& out) {
    static const int modeBits[4] = {0, 1, 2, 3};
    static const int termBits[4] = {3, 5, 7, 9};
    // character count bits [mode][mversion-1]; 0 = not allowed
    static const int ccBits[4][4] = {{3, 4, 5, 6}, {0, 3, 4, 5}, {0, 0, 4, 5}, {0, 0, 3, 4}};
    BitReader br(data, numBits);
    Builder b;
    out = DecodedContent{};
    const int mb = modeBits[mversion - 1], tb = termBits[mversion - 1];
    bool any = false;
    while (br.available() > 0) {
        if (br.available() < tb) {
            if (br.peek(br.available()) != 0) return false;
            break;
        }
        if (br.peek(tb) == 0) break;  // terminator
        int mode = mb ? br.read(mb) : 0;
        if (mode > 3) return false;
        int cc = ccBits[mode][mversion - 1];
        if (!cc || br.available() < cc) return false;
        int count = br.read(cc);
        switch (mode) {
            case 0: {
                std::string seg;
                if (!readNumeric(br, count, seg)) return false;
                b.add(kEciAscii, (const uint8_t*)seg.data(), seg.size());
                break;
            }
            case 1: {
                std::string seg;
                if (!readAlnum(br, count, false, seg)) return false;
                b.add(kEciAscii, (const uint8_t*)seg.data(), seg.size());
                break;
            }
            case 2: {
                std::vector<uint8_t> seg;
                if (!readBytes(br, count, seg)) return false;
                b.add(kEciUnknown, seg.data(), seg.size());
                break;
            }
            case 3: {
                std::vector<uint8_t> seg;
                if (!readKanji(br, count, seg)) return false;
                b.add(kEciKanji, seg.data(), seg.size());
                break;
            }
        }
        any = true;
    }
    if (!any) return false;
    finish(b, out);
    return true;
}

}  // namespace qrscan
