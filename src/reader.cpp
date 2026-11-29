// Symbol localisation, geometry refinement and sampling.
//
// Geometry is estimated in "module space" (u, v) -> image (x, y):
//   * finder centres are refined by template correlation on the gray image
//     (sub-module accuracy even at ~1.5 px / module),
//   * alignment patterns are located progressively (nearest first) and the
//     homography is re-fitted after each one; for version >= 7 a residual
//     field interpolated between alignment patterns absorbs local distortion,
//   * symbols without alignment patterns (QR version 1, Micro QR) are refined
//     by maximising the contrast of function and data modules.
//
#include "reader.hpp"

#include <algorithm>
#include <cmath>

namespace qrscan {

namespace {

constexpr double kPi = 3.14159265358979323846;

constexpr double kMinFisher = 1.0;        // minimum to attempt decoding
constexpr double kMinFisherRefine = 0.8;   // minimum to attempt geometry refinement

struct TPoint {
    float u, v, w;
};

std::vector<TPoint> buildTemplate(int half, bool (*dark)(int ring)) {
    std::vector<TPoint> t;
    int nd = 0, nl = 0;
    for (int y = -half; y <= half; ++y)
        for (int x = -half; x <= half; ++x) {
            int r = std::max(std::abs(x), std::abs(y));
            if (dark(r))
                ++nd;
            else
                ++nl;
        }
    for (int y = -half; y <= half; ++y)
        for (int x = -half; x <= half; ++x) {
            int r = std::max(std::abs(x), std::abs(y));
            t.push_back({(float)x, (float)y, dark(r) ? -1.f / nd : 1.f / nl});
        }
    return t;
}

const std::vector<TPoint>& finderTemplate() {
    static const std::vector<TPoint> t = buildTemplate(4, [](int r) { return r == 3 || r <= 1; });
    return t;
}

// Sparse finder template (axis and diagonal samples on each ring) for coarse scans.
const std::vector<TPoint>& finderTemplateSparse() {
    static const std::vector<TPoint> t = [] {
        std::vector<TPoint> v;
        v.push_back({0, 0, -1.f / 9});
        const int dirs[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
        for (int ring = 2; ring <= 4; ++ring)
            for (auto& d : dirs)
                v.push_back({(float)(d[0] * ring), (float)(d[1] * ring), ring == 3 ? -1.f / 9 : 1.f / 16});
        return v;
    }();
    return t;
}

const std::vector<TPoint>& alignTemplate() {
    static const std::vector<TPoint> t = buildTemplate(2, [](int r) { return r != 1; });
    return t;
}

// Local affine approximation of H around (u, v): p(du, dv) = p0 + J (du, dv)
struct LocalAffine {
    PointF p0;
    double j00, j01, j10, j11;
    inline PointF at(double du, double dv) const {
        return {p0.x + j00 * du + j01 * dv, p0.y + j10 * du + j11 * dv};
    }
};

inline LocalAffine localAffine(const Homography& H, double u, double v) {
    const double* m = H.m;
    double w = m[6] * u + m[7] * v + m[8];
    double iw = 1.0 / w;
    double x = (m[0] * u + m[1] * v + m[2]) * iw, y = (m[3] * u + m[4] * v + m[5]) * iw;
    return {PointF(x, y), (m[0] - x * m[6]) * iw, (m[1] - x * m[7]) * iw, (m[3] - y * m[6]) * iw,
            (m[4] - y * m[7]) * iw};
}

inline double tplScore(const GrayView& g, const Homography& H, double u0, double v0,
                       const std::vector<TPoint>& t) {
    LocalAffine la = localAffine(H, u0, v0);
    double s = 0;
    for (const TPoint& p : t) {
        PointF q = la.at(p.u, p.v);
        s += p.w * g.sample(q.x, q.y);
    }
    return s;
}

// mean of light and dark template samples -> mid level
double tplMid(const GrayView& g, const Homography& H, double u0, double v0,
              const std::vector<TPoint>& t) {
    LocalAffine la = localAffine(H, u0, v0);
    double sl = 0, sd = 0;
    int nl = 0, nd = 0;
    for (const TPoint& p : t) {
        PointF q = la.at(p.u, p.v);
        double v = g.sample(q.x, q.y);
        if (p.w > 0) {
            sl += v;
            ++nl;
        } else {
            sd += v;
            ++nd;
        }
    }
    return 0.5 * (sl / std::max(1, nl) + sd / std::max(1, nd));
}

void tplSearch(const GrayView& g, const Homography& H, double u0, double v0,
               const std::vector<TPoint>& t, double radius, double step, double& bu, double& bv,
               double& best) {
    int n = std::max(1, (int)std::lround(radius / step));
    int w = 2 * n + 1;
    LocalAffine la = localAffine(H, u0, v0);
    const size_t nt = t.size();
    float ox[128], oy[128], wt[128];
    for (size_t k = 0; k < nt && k < 128; ++k) {
        ox[k] = (float)(la.j00 * t[k].u + la.j01 * t[k].v);
        oy[k] = (float)(la.j10 * t[k].u + la.j11 * t[k].v);
        wt[k] = t[k].w;
    }
    std::vector<double> sc((size_t)w * w);
    best = -1e30;
    int bi = n, bj = n;
    for (int j = 0; j < w; ++j)
        for (int i = 0; i < w; ++i) {
            PointF base = la.at((i - n) * step, (j - n) * step);
            double s = 0;
            for (size_t k = 0; k < nt; ++k) s += wt[k] * g.sample(base.x + ox[k], base.y + oy[k]);
            sc[(size_t)j * w + i] = s;
            if (s > best) {
                best = s;
                bi = i;
                bj = j;
            }
        }
    // Module-centre templates produce a plateau (up to one module wide) on sharp
    // images, so the arg-max alone is biased.  Use the weighted centroid of the
    // connected near-maximum region instead.
    double mean = 0;
    for (double s : sc) mean += s;
    mean /= sc.size();
    double thr = best - 0.08 * std::max(best - mean, 1e-6);
    std::vector<uint8_t> seen(sc.size(), 0);
    std::vector<int> stack{bj * w + bi};
    seen[(size_t)bj * w + bi] = 1;
    double sw = 0, su = 0, sv = 0;
    while (!stack.empty()) {
        int k = stack.back();
        stack.pop_back();
        int i = k % w, j = k / w;
        double wgt = sc[k] - thr + 1e-9;
        sw += wgt;
        su += wgt * i;
        sv += wgt * j;
        const int nb[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
        for (auto& o : nb) {
            int x = i + o[0], y = j + o[1];
            if (x < 0 || y < 0 || x >= w || y >= w) continue;
            int kk = y * w + x;
            if (seen[kk] || sc[kk] < thr) continue;
            seen[kk] = 1;
            stack.push_back(kk);
        }
    }
    double ci = su / sw, cj = sv / sw;
    if (std::fabs(ci - bi) < 0.5 && std::fabs(cj - bj) < 0.5) {
        // isolated peak: parabolic refinement
        if (bi > 0 && bi < w - 1) {
            double l = sc[(size_t)bj * w + bi - 1], c = sc[(size_t)bj * w + bi],
                   r = sc[(size_t)bj * w + bi + 1];
            double den = l - 2 * c + r;
            ci = bi + (den < 0 ? std::clamp(0.5 * (l - r) / den, -0.5, 0.5) : 0);
        }
        if (bj > 0 && bj < w - 1) {
            double l = sc[(size_t)(bj - 1) * w + bi], c = sc[(size_t)bj * w + bi],
                   r = sc[(size_t)(bj + 1) * w + bi];
            double den = l - 2 * c + r;
            cj = bj + (den < 0 ? std::clamp(0.5 * (l - r) / den, -0.5, 0.5) : 0);
        }
    }
    bu = u0 + (ci - n) * step;
    bv = v0 + (cj - n) * step;
}

// coarse-to-fine template localisation around (u0, v0)
double tplLocate(const GrayView& g, const Homography& H, double u0, double v0,
                 const std::vector<TPoint>& t, double radius, double& u, double& v) {
    double coarse = radius > 2.5 ? 0.5 : 0.25;
    double sc;
    tplSearch(g, H, u0, v0, t, radius, coarse, u, v, sc);
    tplSearch(g, H, u, v, t, coarse, coarse / 2, u, v, sc);
    return tplScore(g, H, u, v, t);
}

// Residual displacement field interpolated on the alignment-pattern grid.
struct ResidualField {
    std::vector<double> nodes;  // module-space coordinates of grid nodes (same for u and v)
    std::vector<PointF> r;      // residual at node (i, j) -> r[j * n + i]
    bool empty() const { return nodes.empty(); }
    PointF at(double u, double v) const {
        int n = (int)nodes.size();
        auto locate = [&](double x, int& i, double& f) {
            if (x <= nodes[0]) {
                i = 0;
                f = 0;
                return;
            }
            if (x >= nodes[n - 1]) {
                i = n - 2;
                f = 1;
                return;
            }
            i = 0;
            while (i < n - 2 && x > nodes[i + 1]) ++i;
            f = (x - nodes[i]) / (nodes[i + 1] - nodes[i]);
        };
        int i, j;
        double fu, fv;
        locate(u, i, fu);
        locate(v, j, fv);
        PointF a = r[(size_t)j * n + i], b = r[(size_t)j * n + i + 1];
        PointF c = r[(size_t)(j + 1) * n + i], d = r[(size_t)(j + 1) * n + i + 1];
        PointF top = a * (1 - fu) + b * fu, bot = c * (1 - fu) + d * fu;
        return top * (1 - fv) + bot * fv;
    }
};

void sampleGrid(const GrayView& g, const Homography& H, int d, double ms,
                const ResidualField* rf, ModuleGrid& out) {
    out.reset(d);
    const bool multi = ms >= 3.5;
    const double o = 0.2;
    for (int y = -1; y <= d; ++y)
        for (int x = -1; x <= d; ++x) {
            double u = x + 0.5, v = y + 0.5;
            PointF off = (rf && !rf->empty()) ? rf->at(u, v) : PointF(0, 0);
            PointF p = H.map(u, v) + off;
            float val = g.sample(p.x, p.y);
            if (multi) {
                PointF a = H.map(u - o, v - o) + off, b = H.map(u + o, v - o) + off;
                PointF c = H.map(u - o, v + o) + off, e = H.map(u + o, v + o) + off;
                val = 0.4f * val + 0.15f * (g.sample(a.x, a.y) + g.sample(b.x, b.y) +
                                            g.sample(c.x, c.y) + g.sample(e.x, e.y));
            }
            out.at(x, y) = val;
        }
}

// Contrast objective used for geometry refinement.
double geometryScore(const GrayView& g, const Homography& H, SymbolType type, int version, int d,
                     std::vector<float>& buf) {
    const std::vector<int8_t>& ref = referenceColors(type, version);
    buf.resize((size_t)d * d);
    double sd = 0, sl = 0;
    int nd = 0, nl = 0;
    for (int y = 0; y < d; ++y)
        for (int x = 0; x < d; ++x) {
            PointF p = H.map(x + 0.5, y + 0.5);
            float v = g.sample(p.x, p.y);
            buf[(size_t)y * d + x] = v;
            int c = ref[(size_t)y * d + x];
            if (c > 0) {
                sd += v;
                ++nd;
            } else if (c < 0) {
                sl += v;
                ++nl;
            }
        }
    if (!nd || !nl) return -1e9;
    double md = sd / nd, ml = sl / nl;
    if (ml <= md) return -1e9;
    double t = 0.5 * (md + ml);
    double fn = 0, da = 0;
    int nda = 0;
    for (size_t i = 0; i < buf.size(); ++i) {
        int c = ref[i];
        double v = buf[i];
        if (c)
            fn += c * (t - v);
        else {
            da += std::fabs(v - t);
            ++nda;
        }
    }
    fn /= (nd + nl);
    if (nda) da /= nda;
    return fn + da;
}

// Coordinate descent on the four symbol corners maximising geometryScore.
Homography refineCorners(const GrayView& g, const Homography& H0, SymbolType type, int version,
                         int d, double ms, int effort) {
    PointF src[4] = {{0, 0}, {(double)d, 0}, {(double)d, (double)d}, {0, (double)d}};
    PointF q[4];
    for (int i = 0; i < 4; ++i) q[i] = H0.map(src[i]);
    std::vector<float> buf;
    Homography H = H0;
    double best = geometryScore(g, H, type, version, d, buf);
    const double steps[] = {0.6, 0.3, 0.15, 0.075};
    const int nSteps = effort >= 2 ? 4 : 3;
    for (int si = 0; si < nSteps; ++si) {
        double st = steps[si] * ms;
        for (int round = 0; round < 3; ++round) {
            bool improved = false;
            for (int c = 0; c < 8; ++c) {
                for (int sign = -1; sign <= 1; sign += 2) {
                    PointF t[4] = {q[0], q[1], q[2], q[3]};
                    if (c & 1)
                        t[c >> 1].y += sign * st;
                    else
                        t[c >> 1].x += sign * st;
                    Homography Ht;
                    if (!Homography::fromQuad(src, t, Ht)) continue;
                    double s = geometryScore(g, Ht, type, version, d, buf);
                    if (s > best) {
                        best = s;
                        for (int k = 0; k < 4; ++k) q[k] = t[k];
                        H = Ht;
                        improved = true;
                        break;
                    }
                }
            }
            if (!improved) break;
        }
    }
    return H;
}

// Count dark runs on the segment p0->p1 that starts and ends inside finder patterns.
int countTimingRuns(const GrayView& g, PointF p0, PointF p1, double modules) {
    int n = std::max(32, (int)(modules * 4));
    std::vector<float> prof(n);
    for (int i = 0; i < n; ++i) {
        double t = (double)i / (n - 1);
        PointF p = p0 + (p1 - p0) * t;
        if (!g.inside(p.x, p.y)) return 0;
        prof[i] = g.sample(p.x, p.y);
    }
    double t0 = 4.5 / modules, t1 = 1 - 4.5 / modules;
    double sum = 0, sad = 0;
    int cnt = 0;
    for (int i = 0; i < n; ++i) {
        double t = (double)i / (n - 1);
        if (t < t0 || t > t1) continue;
        sum += prof[i];
        ++cnt;
    }
    if (cnt < 4) return 0;
    double thr = sum / cnt;
    for (int i = 0; i < n; ++i) {
        double t = (double)i / (n - 1);
        if (t < t0 || t > t1) continue;
        sad += std::fabs(prof[i] - thr);
    }
    double h = 0.2 * sad / cnt;
    bool dark = true;
    int runs = 1;
    for (int i = 0; i < n; ++i) {
        if (dark && prof[i] > thr + h)
            dark = false;
        else if (!dark && prof[i] < thr - h) {
            dark = true;
            ++runs;
        }
    }
    return dark ? runs : 0;
}

int timingDimension(const GrayView& g, PointF A, PointF B, PointF C, double dEst) {
    double k = 3.0 / (dEst - 7.0);
    PointF offRow = (C - A) * k, offCol = (B - A) * k;
    int r1 = countTimingRuns(g, A + offRow, B + offRow, dEst - 7);
    int r2 = countTimingRuns(g, A + offCol, C + offCol, dEst - 7);
    auto valid = [&](int d) {
        return d >= 21 && d <= 177 && (d - 17) % 4 == 0 &&
               std::fabs(d - dEst) <= std::max(4.5, 0.12 * dEst);
    };
    int d1 = r1 > 0 ? 2 * r1 + 11 : 0, d2 = r2 > 0 ? 2 * r2 + 11 : 0;
    bool v1 = valid(d1), v2 = valid(d2);
    if (v1 && v2) return std::fabs(d1 - dEst) <= std::fabs(d2 - dEst) ? d1 : d2;
    if (v1) return d1;
    if (v2) return d2;
    return 0;
}

// Outline of a finder pattern: rays from the centre locate the outer edge of the
// dark ring (third crossing, sub-pixel), the edge points are split into four sides
// (orientation from the 4th harmonic of the radius) and a line is fitted to each.
// Corners are returned in order of increasing angle.
bool finderQuad(const GrayView& g, PointF c, double m, PointF quad[4]) {
    const int N = 40;
    const double maxR = 6.0 * m, step = std::max(0.25, m / 6);
    const int n = (int)(maxR / step) + 1;
    const int nIn = std::min(n, (int)(4.6 * m / step) + 1);
    struct EP {
        double ang, r;
        PointF p;
    };
    EP pts[N];
    int np = 0;
    std::vector<float> prof(n);
    for (int k = 0; k < N; ++k) {
        double ang = 2 * kPi * k / N;
        PointF dir(std::cos(ang), std::sin(ang));
        PointF end = c + dir * maxR;
        if (!g.inside(end.x, end.y)) continue;
        for (int i = 0; i < n; ++i) {
            PointF p = c + dir * (i * step);
            prof[i] = g.sample(p.x, p.y);
        }
        float mn = 255, mx = 0;
        for (int i = 0; i < nIn; ++i) {
            mn = std::min(mn, prof[i]);
            mx = std::max(mx, prof[i]);
        }
        if (mx - mn < 12) continue;
        float mid = 0.5f * (mn + mx), hy = 0.1f * (mx - mn);
        if (prof[0] > mid) continue;
        int state = 0, trans = -1;
        for (int i = 1; i < n; ++i) {
            if (state == 0 && prof[i] > mid + hy)
                state = 1;
            else if (state == 1 && prof[i] < mid - hy)
                state = 2;
            else if (state == 2 && prof[i] > mid) {  // outer edge: the separator may be blurred
                trans = i;
                break;
            }
        }
        if (trans < 0) continue;
        int i = trans;
        while (i > 1 && prof[i - 1] > mid) --i;
        double den = prof[i] - prof[i - 1];
        double r = (i - 1) * step + (den > 0 ? step * (mid - prof[i - 1]) / den : 0.5 * step);
        pts[np++] = {ang, r, c + dir * r};
    }
    if (np < N / 2) {
        QRSCAN_LOG("   quad: only %d/%d rays\n", np, N);
        return false;
    }
    double sx = 0, sy = 0;
    for (int k = 0; k < np; ++k) {
        sx += pts[k].r * std::cos(4 * pts[k].ang);
        sy += pts[k].r * std::sin(4 * pts[k].ang);
    }
    const double theta0 = std::atan2(sy, sx) / 4;
    // assign edge points to the four sides
    std::vector<PointF> sidePts[4];
    for (int k = 0; k < np; ++k) {
        double rel = std::fmod(pts[k].ang - theta0 + 4 * kPi, 2 * kPi);
        int side = std::min(3, (int)(rel / (kPi / 2)));
        double within = rel - side * kPi / 2;
        if (within < 0.19 || within > kPi / 2 - 0.19) continue;
        sidePts[side].push_back(pts[k].p);
    }
    PointF lc[4], ld[4];  // line centroid and direction
    auto fitLine = [](const std::vector<PointF>& v, PointF& c, PointF& d) {
        double mx = 0, my = 0;
        for (const PointF& p : v) {
            mx += p.x;
            my += p.y;
        }
        mx /= v.size();
        my /= v.size();
        double a = 0, b = 0, cc = 0;
        for (const PointF& p : v) {
            a += (p.x - mx) * (p.x - mx);
            b += (p.x - mx) * (p.y - my);
            cc += (p.y - my) * (p.y - my);
        }
        double ang = 0.5 * std::atan2(2 * b, a - cc);  // principal direction
        c = PointF(mx, my);
        d = PointF(std::cos(ang), std::sin(ang));
    };
    for (int s2 = 0; s2 < 4; ++s2) {
        std::vector<PointF>& v = sidePts[s2];
        if (v.size() < 3) {
            QRSCAN_LOG("   quad: side %d has %zu points\n", s2, v.size());
            return false;
        }
        fitLine(v, lc[s2], ld[s2]);
        // drop the worst outlier while it deviates clearly (blurred separators, adjacent data)
        while (v.size() > 3) {
            size_t worst = 0;
            double wd = 0;
            for (size_t i = 0; i < v.size(); ++i) {
                double r = std::fabs(cross(ld[s2], v[i] - lc[s2]));
                if (r > wd) {
                    wd = r;
                    worst = i;
                }
            }
            if (wd < std::max(0.7, 0.3 * m)) break;
            v.erase(v.begin() + worst);
            fitLine(v, lc[s2], ld[s2]);
        }
    }
    for (int k = 0; k < 4; ++k) {
        // corner k lies between side k-1 and side k
        const PointF &p1 = lc[(k + 3) % 4], &d1 = ld[(k + 3) % 4], &p2 = lc[k], &d2 = ld[k];
        double den = cross(d1, d2);
        if (std::fabs(den) < 0.3) {
            QRSCAN_LOG("   quad: parallel sides\n");
            return false;  // nearly parallel sides
        }
        double t = cross(p2 - p1, d2) / den;
        quad[k] = p1 + d1 * t;
    }
    // validation: side lengths and centre
    PointF qc = (quad[0] + quad[1] + quad[2] + quad[3]) * 0.25;
    if (dist(qc, c) > 1.5 * m) {
        QRSCAN_LOG("   quad: centre off by %.2f\n", dist(qc, c));
        return false;
    }
    for (int k = 0; k < 4; ++k) {
        double l = dist(quad[k], quad[(k + 1) % 4]);
        if (l < 3.5 * m || l > 14 * m) {
            QRSCAN_LOG("   quad: side length %.1f (m %.2f)\n", l, m);
            return false;
        }
        if (cross(quad[(k + 1) % 4] - quad[k], quad[(k + 2) % 4] - quad[(k + 1) % 4]) <= 0) {
            QRSCAN_LOG("   quad: not convex\n");
            return false;
        }
    }
    return true;
}

// Fisher separation of the finder / separator / timing modules under H (cheap gate
// before alignment-pattern search; alignment patterns are excluded because H may
// still be affine).
double quickFisher(const GrayView& g, const Homography& H, int version, bool findersOnly = false) {
    const int d = qrDimension(version);
    double sd = 0, sd2 = 0, sl = 0, sl2 = 0;
    int nd = 0, nl = 0;
    for (const RefModule& r : referenceList(SymbolType::QR, version)) {
        const int x = r.x, y = r.y;
        bool finder = (x < 8 && y < 8) || (x >= d - 8 && y < 8) || (x < 8 && y >= d - 8);
        bool core = finder || (!findersOnly && (x == 6 || y == 6));
        if (!core) continue;
        PointF p = H.map(x + 0.5, y + 0.5);
        double v = g.sample(p.x, p.y);
        if (r.color > 0) {
            sd += v;
            sd2 += v * v;
            ++nd;
        } else {
            sl += v;
            sl2 += v * v;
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

// Version information read directly from the image (QR v >= 7).
int readVersionInfo(const GrayView& g, const Homography& H, int d, double mid) {
    float v1[18], v2[18];
    for (int b = 0; b < 18; ++b) {
        PointF p = H.map(d - 11 + b % 3 + 0.5, b / 3 + 0.5);
        PointF q = H.map(b / 3 + 0.5, d - 11 + b % 3 + 0.5);
        v1[17 - b] = (float)(mid - g.sample(p.x, p.y));
        v2[17 - b] = (float)(mid - g.sample(q.x, q.y));
    }
    int best = 0, bestH = 99;
    for (int ver = 7; ver <= 40; ++ver) {
        uint32_t cw = qrVersionCodeword(ver);
        int h1 = 0, h2 = 0;
        for (int i = 0; i < 18; ++i) {
            bool bit = (cw >> (17 - i)) & 1;
            h1 += bit != (v1[i] > 0);
            h2 += bit != (v2[i] > 0);
        }
        int h = std::min(h1, h2);
        if (h < bestH) {
            bestH = h;
            best = ver;
        }
    }
    return bestH <= 2 ? best : 0;
}

}  // namespace

bool SymbolReader::decodeSampled(const Homography& Hin, SymbolType type, int version,
                                 double moduleSize, SymbolResult& out, int& versionHint,
                                 bool refine) {
    const int d = type == SymbolType::QR ? qrDimension(version) : mqrDimension(version);
    ModuleGrid grid;
    Homography H = Hin;
    const int nVariants = kNumThrVariants;
    for (int pass = 0; pass < (refine ? 2 : 1); ++pass) {
        if (pass == 1) {
            Homography Hr = refineCorners(gray_, H, type, version, d, moduleSize, cfg_.effort);
            H = Hr;
        }
        sampleGrid(gray_, H, d, moduleSize, nullptr, grid);
        const double fisher = functionPatternScore(grid, type, version, false);
        QRSCAN_LOG("    sampled %s v%d pass%d fisher=%.2f\n", type == SymbolType::QR ? "QR" : "MQR", version,
                   pass, fisher);
        // Function patterns of real symbols separate clearly (Fisher ratio >> 1), random
        // finder triples / textures do not: reject early, before any expensive work.
        if (fisher < kMinFisher) {
            if (pass == 0 && refine && fisher >= kMinFisherRefine) continue;
            return false;
        }
        for (int var = 0; var < nVariants; ++var) {
            GridResult r;
            GridStatus st = type == SymbolType::QR ? decodeQrGrid(grid, version, var, r)
                                                   : decodeMqrGrid(grid, version, var, r);
            QRSCAN_LOG("    %s v%d pass%d var%d -> status %d\n", type == SymbolType::QR ? "QR" : "MQR",
                       version, pass, var, (int)st);
            if (st == GridStatus::Ok) {
                out.grid = std::move(r);
                PointF c[4] = {H.map(0, 0), H.map(d, 0), H.map(d, d), H.map(0, d)};
                if (out.grid.mirrored) std::swap(c[1], c[3]);
                for (int i = 0; i < 4; ++i) out.corners[i] = c[i];
                out.moduleSize = moduleSize;
                return true;
            }
            if (st == GridStatus::WrongVersion) {
                versionHint = r.versionFromInfo;
                return false;
            }
            if (st == GridStatus::NoContrast) break;
        }
    }
    return false;
}

bool SymbolReader::readQrWithDimension(const TripleGeometry& tg, int d, double ms,
                                       SymbolResult& out, int& versionHint) {
    const int version = (d - 17) / 4;
    PointF src[3] = {{3.5, 3.5}, {d - 3.5, 3.5}, {3.5, d - 3.5}};
    PointF dst[3] = {tg.A, tg.B, tg.C};
    Homography H;
    const auto& ft = finderTemplate();
    PointF refined[3];
    double contrast = 0;
    bool haveH = false;
    if (tg.quads) {
        // projective fit to the twelve outer finder corners
        const PointF origin[3] = {{0, 0}, {(double)d - 7, 0}, {0, (double)d - 7}};
        const PointF off[4] = {{0, 0}, {7, 0}, {7, 7}, {0, 7}};
        PointF S12[12], D12[12];
        for (int f = 0; f < 3; ++f)
            for (int k = 0; k < 4; ++k) {
                S12[f * 4 + k] = origin[f] + off[k];
                D12[f * 4 + k] = tg.corner[f][k];
            }
        Homography Hq;
        if (Homography::fit(S12, D12, nullptr, 12, Hq)) {
            for (int i = 0; i < 3; ++i) {
                refined[i] = Hq.map(src[i]);
                contrast += tplScore(gray_, Hq, src[i].x, src[i].y, ft);
            }
            contrast /= 3;
            double qf = quickFisher(gray_, Hq, version);
            QRSCAN_LOG("    v%d quad fit: quick fisher %.2f contrast %.1f\n", version, qf, contrast);
            if (qf >= kMinFisherRefine && contrast >= 6) {
                H = Hq;
                haveH = true;
            }
        }
    }
    if (!haveH) {
        // finder centres were refined once per triple in readQr()
        if (!Homography::affine(src, dst, H)) return false;
        contrast = 0;
        for (int i = 0; i < 3; ++i) {
            refined[i] = dst[i];
            contrast += tplScore(gray_, H, src[i].x, src[i].y, ft);
        }
        contrast /= 3;
        if (contrast < 6) return false;
        double qf = quickFisher(gray_, H, version);
        QRSCAN_LOG("    v%d quick fisher %.2f contrast %.1f\n", version, qf, contrast);
        if (qf < kMinFisherRefine) return false;
    }
    double mid = tplMid(gray_, H, 3.5, 3.5, ft);

    if (version >= 7) {
        int vi = readVersionInfo(gray_, H, d, mid);
        if (vi && vi != version) {
            versionHint = vi;
            return false;
        }
    }

    std::vector<PointF> S(src, src + 3), D(refined, refined + 3);
    ResidualField rf;
    if (version >= 2) {
        const auto& at = alignTemplate();
        std::vector<int> ap = qrAlignmentPositions(version);
        const double minScore = 0.3 * contrast;
        if (version < 7) {
            double u0 = d - 6.5, v0 = d - 6.5, u, v;
            double rad = tg.quads && haveH ? 1.25 : std::max(3.0, 0.1 * d);
            double sc = tplLocate(gray_, H, u0, v0, at, rad, u, v);
            if (sc > minScore) {
                S.push_back({u0, v0});
                D.push_back(H.map(u, v));
                Homography H4;
                if (Homography::fit(S.data(), D.data(), nullptr, (int)S.size(), H4)) H = H4;
            }
        } else {
            int n = (int)ap.size(), last = ap.back();
            std::vector<std::pair<int, int>> order;
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i) {
                    int cx = ap[i], cy = ap[j];
                    if ((cx == 6 && cy == 6) || (cx == 6 && cy == last) || (cx == last && cy == 6))
                        continue;
                    order.push_back({i, j});
                }
            std::sort(order.begin(), order.end(), [&](auto a, auto b) {
                int ka = std::max(a.first, a.second) * 100 + a.first + a.second;
                int kb = std::max(b.first, b.second) * 100 + b.first + b.second;
                return ka < kb;
            });
            std::vector<PointF> found((size_t)n * n);
            std::vector<uint8_t> have((size_t)n * n, 0);
            int sinceFit = 0;
            int nFound = 0;
            for (auto [i, j] : order) {
                double u0 = ap[i] + 0.5, v0 = ap[j] + 0.5, u, v;
                // once a few alignment patterns anchor the homography, predictions are
                // accurate: search a small neighbourhood first
                double sc = -1;
                if (nFound >= 3) sc = tplLocate(gray_, H, u0, v0, at, 0.75, u, v);
                if (sc <= minScore || std::hypot(u - u0, v - v0) > 0.7)
                    sc = tplLocate(gray_, H, u0, v0, at, 1.5, u, v);
                if (sc <= minScore) continue;
                ++nFound;
                PointF p = H.map(u, v);
                S.push_back({u0, v0});
                D.push_back(p);
                found[(size_t)j * n + i] = p;
                have[(size_t)j * n + i] = 1;
                if (S.size() >= 4 && ++sinceFit >= 2) {
                    Homography Hn;
                    if (Homography::fit(S.data(), D.data(), nullptr, (int)S.size(), Hn)) H = Hn;
                    sinceFit = 0;
                }
            }
            if (S.size() >= 4) {
                Homography Hn;
                if (Homography::fit(S.data(), D.data(), nullptr, (int)S.size(), Hn)) H = Hn;
            }
            // residual field on the alignment grid
            if (S.size() >= 6) {
                rf.nodes.resize(n);
                for (int i = 0; i < n; ++i) rf.nodes[i] = ap[i] + 0.5;
                rf.r.assign((size_t)n * n, PointF(0, 0));
                std::vector<uint8_t> ok((size_t)n * n, 0);
                for (int j = 0; j < n; ++j)
                    for (int i = 0; i < n; ++i)
                        if (have[(size_t)j * n + i]) {
                            rf.r[(size_t)j * n + i] =
                                found[(size_t)j * n + i] - H.map(ap[i] + 0.5, ap[j] + 0.5);
                            ok[(size_t)j * n + i] = 1;
                        }
                // finder corners of the grid use finder residuals
                PointF fr[3] = {refined[0] - H.map(src[0]), refined[1] - H.map(src[1]),
                                refined[2] - H.map(src[2])};
                rf.r[0] = fr[0];
                ok[0] = 1;
                rf.r[n - 1] = fr[1];
                ok[n - 1] = 1;
                rf.r[(size_t)(n - 1) * n] = fr[2];
                ok[(size_t)(n - 1) * n] = 1;
                // fill missing nodes from neighbours
                for (int it = 0; it < n; ++it) {
                    bool any = false;
                    for (int j = 0; j < n; ++j)
                        for (int i = 0; i < n; ++i) {
                            if (ok[(size_t)j * n + i]) continue;
                            PointF s(0, 0);
                            int c = 0;
                            const int nb[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
                            for (auto& o : nb) {
                                int x = i + o[0], y = j + o[1];
                                if (x < 0 || y < 0 || x >= n || y >= n || ok[(size_t)y * n + x] != 1)
                                    continue;
                                s = s + rf.r[(size_t)y * n + x];
                                ++c;
                            }
                            if (c) {
                                rf.r[(size_t)j * n + i] = s * (1.0 / c);
                                ok[(size_t)j * n + i] = 2;
                                any = true;
                            }
                        }
                    for (auto& o : ok)
                        if (o == 2) o = 1;
                    if (!any) break;
                }
                // clamp unreasonable residuals
                for (auto& r : rf.r)
                    if (norm(r) > 2.0 * ms) r = PointF(0, 0);
            }
        }
    }

    // sample with residual field first (if any), then plain homography with refinement
    if (!rf.empty()) {
        ModuleGrid grid;
        sampleGrid(gray_, H, d, ms, &rf, grid);
        const int nVariants = kNumThrVariants;
        for (int var = 0; var < nVariants; ++var) {
            GridResult r;
            GridStatus st = decodeQrGrid(grid, version, var, r);
            if (st == GridStatus::Ok) {
                out.grid = std::move(r);
                PointF c[4] = {H.map(0, 0) + rf.at(0, 0), H.map(d, 0) + rf.at(d, 0),
                               H.map(d, d) + rf.at(d, d), H.map(0, d) + rf.at(0, d)};
                if (out.grid.mirrored) std::swap(c[1], c[3]);
                for (int i = 0; i < 4; ++i) out.corners[i] = c[i];
                out.moduleSize = ms;
                return true;
            }
            if (st == GridStatus::WrongVersion) {
                versionHint = r.versionFromInfo;
                return false;
            }
        }
    }
    bool refine = cfg_.effort >= 1 && (d <= 45 || cfg_.effort >= 2);
    return decodeSampled(H, SymbolType::QR, version, ms, out, versionHint, refine);
}

bool SymbolReader::readQrTwoFinders(const FinderPattern& p, const FinderPattern& q,
                                    SymbolResult& out, const PointF* quadP, const PointF* quadQ) {
    const PointF P(p.x, p.y), Q(q.x, q.y);
    const PointF dv = Q - P;
    const double L = norm(dv);
    if (L <= 0) return false;
    const PointF nrm(-dv.y, dv.x);  // |nrm| = L
    const PointF M = (P + Q) * 0.5;
    // candidate positions of the missing finder
    const PointF cand[6] = {P + nrm, P - nrm, Q + nrm, Q - nrm, M + nrm * 0.5, M - nrm * 0.5};
    const double m = 0.5 * (p.moduleSize + q.moduleSize);
    for (const PointF& X : cand) {
        if (X.x < 2 * m || X.y < 2 * m || X.x > gray_.width - 2 * m || X.y > gray_.height - 2 * m)
            continue;
        // label the three points: A = right-angle corner (opposite the longest side)
        PointF pts[3] = {P, Q, X};
        const FinderPattern* fp[3] = {&p, &q, nullptr};
        const PointF* qp[3] = {quadP, quadQ, nullptr};
        double d01 = dist(pts[0], pts[1]), d02 = dist(pts[0], pts[2]), d12 = dist(pts[1], pts[2]);
        int ia = (d12 >= d01 && d12 >= d02) ? 0 : (d02 >= d01 && d02 >= d12) ? 1 : 2;
        int ib = (ia + 1) % 3, ic = (ia + 2) % 3;
        if (cross(pts[ib] - pts[ia], pts[ic] - pts[ia]) < 0) std::swap(ib, ic);
        FinderPattern virt;
        virt.x = X.x;
        virt.y = X.y;
        virt.moduleSize = m;
        virt.count = 0;
        // the virtual finder's outline: a real outline translated to X
        PointF vq[4];
        const PointF* src = quadP ? quadP : quadQ;
        const PointF* srcCtr = quadP ? &P : &Q;
        if (src)
            for (int k = 0; k < 4; ++k) vq[k] = src[k] + (X - *srcCtr);
        const FinderPattern* f3[3] = {fp[0], fp[1], &virt};
        const PointF* q3[3] = {qp[0], qp[1], src ? vq : nullptr};
        bool allQuads = q3[0] && q3[1] && q3[2];
        QRSCAN_LOG(" two-finder hypothesis third at (%.1f, %.1f)\n", X.x, X.y);
        if (readQr(*f3[ia], *f3[ib], *f3[ic], out, allQuads ? q3[ia] : nullptr,
                   allQuads ? q3[ib] : nullptr, allQuads ? q3[ic] : nullptr))
            return true;
    }
    return false;
}

bool SymbolReader::finderOutline(const FinderPattern& f, PointF quad[4]) const {
    return finderQuad(gray_, PointF(f.x, f.y), f.moduleSize, quad);
}

bool SymbolReader::readQr(const FinderPattern& fa, const FinderPattern& fb,
                          const FinderPattern& fc, SymbolResult& out, const PointF* quadA,
                          const PointF* quadB, const PointF* quadC) {
    PointF A(fa.x, fa.y), B(fb.x, fb.y), C(fc.x, fc.y);
    TripleGeometry tg;
    tg.A = A;
    tg.B = B;
    tg.C = C;
    {
        PointF qa[4], qb[4], qc[4];
        const PointF u = B - A, v = C - A;
        const double det = cross(u, v);
        auto assign = [&](const PointF q[4], PointF outq[4]) {
            PointF ctr = (q[0] + q[1] + q[2] + q[3]) * 0.25;
            bool used[4] = {false, false, false, false};
            for (int k = 0; k < 4; ++k) {
                PointF dl = q[k] - ctr;
                double a = cross(dl, v) / det, b = cross(u, dl) / det;
                int idx = a < 0 ? (b < 0 ? 0 : 3) : (b < 0 ? 1 : 2);
                if (used[idx]) return false;
                used[idx] = true;
                outq[idx] = q[k];
            }
            return true;
        };
        auto get = [&](const PointF* cached, const FinderPattern& f, PointF q[4]) {
            if (cached) {
                for (int k = 0; k < 4; ++k) q[k] = cached[k];
                return true;
            }
            return finderQuad(gray_, PointF(f.x, f.y), f.moduleSize, q);
        };
        bool usable = quadA || quadB || quadC ? (quadA && quadB && quadC) : true;
        if (std::fabs(det) > 1e-9 && usable && get(quadA, fa, qa) && get(quadB, fb, qb) &&
            get(quadC, fc, qc)) {
            tg.quads = assign(qa, tg.corner[0]) && assign(qb, tg.corner[1]) && assign(qc, tg.corner[2]);
            QRSCAN_LOG("  outlines found, assignment %s\n", tg.quads ? "ok" : "failed");
        } else {
            QRSCAN_LOG("  outlines missing (cached %d %d %d) A(%.2f,%.2f,%.3f)=%d B(%.2f,%.2f,%.3f)=%d C(%.2f,%.2f,%.3f)=%d\n",
                       quadA != nullptr, quadB != nullptr, quadC != nullptr, fa.x, fa.y, fa.moduleSize,
                       (int)finderQuad(gray_, PointF(fa.x, fa.y), fa.moduleSize, qa), fb.x, fb.y, fb.moduleSize,
                       (int)finderQuad(gray_, PointF(fb.x, fb.y), fb.moduleSize, qb), fc.x, fc.y, fc.moduleSize,
                       (int)finderQuad(gray_, PointF(fc.x, fc.y), fc.moduleSize, qc));
        }
    }
    PointF uAB = normalized(B - A), uAC = normalized(C - A);
    double mAB, mAC;
    if (tg.quads) {
        // module size from the finder outlines (sides parallel to AB resp. AC)
        mAB = (dist(tg.corner[0][0], tg.corner[0][1]) + dist(tg.corner[0][3], tg.corner[0][2]) +
               dist(tg.corner[1][0], tg.corner[1][1]) + dist(tg.corner[1][3], tg.corner[1][2])) / 28;
        mAC = (dist(tg.corner[0][0], tg.corner[0][3]) + dist(tg.corner[0][1], tg.corner[0][2]) +
               dist(tg.corner[2][0], tg.corner[2][3]) + dist(tg.corner[2][1], tg.corner[2][2])) / 28;
        // finder centres from the outlines
        PointF ca = (tg.corner[0][0] + tg.corner[0][1] + tg.corner[0][2] + tg.corner[0][3]) * 0.25;
        PointF cb = (tg.corner[1][0] + tg.corner[1][1] + tg.corner[1][2] + tg.corner[1][3]) * 0.25;
        PointF cc = (tg.corner[2][0] + tg.corner[2][1] + tg.corner[2][2] + tg.corner[2][3]) * 0.25;
        A = ca;
        B = cb;
        C = cc;
    } else {
        auto width = [&](PointF c, PointF dir, double m) -> double {
            double maxD = m * 7;
            double a = finderEdgeDistance(bin_, c, dir, maxD);
            double b = finderEdgeDistance(bin_, c, dir * -1.0, maxD);
            if (a < 0 || b < 0) return -1;
            return a + b;
        };
        double wA1 = width(A, uAB, fa.moduleSize), wB1 = width(B, uAB, fb.moduleSize);
        double wA2 = width(A, uAC, fa.moduleSize), wC2 = width(C, uAC, fc.moduleSize);
        mAB = (wA1 > 0 && wB1 > 0) ? (wA1 + wB1) / 14.0 : 0.5 * (fa.moduleSize + fb.moduleSize);
        mAC = (wA2 > 0 && wC2 > 0) ? (wA2 + wC2) / 14.0 : 0.5 * (fa.moduleSize + fc.moduleSize);
    }
    double dAB = dist(A, B) / mAB + 7, dAC = dist(A, C) / mAC + 7;
    double dEst = 0.5 * (dAB + dAC);
    if (dEst < 17 || dEst > 190) return false;
    if (std::fabs(dAB - dAC) > 0.3 * dEst + 4) return false;
    double ms = 0.5 * (mAB + mAC);

    std::vector<int> dims;
    auto addDim = [&](int d) {
        if (d >= 21 && d <= 177 && (d - 17) % 4 == 0 &&
            std::find(dims.begin(), dims.end(), d) == dims.end())
            dims.push_back(d);
    };
    int dR = std::clamp((int)std::lround((dEst - 17) / 4.0), 1, 40) * 4 + 17;
    int dT = 0;
    if (tg.quads) {
        // count timing modules along module rows / columns mapped by the outline homography
        int dq = std::clamp(dR, 21, 177);
        const PointF origin[3] = {{0, 0}, {(double)dq - 7, 0}, {0, (double)dq - 7}};
        const PointF off[4] = {{0, 0}, {7, 0}, {7, 7}, {0, 7}};
        PointF S12[12], D12[12];
        for (int f = 0; f < 3; ++f)
            for (int k = 0; k < 4; ++k) {
                S12[f * 4 + k] = origin[f] + off[k];
                D12[f * 4 + k] = tg.corner[f][k];
            }
        Homography Hq;
        if (Homography::fit(S12, D12, nullptr, 12, Hq)) {
            int r1 = countTimingRuns(gray_, Hq.map(3.5, 6.5), Hq.map(dq - 3.5, 6.5), dq - 7);
            int r2 = countTimingRuns(gray_, Hq.map(6.5, 3.5), Hq.map(6.5, dq - 3.5), dq - 7);
            auto valid = [&](int d) {
                return d >= 21 && d <= 177 && (d - 17) % 4 == 0 &&
                       std::fabs(d - dEst) <= std::max(4.5, 0.12 * dEst);
            };
            int d1 = r1 > 0 ? 2 * r1 + 11 : 0, d2 = r2 > 0 ? 2 * r2 + 11 : 0;
            if (valid(d1) && valid(d2))
                dT = std::fabs(d1 - dEst) <= std::fabs(d2 - dEst) ? d1 : d2;
            else if (valid(d1))
                dT = d1;
            else if (valid(d2))
                dT = d2;
        }
    }
    if (!dT) dT = timingDimension(gray_, A, B, C, dEst);
    if (dT) addDim(dT);
    addDim(dR);
    if (cfg_.effort >= 1) {
        double frac = (dEst - 17) / 4.0 - std::floor((dEst - 17) / 4.0);
        addDim(frac >= 0.5 ? dR - 4 : dR + 4);
        addDim(frac >= 0.5 ? dR + 4 : dR - 4);
    }
    QRSCAN_LOG("  dEst=%.2f (AB %.2f AC %.2f) timing=%d ms=%.2f quads=%d\n", dEst, dAB, dAC, dT, ms,
               (int)tg.quads);
    if (dims.empty()) return false;
    if (!tg.quads) {
        // No outlines: affine model from the centres.  Reject random triples cheaply, then
        // refine the centres once by template correlation (independent of the dimension).
        int d0 = dims[0];
        PointF src[3] = {{3.5, 3.5}, {d0 - 3.5, 3.5}, {3.5, d0 - 3.5}};
        PointF dst[3] = {A, B, C};
        Homography H0;
        if (!Homography::affine(src, dst, H0)) return false;
        // finder regions only: the affine model is unreliable far from the centres
        double qf0 = quickFisher(gray_, H0, (d0 - 17) / 4, true);
        QRSCAN_LOG("   unrefined quick fisher %.2f\n", qf0);
        if (qf0 < 0.3) return false;
        const auto& ft = finderTemplate();
        PointF refined[3];
        for (int i = 0; i < 3; ++i) {
            double u, v;
            tplLocate(gray_, H0, src[i].x, src[i].y, ft, 0.75, u, v);
            refined[i] = H0.map(u, v);
        }
        A = refined[0];
        B = refined[1];
        C = refined[2];
    }
    tg.A = A;
    tg.B = B;
    tg.C = C;
    for (size_t i = 0; i < dims.size() && i < 6; ++i) {
        int hint = 0;
        QRSCAN_LOG("   try dim %d\n", dims[i]);
        if (readQrWithDimension(tg, dims[i], ms, out, hint)) return true;
        if (hint) {
            int d = qrDimension(hint);
            if (std::find(dims.begin(), dims.end(), d) == dims.end())
                dims.insert(dims.begin() + i + 1, d);
        }
    }
    return false;
}

bool SymbolReader::readMicroQr(const FinderPattern& f, SymbolResult& out) {
    const PointF c0(f.x, f.y);
    const double m0 = f.moduleSize;
    const auto& ft = finderTemplate();

    // affine map: (u, v) -> centre + (u - 3.5) * eu + (v - 3.5) * ev
    auto axes = [](PointF centre, PointF eu, PointF ev) {
        Homography S;
        S.m[0] = eu.x;
        S.m[1] = ev.x;
        S.m[2] = centre.x - 3.5 * (eu.x + ev.x);
        S.m[3] = eu.y;
        S.m[4] = ev.y;
        S.m[5] = centre.y - 3.5 * (eu.y + ev.y);
        S.m[6] = 0;
        S.m[7] = 0;
        S.m[8] = 1;
        return S;
    };
    auto rot = [](double a, double s) { return PointF(std::cos(a) * s, std::sin(a) * s); };
    auto perp = [](PointF e) { return PointF(-e.y, e.x); };

    // 1. orientation (mod 90 degrees): template scan, centroid of the plateau
    const int nA = 36;
    const double scales[4] = {0.72, 0.84, 1.0, 1.15};
    // coarse: sparse template over angle x scale, then the full template on the best scale
    const auto& fs = finderTemplateSparse();
    double coarseBest = -1e30;
    int bs = 2;
    for (int si = 0; si < 4; ++si)
        for (int ai = 0; ai < nA; ++ai) {
            double a = ai * (kPi / 2) / nA;
            PointF eu = rot(a, m0 * scales[si]);
            double v = tplScore(gray_, axes(c0, eu, perp(eu)), 3.5, 3.5, fs);
            if (v > coarseBest) {
                coarseBest = v;
                bs = si;
            }
        }
    if (coarseBest < 6) return false;
    double sc[4][nA];
    double best = -1e30;
    int ba = 0;
    for (int ai = 0; ai < nA; ++ai) {
        double a = ai * (kPi / 2) / nA;
        PointF eu = rot(a, m0 * scales[bs]);
        sc[bs][ai] = tplScore(gray_, axes(c0, eu, perp(eu)), 3.5, 3.5, ft);
        if (sc[bs][ai] > best) {
            best = sc[bs][ai];
            ba = ai;
        }
    }
    if (best < 6) return false;
    double mean = 0;
    for (int ai = 0; ai < nA; ++ai) mean += sc[bs][ai];
    mean /= nA;
    double thr = best - 0.1 * (best - mean);
    double sw = sc[bs][ba] - thr + 1e-9, sa = 0;
    for (int dir = -1; dir <= 1; dir += 2)
        for (int k = 1; k < nA / 2; ++k) {
            double v = sc[bs][((ba + dir * k) % nA + nA) % nA];
            if (v < thr) break;
            sw += v - thr;
            sa += (v - thr) * dir * k;
        }
    double angle = (ba + sa / sw) * (kPi / 2) / nA;
    double scale = m0 * scales[bs];

    // 2. module size along both axes from the finder outline
    double su = scale, sv = scale;
    {
        PointF du = rot(angle, 1.0), dv = perp(du);
        double maxD = 7 * m0;
        double a1 = finderEdgeDistance(bin_, c0, du, maxD), a2 = finderEdgeDistance(bin_, c0, du * -1.0, maxD);
        double b1 = finderEdgeDistance(bin_, c0, dv, maxD), b2 = finderEdgeDistance(bin_, c0, dv * -1.0, maxD);
        if (a1 > 0 && a2 > 0 && std::fabs((a1 + a2) / 7 - scale) < 0.35 * scale) su = (a1 + a2) / 7;
        if (b1 > 0 && b2 > 0 && std::fabs((b1 + b2) / 7 - scale) < 0.35 * scale) sv = (b1 + b2) / 7;
    }
    // refine centre
    Homography S0 = axes(c0, rot(angle, su), perp(rot(angle, sv)));
    double u, v;
    double contrast = tplLocate(gray_, S0, 3.5, 3.5, ft, 0.75, u, v);
    if (contrast < 6) return false;
    const PointF c = S0.map(u, v);
    S0 = axes(c, rot(angle, su), perp(rot(angle, sv)));
    const double mid = tplMid(gray_, S0, 3.5, 3.5, ft);

    // 3. rotation: the timing patterns start at the symbol's top-left corner
    double bestRot = -1e30;
    int rk = 0;
    for (int k = 0; k < 4; ++k) {
        double a = angle + k * kPi / 2;
        // axis lengths swap with odd rotations
        double s1 = (k & 1) ? sv : su, s2 = (k & 1) ? su : sv;
        Homography S = axes(c, rot(a, s1), perp(rot(a, s2)));
        double score = 0;
        for (int i = 0; i < 4; ++i) {
            int sign = (i & 1) ? 1 : -1;  // module 7: light, 8: dark, 9: light, 10: dark
            PointF p = S.map(7.5 + i, 0.5), q = S.map(0.5, 7.5 + i);
            score += sign * (mid - gray_.sample(p.x, p.y)) + sign * (mid - gray_.sample(q.x, q.y));
        }
        if (score > bestRot) {
            bestRot = score;
            rk = k;
        }
    }
    // ideal: 8 samples x half contrast = 4 * contrast
    if (bestRot <= 1.2 * contrast) return false;
    const double a = angle + rk * kPi / 2;
    const double s1 = (rk & 1) ? sv : su, s2 = (rk & 1) ? su : sv;
    const PointF du = rot(a, 1.0), dv = perp(du);

    // 4. size: timing pattern + quiet zone along both edges, with per-axis scale search
    auto edgeScore = [&](int d, bool alongU, double s) {
        double score = 0;
        int cnt = 0;
        for (int x = 7; x <= d + 1; ++x) {
            int sign = x == 7 ? -1 : x < d ? ((x & 1) ? -1 : 1) : -1;
            double t = x + 0.5 - 3.5, o = 0.5 - 3.5;
            PointF p = alongU ? c + du * (t * s) + dv * (o * s2) : c + dv * (t * s) + du * (o * s1);
            score += sign * (mid - gray_.sample(p.x, p.y));
            ++cnt;
        }
        return score / cnt;
    };
    struct DimScore {
        int mv;
        double score, su, sv;
    };
    std::vector<DimScore> ds;
    for (int mv = 1; mv <= 4; ++mv) {
        int d = mqrDimension(mv);
        double bestU = -1e30, bestV = -1e30, bu = s1, bv = s2;
        for (int i = -12; i <= 12; ++i) {
            double f = 1 + 0.01 * i;
            double eu = edgeScore(d, true, s1 * f), ev = edgeScore(d, false, s2 * f);
            if (eu > bestU) {
                bestU = eu;
                bu = s1 * f;
            }
            if (ev > bestV) {
                bestV = ev;
                bv = s2 * f;
            }
        }
        ds.push_back({mv, bestU + bestV, bu, bv});
    }
    std::sort(ds.begin(), ds.end(), [](const DimScore& x, const DimScore& y) { return x.score > y.score; });
    int tries = cfg_.effort >= 1 ? 2 : 1;
    for (int t = 0; t < tries; ++t) {
        if (ds[t].score <= 0) break;
        Homography H = axes(c, du * ds[t].su, dv * ds[t].sv);
        int hint = 0;
        double ms = 0.5 * (ds[t].su + ds[t].sv);
        if (decodeSampled(H, SymbolType::MicroQR, ds[t].mv, ms, out, hint, true)) return true;
    }
    return false;
}

}  // namespace qrscan
