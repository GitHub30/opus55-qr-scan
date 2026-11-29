// Grid decoder test: ideal module matrices produced by segno (tests/gen_grid_vectors.py).
#include <cstdio>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>

#include "../src/gridcodec.hpp"

using namespace qrscan;

static std::string unhex(const std::string& h) {
    std::string s;
    for (size_t i = 0; i + 1 < h.size(); i += 2) s.push_back((char)std::stoi(h.substr(i, 2), nullptr, 16));
    return s;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_grid vectors.txt\n");
        return 2;
    }
    std::ifstream in(argv[1]);
    std::string line;
    int total = 0, ok = 0, okNoisy = 0, okMirror = 0;
    std::mt19937 rng(42);
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::istringstream hs(line);
        char type;
        int version, dim;
        hs >> type >> version >> dim;
        std::vector<std::string> rows(dim);
        for (int i = 0; i < dim; ++i) std::getline(in, rows[i]);
        std::string hex;
        std::getline(in, hex);
        std::string expect = unhex(hex);
        ++total;

        ModuleGrid g;
        g.reset(dim);
        for (int y = -1; y <= dim; ++y)
            for (int x = -1; x <= dim; ++x) g.at(x, y) = 230.f;
        for (int y = 0; y < dim; ++y)
            for (int x = 0; x < dim; ++x) {
                int nib = std::stoi(rows[y].substr(x / 4, 1), nullptr, 16);
                bool dark = (nib >> (3 - x % 4)) & 1;
                g.at(x, y) = dark ? 25.f : 230.f;
            }

        auto run = [&](const ModuleGrid& grid, GridResult& r) {
            GridStatus st = type == 'Q' ? decodeQrGrid(grid, version, 0, r) : decodeMqrGrid(grid, version, 0, r);
            return st == GridStatus::Ok && r.content.text == expect;
        };
        GridResult r;
        if (run(g, r)) {
            ++ok;
        } else {
            std::printf("FAIL clean %c%d dim=%d expect='%s' got='%s'\n", type, version, dim, expect.c_str(),
                        r.content.text.c_str());
        }
        // mirrored (transposed) grid
        ModuleGrid gm = g;
        for (int y = 0; y < dim; ++y)
            for (int x = 0; x < dim; ++x) gm.at(x, y) = g.at(y, x);
        GridResult rm;
        if (run(gm, rm) && rm.mirrored) ++okMirror;
        else std::printf("FAIL mirror %c%d\n", type, version);

        // noisy: flip a few data modules (well within EC capacity), with low-confidence values
        ModuleGrid gn = g;
        int flips = type == 'Q' ? std::max(1, dim / 10) : 1;
        if (type == 'M' && version == 1) flips = 0;
        std::uniform_int_distribution<int> U(9, dim - 1);
        for (int i = 0; i < flips; ++i) {
            int x = U(rng), y = U(rng);
            gn.at(x, y) = gn.at(x, y) < 128 ? 140.f : 115.f;
        }
        GridResult rn;
        if (run(gn, rn)) ++okNoisy;
        else std::printf("FAIL noisy %c%d flips=%d\n", type, version, flips);
    }
    std::printf("grid test: clean %d/%d, mirrored %d/%d, noisy %d/%d\n", ok, total, okMirror, total, okNoisy,
                total);
    return (ok == total && okMirror == total && okNoisy == total) ? 0 : 1;
}
