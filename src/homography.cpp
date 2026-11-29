// Projective transform estimation.
// SPDX-License-Identifier: Apache-2.0
#include "common.hpp"

namespace qrscan {

namespace {

// Solve the n x n system A x = b in place (Gaussian elimination, partial pivoting).
bool solve(double* A, double* b, int n) {
    for (int c = 0; c < n; ++c) {
        int piv = c;
        double best = std::fabs(A[c * n + c]);
        for (int r = c + 1; r < n; ++r) {
            double v = std::fabs(A[r * n + c]);
            if (v > best) {
                best = v;
                piv = r;
            }
        }
        if (best < 1e-12) return false;
        if (piv != c) {
            for (int k = 0; k < n; ++k) std::swap(A[c * n + k], A[piv * n + k]);
            std::swap(b[c], b[piv]);
        }
        double inv = 1.0 / A[c * n + c];
        for (int r = c + 1; r < n; ++r) {
            double f = A[r * n + c] * inv;
            if (f == 0) continue;
            for (int k = c; k < n; ++k) A[r * n + k] -= f * A[c * n + k];
            b[r] -= f * b[c];
        }
    }
    for (int r = n - 1; r >= 0; --r) {
        double s = b[r];
        for (int k = r + 1; k < n; ++k) s -= A[r * n + k] * b[k];
        b[r] = s / A[r * n + r];
    }
    return true;
}

void normalization(const PointF* p, int n, double& cx, double& cy, double& s) {
    cx = cy = 0;
    for (int i = 0; i < n; ++i) {
        cx += p[i].x;
        cy += p[i].y;
    }
    cx /= n;
    cy /= n;
    double d = 0;
    for (int i = 0; i < n; ++i) d += std::hypot(p[i].x - cx, p[i].y - cy);
    d /= n;
    s = d > 1e-12 ? std::sqrt(2.0) / d : 1.0;
}

void mul3(const double* a, const double* b, double* out) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            out[r * 3 + c] = a[r * 3] * b[c] + a[r * 3 + 1] * b[3 + c] + a[r * 3 + 2] * b[6 + c];
}

}  // namespace

bool Homography::fit(const PointF* src, const PointF* dst, const double* weights, int n,
                     Homography& out) {
    if (n < 4) return false;
    double scx, scy, ss, dcx, dcy, ds;
    normalization(src, n, scx, scy, ss);
    normalization(dst, n, dcx, dcy, ds);
    double AtA[64] = {0}, Atb[8] = {0};
    for (int i = 0; i < n; ++i) {
        double u = (src[i].x - scx) * ss, v = (src[i].y - scy) * ss;
        double x = (dst[i].x - dcx) * ds, y = (dst[i].y - dcy) * ds;
        double w = weights ? weights[i] : 1.0;
        double r1[8] = {u, v, 1, 0, 0, 0, -u * x, -v * x};
        double r2[8] = {0, 0, 0, u, v, 1, -u * y, -v * y};
        for (int a = 0; a < 8; ++a) {
            Atb[a] += w * (r1[a] * x + r2[a] * y);
            for (int b = 0; b < 8; ++b) AtA[a * 8 + b] += w * (r1[a] * r1[b] + r2[a] * r2[b]);
        }
    }
    if (!solve(AtA, Atb, 8)) return false;
    double hn[9] = {Atb[0], Atb[1], Atb[2], Atb[3], Atb[4], Atb[5], Atb[6], Atb[7], 1.0};
    double Ts[9] = {ss, 0, -ss * scx, 0, ss, -ss * scy, 0, 0, 1};
    double TdInv[9] = {1 / ds, 0, dcx, 0, 1 / ds, dcy, 0, 0, 1};
    double tmp[9];
    mul3(hn, Ts, tmp);
    mul3(TdInv, tmp, out.m);
    if (std::fabs(out.m[8]) < 1e-15) return false;
    double inv = 1.0 / out.m[8];
    for (double& v : out.m) v *= inv;
    for (double v : out.m)
        if (!std::isfinite(v)) return false;
    return true;
}

bool Homography::fromQuad(const PointF src[4], const PointF dst[4], Homography& out) {
    return fit(src, dst, nullptr, 4, out);
}

bool Homography::affine(const PointF src[3], const PointF dst[3], Homography& out) {
    // x = a u + b v + c ; y = d u + e v + f
    double A[9], bx[3], by[3];
    for (int i = 0; i < 3; ++i) {
        A[i * 3 + 0] = src[i].x;
        A[i * 3 + 1] = src[i].y;
        A[i * 3 + 2] = 1;
        bx[i] = dst[i].x;
        by[i] = dst[i].y;
    }
    double A2[9];
    std::memcpy(A2, A, sizeof A);
    if (!solve(A, bx, 3) || !solve(A2, by, 3)) return false;
    out.m[0] = bx[0];
    out.m[1] = bx[1];
    out.m[2] = bx[2];
    out.m[3] = by[0];
    out.m[4] = by[1];
    out.m[5] = by[2];
    out.m[6] = 0;
    out.m[7] = 0;
    out.m[8] = 1;
    return true;
}

bool Homography::inverse(Homography& out) const {
    const double* a = m;
    double c00 = a[4] * a[8] - a[5] * a[7];
    double c01 = a[5] * a[6] - a[3] * a[8];
    double c02 = a[3] * a[7] - a[4] * a[6];
    double det = a[0] * c00 + a[1] * c01 + a[2] * c02;
    if (std::fabs(det) < 1e-15) return false;
    double id = 1.0 / det;
    out.m[0] = c00 * id;
    out.m[1] = (a[2] * a[7] - a[1] * a[8]) * id;
    out.m[2] = (a[1] * a[5] - a[2] * a[4]) * id;
    out.m[3] = c01 * id;
    out.m[4] = (a[0] * a[8] - a[2] * a[6]) * id;
    out.m[5] = (a[2] * a[3] - a[0] * a[5]) * id;
    out.m[6] = c02 * id;
    out.m[7] = (a[1] * a[6] - a[0] * a[7]) * id;
    out.m[8] = (a[0] * a[4] - a[1] * a[3]) * id;
    return true;
}

}  // namespace qrscan
