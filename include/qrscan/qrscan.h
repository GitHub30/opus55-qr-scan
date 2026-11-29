/*
 * qrscan - fast, accurate QR Code / Micro QR Code reader
 *
 * C API.  All functions are thread-safe as long as each call uses its own
 * result object.  Images are 8-bit grayscale, row-major, with an arbitrary
 * stride (bytes between rows).
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef QRSCAN_H
#define QRSCAN_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(QRSCAN_BUILD_SHARED)
#define QRSCAN_API __declspec(dllexport)
#elif defined(__GNUC__)
#define QRSCAN_API __attribute__((visibility("default")))
#else
#define QRSCAN_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Symbologies (bit mask). */
#define QRSCAN_FORMAT_QR 1      /* QR Code Model 2, versions 1-40     */
#define QRSCAN_FORMAT_MICROQR 2 /* Micro QR Code, M1-M4               */
#define QRSCAN_FORMAT_ALL 3

/* Effort levels. */
#define QRSCAN_EFFORT_FAST 0     /* single pass, for video streams      */
#define QRSCAN_EFFORT_NORMAL 1   /* default: fall-backs when nothing found */
#define QRSCAN_EFFORT_THOROUGH 2 /* every fall-back, slowest            */

typedef struct qrscan_options {
    int formats;     /* QRSCAN_FORMAT_* bit mask (default: ALL)            */
    int effort;      /* QRSCAN_EFFORT_* (default: NORMAL)                  */
    int try_invert;  /* also look for light-on-dark symbols (default: 1)   */
    int max_symbols; /* stop after this many symbols, 0 = no limit         */
} qrscan_options;

typedef struct qrscan_point {
    float x, y;
} qrscan_point;

typedef struct qrscan_result {
    int format;         /* QRSCAN_FORMAT_QR or QRSCAN_FORMAT_MICROQR          */
    int version;        /* 1..40 (QR) or 1..4 (Micro QR M1..M4)               */
    char ec_level;      /* 'L','M','Q','H'; 'D' for M1 (detection only)       */
    int mask;           /* data mask pattern                                  */
    int mirrored;       /* symbol was mirrored                                */
    int inverted;       /* light-on-dark                                      */
    qrscan_point corners[4]; /* top-left, top-right, bottom-right, bottom-left */
    const char *text;   /* UTF-8 text, NUL terminated                         */
    size_t text_len;
    const uint8_t *bytes; /* raw payload bytes (all segments concatenated)    */
    size_t bytes_len;
    int eci;            /* first ECI assignment number, -1 if none            */
    int sa_index;       /* structured append: symbol index, -1 if none        */
    int sa_count;       /* structured append: total symbols                   */
    int sa_parity;      /* structured append: parity byte                     */
    int errors_corrected; /* number of codewords repaired by Reed-Solomon     */
    float module_size;  /* average module size in pixels                      */
} qrscan_result;

typedef struct qrscan_results qrscan_results;

QRSCAN_API void qrscan_default_options(qrscan_options *opt);

/* Decode all symbols in an 8-bit grayscale image.  Returns NULL only on
 * allocation failure.  Free the result with qrscan_results_free(). */
QRSCAN_API qrscan_results *qrscan_decode_gray(const uint8_t *data, int width, int height,
                                              int stride, const qrscan_options *opt);

QRSCAN_API int qrscan_results_count(const qrscan_results *res);
QRSCAN_API const qrscan_result *qrscan_results_get(const qrscan_results *res, int index);
QRSCAN_API void qrscan_results_free(qrscan_results *res);

QRSCAN_API const char *qrscan_version_string(void);

#ifdef __cplusplus
}
#endif

#endif /* QRSCAN_H */
