// Local adaptive binarisation.
// SPDX-License-Identifier: Apache-2.0
#include "binarizer.hpp"

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define QRSCAN_SSE2 1
#endif

namespace qrscan {

void binarize(const GrayView& img, const BinarizerParams& p, BitImage& out) {
    const int W = img.width, H = img.height;
    const int shift = p.blockShift, bs = 1 << shift;
    const int bw = (W + bs - 1) >> shift, bh = (H + bs - 1) >> shift;
    std::vector<uint8_t> bmin((size_t)bw * bh), bmax((size_t)bw * bh);
    std::vector<uint8_t> cmin(W), cmax(W);

    // per-block min / max: vertical accumulation (vectorisable) then horizontal reduce
    for (int by = 0; by < bh; ++by) {
        int y0 = by << shift, y1 = std::min(H, y0 + bs);
        std::memcpy(cmin.data(), img.row(y0), W);
        std::memcpy(cmax.data(), img.row(y0), W);
        for (int y = y0 + 1; y < y1; ++y) {
            const uint8_t* r = img.row(y);
            uint8_t* mn = cmin.data();
            uint8_t* mx = cmax.data();
            for (int x = 0; x < W; ++x) {
                uint8_t v = r[x];
                mn[x] = v < mn[x] ? v : mn[x];
                mx[x] = v > mx[x] ? v : mx[x];
            }
        }
        int bx = 0;
#ifdef QRSCAN_SSE2
        if (bs == 8) {
            // two 8-pixel blocks per 16-byte vector: fold 8 -> 1 within each 64-bit lane
            for (; (bx + 2) * 8 <= W; bx += 2) {
                __m128i a = _mm_loadu_si128((const __m128i*)(cmin.data() + bx * 8));
                __m128i b = _mm_loadu_si128((const __m128i*)(cmax.data() + bx * 8));
                a = _mm_min_epu8(a, _mm_srli_epi64(a, 32));
                b = _mm_max_epu8(b, _mm_srli_epi64(b, 32));
                a = _mm_min_epu8(a, _mm_srli_epi64(a, 16));
                b = _mm_max_epu8(b, _mm_srli_epi64(b, 16));
                a = _mm_min_epu8(a, _mm_srli_epi64(a, 8));
                b = _mm_max_epu8(b, _mm_srli_epi64(b, 8));
                bmin[(size_t)by * bw + bx] = (uint8_t)_mm_cvtsi128_si32(a);
                bmax[(size_t)by * bw + bx] = (uint8_t)_mm_cvtsi128_si32(b);
                bmin[(size_t)by * bw + bx + 1] = (uint8_t)_mm_extract_epi16(a, 4);
                bmax[(size_t)by * bw + bx + 1] = (uint8_t)_mm_extract_epi16(b, 4);
            }
        }
#endif
        for (; bx < bw; ++bx) {
            int x0 = bx << shift, x1 = std::min(W, x0 + bs);
            uint8_t mn = 255, mx = 0;
            for (int x = x0; x < x1; ++x) {
                mn = std::min(mn, cmin[x]);
                mx = std::max(mx, cmax[x]);
            }
            bmin[(size_t)by * bw + bx] = mn;
            bmax[(size_t)by * bw + bx] = mx;
        }
    }

    // neighbourhood min / max (separable)
    const int r = p.radius;
    std::vector<uint8_t> hmin((size_t)bw * bh), hmax((size_t)bw * bh);
    for (int by = 0; by < bh; ++by)
        for (int bx = 0; bx < bw; ++bx) {
            uint8_t mn = 255, mx = 0;
            for (int k = std::max(0, bx - r); k <= std::min(bw - 1, bx + r); ++k) {
                mn = std::min(mn, bmin[(size_t)by * bw + k]);
                mx = std::max(mx, bmax[(size_t)by * bw + k]);
            }
            hmin[(size_t)by * bw + bx] = mn;
            hmax[(size_t)by * bw + bx] = mx;
        }
    std::vector<int16_t> thr((size_t)bw * bh, -1);
    bool anyValid = false, anyInvalid = false;
    for (int by = 0; by < bh; ++by) {
        const int k0 = std::max(0, by - r), k1 = std::min(bh - 1, by + r);
        for (int bx = 0; bx < bw; ++bx) {
            uint8_t mn = 255, mx = 0;
            for (int k = k0; k <= k1; ++k) {
                uint8_t a = hmin[(size_t)k * bw + bx], b = hmax[(size_t)k * bw + bx];
                mn = a < mn ? a : mn;
                mx = b > mx ? b : mx;
            }
            if (mx - mn >= p.minContrast) {
                thr[(size_t)by * bw + bx] = (int16_t)((mn + mx + 1) >> 1);
                anyValid = true;
            } else {
                anyInvalid = true;
            }
        }
    }
    // propagate thresholds into low-contrast blocks from the nearest valid neighbours
    if (!anyValid) {
        std::fill(thr.begin(), thr.end(), 0);
    } else if (anyInvalid) {
        std::vector<uint8_t> src((size_t)bw * bh);
        for (size_t i = 0; i < thr.size(); ++i) src[i] = thr[i] >= 0;
        for (int pass = 0; pass < 2; ++pass) {
            const bool fwd = pass == 0;
            for (int yy = 0; yy < bh; ++yy) {
                int by = fwd ? yy : bh - 1 - yy;
                for (int xx = 0; xx < bw; ++xx) {
                    int bx = fwd ? xx : bw - 1 - xx;
                    size_t i = (size_t)by * bw + bx;
                    if (src[i]) continue;
                    int nx = fwd ? bx - 1 : bx + 1, ny = fwd ? by - 1 : by + 1;
                    int sum = 0, cnt = 0;
                    if (nx >= 0 && nx < bw && thr[(size_t)by * bw + nx] >= 0) {
                        sum += thr[(size_t)by * bw + nx];
                        ++cnt;
                    }
                    if (ny >= 0 && ny < bh && thr[(size_t)ny * bw + bx] >= 0) {
                        sum += thr[(size_t)ny * bw + bx];
                        ++cnt;
                    }
                    if (cnt) {
                        int v = (sum + cnt / 2) / cnt;
                        thr[i] = (int16_t)(thr[i] >= 0 && pass == 1 ? (thr[i] + v + 1) / 2 : v);
                    }
                }
            }
        }
        for (auto& t : thr)
            if (t < 0) t = 0;
    }

    out.resize(W, H);
    std::vector<uint8_t> trow((size_t)bw * bs);
    for (int by = 0; by < bh; ++by) {
        for (int bx = 0; bx < bw; ++bx)
            std::memset(trow.data() + (bx << shift), (uint8_t)thr[(size_t)by * bw + bx], bs);
        int y0 = by << shift, y1 = std::min(H, y0 + bs);
        for (int y = y0; y < y1; ++y) {
            const uint8_t* src = img.row(y);
            uint8_t* dst = out.data() + (size_t)y * W;
            const uint8_t* t = trow.data();
            for (int x = 0; x < W; ++x) dst[x] = src[x] < t[x] ? 1 : 0;
        }
    }
}

void invertBits(BitImage& img) {
    uint8_t* p = img.data();
    size_t n = (size_t)img.width * img.height;
    for (size_t i = 0; i < n; ++i) p[i] ^= 1;
}

void downscale2(const GrayView& in, GrayImage& out) {
    out.width = in.width / 2;
    out.height = in.height / 2;
    out.pixels.resize((size_t)out.width * out.height);
    std::vector<uint16_t> sum((size_t)in.width);
    for (int y = 0; y < out.height; ++y) {
        const uint8_t* r0 = in.row(2 * y);
        const uint8_t* r1 = in.row(2 * y + 1);
        for (int x = 0; x < 2 * out.width; ++x) sum[x] = (uint16_t)(r0[x] + r1[x]);
        uint8_t* o = out.pixels.data() + (size_t)y * out.width;
        const uint16_t* sp = sum.data();
        for (int x = 0; x < out.width; ++x) o[x] = (uint8_t)((sp[2 * x] + sp[2 * x + 1] + 2) >> 2);
    }
}

void upscale2(const GrayView& in, int x0, int y0, int w, int h, GrayImage& out) {
    out.width = 2 * w;
    out.height = 2 * h;
    out.pixels.resize((size_t)out.width * out.height);
    const int W2 = 2 * w;
    std::vector<int32_t> tmp((size_t)(h + 4) * W2);
    std::vector<int> xi(w + 4);
    for (int i = 0; i < w + 4; ++i) xi[i] = std::clamp(x0 + i - 2, 0, in.width - 1);
    // Catmull-Rom weights (x256) for phases 0.75 and 0.25
    for (int r = 0; r < h + 4; ++r) {
        const uint8_t* src = in.row(std::clamp(y0 + r - 2, 0, in.height - 1));
        int32_t* t = tmp.data() + (size_t)r * W2;
        for (int i = 0; i < w; ++i) {
            int a = src[xi[i]], b = src[xi[i + 1]], c = src[xi[i + 2]], d = src[xi[i + 3]],
                e = src[xi[i + 4]];
            t[2 * i] = -6 * a + 58 * b + 222 * c - 18 * d;
            t[2 * i + 1] = -18 * b + 222 * c + 58 * d - 6 * e;
        }
    }
    for (int j = 0; j < h; ++j) {
        const int32_t* r0 = tmp.data() + (size_t)j * W2;
        const int32_t* r1 = r0 + W2;
        const int32_t* r2 = r1 + W2;
        const int32_t* r3 = r2 + W2;
        const int32_t* r4 = r3 + W2;
        uint8_t* o0 = out.pixels.data() + (size_t)(2 * j) * W2;
        uint8_t* o1 = o0 + W2;
        for (int x = 0; x < W2; ++x) {
            int v0 = (-6 * r0[x] + 58 * r1[x] + 222 * r2[x] - 18 * r3[x] + 32768) >> 16;
            int v1 = (-18 * r1[x] + 222 * r2[x] + 58 * r3[x] - 6 * r4[x] + 32768) >> 16;
            o0[x] = (uint8_t)std::clamp(v0, 0, 255);
            o1[x] = (uint8_t)std::clamp(v1, 0, 255);
        }
    }
}

}  // namespace qrscan
