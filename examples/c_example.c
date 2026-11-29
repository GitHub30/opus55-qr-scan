/* Minimal C usage example: decode a binary PGM (P5) file.
 *   cc -std=c99 examples/c_example.c -Iinclude -Lbuild -lqrscan -lstdc++ -lm
 */
#include <stdio.h>
#include <stdlib.h>

#include "qrscan/qrscan.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s image.pgm\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    int w, h, maxv;
    if (!f || fscanf(f, "P5 %d %d %d", &w, &h, &maxv) != 3 || maxv != 255) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 1;
    }
    fgetc(f);
    unsigned char *pix = (unsigned char *)malloc((size_t)w * h);
    if (fread(pix, 1, (size_t)w * h, f) != (size_t)w * h) return 1;
    fclose(f);

    qrscan_options opt;
    qrscan_default_options(&opt);
    qrscan_results *res = qrscan_decode_gray(pix, w, h, w, &opt);
    int n = qrscan_results_count(res);
    for (int i = 0; i < n; ++i) {
        const qrscan_result *r = qrscan_results_get(res, i);
        printf("%s v%d-%c: %s\n", r->format == QRSCAN_FORMAT_QR ? "QR" : "MicroQR", r->version,
               r->ec_level, r->text);
    }
    qrscan_results_free(res);
    free(pix);
    return n > 0 ? 0 : 1;
}
