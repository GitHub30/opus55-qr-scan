// Local adaptive binarisation.
// SPDX-License-Identifier: Apache-2.0
#include "binarizer.hpp"

#include <cstdlib>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define QRSCAN_SSE2 1
#endif

#if defined(_MSC_VER)
#define QRSCAN_RESTRICT __restrict
#else
#define QRSCAN_RESTRICT __restrict__
#endif

namespace qrscan {

namespace {

// out[x] = min(out[x], in[x]) and the max counterpart (vectorisable)
inline void minInto(uint8_t* QRSCAN_RESTRICT out, const uint8_t* QRSCAN_RESTRICT in, int n) {
    for (int x = 0; x < n; ++x) out[x] = in[x] < out[x] ? in[x] : out[x];
}
inline void maxInto(uint8_t* QRSCAN_RESTRICT out, const uint8_t* QRSCAN_RESTRICT in, int n) {
    for (int x = 0; x < n; ++x) out[x] = in[x] > out[x] ? in[x] : out[x];
}

}  // namespace

void binarize(const GrayView& img, const BinarizerParams& p, BitImage& out, BinarizeStats* stats) {
    int lowContrast = 0;
    const int W = img.width, H = img.height;
    const int shift = p.blockShift, bs = 1 << shift;
    const int bw = (W + bs - 1) >> shift, bh = (H + bs - 1) >> shift;
    std::vector<uint8_t> bmin((size_t)bw * bh), bmax((size_t)bw * bh);
    std::vector<uint16_t> bsum((size_t)bw * bh);
    std::vector<uint8_t> cmin(W), cmax(W);
    std::vector<uint16_t> csum(W);
    static const int envMean = [] {
        const char* e = std::getenv("QRSCAN_MEANW");
        return e ? std::atoi(e) : -1;
    }();
    const int meanW = p.meanWeight >= 0 ? p.meanWeight : (envMean >= 0 ? envMean : 0);

    // per-block min / max: vertical accumulation (vectorisable) then horizontal reduce
    for (int by = 0; by < bh; ++by) {
        int y0 = by << shift, y1 = std::min(H, y0 + bs);
        std::memcpy(cmin.data(), img.row(y0), W);
        std::memcpy(cmax.data(), img.row(y0), W);
        if (meanW) {
            const uint8_t* r = img.row(y0);
            for (int x = 0; x < W; ++x) csum[x] = r[x];
        }
        for (int y = y0 + 1; y < y1; ++y) {
            const uint8_t* r = img.row(y);
            minInto(cmin.data(), r, W);
            maxInto(cmax.data(), r, W);
            if (meanW) {
                uint16_t* cs = csum.data();
                for (int x = 0; x < W; ++x) cs[x] = (uint16_t)(cs[x] + r[x]);
            }
        }
        if (meanW) {
            const int rows = y1 - y0;
            for (int bx = 0; bx < bw; ++bx) {
                int x0 = bx << shift, x1 = std::min(W, x0 + bs);
                uint32_t sum = 0;
                for (int x = x0; x < x1; ++x) sum += csum[x];
                bsum[(size_t)by * bw + bx] = (uint16_t)(sum / ((x1 - x0) * rows));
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

    const int r = std::max(1, p.radius);
    std::vector<int16_t> nmean;
    if (meanW) {
        std::vector<uint32_t> hs((size_t)bw * bh);
        for (int by = 0; by < bh; ++by)
            for (int bx = 0; bx < bw; ++bx) {
                uint32_t sum = 0;
                int k0 = std::max(0, bx - r), k1 = std::min(bw - 1, bx + r);
                for (int k = k0; k <= k1; ++k) sum += bsum[(size_t)by * bw + k];
                hs[(size_t)by * bw + bx] = (sum << 8) / (k1 - k0 + 1);
            }
        nmean.resize((size_t)bw * bh);
        for (int by = 0; by < bh; ++by)
            for (int bx = 0; bx < bw; ++bx) {
                uint32_t sum = 0;
                int k0 = std::max(0, by - r), k1 = std::min(bh - 1, by + r);
                for (int k = k0; k <= k1; ++k) sum += hs[(size_t)k * bw + bx];
                nmean[(size_t)by * bw + bx] = (int16_t)((sum / (k1 - k0 + 1) + 128) >> 8);
            }
    }
    // neighbourhood min / max (separable, vectorisable), for radius r and the inner radius 1
    const bool adaptive = r >= 2 && p.adaptive;
    const size_t nb = (size_t)bw * bh;
    std::vector<uint8_t> h2min(nb), h2max(nb), h1min(adaptive ? nb : 0), h1max(adaptive ? nb : 0);
    {
        std::vector<uint8_t> pmin(bw + 2 * r), pmax(bw + 2 * r);
        for (int by = 0; by < bh; ++by) {
            std::fill(pmin.begin(), pmin.end(), 255);
            std::fill(pmax.begin(), pmax.end(), 0);
            std::memcpy(pmin.data() + r, bmin.data() + (size_t)by * bw, bw);
            std::memcpy(pmax.data() + r, bmax.data() + (size_t)by * bw, bw);
            uint8_t* omin = h2min.data() + (size_t)by * bw;
            uint8_t* omax = h2max.data() + (size_t)by * bw;
            // inner radius 1 first, then widen to radius r
            if (adaptive) {
                uint8_t* o1min = h1min.data() + (size_t)by * bw;
                uint8_t* o1max = h1max.data() + (size_t)by * bw;
                std::memcpy(o1min, pmin.data() + r - 1, bw);
                std::memcpy(o1max, pmax.data() + r - 1, bw);
                for (int k = r; k <= r + 1; ++k) {
                    minInto(o1min, pmin.data() + k, bw);
                    maxInto(o1max, pmax.data() + k, bw);
                }
                std::memcpy(omin, o1min, bw);
                std::memcpy(omax, o1max, bw);
                for (int k = 0; k <= 2 * r; ++k) {
                    if (k >= r - 1 && k <= r + 1) continue;
                    minInto(omin, pmin.data() + k, bw);
                    maxInto(omax, pmax.data() + k, bw);
                }
            } else {
                std::memcpy(omin, pmin.data(), bw);
                std::memcpy(omax, pmax.data(), bw);
                for (int k = 1; k <= 2 * r; ++k) {
                    minInto(omin, pmin.data() + k, bw);
                    maxInto(omax, pmax.data() + k, bw);
                }
            }
        }
    }
    // Edge evidence: the largest per-block range in the window.  A smooth illumination
    // ramp has window contrast but no block with a sizeable range of its own; such
    // windows are treated like flat ones (no noise-driven dark / light speckle).
    std::vector<uint8_t> edge(nb);
    {
        std::vector<uint8_t> rng(nb), hr(nb), pr(bw + 2 * r);
        for (size_t i = 0; i < nb; ++i) rng[i] = (uint8_t)(bmax[i] - bmin[i]);
        for (int by = 0; by < bh; ++by) {
            std::fill(pr.begin(), pr.end(), 0);
            std::memcpy(pr.data() + r, rng.data() + (size_t)by * bw, bw);
            uint8_t* o = hr.data() + (size_t)by * bw;
            std::memcpy(o, pr.data(), bw);
            for (int k = 1; k <= 2 * r; ++k) maxInto(o, pr.data() + k, bw);
        }
        for (int by = 0; by < bh; ++by) {
            uint8_t* o = edge.data() + (size_t)by * bw;
            std::memset(o, 0, bw);
            for (int k = std::max(0, by - r); k <= std::min(bh - 1, by + r); ++k)
                maxInto(o, hr.data() + (size_t)k * bw, bw);
        }
    }
    std::vector<int16_t> thr(nb, -1);
    bool anyValid = false, anyInvalid = false;
    {
        std::vector<uint8_t> v2min(bw), v2max(bw), v1min(bw), v1max(bw);
        for (int by = 0; by < bh; ++by) {
            std::fill(v2min.begin(), v2min.end(), 255);
            std::fill(v2max.begin(), v2max.end(), 0);
            for (int k = std::max(0, by - r); k <= std::min(bh - 1, by + r); ++k) {
                minInto(v2min.data(), h2min.data() + (size_t)k * bw, bw);
                maxInto(v2max.data(), h2max.data() + (size_t)k * bw, bw);
            }
            if (adaptive) {
                std::fill(v1min.begin(), v1min.end(), 255);
                std::fill(v1max.begin(), v1max.end(), 0);
                for (int k = std::max(0, by - 1); k <= std::min(bh - 1, by + 1); ++k) {
                    minInto(v1min.data(), h1min.data() + (size_t)k * bw, bw);
                    maxInto(v1max.data(), h1max.data() + (size_t)k * bw, bw);
                }
            }
            for (int bx = 0; bx < bw; ++bx) {
                int mn = v2min[bx], mx = v2max[bx];
                if (adaptive) {
                    // prefer the smaller window when it has enough contrast of its own: this
                    // keeps a bright / dark surrounding from biasing a low-contrast symbol
                    int c1 = v1max[bx] - v1min[bx];
                    if (c1 >= std::max(p.minContrast, p.adaptiveMinContrast) && c1 * 20 >= (mx - mn) * 7) {
                        mn = v1min[bx];
                        mx = v1max[bx];
                    } else if (c1 >= p.minContrast && c1 < 72) {
                        ++lowContrast;
                    }
                }
                if (mx - mn >= p.minContrast && edge[(size_t)by * bw + bx] >= p.minContrast) {
                    int mid = (mn + mx + 1) >> 1;
                    if (meanW) mid = (meanW * nmean[(size_t)by * bw + bx] + (4 - meanW) * mid + 2) >> 2;
                    thr[(size_t)by * bw + bx] = (int16_t)mid;
                    anyValid = true;
                } else {
                    anyInvalid = true;
                }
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
        // A flat block must not be split by the inherited threshold (noise would become
        // random dark/light patterns): classify it as a whole by its own mid level.
        for (size_t i = 0; i < thr.size(); ++i) {
            if (src[i]) continue;
            int own = (bmin[i] + bmax[i] + 1) >> 1;
            thr[i] = own >= thr[i] ? 0 : 255;
        }
    }

    if (stats) stats->lowContrastBlocks = lowContrast;
    out.resize(W, H);
    std::vector<uint8_t> trow((size_t)bw * bs);
    for (int by = 0; by < bh; ++by) {
        if (bs == 8) {
            for (int bx = 0; bx < bw; ++bx) {
                uint64_t v = 0x0101010101010101ull * (uint8_t)thr[(size_t)by * bw + bx];
                std::memcpy(trow.data() + (bx << 3), &v, 8);
            }
        } else {
            for (int bx = 0; bx < bw; ++bx)
                std::memset(trow.data() + (bx << shift), (uint8_t)thr[(size_t)by * bw + bx], bs);
        }
        int y0 = by << shift, y1 = std::min(H, y0 + bs);
        for (int y = y0; y < y1; ++y) {
            const uint8_t* src = img.row(y);
            uint8_t* dst = out.data() + (size_t)y * W;
            const uint8_t* t = trow.data();
            for (int x = 0; x < W; ++x) dst[x] = src[x] < t[x] ? 1 : 0;
        }
    }
}

double estimateNoise(const GrayView& img) {
    uint32_t hist[256] = {0};
    uint32_t n = 0;
    const int step = std::max(1, img.height / 32);
    for (int y = 1; y < img.height; y += step) {
        const uint8_t* r = img.row(y);
        for (int x = 1; x < img.width; x += 3) {
            int d = r[x] - r[x - 1];
            ++hist[d < 0 ? -d : d];
            ++n;
        }
    }
    if (!n) return 0;
    uint32_t acc = 0;
    int med = 0;
    for (; med < 255; ++med) {
        acc += hist[med];
        if (acc * 2 >= n) break;
    }
    // |N(0, 2 s^2)| has median 0.954 s; +0.5 for the integer histogram
    return (med + 0.5) / 0.954;
}

void smooth3(const GrayView& in, GrayImage& out) {
    const int W = in.width, H = in.height;
    out.width = W;
    out.height = H;
    out.pixels.resize((size_t)W * H);
    std::vector<uint16_t> tmp((size_t)W * 3);
    auto hrow = [&](int y, uint16_t* t) {
        const uint8_t* r = in.row(std::clamp(y, 0, H - 1));
        t[0] = (uint16_t)(3 * r[0] + r[std::min(1, W - 1)]);
        for (int x = 1; x < W - 1; ++x) t[x] = (uint16_t)(r[x - 1] + 2 * r[x] + r[x + 1]);
        if (W > 1) t[W - 1] = (uint16_t)(r[W - 2] + 3 * r[W - 1]);
    };
    uint16_t* rows[3] = {tmp.data(), tmp.data() + W, tmp.data() + 2 * W};
    hrow(-1, rows[0]);
    hrow(0, rows[1]);
    for (int y = 0; y < H; ++y) {
        hrow(y + 1, rows[2]);
        uint8_t* o = out.pixels.data() + (size_t)y * W;
        const uint16_t *a = rows[0], *b = rows[1], *c = rows[2];
        for (int x = 0; x < W; ++x) o[x] = (uint8_t)((a[x] + 2 * b[x] + c[x] + 8) >> 4);
        uint16_t* t = rows[0];
        rows[0] = rows[1];
        rows[1] = rows[2];
        rows[2] = t;
    }
}

void invertBits(BitImage& img) {
    uint8_t* p = img.data();
    size_t n = (size_t)img.width * img.height;
    for (size_t i = 0; i < n; ++i) p[i] ^= 1;
}

void invertInto(const GrayView& in, GrayImage& out) {
    out.width = in.width;
    out.height = in.height;
    out.pixels.resize((size_t)in.width * in.height);
    for (int y = 0; y < in.height; ++y) {
        const uint8_t* QRSCAN_RESTRICT src = in.row(y);
        uint8_t* QRSCAN_RESTRICT dst = out.pixels.data() + (size_t)y * in.width;
        for (int x = 0; x < in.width; ++x) dst[x] = (uint8_t)(255 - src[x]);
    }
}

void downscale2(const GrayView& in, GrayImage& out) {
    out.width = in.width / 2;
    out.height = in.height / 2;
    out.pixels.resize((size_t)out.width * out.height);
    const int OW = out.width;
    for (int y = 0; y < out.height; ++y) {
        const uint8_t* r0 = in.row(2 * y);
        const uint8_t* r1 = in.row(2 * y + 1);
        uint8_t* o = out.pixels.data() + (size_t)y * OW;
        int x = 0;
#ifdef QRSCAN_SSE2
        const __m128i lowMask = _mm_set1_epi16(0x00FF), one = _mm_set1_epi16(1);
        for (; x + 16 <= OW; x += 16) {
            __m128i v0 = _mm_avg_epu8(_mm_loadu_si128((const __m128i*)(r0 + 2 * x)),
                                      _mm_loadu_si128((const __m128i*)(r1 + 2 * x)));
            __m128i v1 = _mm_avg_epu8(_mm_loadu_si128((const __m128i*)(r0 + 2 * x + 16)),
                                      _mm_loadu_si128((const __m128i*)(r1 + 2 * x + 16)));
            __m128i s0 = _mm_add_epi16(_mm_and_si128(v0, lowMask), _mm_srli_epi16(v0, 8));
            __m128i s1 = _mm_add_epi16(_mm_and_si128(v1, lowMask), _mm_srli_epi16(v1, 8));
            s0 = _mm_srli_epi16(_mm_add_epi16(s0, one), 1);
            s1 = _mm_srli_epi16(_mm_add_epi16(s1, one), 1);
            _mm_storeu_si128((__m128i*)(o + x), _mm_packus_epi16(s0, s1));
        }
#endif
        for (; x < OW; ++x)
            o[x] = (uint8_t)((r0[2 * x] + r0[2 * x + 1] + r1[2 * x] + r1[2 * x + 1] + 2) >> 2);
    }
}

void upscale2(const GrayView& in, int x0, int y0, int w, int h, GrayImage& out) {
    // bilinear 2x: output samples at input offsets -0.25 / +0.25 (weights 3:1)
    out.width = 2 * w;
    out.height = 2 * h;
    out.pixels.resize((size_t)out.width * out.height);
    const int W2 = 2 * w;
    std::vector<uint16_t> rows((size_t)3 * W2);
    std::vector<uint8_t> line(w + 2);
    auto hpass = [&](int y, uint16_t* t) {
        const uint8_t* src = in.row(std::clamp(y, 0, in.height - 1));
        for (int i = 0; i < w + 2; ++i) line[i] = src[std::clamp(x0 + i - 1, 0, in.width - 1)];
        const uint8_t* l = line.data() + 1;
        for (int i = 0; i < w; ++i) {
            t[2 * i] = (uint16_t)(l[i - 1] + 3 * l[i]);
            t[2 * i + 1] = (uint16_t)(3 * l[i] + l[i + 1]);
        }
    };
    uint16_t* r0 = rows.data();
    uint16_t* r1 = r0 + W2;
    uint16_t* r2 = r1 + W2;
    hpass(y0 - 1, r0);
    hpass(y0, r1);
    for (int j = 0; j < h; ++j) {
        hpass(y0 + j + 1, r2);
        uint8_t* o0 = out.pixels.data() + (size_t)(2 * j) * W2;
        uint8_t* o1 = o0 + W2;
        for (int x = 0; x < W2; ++x) {
            o0[x] = (uint8_t)((r0[x] + 3 * r1[x] + 8) >> 4);
            o1[x] = (uint8_t)((3 * r1[x] + r2[x] + 8) >> 4);
        }
        uint16_t* t = r0;
        r0 = r1;
        r1 = r2;
        r2 = t;
    }
}

}  // namespace qrscan
