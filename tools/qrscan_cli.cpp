// qrscan command line tool: decode PGM / PPM images.
//   qrscan [--fast|--thorough] [--repeat N] image.pgm ...
// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "qrscan/qrscan.hpp"

namespace {

bool readToken(std::istream& in, std::string& tok) {
    tok.clear();
    char c;
    while (in.get(c)) {
        if (c == '#') {
            std::string dummy;
            std::getline(in, dummy);
            continue;
        }
        if (std::isspace((unsigned char)c)) {
            if (!tok.empty()) return true;
            continue;
        }
        tok.push_back(c);
    }
    return !tok.empty();
}

bool loadPnm(const char* path, std::vector<uint8_t>& gray, int& w, int& h) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string magic, sw, sh, smax;
    if (!readToken(in, magic) || !readToken(in, sw) || !readToken(in, sh) || !readToken(in, smax))
        return false;
    w = std::stoi(sw);
    h = std::stoi(sh);
    if (std::stoi(smax) != 255 || w <= 0 || h <= 0) return false;
    int ch = magic == "P5" ? 1 : magic == "P6" ? 3 : 0;
    if (!ch) return false;
    std::vector<uint8_t> raw((size_t)w * h * ch);
    in.read((char*)raw.data(), raw.size());
    if ((size_t)in.gcount() != raw.size()) return false;
    gray.resize((size_t)w * h);
    if (ch == 1) {
        gray = std::move(raw);
    } else {
        for (size_t i = 0; i < gray.size(); ++i)
            gray[i] = (uint8_t)((raw[3 * i] * 77 + raw[3 * i + 1] * 150 + raw[3 * i + 2] * 29 + 128) >> 8);
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    qrscan::Options opt;
    int repeat = 1;
    bool useMin = false, quiet = false;
    std::vector<const char*> files;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--fast"))
            opt.effort = qrscan::Effort::Fast;
        else if (!std::strcmp(argv[i], "--thorough"))
            opt.effort = qrscan::Effort::Thorough;
        else if (!std::strcmp(argv[i], "--no-invert"))
            opt.tryInvert = false;
        else if (!std::strcmp(argv[i], "--qr"))
            opt.formats = qrscan::QR;
        else if (!std::strcmp(argv[i], "--micro"))
            opt.formats = qrscan::MicroQR;
        else if (!std::strcmp(argv[i], "--min"))
            useMin = true;
        else if (!std::strcmp(argv[i], "--quiet"))
            quiet = true;
        else if (!std::strcmp(argv[i], "--repeat") && i + 1 < argc)
            repeat = std::max(1, std::atoi(argv[++i]));
        else if (!std::strcmp(argv[i], "--version")) {
            std::printf("qrscan %s\n", qrscan::versionString());
            return 0;
        } else
            files.push_back(argv[i]);
    }
    if (files.empty()) {
        std::fprintf(stderr,
                     "usage: qrscan [--fast|--thorough] [--qr|--micro] [--no-invert] [--repeat N] "
                     "image.pgm|ppm ...\n");
        return 2;
    }
    int failures = 0;
    double sumMs = 0;
    for (const char* f : files) {
        std::vector<uint8_t> gray;
        int w, h;
        if (!loadPnm(f, gray, w, h)) {
            std::fprintf(stderr, "%s: cannot read (binary PGM/PPM expected)\n", f);
            ++failures;
            continue;
        }
        std::vector<qrscan::Result> res;
        double total = 0, best = 1e30;
        for (int r = 0; r < repeat; ++r) {
            auto t0 = std::chrono::steady_clock::now();
            res = qrscan::decode(gray.data(), w, h, w, opt);
            auto t1 = std::chrono::steady_clock::now();
            double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            total += ms;
            best = std::min(best, ms);
        }
        double ms = useMin ? best : total / repeat;
        sumMs += ms;
        std::printf("%s: %zu symbol(s), %.3f ms\n", f, res.size(), ms);
        if (quiet) continue;
        for (const auto& r : res) {
            std::printf("  %s %s%d-%c mask=%d%s%s ec=%d module=%.2fpx  [%.1f,%.1f %.1f,%.1f %.1f,%.1f %.1f,%.1f]\n",
                        r.format == qrscan::QR ? "QR" : "MicroQR", r.format == qrscan::QR ? "v" : "M",
                        r.version, r.ecLevel, r.mask, r.mirrored ? " mirrored" : "",
                        r.inverted ? " inverted" : "", r.errorsCorrected, r.moduleSize, r.corners[0].x,
                        r.corners[0].y, r.corners[1].x, r.corners[1].y, r.corners[2].x, r.corners[2].y,
                        r.corners[3].x, r.corners[3].y);
            std::printf("  text: %s\n", r.text.c_str());
        }
        if (res.empty()) ++failures;
    }
    if (files.size() > 1) std::printf("total %.3f ms over %zu files\n", sumMs, files.size());
    return failures ? 1 : 0;
}
