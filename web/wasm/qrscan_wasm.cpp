// WebAssembly entry points for the browser app (WASI reactor, no Emscripten).
//
//   qs_alloc(n)                      -> pointer to n bytes in linear memory
//   qs_free(p)
//   qs_decode(gray, w, h, effort)    -> pointer to a NUL-terminated JSON array
//   qs_decode_rgba(rgba, w, h, effort)  same, from RGBA pixels (converted in place)
//
// The JSON buffer stays valid until the next qs_decode call.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>

#include "qrscan/qrscan.hpp"

// Built without exceptions: allocation failure aborts instead of throwing, which also
// keeps libc++abi's exception machinery out of the module.
void* operator new(std::size_t n) {
    if (void* p = std::malloc(n ? n : 1)) return p;
    std::abort();
}
void* operator new[](std::size_t n) { return operator new(n); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return std::malloc(n ? n : 1); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return std::malloc(n ? n : 1); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

// libc++'s throw helpers (bad_alloc, length_error, ...) still reference these.
extern "C" void* __cxa_allocate_exception(std::size_t) noexcept { std::abort(); }
extern "C" void __cxa_throw(void*, void*, void (*)(void*)) { std::abort(); }

namespace {

std::string g_out;

void appendEscaped(std::string& o, const std::string& s) {
    o += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o += (char)c;  // UTF-8 passes through
                }
        }
    }
    o += '"';
}

}  // namespace

extern "C" {

__attribute__((export_name("qs_alloc"))) void* qs_alloc(int n) { return std::malloc(n > 0 ? n : 1); }

__attribute__((export_name("qs_free"))) void qs_free(void* p) { std::free(p); }

const char* qs_decode(const uint8_t* gray, int w, int h, int effort);

// RGBA (canvas ImageData) in place to luminance (BT.601, integer), then decode.
// The first w*h bytes of the buffer are overwritten with the grey image.
__attribute__((export_name("qs_decode_rgba"))) const char* qs_decode_rgba(uint8_t* rgba, int w, int h,
                                                                         int effort) {
    const size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t* p = rgba + 4 * i;
        rgba[i] = (uint8_t)((77 * p[0] + 150 * p[1] + 29 * p[2] + 128) >> 8);
    }
    return qs_decode(rgba, w, h, effort);
}

__attribute__((export_name("qs_decode"))) const char* qs_decode(const uint8_t* gray, int w, int h,
                                                               int effort) {
    qrscan::Options opt;
    opt.effort = effort <= 0 ? qrscan::Effort::Fast : effort >= 2 ? qrscan::Effort::Thorough
                                                                  : qrscan::Effort::Normal;
    std::vector<qrscan::Result> res = qrscan::decode(gray, w, h, w, opt);
    g_out.clear();
    g_out += '[';
    char num[64];
    for (size_t i = 0; i < res.size(); ++i) {
        const qrscan::Result& r = res[i];
        if (i) g_out += ',';
        g_out += "{\"text\":";
        appendEscaped(g_out, r.text);
        g_out += ",\"format\":";
        g_out += r.format == qrscan::MicroQR ? "\"MicroQR\"" : "\"QR\"";
        std::snprintf(num, sizeof num, ",\"version\":%d,\"ec\":\"%c\",\"corners\":[", r.version, r.ecLevel);
        g_out += num;
        for (int k = 0; k < 4; ++k) {
            std::snprintf(num, sizeof num, "%s%.1f,%.1f", k ? "," : "", r.corners[k].x, r.corners[k].y);
            g_out += num;
        }
        g_out += "]}";
    }
    g_out += ']';
    return g_out.c_str();
}

}  // extern "C"
