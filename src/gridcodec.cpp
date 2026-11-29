// Decoding of a sampled module grid (QR Code / Micro QR Code).
//
// The grid holds gray samples at the centre of each module.  Instead of a
// hard binarisation we compute a soft decision per module:
//   1. inter-symbol interference (blur) compensation: v' = v + k (v - mean4)
//      where k is chosen to maximise the separation of the function patterns
//      (timing patterns are the worst-case alternating sequence),
//   2. a planar threshold surface fitted to the known function modules,
//   3. soft value = (threshold - v') / half-contrast (positive = dark).
// The soft values drive maximum-likelihood decoding of format / version
// information and give per-codeword reliabilities that are used for
// Reed-Solomon erasure decoding.
//
// SPDX-License-Identifier: Apache-2.0
#include "gridcodec.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "reedsolomon.hpp"

namespace qrscan {

namespace {

struct SoftGrid {
    int dim = 0;
    std::vector<float> s;  // positive = dark, in grid (non-mirrored) coordinates
    // symbol coordinates; a mirrored symbol is read transposed
    inline float at(int x, int y, bool mir) const {
        return mir ? s[(size_t)x * dim + y] : s[(size_t)y * dim + x];
    }
};

bool solve4(double A[16], double b[4]) {
    for (int c = 0; c < 4; ++c) {
        int piv = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(A[r * 4 + c]) > std::fabs(A[piv * 4 + c])) piv = r;
        if (std::fabs(A[piv * 4 + c]) < 1e-9) return false;
        if (piv != c) {
            for (int k = 0; k < 4; ++k) std::swap(A[c * 4 + k], A[piv * 4 + k]);
            std::swap(b[c], b[piv]);
        }
        for (int r = c + 1; r < 4; ++r) {
            double f = A[r * 4 + c] / A[c * 4 + c];
            for (int k = c; k < 4; ++k) A[r * 4 + k] -= f * A[c * 4 + k];
            b[r] -= f * b[c];
        }
    }
    for (int r = 3; r >= 0; --r) {
        double s = b[r];
        for (int k = r + 1; k < 4; ++k) s -= A[r * 4 + k] * b[k];
        b[r] = s / A[r * 4 + r];
    }
    return true;
}

inline float neigh4(const ModuleGrid& g, int x, int y) {
    return 0.25f * (g.at(x - 1, y) + g.at(x + 1, y) + g.at(x, y - 1) + g.at(x, y + 1));
}

// Fisher separation of known dark / light modules for equalisation strength k.
double fisher(const ModuleGrid& g, const std::vector<RefModule>& ref, float k) {
    double sd = 0, sd2 = 0, sl = 0, sl2 = 0;
    int nd = 0, nl = 0;
    for (const RefModule& r : ref) {
        float v = g.at(r.x, r.y);
        float e = k != 0 ? v + k * (v - neigh4(g, r.x, r.y)) : v;
        if (r.color > 0) {
            sd += e;
            sd2 += e * e;
            ++nd;
        } else {
            sl += e;
            sl2 += e * e;
            ++nl;
        }
    }
    if (nd < 4 || nl < 4) return 0;
    double md = sd / nd, ml = sl / nl;
    double vd = sd2 / nd - md * md, vl = sl2 / nl - ml * ml;
    double diff = ml - md;
    if (diff <= 0) return 0;
    return diff * diff / (std::max(vd, 0.0) + std::max(vl, 0.0) + 4.0);
}

// Computes soft decisions in grid coordinates.  The function patterns of QR and
// Micro QR are (up to the single dark module) symmetric under transposition, so
// the result serves both the normal and the mirrored reading.
bool computeSoft(const ModuleGrid& g, SymbolType type, int version, int variant, SoftGrid& out,
                 double& score) {
    const std::vector<RefModule>& ref = referenceList(type, version);
    int d = g.dim;
    float k = 0;
    if (variant == kThrEqualizedPlanar) {
        static const float ks[] = {0.f, 0.4f, 0.8f, 1.3f};
        double best = -1;
        for (float kk : ks) {
            double j = fisher(g, ref, kk);
            if (j > best + 1e-9) {
                best = j;
                k = kk;
            }
        }
        score = best;
    } else {
        score = fisher(g, ref, 0);
    }
    std::vector<float> e((size_t)d * d);
    for (int y = 0; y < d; ++y)
        for (int x = 0; x < d; ++x) {
            float v = g.at(x, y);
            if (k != 0) v = v + k * (v - neigh4(g, x, y));
            e[(size_t)y * d + x] = v;
        }
    // planar fit  e = a + b*x + c*y - col*h   (unknowns a, b, c, h)
    double A[16] = {0}, B[4] = {0};
    double nx = 1.0 / d;
    for (const RefModule& r : ref) {
        double row[4] = {1.0, r.x * nx, r.y * nx, -(double)r.color};
        double val = e[(size_t)r.y * d + r.x];
        for (int i = 0; i < 4; ++i) {
            B[i] += row[i] * val;
            for (int j = 0; j < 4; ++j) A[i * 4 + j] += row[i] * row[j];
        }
    }
    if (!solve4(A, B)) return false;
    double a = B[0], bx = B[1], cy = B[2], h = B[3];
    if (!(h > 2.0)) return false;  // no (or inverted) contrast
    out.dim = d;
    out.s.resize((size_t)d * d);
    double invH = 1.0 / h;
    if (variant == kThrLocalMean) {
        // local mean over a 7x7 module window, blended with the planar model
        std::vector<double> integ((size_t)(d + 1) * (d + 1), 0.0);
        for (int y = 0; y < d; ++y) {
            double rs = 0;
            for (int x = 0; x < d; ++x) {
                rs += e[(size_t)y * d + x];
                integ[(size_t)(y + 1) * (d + 1) + x + 1] = integ[(size_t)y * (d + 1) + x + 1] + rs;
            }
        }
        const int r = 3;
        for (int y = 0; y < d; ++y)
            for (int x = 0; x < d; ++x) {
                int x0 = std::max(0, x - r), x1 = std::min(d, x + r + 1);
                int y0 = std::max(0, y - r), y1 = std::min(d, y + r + 1);
                double sum = integ[(size_t)y1 * (d + 1) + x1] - integ[(size_t)y0 * (d + 1) + x1] -
                             integ[(size_t)y1 * (d + 1) + x0] + integ[(size_t)y0 * (d + 1) + x0];
                double lm = sum / ((x1 - x0) * (y1 - y0));
                double t = 0.5 * lm + 0.5 * (a + bx * x * nx + cy * y * nx);
                out.s[(size_t)y * d + x] = (float)((t - e[(size_t)y * d + x]) * invH);
            }
    } else {
        for (int y = 0; y < d; ++y) {
            double t0 = a + cy * y * nx;
            for (int x = 0; x < d; ++x) {
                double t = t0 + bx * x * nx;
                out.s[(size_t)y * d + x] = (float)((t - e[(size_t)y * d + x]) * invH);
            }
        }
    }
    return true;
}

struct BitPos {
    int8_t x, y;  // negative values are relative to dim (d + value)
};

inline int coord(int v, int d) { return v < 0 ? d + v : v; }

// Soft-decision maximum likelihood decoding of a BCH codeword.
//  bits[i] holds the soft value of codeword bit (len - 1 - i) (MSB first).
// Returns index of best candidate or -1; hd receives Hamming distance.
template <typename F>
int softDecode(const float* soft, int len, int numCand, F codeword, int& hd, double& margin) {
    int best = -1;
    double bestScore = -1e30, second = -1e30;
    hd = 99;
    for (int c = 0; c < numCand; ++c) {
        uint32_t cw = codeword(c);
        if (cw == 0xFFFFFFFFu) continue;
        double sc = 0;
        int h = 0;
        for (int i = 0; i < len; ++i) {
            bool bit = (cw >> (len - 1 - i)) & 1;
            float s = soft[i];
            sc += bit ? s : -s;
            h += (bit != (s > 0));
        }
        if (sc > bestScore) {
            second = bestScore;
            bestScore = sc;
            best = c;
            hd = h;
        } else if (sc > second) {
            second = sc;
        }
    }
    margin = bestScore - second;
    return best;
}

int hamming(const float* soft, int len, uint32_t cw) {
    int h = 0;
    for (int i = 0; i < len; ++i) h += (((cw >> (len - 1 - i)) & 1) != (soft[i] > 0));
    return h;
}

// Decodes one RS block with erasure fall-back.  Returns corrected count or -1.
int decodeBlock(uint8_t* cw, const float* rel, int n, int ec, int p) {
    int maxErr = ec - p;
    if (maxErr <= 0) {
        // detection only (M1)
        return rsDecode(cw, n, ec, nullptr, 0, 0) == 0 ? 0 : -1;
    }
    int r = rsDecode(cw, n, ec, nullptr, 0, maxErr);
    if (r >= 0) return r;
    int spare = std::max(p, 2);
    int maxErasure = ec - spare;
    if (maxErasure < 2) return -1;
    int idx[256];
    for (int i = 0; i < n; ++i) idx[i] = i;
    std::sort(idx, idx + n, [&](int a, int b) { return rel[a] < rel[b]; });
    uint8_t tmp[256];
    for (int f = maxErasure; f >= 2; f -= 2) {
        std::copy(cw, cw + n, tmp);
        int rr = rsDecode(tmp, n, ec, idx, f, maxErasure);
        if (rr >= 0) {
            std::copy(tmp, tmp + n, cw);
            return rr;
        }
    }
    return -1;
}

const int kQrEcFromBits[4] = {1, 0, 3, 2};  // format EC bits -> level index (L=0,M=1,Q=2,H=3)

}  // namespace

double functionPatternScore(const ModuleGrid& g, SymbolType type, int version, bool /*mirrored*/) {
    return fisher(g, referenceList(type, version), 0);
}

GridStatus decodeQrGrid(const ModuleGrid& g, int version, int variant, GridResult& out) {
    const int d = g.dim;
    if (d != qrDimension(version)) return GridStatus::BadFormat;

    static const BitPos kFmt1[15] = {{0, 8}, {1, 8}, {2, 8}, {3, 8}, {4, 8}, {5, 8}, {7, 8}, {8, 8},
                                     {8, 7}, {8, 5}, {8, 4}, {8, 3}, {8, 2}, {8, 1}, {8, 0}};
    static const BitPos kFmt2[15] = {{8, -1}, {8, -2}, {8, -3}, {8, -4}, {8, -5},
                                     {8, -6}, {8, -7}, {-8, 8}, {-7, 8}, {-6, 8},
                                     {-5, 8}, {-4, 8}, {-3, 8}, {-2, 8}, {-1, 8}};

    // Try both orientations; choose the one whose format information fits best.
    struct Cand {
        bool mir;
        int fmt;
        int hd;
        double score;
    };
    SoftGrid soft;
    double fpScore = 0;
    if (!computeSoft(g, SymbolType::QR, version, variant, soft, fpScore)) return GridStatus::NoContrast;
    Cand cands[2];
    int nc = 0;
    for (int m = 0; m < 2; ++m) {
        Cand c;
        c.mir = m == 1;
        float fs[30];
        for (int i = 0; i < 15; ++i) {
            fs[i] = soft.at(coord(kFmt1[i].x, d), coord(kFmt1[i].y, d), c.mir);
            fs[15 + i] = soft.at(coord(kFmt2[i].x, d), coord(kFmt2[i].y, d), c.mir);
        }
        // joint soft decoding of both copies
        int bestFmt = -1;
        double bestScore = -1e30;
        for (int f = 0; f < 32; ++f) {
            uint32_t cw = qrFormatCodeword(f);
            double sc = 0;
            for (int i = 0; i < 15; ++i) {
                bool bit = (cw >> (14 - i)) & 1;
                sc += bit ? fs[i] : -fs[i];
                sc += bit ? fs[15 + i] : -fs[15 + i];
            }
            if (sc > bestScore) {
                bestScore = sc;
                bestFmt = f;
            }
        }
        uint32_t cw = qrFormatCodeword(bestFmt);
        int h1 = hamming(fs, 15, cw), h2 = hamming(fs + 15, 15, cw);
        c.fmt = bestFmt;
        c.hd = std::min(h1, h2);
        c.score = bestScore;
        if (c.hd > 3 && h1 + h2 > 8) continue;
        cands[nc++] = std::move(c);
    }
    if (nc == 0) return GridStatus::BadFormat;
    if (nc == 2 && (cands[1].hd < cands[0].hd ||
                    (cands[1].hd == cands[0].hd && cands[1].score > cands[0].score)))
        std::swap(cands[0], cands[1]);

    GridStatus status = GridStatus::BadData;
    for (int ci = 0; ci < nc; ++ci) {
        Cand& c = cands[ci];
        const bool mir = c.mir;
        // version information
        int verInfo = 0;
        if (version >= 7) {
            float v1[18], v2[18];
            for (int i = 0; i < 18; ++i) {
                // codeword bit (17 - i) is element i (MSB first)
                int b = 17 - i;
                v1[i] = soft.at(d - 11 + b % 3, b / 3, mir);
                v2[i] = soft.at(b / 3, d - 11 + b % 3, mir);
            }
            float vs[18];
            for (int i = 0; i < 18; ++i) vs[i] = v1[i] + v2[i];
            int hd;
            double margin;
            int best = softDecode(vs, 18, 34, [](int c) { return qrVersionCodeword(c + 7); }, hd,
                                  margin);
            if (best >= 0) {
                uint32_t cw = qrVersionCodeword(best + 7);
                int h1 = hamming(v1, 18, cw), h2 = hamming(v2, 18, cw);
                if (std::min(h1, h2) <= 3 || h1 + h2 <= 8) verInfo = best + 7;
            }
            if (verInfo && verInfo != version) {
                out.versionFromInfo = verInfo;
                status = GridStatus::WrongVersion;
                continue;
            }
        }

        int ecLevel = kQrEcFromBits[c.fmt >> 3];
        int mask = c.fmt & 7;
        const ECBlockInfo& eb = qrEcBlocks(version, ecLevel);
        const int total = eb.numTotal();
        const std::vector<uint16_t>& order = dataModuleOrder(SymbolType::QR, version);
        if ((int)order.size() < total * 8) return GridStatus::BadData;

        std::vector<uint8_t> cws(total);
        std::vector<float> rel(total);
        for (int i = 0; i < total; ++i) {
            int byte = 0;
            float r = 1e9f;
            for (int b = 0; b < 8; ++b) {
                int pos = order[i * 8 + b];
                int x = pos % d, y = pos / d;
                float s = soft.at(x, y, mir);
                bool bit = (s > 0) != qrMaskBit(mask, x, y);
                byte = (byte << 1) | (bit ? 1 : 0);
                r = std::min(r, std::fabs(s));
            }
            cws[i] = (uint8_t)byte;
            rel[i] = r;
        }

        // de-interleave
        const int nb = eb.numBlocks();
        const int ec = eb.ecPerBlock;
        const int p = qrMisdecodeProtection(version, ecLevel);
        std::vector<int> dataLen(nb);
        int maxData = 0;
        for (int b = 0; b < nb; ++b) {
            dataLen[b] = b < eb.count1 ? eb.data1 : eb.data2;
            maxData = std::max(maxData, dataLen[b]);
        }
        std::vector<std::vector<uint8_t>> blk(nb);
        std::vector<std::vector<float>> brel(nb);
        for (int b = 0; b < nb; ++b) {
            blk[b].resize(dataLen[b] + ec);
            brel[b].resize(dataLen[b] + ec);
        }
        int k = 0;
        for (int i = 0; i < maxData; ++i)
            for (int b = 0; b < nb; ++b)
                if (i < dataLen[b]) {
                    blk[b][i] = cws[k];
                    brel[b][i] = rel[k++];
                }
        for (int i = 0; i < ec; ++i)
            for (int b = 0; b < nb; ++b) {
                blk[b][dataLen[b] + i] = cws[k];
                brel[b][dataLen[b] + i] = rel[k++];
            }

        int corrected = 0;
        bool ok = true;
        std::vector<uint8_t> data;
        data.reserve(eb.numData());
        for (int b = 0; b < nb && ok; ++b) {
            int r = decodeBlock(blk[b].data(), brel[b].data(), (int)blk[b].size(), ec, p);
            if (r < 0) {
                ok = false;
                break;
            }
            corrected += r;
            data.insert(data.end(), blk[b].begin(), blk[b].begin() + dataLen[b]);
        }
        if (!ok) continue;

        DecodedContent content;
        if (!parseQrBitstream(data.data(), (int)data.size(), version, content)) continue;

        out.type = SymbolType::QR;
        out.version = version;
        out.ecLevel = ecLevel;
        out.mask = mask;
        out.mirrored = c.mir;
        out.versionFromInfo = verInfo;
        out.errorsCorrected = corrected;
        out.patternScore = fpScore;
        out.content = std::move(content);
        return GridStatus::Ok;
    }
    return status;
}

GridStatus decodeMqrGrid(const ModuleGrid& g, int mversion, int variant, GridResult& out) {
    const int d = g.dim;
    if (d != mqrDimension(mversion)) return GridStatus::BadFormat;
    // symbol number -> (mversion, ecLevel)
    static const int kSnVer[8] = {1, 2, 2, 3, 3, 4, 4, 4};
    static const int kSnEc[8] = {0, 0, 1, 0, 1, 0, 1, 2};

    struct Cand {
        bool mir;
        int fmt;
        int hd;
        double score;
    };
    SoftGrid soft;
    double fpScore = 0;
    if (!computeSoft(g, SymbolType::MicroQR, mversion, variant, soft, fpScore))
        return GridStatus::NoContrast;
    Cand cands[2];
    int nc = 0;
    for (int m = 0; m < 2; ++m) {
        Cand c;
        c.mir = m == 1;
        float fs[15];
        for (int i = 0; i < 8; ++i) fs[i] = soft.at(1 + i, 8, c.mir);
        for (int i = 0; i < 7; ++i) fs[8 + i] = soft.at(8, 7 - i, c.mir);
        int bestFmt = -1, bestHd = 99;
        double bestScore = -1e30;
        for (int sn = 0; sn < 8; ++sn) {
            if (kSnVer[sn] != mversion) continue;
            for (int mask = 0; mask < 4; ++mask) {
                int f = (sn << 2) | mask;
                uint32_t cw = mqrFormatCodeword(f);
                double sc = 0;
                for (int i = 0; i < 15; ++i) {
                    bool bit = (cw >> (14 - i)) & 1;
                    sc += bit ? fs[i] : -fs[i];
                }
                if (sc > bestScore) {
                    bestScore = sc;
                    bestFmt = f;
                    bestHd = hamming(fs, 15, cw);
                }
            }
        }
        if (bestFmt < 0 || bestHd > 3) continue;
        c.fmt = bestFmt;
        c.hd = bestHd;
        c.score = bestScore;
        cands[nc++] = std::move(c);
    }
    if (nc == 0) return GridStatus::BadFormat;
    if (nc == 2 && (cands[1].hd < cands[0].hd ||
                    (cands[1].hd == cands[0].hd && cands[1].score > cands[0].score)))
        std::swap(cands[0], cands[1]);

    for (int ci = 0; ci < nc; ++ci) {
        Cand& c = cands[ci];
        int sn = c.fmt >> 2, mask = c.fmt & 3;
        int ecLevel = kSnEc[sn];
        const ECBlockInfo& eb = mqrEcBlocks(mversion, ecLevel);
        const int dataBits = mqrDataBits(mversion, ecLevel);
        const int ec = eb.ecPerBlock;
        const int numData = (dataBits + 7) / 8;
        const bool half = (dataBits % 8) != 0;
        const std::vector<uint16_t>& order = dataModuleOrder(SymbolType::MicroQR, mversion);
        const int totalBits = dataBits + 8 * ec;
        if ((int)order.size() < totalBits) continue;
        std::vector<uint8_t> bits(totalBits);
        std::vector<float> brel(totalBits);
        for (int i = 0; i < totalBits; ++i) {
            int pos = order[i];
            int x = pos % d, y = pos / d;
            float s = soft.at(x, y, c.mir);
            bits[i] = (uint8_t)((s > 0) != mqrMaskBit(mask, x, y));
            brel[i] = std::fabs(s);
        }
        const int n = numData + ec;
        std::vector<uint8_t> cw(n, 0);
        std::vector<float> rel(n, 1e9f);
        int bi = 0;
        for (int i = 0; i < numData; ++i) {
            int nbits = (half && i == numData - 1) ? 4 : 8;
            int v = 0;
            for (int b = 0; b < nbits; ++b, ++bi) {
                v = (v << 1) | bits[bi];
                rel[i] = std::min(rel[i], brel[bi]);
            }
            if (nbits == 4) v <<= 4;
            cw[i] = (uint8_t)v;
        }
        for (int i = numData; i < n; ++i) {
            int v = 0;
            for (int b = 0; b < 8; ++b, ++bi) {
                v = (v << 1) | bits[bi];
                rel[i] = std::min(rel[i], brel[bi]);
            }
            cw[i] = (uint8_t)v;
        }
        int p = mqrMisdecodeProtection(mversion, ecLevel);
        int r = decodeBlock(cw.data(), rel.data(), n, ec, p);
        if (r < 0) continue;
        if (half && (cw[numData - 1] & 0x0F)) continue;  // miscorrection
        DecodedContent content;
        if (!parseMqrBitstream(cw.data(), dataBits, mversion, content)) continue;
        out.type = SymbolType::MicroQR;
        out.version = mversion;
        out.ecLevel = ecLevel;
        out.mask = mask;
        out.mirrored = c.mir;
        out.errorsCorrected = r;
        out.patternScore = fpScore;
        out.content = std::move(content);
        return GridStatus::Ok;
    }
    return GridStatus::BadData;
}

}  // namespace qrscan
