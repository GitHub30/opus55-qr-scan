// Internal helpers: geometry, image access, bilinear sampling.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace qrscan {

// Debug tracing (enabled with environment variable QRSCAN_DEBUG=1).
bool debugEnabled();
#define QRSCAN_LOG(...)                               \
    do {                                              \
        if (::qrscan::debugEnabled()) std::fprintf(stderr, __VA_ARGS__); \
    } while (0)

struct PointF {
    double x = 0, y = 0;
    PointF() = default;
    PointF(double x_, double y_) : x(x_), y(y_) {}
};

inline PointF operator+(PointF a, PointF b) { return {a.x + b.x, a.y + b.y}; }
inline PointF operator-(PointF a, PointF b) { return {a.x - b.x, a.y - b.y}; }
inline PointF operator*(PointF a, double s) { return {a.x * s, a.y * s}; }
inline PointF operator*(double s, PointF a) { return {a.x * s, a.y * s}; }
inline double dot(PointF a, PointF b) { return a.x * b.x + a.y * b.y; }
inline double cross(PointF a, PointF b) { return a.x * b.y - a.y * b.x; }
inline double norm(PointF a) { return std::sqrt(a.x * a.x + a.y * a.y); }
inline double dist(PointF a, PointF b) { return norm(a - b); }
inline PointF normalized(PointF a) {
    double n = norm(a);
    return n > 0 ? a * (1.0 / n) : PointF{0, 0};
}

// Gray image view.  Pixel (i, j) covers [j, j+1) x [i, i+1); its centre is at
// (j + 0.5, i + 0.5) in continuous coordinates.
struct GrayView {
    const uint8_t* data = nullptr;
    int width = 0, height = 0, stride = 0;

    inline int at(int x, int y) const { return data[(size_t)y * stride + x]; }
    inline const uint8_t* row(int y) const { return data + (size_t)y * stride; }

    // Bilinear interpolation at continuous coordinates.
    inline float sample(double x, double y) const {
        float gx = (float)x - 0.5f, gy = (float)y - 0.5f;
        if (gx >= 0.f && gy >= 0.f && gx < (float)(width - 1) && gy < (float)(height - 1)) {
            int x0 = (int)gx, y0 = (int)gy;
            float ax = gx - (float)x0, ay = gy - (float)y0;
            const uint8_t* p = data + (size_t)y0 * stride + x0;
            float top = p[0] + (float)(p[1] - p[0]) * ax;
            float bot = p[stride] + (float)(p[stride + 1] - p[stride]) * ax;
            return top + (bot - top) * ay;
        }
        double fx = x - 0.5, fy = y - 0.5;
        if (fx < 0) fx = 0;
        if (fy < 0) fy = 0;
        if (fx > width - 1) fx = width - 1;
        if (fy > height - 1) fy = height - 1;
        int x0 = (int)fx, y0 = (int)fy;
        int x1 = std::min(x0 + 1, width - 1), y1 = std::min(y0 + 1, height - 1);
        float ax = (float)(fx - x0), ay = (float)(fy - y0);
        const uint8_t* r0 = row(y0);
        const uint8_t* r1 = row(y1);
        float top = r0[x0] + (r0[x1] - r0[x0]) * ax;
        float bot = r1[x0] + (r1[x1] - r1[x0]) * ax;
        return top + (bot - top) * ay;
    }
    inline bool inside(double x, double y) const {
        return x >= 0 && y >= 0 && x < width && y < height;
    }
};

// Byte buffer that does not zero-initialise on resize (every user overwrites it).
struct ByteBuffer {
    std::unique_ptr<uint8_t[]> p;
    size_t n = 0, cap = 0;
    void resize(size_t k) {
        if (k > cap) {
            p.reset(new uint8_t[k]);
            cap = k;
        }
        n = k;
    }
    uint8_t* data() { return p.get(); }
    const uint8_t* data() const { return p.get(); }
    size_t size() const { return n; }
    bool empty() const { return n == 0; }
};

// Owned gray image.
struct GrayImage {
    int width = 0, height = 0;
    ByteBuffer pixels;
    GrayView view() const { return GrayView{pixels.data(), width, height, width}; }
};

// Binary image, one byte per pixel (1 = dark).  Storage is not zero-initialised.
struct BitImage {
    int width = 0, height = 0;
    std::unique_ptr<uint8_t[]> buf;
    size_t capacity = 0;
    void resize(int w, int h) {
        size_t n = (size_t)w * h;
        if (n > capacity) {
            buf.reset(new uint8_t[n]);
            capacity = n;
        }
        width = w;
        height = h;
    }
    inline uint8_t* data() { return buf.get(); }
    inline const uint8_t* data() const { return buf.get(); }
    inline uint8_t get(int x, int y) const { return buf[(size_t)y * width + x]; }
    inline bool inside(int x, int y) const {
        return (unsigned)x < (unsigned)width && (unsigned)y < (unsigned)height;
    }
    inline const uint8_t* row(int y) const { return buf.get() + (size_t)y * width; }
};

// 2D projective transform mapping module space (u, v) to image space (x, y).
struct Homography {
    double m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};

    inline PointF map(double u, double v) const {
        double w = m[6] * u + m[7] * v + m[8];
        double iw = 1.0 / w;
        return {(m[0] * u + m[1] * v + m[2]) * iw, (m[3] * u + m[4] * v + m[5]) * iw};
    }
    inline PointF map(PointF p) const { return map(p.x, p.y); }

    // Exact transform from 4 point correspondences.
    static bool fromQuad(const PointF src[4], const PointF dst[4], Homography& out);
    // Least-squares fit (n >= 4).  weights may be null.
    static bool fit(const PointF* src, const PointF* dst, const double* weights, int n,
                    Homography& out);
    // Affine transform from 3 correspondences.
    static bool affine(const PointF src[3], const PointF dst[3], Homography& out);

    bool inverse(Homography& out) const;
};

}  // namespace qrscan
