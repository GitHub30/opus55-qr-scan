// Finder pattern detection.
#include "finder.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define QRSCAN_SSE2 1
#endif

namespace qrscan {

namespace {

// index of the first x >= from with r[x] != cur (or W)
inline int nextChange(const uint8_t* r, int from, int W, uint8_t cur) {
    int x = from;
#ifdef QRSCAN_SSE2
    const __m128i c = _mm_set1_epi8((char)cur);
    for (; x + 16 <= W; x += 16) {
        __m128i v = _mm_loadu_si128((const __m128i*)(r + x));
        int m = _mm_movemask_epi8(_mm_cmpeq_epi8(v, c)) ^ 0xFFFF;
        if (m) return x + __builtin_ctz((unsigned)m);
    }
#else
    const uint64_t pat = cur ? 0x0101010101010101ull : 0;
    for (; x + 8 <= W; x += 8) {
        uint64_t w;
        std::memcpy(&w, r + x, 8);
        if (w != pat) break;
    }
#endif
    while (x < W && r[x] == cur) ++x;
    return x;
}

// 1:1:3:1:1 ratio test.  Blur combined with a threshold that is not exactly at the
// mid level shifts every edge by the same amount: dark runs shrink and light runs
// grow (or vice versa).  Sums of adjacent runs (edge-to-edge distances) are invariant
// to that bias, so they carry the test; single runs only get a loose sanity check.
inline bool finderRatio(const int s[5], double& moduleSize) {
    const int total = s[0] + s[1] + s[2] + s[3] + s[4];
    if (total < 7) return false;
    const double e1 = s[0] + s[1], e2 = s[1] + s[2], e3 = s[2] + s[3], e4 = s[3] + s[4];
    const double m = (e1 + e2 + e3 + e4) / 12.0;
    if (std::fabs(e1 - 2 * m) > 0.75 * m + 0.6 || std::fabs(e4 - 2 * m) > 0.75 * m + 0.6) return false;
    if (std::fabs(e2 - 4 * m) > 1.25 * m + 0.6 || std::fabs(e3 - 4 * m) > 1.25 * m + 0.6) return false;
    const double lo = 0.3 * m - 0.6, hi = 2.0 * m + 0.8;
    if (s[0] < lo || s[1] < lo || s[3] < lo || s[4] < lo) return false;
    if (s[0] > hi || s[1] > hi || s[3] > hi || s[4] > hi) return false;
    if (s[2] < 1.7 * m - 0.6 || s[2] > 4.5 * m + 0.8) return false;
    moduleSize = m;
    return true;
}

// Cross check through a dark pixel along (dx, dy).  On success returns the
// five run lengths and the centre offset (in steps) relative to the start pixel.
bool crossCheck(const BitImage& b, int x, int y, int dx, int dy, int maxRun, int s[5],
                double& centerOffset) {
    if (!b.inside(x, y) || !b.get(x, y)) return false;
    int cx = x, cy = y, c = 0;
    const int maxCenter = 3 * maxRun + 2;
    while (b.inside(cx, cy) && b.get(cx, cy)) {
        if (++c > maxCenter) return false;
        cx -= dx;
        cy -= dy;
    }
    int s2b = c;
    if (!b.inside(cx, cy)) return false;
    c = 0;
    while (b.inside(cx, cy) && !b.get(cx, cy)) {
        if (++c > maxRun) return false;
        cx -= dx;
        cy -= dy;
    }
    if (!b.inside(cx, cy)) return false;
    int s1 = c;
    c = 0;
    while (b.inside(cx, cy) && b.get(cx, cy)) {
        if (++c > maxRun) return false;
        cx -= dx;
        cy -= dy;
    }
    int s0 = c;
    cx = x + dx;
    cy = y + dy;
    c = 0;
    while (b.inside(cx, cy) && b.get(cx, cy)) {
        if (++c > maxCenter) return false;
        cx += dx;
        cy += dy;
    }
    int s2f = c;
    if (!b.inside(cx, cy)) return false;
    c = 0;
    while (b.inside(cx, cy) && !b.get(cx, cy)) {
        if (++c > maxRun) return false;
        cx += dx;
        cy += dy;
    }
    if (!b.inside(cx, cy)) return false;
    int s3 = c;
    c = 0;
    while (b.inside(cx, cy) && b.get(cx, cy)) {
        if (++c > maxRun) return false;
        cx += dx;
        cy += dy;
    }
    int s4 = c;
    s[0] = s0;
    s[1] = s1;
    s[2] = s2b + s2f;
    s[3] = s3;
    s[4] = s4;
    double cRun = (s2f - (s2b - 1)) * 0.5;
    double cAll = ((s2f + s3 + s4) - (s2b - 1 + s1 + s0)) * 0.5;
    centerOffset = 0.5 * (cRun + cAll);
    return true;
}

struct Detector {
    const BitImage& bin;
    std::vector<FinderPattern> found;
    std::vector<FinderPattern>* weak = nullptr;
    double weakMax = 0;
    int row = 0;  // scan line being processed

    // Spatial index of `found` (cells of kCell pixels). The merge lookups below return
    // the first matching pattern in insertion order, exactly like a linear scan, but
    // only visit the cells a match can lie in: texture such as moire on screen photos
    // yields thousands of candidates, and linear scans made detection quadratic.
    static constexpr int kCell = 16;
    int gw = 1, gh = 1;
    std::vector<std::vector<int>> grid;
    std::vector<int> cellOf;
    size_t weakLo = 0;  // weak candidates before this index can no longer be matched

    explicit Detector(const BitImage& b) : bin(b) {
        gw = b.width / kCell + 1;
        gh = b.height / kCell + 1;
        grid.resize((size_t)gw * gh);
    }

    int cellX(double x) const { return std::clamp((int)std::floor(x / kCell), 0, gw - 1); }
    int cellY(double y) const { return std::clamp((int)std::floor(y / kCell), 0, gh - 1); }

    // smallest index i with |x - found[i].x| < rx, |y - found[i].y| < ry and pred(found[i])
    template <class Pred>
    int firstMatch(double x, double y, double rx, double ry, Pred pred) const {
        const int x0 = cellX(x - rx), x1 = cellX(x + rx), y0 = cellY(y - ry), y1 = cellY(y + ry);
        int best = -1;
        for (int cy = y0; cy <= y1; ++cy)
            for (int cx = x0; cx <= x1; ++cx)
                for (int i : grid[(size_t)cy * gw + cx])
                    if ((best < 0 || i < best) && pred(found[i])) best = i;
        return best;
    }

    void place(int i) {
        const int c = cellY(found[i].y) * gw + cellX(found[i].x);
        if (i < (int)cellOf.size()) {
            if (cellOf[i] == c) return;
            auto& v = grid[cellOf[i]];
            v.erase(std::find(v.begin(), v.end(), i));
            cellOf[i] = c;
        } else {
            cellOf.push_back(c);
        }
        grid[c].push_back(i);
    }

    void addWeak(double x, double y, double m) {
        if (!weak || m >= weakMax) return;
        // A weak hit lies at most 6 weakMax + 3 above the scan line (vertical centre
        // offset) and matches within 4 m + 2 < 4 weakMax + 2: candidates further up
        // can never be matched again.
        std::vector<FinderPattern>& w = *weak;
        const double dead = row - (10 * weakMax + 6);
        while (weakLo < w.size() && w[weakLo].y < dead) ++weakLo;
        for (size_t i = weakLo; i < w.size(); ++i) {
            FinderPattern& f = w[i];
            if (std::fabs(x - f.x) < 4 * m + 2 && std::fabs(y - f.y) < 4 * m + 2) {
                ++f.count;
                return;
            }
        }
        FinderPattern f;
        f.x = x;
        f.y = y;
        f.moduleSize = m;
        f.count = 1;
        w.push_back(f);
    }

    // returns true if the candidate was absorbed by an existing pattern
    bool absorb(double x, double y, double m) {
        // a match has moduleSize < 1.8 m, hence lim < 1.8 m
        const int i = firstMatch(x, y, 2.16 * m, 3.6 * m, [&](const FinderPattern& f) {
            double lim = std::max(f.moduleSize, m);
            return std::fabs(x - f.x) < 1.2 * lim && std::fabs(y - f.y) < 2.0 * lim &&
                   m < 1.8 * f.moduleSize && f.moduleSize < 1.8 * m;
        });
        if (i < 0) return false;
        ++found[i].count;
        return true;
    }

    void add(double x, double y, double m) {
        const int i = firstMatch(x, y, 1.44 * m + 1, 1.44 * m + 1, [&](const FinderPattern& f) {
            double lim = std::max(f.moduleSize, m);
            return std::fabs(x - f.x) < 0.8 * lim + 1 && std::fabs(y - f.y) < 0.8 * lim + 1 &&
                   m < 1.8 * f.moduleSize && f.moduleSize < 1.8 * m;
        });
        if (i >= 0) {
            FinderPattern& f = found[i];
            double n = f.count;
            f.x = (f.x * n + x) / (n + 1);
            f.y = (f.y * n + y) / (n + 1);
            f.moduleSize = (f.moduleSize * n + m) / (n + 1);
            ++f.count;
            place(i);
            return;
        }
        FinderPattern f;
        f.x = x;
        f.y = y;
        f.moduleSize = m;
        f.count = 1;
        found.push_back(f);
        place((int)found.size() - 1);
    }

    void candidate(int y, int xCenterRunStart, int centerRunLen, double mh) {
        double hx = xCenterRunStart + centerRunLen * 0.5;
        double hy = y + 0.5;
        if (absorb(hx, hy, mh)) return;
        int maxRun = (int)std::ceil(mh * 3.0) + 2;
        int s[5];
        double off;
        int ix = (int)hx;
        if (!crossCheck(bin, ix, y, 0, 1, maxRun, s, off)) {
            if (mh < weakMax) addWeak(hx, hy, mh);
            return;
        }
        double mv;
        if (!finderRatio(s, mv)) {
            double tv = (s[0] + s[1] + s[2] + s[3] + s[4]) / 7.0;
            if (tv > 0.5 * mh && tv < 2 * mh) addWeak(hx, y + 0.5 + off, mh);
            return;
        }
        if (mv > 3 * mh || mh > 3 * mv) return;
        double cy = y + 0.5 + off;
        int iy = (int)cy;
        maxRun = (int)std::ceil(std::max(mh, mv) * 3.0) + 2;
        if (!crossCheck(bin, ix, iy, 1, 0, maxRun, s, off)) return;
        double mh2;
        if (!finderRatio(s, mh2)) {
            addWeak(hx, cy, 0.5 * (mh + mv));
            return;
        }
        double cx = ix + 0.5 + off;
        // diagonal check (rejects many false positives in text / texture)
        int sd[5];
        double offd;
        if (!crossCheck(bin, (int)cx, iy, 1, 1, maxRun, sd, offd)) {
            addWeak(cx, cy, 0.5 * (mh2 + mv));
            return;
        }
        double md;
        if (!finderRatio(sd, md)) {
            addWeak(cx, cy, 0.5 * (mh2 + mv));
            return;
        }
        double m = (mh2 + mv) * 0.5;
        add(cx, cy, m);
    }

    void run(int rowStep) {
        const int W = bin.width, H = bin.height;
        std::vector<int> len(W + 1), start(W + 1);
        for (int y = 0; y < H; y += rowStep) {
            row = y;
            const uint8_t* r = bin.row(y);
            int n = 0, st = 0;
            uint8_t cur = r[0];
            const uint8_t first = cur;
            while (st < W) {
                int nx = nextChange(r, st, W, cur);
                start[n] = st;
                len[n++] = nx - st;
                st = nx;
                cur ^= 1;
            }
            for (int i = first ? 0 : 1; i + 4 < n; i += 2) {
                int s[5] = {len[i], len[i + 1], len[i + 2], len[i + 3], len[i + 4]};
                double m;
                if (!finderRatio(s, m)) continue;
                candidate(y, start[i + 2], len[i + 2], m);
            }
        }
    }
};

}  // namespace

std::vector<FinderPattern> findFinderPatterns(const BitImage& bin, const FinderParams& p,
                                              std::vector<FinderPattern>* weak) {
    Detector d(bin);
    d.weak = weak;
    d.weakMax = p.weakMaxModule;
    d.run(std::max(1, p.rowStep));
    return std::move(d.found);
}

double finderEdgeDistance(const BitImage& bin, PointF c, PointF dir, double maxDist) {
    // walk in half-pixel steps; count colour changes starting from dark centre
    int transitions = 0;
    bool prev = true;
    const double step = 0.5;
    double lastDark = 0;
    for (double t = step; t <= maxDist; t += step) {
        double x = c.x + dir.x * t, y = c.y + dir.y * t;
        int ix = (int)std::floor(x), iy = (int)std::floor(y);
        if (!bin.inside(ix, iy)) return -1;
        bool dark = bin.get(ix, iy) != 0;
        if (dark) lastDark = t;
        if (dark != prev) {
            ++transitions;
            prev = dark;
            if (transitions == 3) return 0.5 * (lastDark + t);
        }
    }
    return -1;
}

}  // namespace qrscan
