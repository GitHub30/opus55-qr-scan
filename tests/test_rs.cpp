// Reed-Solomon errors-and-erasures decoder test.
#include <algorithm>
#include <cstdio>
#include <random>
#include <vector>

#include "../src/reedsolomon.hpp"

using namespace qrscan;

int main() {
    std::mt19937 rng(7);
    int fails = 0, cases = 0;
    for (int trial = 0; trial < 20000; ++trial) {
        int ec = 2 + rng() % 29;
        int k = 1 + rng() % (200 - ec);
        int n = k + ec;
        std::vector<uint8_t> msg(n);
        for (int i = 0; i < k; ++i) msg[i] = rng() & 0xFF;
        rsEncode(msg.data(), k, ec, msg.data() + k);
        // choose erasures f and errors e with 2e + f <= ec
        int f = rng() % (ec + 1);
        int e = (ec - f) / 2 > 0 ? rng() % ((ec - f) / 2 + 1) : 0;
        std::vector<int> pos(n);
        for (int i = 0; i < n; ++i) pos[i] = i;
        std::shuffle(pos.begin(), pos.end(), rng);
        std::vector<uint8_t> rx = msg;
        std::vector<int> er(pos.begin(), pos.begin() + f);
        for (int i = 0; i < f + e; ++i) rx[pos[i]] ^= (i < f ? rng() & 0xFF : 1 + rng() % 255);
        int r = rsDecode(rx.data(), n, ec, er.data(), f, ec);
        ++cases;
        if (r < 0 || rx != msg) {
            if (++fails < 10) std::printf("fail: n=%d ec=%d f=%d e=%d r=%d\n", n, ec, f, e, r);
        }
    }
    // uncorrectable patterns must not crash and should be mostly rejected
    int rejected = 0, total = 0;
    for (int trial = 0; trial < 2000; ++trial) {
        int ec = 10, k = 30, n = k + ec;
        std::vector<uint8_t> msg(n);
        for (int i = 0; i < k; ++i) msg[i] = rng() & 0xFF;
        rsEncode(msg.data(), k, ec, msg.data() + k);
        for (int i = 0; i < 12; ++i) msg[rng() % n] ^= 1 + rng() % 255;
        ++total;
        if (rsDecode(msg.data(), n, ec, nullptr, 0, ec) < 0) ++rejected;
    }
    std::printf("RS: %d/%d corrected, %d/%d uncorrectable rejected\n", cases - fails, cases, rejected,
                total);
    return fails == 0 && rejected > total * 9 / 10 ? 0 : 1;
}
