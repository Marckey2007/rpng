/*
 * rpng: A PNG decoder for the original Xbox.
 *
 * Copyright (c) 2026 Marckey2007
 * SPDX-License-Identifier: Zlib
 *
 * Decodes into an A8R8G8B8 texture, linear or swizzled. It's thread safe as long as each
 * thread has its own work memory.
 */
#ifndef RPNG_H
#define RPNG_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct rpng_info {
    unsigned width, height;
    int has_alpha;              /* 0: alpha is always 255 */
    unsigned work_size;         /* bytes of work memory needed */
} rpng_info;

enum {
    RPNG_OK = 0,
    RPNG_ERR_FORMAT = -1,       /* not a PNG or corrupted */
    RPNG_ERR_TRUNCATED = -2,    /* rows before the cut are still drawn */
    RPNG_ERR_SIZE = -3          /* over 4096x4096 or doesn't fit the texture */
};

/* Reads the header only */
int rpng_get_info(const void *png, unsigned png_size, rpng_info *info);

/* Linear (D3DFMT_LIN_A8R8G8B8). dst and pitch (in bytes) should be multiples of 8 */
int rpng_decode_linear(const void *png, unsigned png_size, void *dst, int pitch, void *work);

/*
 * Swizzled (D3DFMT_A8R8G8B8). tex_w and tex_h must be powers of two that fit the image, which
 * goes in the top left corner. Its last column and row are repeated once for bilinear filtering.
 * dst should be a multiple of 8.
 */
int rpng_decode_swizzled(const void *png, unsigned png_size, void *dst,
                         unsigned tex_w, unsigned tex_h, void *work);

#ifdef __cplusplus
}
#endif
#endif
