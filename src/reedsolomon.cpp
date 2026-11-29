// Reed-Solomon errors-and-erasures decoder (Berlekamp-Massey + Forney).
// SPDX-License-Identifier: Apache-2.0
#include "reedsolomon.hpp"

#include <algorithm>
#include <cstring>

namespace qrscan {

namespace {

struct GF256 {
    uint8_t exp[512];
    uint8_t log[256];
    GF256() {
        int x = 1;
        for (int i = 0; i < 255; ++i) {
            exp[i] = (uint8_t)x;
            log[x] = (uint8_t)i;
            x <<= 1;
            if (x & 0x100) x ^= 0x11D;
        }
        for (int i = 255; i < 512; ++i) exp[i] = exp[i - 255];
        log[0] = 0;
    }
    inline uint8_t mul(uint8_t a, uint8_t b) const {
        return (a && b) ? exp[log[a] + log[b]] : 0;
    }
    inline uint8_t div(uint8_t a, uint8_t b) const {
        return a ? exp[log[a] + 255 - log[b]] : 0;
    }
    inline uint8_t pow(int e) const {  // alpha^e, e may be negative
        e %= 255;
        if (e < 0) e += 255;
        return exp[e];
    }
};

const GF256& gf() {
    static const GF256 g;
    return g;
}

// Evaluate polynomial (coefficients low -> high degree) at x.
inline uint8_t polyEval(const uint8_t* p, int len, uint8_t x, const GF256& g) {
    uint8_t r = 0;
    for (int i = len - 1; i >= 0; --i) r = g.mul(r, x) ^ p[i];
    return r;
}

constexpr int kMax = 256;

}  // namespace

void rsEncode(const uint8_t* data, int k, int ecCount, uint8_t* parity) {
    const GF256& g = gf();
    // generator polynomial, high -> low coefficients, gen[0] = 1
    uint8_t gen[kMax] = {1};
    int glen = 1;
    for (int i = 0; i < ecCount; ++i) {
        // multiply by (x - alpha^i)
        uint8_t a = g.pow(i);
        gen[glen] = 0;
        for (int j = glen; j > 0; --j) gen[j] ^= g.mul(gen[j - 1], a);
        ++glen;
    }
    std::memset(parity, 0, ecCount);
    for (int i = 0; i < k; ++i) {
        uint8_t coef = data[i] ^ parity[0];
        std::memmove(parity, parity + 1, ecCount - 1);
        parity[ecCount - 1] = 0;
        if (coef)
            for (int j = 0; j < ecCount; ++j) parity[j] ^= g.mul(gen[j + 1], coef);
    }
}

int rsDecode(uint8_t* data, int n, int ecCount, const int* erasures, int numErasures,
             int maxErrata) {
    const GF256& g = gf();
    if (n <= 0 || n > 255 || ecCount <= 0 || ecCount >= n) return -1;
    if (maxErrata > ecCount) maxErrata = ecCount;

    // Syndromes S_j = r(alpha^j), j = 0..ec-1
    uint8_t S[kMax];
    bool allZero = true;
    for (int j = 0; j < ecCount; ++j) {
        uint8_t a = g.pow(j), s = 0;
        for (int i = 0; i < n; ++i) s = g.mul(s, a) ^ data[i];
        S[j] = s;
        allZero &= (s == 0);
    }
    if (allZero) return 0;

    if (numErasures > maxErrata) numErasures = maxErrata;
    int f = numErasures;

    // Erasure locator Gamma(x) = prod (1 + X_k x)
    uint8_t Gamma[kMax] = {1};
    int gLen = 1;
    for (int k = 0; k < f; ++k) {
        int idx = erasures[k];
        if (idx < 0 || idx >= n) return -1;
        uint8_t X = g.pow(n - 1 - idx);
        Gamma[gLen] = 0;
        for (int j = gLen; j > 0; --j) Gamma[j] ^= g.mul(Gamma[j - 1], X);
        ++gLen;
    }

    // Forney syndromes T(x) = Gamma(x) S(x) mod x^ec
    uint8_t T[kMax];
    for (int j = 0; j < ecCount; ++j) {
        uint8_t t = 0;
        for (int i = 0; i < gLen && i <= j; ++i) t ^= g.mul(Gamma[i], S[j - i]);
        T[j] = t;
    }

    // Berlekamp-Massey on s_i = T_{f+i}
    int N = ecCount - f;
    uint8_t C[kMax] = {1}, B[kMax] = {1}, Tmp[kMax];
    int L = 0, m = 1;
    uint8_t b = 1;
    int cLen = 1, bLen = 1;
    for (int r = 0; r < N; ++r) {
        uint8_t d = T[f + r];
        for (int i = 1; i <= L && i < cLen; ++i) d ^= g.mul(C[i], T[f + r - i]);
        if (d == 0) {
            ++m;
            continue;
        }
        uint8_t coef = g.div(d, b);
        if (2 * L <= r) {
            std::memcpy(Tmp, C, cLen);
            int tLen = cLen;
            int newLen = std::max(cLen, bLen + m);
            for (int i = cLen; i < newLen; ++i) C[i] = 0;
            for (int i = 0; i < bLen; ++i) C[i + m] ^= g.mul(coef, B[i]);
            cLen = newLen;
            L = r + 1 - L;
            std::memcpy(B, Tmp, tLen);
            bLen = tLen;
            b = d;
            m = 1;
        } else {
            int newLen = std::max(cLen, bLen + m);
            for (int i = cLen; i < newLen; ++i) C[i] = 0;
            for (int i = 0; i < bLen; ++i) C[i + m] ^= g.mul(coef, B[i]);
            cLen = newLen;
            ++m;
        }
    }
    while (cLen > 1 && C[cLen - 1] == 0) --cLen;
    if (cLen - 1 != L) return -1;
    if (2 * L + f > maxErrata) return -1;

    // Errata locator Psi = Lambda * Gamma
    uint8_t Psi[kMax];
    int pLen = cLen + gLen - 1;
    std::memset(Psi, 0, pLen);
    for (int i = 0; i < cLen; ++i)
        for (int j = 0; j < gLen; ++j) Psi[i + j] ^= g.mul(C[i], Gamma[j]);

    // Errata evaluator Omega = S * Psi mod x^ec
    uint8_t Omega[kMax];
    for (int j = 0; j < ecCount; ++j) {
        uint8_t o = 0;
        for (int i = 0; i < pLen && i <= j; ++i) o ^= g.mul(Psi[i], S[j - i]);
        Omega[j] = o;
    }

    // Formal derivative of Psi
    uint8_t dPsi[kMax];
    int dLen = pLen > 1 ? pLen - 1 : 1;
    for (int i = 0; i < dLen; ++i) dPsi[i] = ((i + 1) & 1) ? Psi[i + 1] : 0;
    if (pLen <= 1) dPsi[0] = 0;

    // Chien search + Forney
    int roots = 0;
    int pos[kMax];
    uint8_t mag[kMax];
    for (int idx = 0; idx < n; ++idx) {
        int deg = n - 1 - idx;
        uint8_t Xinv = g.pow(-deg);
        if (polyEval(Psi, pLen, Xinv, g) != 0) continue;
        uint8_t num = polyEval(Omega, ecCount, Xinv, g);
        uint8_t den = polyEval(dPsi, dLen, Xinv, g);
        if (den == 0) return -1;
        uint8_t X = g.pow(deg);
        pos[roots] = idx;
        mag[roots] = g.mul(X, g.div(num, den));
        ++roots;
    }
    if (roots != pLen - 1) return -1;

    int changed = 0;
    for (int k = 0; k < roots; ++k) {
        if (mag[k]) {
            data[pos[k]] ^= mag[k];
            ++changed;
        }
    }
    // Verify
    for (int j = 0; j < ecCount; ++j) {
        uint8_t a = g.pow(j), s = 0;
        for (int i = 0; i < n; ++i) s = g.mul(s, a) ^ data[i];
        if (s) {
            for (int k = 0; k < roots; ++k) data[pos[k]] ^= mag[k];  // undo
            return -1;
        }
    }
    return changed;
}

}  // namespace qrscan
