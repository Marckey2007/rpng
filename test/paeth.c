/*
 * rpng: Checks the assembly Paeth against the standard one for all 2^24 values.
 *
 * Copyright (c) 2026 Marckey2007
 * SPDX-License-Identifier: Zlib
 */
#include <stdio.h>
#include <stdlib.h>
typedef unsigned char u8;
typedef unsigned int u32;
void rpng_unfilter4(u8 *d, const u8 *s, const u8 *p, u32 n, u32 type);
void rpng_end(void);
int main(void)
{
    static u8 d[64], s[64], p[64]; int a, b, c, k, bad = 0;
    for (a = 0; a < 256; a++) for (c = 0; c < 256; c++) for (b = 0; b < 256; b += 4) {
        for (k = 0; k < 4; k++) { p[k] = c; p[4 + k] = b + k; s[k] = a - c; }   /* the first pixel is predicted from above */
        rpng_unfilter4(d, s, p, 2, 4);
        for (k = 0; k < 4; k++) {
            int B = b + k, pa = abs(B - c), pb = abs(a - c), pc = abs(a + B - 2 * c);
            if (d[4 + k] != (pa <= pb && pa <= pc ? a : pb <= pc ? B : c)) bad++;
        }
    }
    rpng_end(); printf("paeth: %d wrong of 16777216\n", bad); return bad != 0;
}
