// Top-level decoding pipeline and C / C++ API.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <new>

#include "binarizer.hpp"
#include "common.hpp"
#include "finder.hpp"
#include "qrscan/qrscan.h"
#include "qrscan/qrscan.hpp"
#include "reader.hpp"

namespace qrscan {

// with QRSCAN_DEBUG set, report which pass produced the result
#define QRSCAN_STAT(name) QRSCAN_LOG("decoded in pass: %s\n", name)

bool debugEnabled() {
    static const bool on = [] {
        const char* e = std::getenv("QRSCAN_DEBUG");
        return e && *e && *e != '0';
    }();
    return on;
}

namespace {

constexpr const char* kVersion = "0.1.0";

struct Triple {
    int a, b, c;  // corner, top-right, bottom-left
    double score;
};

bool pairCompatible(const FinderPattern& p, const FinderPattern& q) {
    double r = p.moduleSize / q.moduleSize;
    if (r > 2.0 || r < 0.5) return false;
    double m = 0.5 * (p.moduleSize + q.moduleSize);
    double dd = dist(PointF(p.x, p.y), PointF(q.x, q.y)) / m;
    return dd >= 7.0 && dd <= 250.0;
}

bool makeTriple(const std::vector<FinderPattern>& f, int i, int j, int k, Triple& t) {
    const FinderPattern* p[3] = {&f[i], &f[j], &f[k]};
    int id[3] = {i, j, k};
    PointF P[3] = {{p[0]->x, p[0]->y}, {p[1]->x, p[1]->y}, {p[2]->x, p[2]->y}};
    double d01 = dist(P[0], P[1]), d02 = dist(P[0], P[2]), d12 = dist(P[1], P[2]);
    int ia, ib, ic;
    if (d12 >= d01 && d12 >= d02) {
        ia = 0;
        ib = 1;
        ic = 2;
    } else if (d02 >= d01 && d02 >= d12) {
        ia = 1;
        ib = 0;
        ic = 2;
    } else {
        ia = 2;
        ib = 0;
        ic = 1;
    }
    PointF A = P[ia], Bp = P[ib], Cp = P[ic];
    double L1 = dist(A, Bp), L2 = dist(A, Cp);
    if (L1 <= 0 || L2 <= 0) return false;
    double cosA = dot(Bp - A, Cp - A) / (L1 * L2);
    if (std::fabs(cosA) > 0.6) return false;  // strong perspective: 53..127 degrees
    double r = std::max(L1, L2) / std::min(L1, L2);
    if (r > 2.0) return false;
    double mMax = std::max({p[0]->moduleSize, p[1]->moduleSize, p[2]->moduleSize});
    double mMin = std::min({p[0]->moduleSize, p[1]->moduleSize, p[2]->moduleSize});
    if (mMax > 2.2 * mMin) return false;
    double m = (p[0]->moduleSize + p[1]->moduleSize + p[2]->moduleSize) / 3;
    double dimEst = 0.5 * (L1 + L2) / m + 7;
    if (dimEst < 13 || dimEst > 200) return false;
    if (cross(Bp - A, Cp - A) < 0) std::swap(ib, ic);
    t.a = id[ia];
    t.b = id[ib];
    t.c = id[ic];
    t.score = std::fabs(cosA) + 0.5 * (r - 1) + 0.5 * std::log(mMax / mMin);
    return true;
}

bool insideQuad(const PointF q[4], PointF p, double margin) {
    // expand by margin around centroid
    PointF c = (q[0] + q[1] + q[2] + q[3]) * 0.25;
    PointF e[4];
    for (int i = 0; i < 4; ++i) {
        PointF d = q[i] - c;
        double n = norm(d);
        e[i] = n > 0 ? q[i] + d * (margin / n) : q[i];
    }
    bool pos = false, neg = false;
    for (int i = 0; i < 4; ++i) {
        double cr = cross(e[(i + 1) % 4] - e[i], p - e[i]);
        if (cr > 0) pos = true;
        if (cr < 0) neg = true;
    }
    return !(pos && neg);
}

struct Roi {
    int x0, y0, x1, y1;
    int seeds;
};

// Regions around small finder candidates, merged; empty if there are none.
// Confirmed finders always qualify; weak candidates only if another candidate lies
// at a distance compatible with a second finder pattern of the same symbol.
std::vector<Roi> tinyRois(const std::vector<FinderPattern>& seeds, int nStrong, int W, int H,
                          int effort) {
    struct Cand {
        const FinderPattern* f;
        int prio;
    };
    std::vector<Cand> cands;
    const int n = (int)seeds.size();
    for (int i = 0; i < n; ++i) {
        const FinderPattern& f = seeds[i];
        const bool strong = i >= n - nStrong;
        bool ok = strong;
        if (!ok && f.count < 2) continue;  // single scan-line hits are mostly texture
        for (int j = 0; j < n && !ok; ++j) {
            if (j == i || (j < n - nStrong && seeds[j].count < 2)) continue;
            double ratio = f.moduleSize / seeds[j].moduleSize;
            if (ratio > 1.5 || ratio < 1 / 1.5) continue;
            double m = 0.5 * (f.moduleSize + seeds[j].moduleSize);
            double d = dist(PointF(f.x, f.y), PointF(seeds[j].x, seeds[j].y)) / m;
            ok = d >= 8 && d <= 60;
        }
        if (ok) cands.push_back({&f, (strong ? 1000 : 0) + f.count});
    }
    // confirmed finders first, then by the amount of weak evidence
    std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.prio > b.prio; });
    const double budget = (effort >= 2 ? 1.0 : 0.35) * W * H;
    const int maxRois = effort >= 2 ? 64 : 3;
    double area = 0;
    std::vector<Roi> out;
    for (const Cand& c : cands) {
        const FinderPattern& f = *c.f;
        bool covered = false;
        for (const Roi& r : out)
            if (f.x >= r.x0 + 8 * f.moduleSize && f.x < r.x1 - 8 * f.moduleSize &&
                f.y >= r.y0 + 8 * f.moduleSize && f.y < r.y1 - 8 * f.moduleSize)
                covered = true;
        if (covered) continue;
        int rad = (int)std::ceil(45 * f.moduleSize + 8);
        Roi r{std::max(0, (int)f.x - rad), std::max(0, (int)f.y - rad), std::min(W, (int)f.x + rad),
              std::min(H, (int)f.y + rad), c.prio};
        double a = (double)(r.x1 - r.x0) * (r.y1 - r.y0);
        if (area + a > budget) break;
        area += a;
        out.push_back(r);
        if ((int)out.size() >= maxRois) break;
    }
    return out;
}

struct PassConfig {
    int effort;
    int formats;
    int maxSymbols;
    BinarizerParams bin;
    int rowStep;
    bool fallback = false;  // later passes get a smaller attempt budget
    int minFinderCount = 0; // drop finder candidates with fewer supporting scan lines
};

Result toResult(const SymbolResult& s, bool inverted, double scale, PointF offset) {
    Result r;
    const GridResult& g = s.grid;
    r.format = g.type == SymbolType::QR ? QR : MicroQR;
    r.version = g.version;
    if (g.type == SymbolType::QR) {
        r.ecLevel = "LMQH"[g.ecLevel];
    } else {
        r.ecLevel = g.version == 1 ? 'D' : "LMQ"[g.ecLevel];
    }
    r.mask = g.mask;
    r.mirrored = g.mirrored;
    r.inverted = inverted;
    for (int i = 0; i < 4; ++i)
        r.corners[i] = Point{(float)(s.corners[i].x * scale + offset.x),
                             (float)(s.corners[i].y * scale + offset.y)};
    r.text = g.content.text;
    r.bytes = g.content.bytes;
    r.eci = g.content.eci;
    r.saIndex = g.content.saIndex;
    r.saCount = g.content.saCount;
    r.saParity = g.content.saParity;
    r.errorsCorrected = g.errorsCorrected;
    r.moduleSize = (float)(s.moduleSize * scale);
    return r;
}

bool duplicate(const std::vector<Result>& res, const Result& r) {
    for (const Result& o : res) {
        if (o.format != r.format || o.bytes != r.bytes) continue;
        float cx = 0, cy = 0, ox = 0, oy = 0;
        for (int i = 0; i < 4; ++i) {
            cx += r.corners[i].x;
            cy += r.corners[i].y;
            ox += o.corners[i].x;
            oy += o.corners[i].y;
        }
        float d = std::hypot((cx - ox) / 4, (cy - oy) / 4);
        if (d < 4 * std::max(1.f, r.moduleSize) * 3) return true;
    }
    return false;
}

constexpr double kTinyModule = 2.5;

// With `invStore`, `src` is the non-inverted image: the inverted copy needed for
// sampling is only built when the (inverted) binary image yields finder candidates.
void runPass(const GrayView& src, const BitImage& bin, const PassConfig& pc, bool inverted,
             double scale, PointF offset, std::vector<Result>& results,
             std::vector<FinderPattern>* seeds, int* nStrong = nullptr, GrayImage* invStore = nullptr,
             int* nFinders = nullptr) {
    FinderParams fp;
    fp.rowStep = pc.rowStep;
    fp.weakMaxModule = seeds ? kTinyModule : 0;
    std::vector<FinderPattern> weak;
    std::vector<FinderPattern> finders = findFinderPatterns(bin, fp, seeds ? &weak : nullptr);
    if (seeds) {
        // weak candidates first, confirmed (strong) ones at the end; count stored in nStrong
        *seeds = weak;
        int strong = 0;
        for (const FinderPattern& f : finders)
            if (f.moduleSize < kTinyModule) {
                seeds->push_back(f);
                ++strong;
            }
        if (nStrong) *nStrong = strong;
    }
    // a finder of >= 1.6 px modules spans several scan lines; single hits are mostly noise
    finders.erase(std::remove_if(finders.begin(), finders.end(),
                                 [&](const FinderPattern& f) {
                                     return (f.count < 2 && f.moduleSize >= 1.6) || f.count < pc.minFinderCount;
                                 }),
                  finders.end());
    if (nFinders) *nFinders = (int)finders.size();
    if (finders.empty()) return;
    GrayView g = src;
    if (invStore) {
        if (invStore->pixels.empty()) invertInto(src, *invStore);
        g = invStore->view();
    }
    std::stable_sort(finders.begin(), finders.end(),
                     [](const FinderPattern& a, const FinderPattern& b) { return a.count > b.count; });
    const size_t maxFinders = pc.effort >= 2 ? 1000 : pc.effort == 1 ? 600 : 300;
    if (finders.size() > maxFinders) finders.resize(maxFinders);
    const int n = (int)finders.size();
    QRSCAN_LOG("pass %dx%d inv=%d scale=%.0f: %d finders\n", g.width, g.height, inverted, scale, n);
    for (int i = 0; i < n && i < 40; ++i)
        QRSCAN_LOG("  finder %d: (%.1f, %.1f) m=%.2f n=%d\n", i, finders[i].x, finders[i].y,
                   finders[i].moduleSize, finders[i].count);

    ReaderConfig rc;
    rc.effort = pc.effort;
    SymbolReader reader(g, bin, rc);
    std::vector<uint8_t> used(n, 0);
    auto limitReached = [&]() { return pc.maxSymbols > 0 && (int)results.size() >= pc.maxSymbols; };
    auto markInside = [&](const SymbolResult& s) {
        for (int i = 0; i < n; ++i)
            if (!used[i] && insideQuad(s.corners, PointF(finders[i].x, finders[i].y), 2 * s.moduleSize))
                used[i] = 1;
    };
    // symbols read by an earlier pass (another pyramid level or region): not tried again
    for (const Result& r : results) {
        PointF q[4];
        for (int k = 0; k < 4; ++k)
            q[k] = PointF((r.corners[k].x - offset.x) / scale, (r.corners[k].y - offset.y) / scale);
        const double m = r.moduleSize / scale;
        for (int i = 0; i < n; ++i)
            if (!used[i] && insideQuad(q, PointF(finders[i].x, finders[i].y), 2 * m)) used[i] = 1;
    }

    // Rotation-invariant finder check: the circle of radius 2.2 modules lies inside the
    // light ring for every orientation, the circle of radius 0.9 inside the dark centre.
    std::vector<float> ringContrast(n);
    for (int i = 0; i < n; ++i) {
        const FinderPattern& f = finders[i];
        double sumRing = 0, sumCtr = 0;
        for (int k = 0; k < 16; ++k) {
            double a = k * (3.14159265358979 / 8);
            double ca = std::cos(a), sa = std::sin(a);
            sumRing += g.sample(f.x + 2.2 * f.moduleSize * ca, f.y + 2.2 * f.moduleSize * sa);
            if (k % 2 == 0) sumCtr += g.sample(f.x + 0.9 * f.moduleSize * ca, f.y + 0.9 * f.moduleSize * sa);
        }
        ringContrast[i] = (float)(sumRing / 16 - sumCtr / 8);
    }
    if (pc.formats & QR) {
        // candidate triples: each finder with pairs of its nearest compatible neighbours
        // (O(n K^2) instead of O(n^3), so images with dozens of symbols stay fast)
        // Dense high-version symbols produce many finder-like textures near the real
        // finders, so the nearest neighbours alone may miss the true partners: the best
        // supported candidates (most scan lines; finders is sorted by count) are added.
        const int K = 10, KS = 8;
        std::vector<std::vector<int>> near(n);
        for (int i = 0; i < n; ++i) {
            std::vector<std::pair<double, int>> cand;
            for (int j = 0; j < n; ++j)
                if (j != i && pairCompatible(finders[i], finders[j]))
                    cand.push_back({dist(PointF(finders[i].x, finders[i].y), PointF(finders[j].x, finders[j].y)), j});
            std::sort(cand.begin(), cand.end());
            for (int k = 0; k < (int)cand.size() && k < K; ++k) near[i].push_back(cand[k].second);
            int added = 0;
            for (int j = 0; j < n && added < KS; ++j) {
                if (j == i || !pairCompatible(finders[i], finders[j])) continue;
                if (std::find(near[i].begin(), near[i].end(), j) == near[i].end()) near[i].push_back(j);
                ++added;
            }
        }
        std::vector<Triple> triples;
        std::vector<uint64_t> seen;
        for (int i = 0; i < n; ++i)
            for (size_t a = 0; a < near[i].size(); ++a)
                for (size_t b = a + 1; b < near[i].size(); ++b) {
                    int t3[3] = {i, near[i][a], near[i][b]};
                    std::sort(t3, t3 + 3);
                    uint64_t key = ((uint64_t)t3[0] << 40) | ((uint64_t)t3[1] << 20) | (uint64_t)t3[2];
                    seen.push_back(key);
                }
        // all triples among the best supported candidates (finders is sorted by count):
        // the finders of a large, dense symbol are far apart but well supported
        const int top = std::min(n, 30);
        for (int i = 0; i < top; ++i)
            for (int j = i + 1; j < top; ++j) {
                if (!pairCompatible(finders[i], finders[j])) continue;
                for (int k = j + 1; k < top; ++k)
                    seen.push_back(((uint64_t)i << 40) | ((uint64_t)j << 20) | (uint64_t)k);
            }
        std::sort(seen.begin(), seen.end());
        seen.erase(std::unique(seen.begin(), seen.end()), seen.end());
        for (uint64_t key : seen) {
            int i = (int)(key >> 40), j = (int)((key >> 20) & 0xFFFFF), k = (int)(key & 0xFFFFF);
            if (!pairCompatible(finders[i], finders[j]) || !pairCompatible(finders[i], finders[k]) ||
                !pairCompatible(finders[j], finders[k]))
                continue;
            Triple t;
            if (makeTriple(finders, i, j, k, t)) {
                int mc = std::min({finders[i].count, finders[j].count, finders[k].count});
                t.score += 0.3 / std::sqrt((double)std::max(1, mc));
                for (int q : {i, j, k})
                    if (ringContrast[q] < 8) t.score += 0.25;
                triples.push_back(t);
            }
        }
        std::sort(triples.begin(), triples.end(),
                  [](const Triple& a, const Triple& b) { return a.score < b.score; });
        int maxAttempts = pc.effort == 0 ? 24 : pc.effort == 1 ? 96 : 400;
        if (pc.fallback) maxAttempts /= 3;
        maxAttempts = std::max(maxAttempts, 2 * n);  // many symbols: budget grows with candidates
        int attempts = 0;
        // finder outlines are computed once per finder and shared by all triples
        std::vector<int8_t> qstate(n, 0);
        std::vector<std::array<PointF, 4>> quads(n);
        auto outline = [&](int i) -> const PointF* {
            if (!qstate[i]) qstate[i] = reader.finderOutline(finders[i], quads[i].data()) ? 1 : -1;
            return qstate[i] > 0 ? quads[i].data() : nullptr;
        };
        for (const Triple& t : triples) {
            if (used[t.a] || used[t.b] || used[t.c]) continue;
            // once a symbol has been read, only well-formed, well-supported triples remain
            // plausible candidates for further symbols
            if (!results.empty() && t.score > 0.75) break;
            if (++attempts > maxAttempts) break;
            SymbolResult s;
            QRSCAN_LOG(" triple %d %d %d score=%.3f\n", t.a, t.b, t.c, t.score);
            const PointF *qa = outline(t.a), *qb = outline(t.b), *qc = outline(t.c);
            bool all = qa && qb && qc;
            // when an outline is missing, let readQr use its own fall-back geometry
            if (reader.readQr(finders[t.a], finders[t.b], finders[t.c], s, all ? qa : nullptr,
                              all ? qb : nullptr, all ? qc : nullptr)) {
                used[t.a] = used[t.b] = used[t.c] = 1;
                markInside(s);
                Result r = toResult(s, inverted, scale, offset);
                if (!duplicate(results, r)) results.push_back(std::move(r));
                if (limitReached()) return;
            }
        }
    }
    if ((pc.formats & QR) && !pc.fallback) {
        // damaged symbols: pairs of well-supported finders whose third finder is missing
        std::vector<int8_t> qstate(n, 0);
        std::vector<std::array<PointF, 4>> quads(n);
        auto outline = [&](int i) -> const PointF* {
            if (!qstate[i]) qstate[i] = reader.finderOutline(finders[i], quads[i].data()) ? 1 : -1;
            return qstate[i] > 0 ? quads[i].data() : nullptr;
        };
        auto strong = [&](int i) { return !used[i] && finders[i].count >= 3 && finders[i].moduleSize >= 1.5; };
        int pairs = 0;
        int maxPairs = pc.effort >= 2 ? 40 : pc.effort == 1 ? 12 : 4;
        if (!results.empty()) maxPairs = std::min(maxPairs, 4);  // symbol(s) already read
        for (int i = 0; i < n && pairs < maxPairs; ++i) {
            if (!strong(i)) continue;
            for (int j = i + 1; j < n && pairs < maxPairs; ++j) {
                if (!strong(j) || used[i]) continue;
                double r = finders[i].moduleSize / finders[j].moduleSize;
                if (r > 1.5 || r < 1 / 1.5) continue;
                double m = 0.5 * (finders[i].moduleSize + finders[j].moduleSize);
                double dd = dist(PointF(finders[i].x, finders[i].y), PointF(finders[j].x, finders[j].y)) / m;
                if (dd < 12 || dd > 250) continue;
                const PointF *qa = outline(i), *qb = outline(j);
                if (!qa || !qb) continue;  // outlines make the extrapolation reliable
                ++pairs;
                SymbolResult s;
                QRSCAN_LOG(" pair %d %d\n", i, j);
                if (reader.readQrTwoFinders(finders[i], finders[j], s, qa, qb)) {
                    used[i] = used[j] = 1;
                    markInside(s);
                    Result r2 = toResult(s, inverted, scale, offset);
                    if (!duplicate(results, r2)) results.push_back(std::move(r2));
                    if (limitReached()) return;
                }
            }
        }
    }
    if (pc.formats & MicroQR) {
        int maxAttempts = pc.effort == 0 ? 16 : pc.effort == 1 ? 64 : 256;
        if (pc.fallback) maxAttempts /= 4;
        maxAttempts = std::max(maxAttempts, n / 2);
        int attempts = 0;
        for (int i = 0; i < n; ++i) {
            if (used[i]) continue;
            // fall-back passes see more texture: only well-supported candidates
            if (pc.fallback && finders[i].count < 3) continue;
            // after a QR symbol was read, only candidates that look like real finders
            if (!results.empty() && (finders[i].count < 4 || ringContrast[i] < 24)) continue;
            if (++attempts > maxAttempts) break;
            SymbolResult s;
            if (reader.readMicroQr(finders[i], s)) {
                used[i] = 1;
                markInside(s);
                Result r = toResult(s, inverted, scale, offset);
                if (!duplicate(results, r)) results.push_back(std::move(r));
                if (limitReached()) return;
            }
        }
    }
}

}  // namespace

std::vector<Result> decode(const uint8_t* gray, int width, int height, int stride,
                           const Options& opt) {
    std::vector<Result> results;
    if (!gray || width < 15 || height < 15) return results;
    if (stride <= 0) stride = width;
    GrayView view{gray, width, height, stride};
    PassConfig pc;
    pc.effort = std::clamp((int)opt.effort, 0, 2);
    pc.formats = opt.formats ? opt.formats : AllFormats;
    pc.maxSymbols = opt.maxSymbols;
    pc.rowStep = pc.effort == 0 ? 2 : 1;

    // heavy sensor noise: smooth before detection and sampling, raise the contrast floor
    GrayImage smoothed;
    const double noise = estimateNoise(view);
    if (noise > 3.0 && noise <= 7.0) pc.bin.minContrast = std::max(pc.bin.minContrast, (int)(6 * noise));
    if (noise > 7.0) {
        smooth3(view, smoothed);
        view = smoothed.view();
        // residual noise after the 3x3 binomial filter is ~0.375 sigma; an 8x8 block of it
        // spans ~5 sigma, which must not count as an edge
        pc.bin.minContrast = std::max(pc.bin.minContrast, (int)(noise * 0.375 * 5.5));
        pc.bin.adaptiveMinContrast = 2 * pc.bin.minContrast;
        QRSCAN_LOG("noise %.1f: smoothing, minContrast %d\n", noise, pc.bin.minContrast);
    }
    // ---- image pyramid: level k is the image reduced by 2^k (box filter)
    std::vector<GrayImage> pyr;
    auto levelView = [&](int k) -> GrayView {
        if (k == 0) return view;
        while ((int)pyr.size() < k) {
            GrayView src = pyr.empty() ? view : pyr.back().view();
            pyr.emplace_back();
            downscale2(src, pyr.back());
        }
        return pyr[k - 1].view();
    };
    int numLevels = 1;
    while (numLevels < 7 && (std::min(width, height) >> numLevels) >= 96) ++numLevels;
    // Large photos: start at the level of at most ~2.6 megapixels (symbols in such
    // photos are usually large); finer levels follow only if nothing is found.
    int start = 0;
    while (start + 1 < numLevels && (double)width * height / (double)(1u << (2 * start)) > 2.6e6) ++start;

    std::vector<FinderPattern> seeds, seedsInv;
    int nStrong = 0, nStrongInv = 0, nFound = 0, nFoundInv = 0;
    const bool tiny = pc.effort >= 1;
    BitImage bin0;  // binary image of level 0 (kept for the tiny-symbol pass)

    // One pass at pyramid level k: normal polarity, then (optionally) inverted.
    auto levelPass = [&](int k, bool withInverted) -> bool {
        GrayView v = levelView(k);
        const double scale = (double)(1u << k);
        PassConfig pck = pc;
        pck.fallback = k != start;
        BitImage local;
        BitImage& b = k == 0 ? bin0 : local;
        binarize(v, pc.bin, b);
        const bool withSeeds = tiny && k == 0;
        runPass(v, b, pck, false, scale, PointF(0, 0), results, withSeeds ? &seeds : nullptr, &nStrong,
                nullptr, &nFound);
        if (!results.empty()) {
            QRSCAN_STAT(k == start ? "normal" : k > start ? "coarse" : "fine");
            return true;
        }
        if (withInverted && opt.tryInvert) {
            invertBits(b);  // the local threshold is symmetric, no need to binarise again
            GrayImage inv;  // built lazily, only if the inverted image has finder candidates
            runPass(v, b, pck, true, scale, PointF(0, 0), results, withSeeds ? &seedsInv : nullptr,
                    &nStrongInv, &inv, &nFoundInv);
            invertBits(b);
            if (!results.empty()) {
                QRSCAN_STAT("inverted");
                return true;
            }
        }
        return false;
    };

    // 1. start level, both polarities
    if (levelPass(start, true)) {
        // Large photos with many symbols (a sheet of labels): when the symbols read at
        // the start level are small there, others of the same size may have failed, so
        // the next finer level completes the set (symbols already read are skipped).
        if (start > 0 && (pc.maxSymbols <= 0 || (int)results.size() < pc.maxSymbols)) {
            float mMin = results[0].moduleSize;
            for (const Result& r : results) mMin = std::min(mMin, r.moduleSize);
            if (mMin < 2.5f * (float)(1u << start)) {
                QRSCAN_LOG("completing at level %d (module %.2f)\n", start - 1, mMin);
                levelPass(start - 1, false);
            }
        }
        return results;
    }
    if (pc.effort == 0) {
        // fast: one coarser level when the image is large (cheap, catches close-ups)
        if (start > 0 && start + 1 < numLevels) levelPass(start + 1, false);
        return results;
    }

    // tiny symbols: 2x bilinear upscaling of the regions around small finder candidates
    auto roiPass = [&](const GrayView& src, const std::vector<FinderPattern>& sd, int strong,
                       bool inverted) {
        for (const FinderPattern& f : sd)
            QRSCAN_LOG(" seed (%.1f,%.1f) m=%.2f n=%d\n", f.x, f.y, f.moduleSize, f.count);
        for (const Roi& r : tinyRois(sd, strong, width, height, pc.effort)) {
            QRSCAN_LOG(" roi [%d,%d]-[%d,%d] seeds=%d\n", r.x0, r.y0, r.x1, r.y1, r.seeds);
            GrayImage up;
            upscale2(src, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0, up);
            BitImage binUp;
            binarize(up.view(), pc.bin, binUp);
            QRSCAN_LOG(" roi upscaled %dx%d inverted=%d\n", up.width, up.height, (int)inverted);
            PassConfig pcr = pc;
            pcr.fallback = true;
            runPass(up.view(), binUp, pcr, inverted, 0.5, PointF(r.x0, r.y0), results, nullptr);
            if (!results.empty() && pc.maxSymbols == 1) return;
        }
    };
    auto tinyPass = [&]() -> bool {
        if (!seeds.empty()) {
            roiPass(view, seeds, nStrong, false);
            if (!results.empty()) {
                QRSCAN_STAT("tiny");
                return true;
            }
        }
        if (opt.tryInvert && !seedsInv.empty() && pc.effort >= 2) {
            GrayImage inv;
            invertInto(view, inv);
            roiPass(inv.view(), seedsInv, nStrongInv, true);
            if (!results.empty()) {
                QRSCAN_STAT("tiny-inv");
                return true;
            }
        }
        return false;
    };
    if (start == 0 && tinyPass()) return results;

    // 2. coarser levels: large modules, heavy blur and noise
    for (int k = start + 1; k < numLevels; ++k)
        if (levelPass(k, pc.effort >= 2)) return results;

    // 3. finer levels of large photos: small symbols
    for (int k = start - 1; k >= 0; --k) {
        if (levelPass(k, true)) return results;
        if (k == 0 && tinyPass()) return results;
    }

    if (pc.effort >= 2) {
        // low contrast against a bright or dark surrounding: local-mean threshold
        PassConfig pcm = pc;
        pcm.bin.meanWeight = 4;
        pcm.fallback = true;
        pcm.minFinderCount = 3;  // textures produce many weakly supported candidates here
        pcm.formats = pc.formats & QR;
        BitImage binM;
        binarize(view, pcm.bin, binM);
        runPass(view, binM, pcm, false, 1.0, PointF(0, 0), results, nullptr);
        if (!results.empty()) {
            QRSCAN_STAT("mean");
            return results;
        }
        // alternative binariser: smaller neighbourhood for tiny, dense symbols
        PassConfig pc2 = pc;
        pc2.bin.radius = 1;
        pc2.bin.minContrast = 12;
        pc2.fallback = true;
        BitImage bin2;
        binarize(view, pc2.bin, bin2);
        runPass(view, bin2, pc2, false, 1.0, PointF(0, 0), results, nullptr);
        if (!results.empty()) {
            QRSCAN_STAT("alt");
            return results;
        }
    }
    return results;
}

const char* versionString() { return kVersion; }

}  // namespace qrscan

// ------------------------------------------------------------------ C API

struct qrscan_results {
    std::vector<qrscan::Result> storage;
    std::vector<qrscan_result> items;
};

extern "C" {

void qrscan_default_options(qrscan_options* opt) {
    if (!opt) return;
    opt->formats = QRSCAN_FORMAT_ALL;
    opt->effort = QRSCAN_EFFORT_NORMAL;
    opt->try_invert = 1;
    opt->max_symbols = 0;
}

qrscan_results* qrscan_decode_gray(const uint8_t* data, int width, int height, int stride,
                                   const qrscan_options* opt) {
    qrscan_options o;
    qrscan_default_options(&o);
    if (opt) o = *opt;
    qrscan::Options cpp;
    cpp.formats = o.formats;
    cpp.effort = (qrscan::Effort)o.effort;
    cpp.tryInvert = o.try_invert != 0;
    cpp.maxSymbols = o.max_symbols;
    auto* res = new (std::nothrow) qrscan_results;
    if (!res) return nullptr;
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS)
    try {
        res->storage = qrscan::decode(data, width, height, stride, cpp);
    } catch (...) {
        res->storage.clear();
    }
#else
    res->storage = qrscan::decode(data, width, height, stride, cpp);
#endif
    res->items.resize(res->storage.size());
    for (size_t i = 0; i < res->storage.size(); ++i) {
        const qrscan::Result& r = res->storage[i];
        qrscan_result& c = res->items[i];
        c.format = r.format == qrscan::QR ? QRSCAN_FORMAT_QR : QRSCAN_FORMAT_MICROQR;
        c.version = r.version;
        c.ec_level = r.ecLevel;
        c.mask = r.mask;
        c.mirrored = r.mirrored;
        c.inverted = r.inverted;
        for (int k = 0; k < 4; ++k) {
            c.corners[k].x = r.corners[k].x;
            c.corners[k].y = r.corners[k].y;
        }
        c.text = r.text.c_str();
        c.text_len = r.text.size();
        c.bytes = r.bytes.data();
        c.bytes_len = r.bytes.size();
        c.eci = r.eci;
        c.sa_index = r.saIndex;
        c.sa_count = r.saCount;
        c.sa_parity = r.saParity;
        c.errors_corrected = r.errorsCorrected;
        c.module_size = r.moduleSize;
    }
    return res;
}

int qrscan_results_count(const qrscan_results* res) { return res ? (int)res->items.size() : 0; }

const qrscan_result* qrscan_results_get(const qrscan_results* res, int index) {
    if (!res || index < 0 || index >= (int)res->items.size()) return nullptr;
    return &res->items[index];
}

void qrscan_results_free(qrscan_results* res) { delete res; }

const char* qrscan_version_string(void) { return qrscan::versionString(); }

}  // extern "C"
