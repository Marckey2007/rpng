/*
 * rpng: Compares both versions (assembly and C) with libpng, then tries corrupted files.
 *
 * Copyright (c) 2026 Marckey2007
 * SPDX-License-Identifier: Zlib
 *
 * Usage: ./test [files.png...]
 */
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/rpng.h"

int c_get_info(const void *, unsigned, rpng_info *);
int c_decode_linear(const void *, unsigned, void *, int, void *);
int c_decode_swizzled(const void *, unsigned, void *, unsigned, unsigned, void *);

typedef unsigned char u8;
typedef unsigned int u32;
static unsigned long fails, images, broken, broken_ok;
static u32 seed = 1;
static u32 rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }

typedef struct { const u8 *p; size_t n, at; } rd;
static void rd_fn(png_structp s, png_bytep d, size_t n)
{
    rd *r = png_get_io_ptr(s);
    if (n > r->n - r->at) png_error(s, "end");
    memcpy(d, r->p + r->at, n); r->at += n;
}
static void quiet(png_structp s, png_const_charp m) { (void)m; longjmp(png_jmpbuf(s), 1); }
static void quiet_w(png_structp s, png_const_charp m) { (void)s; (void)m; }

/* Decode with libpng to BGRA */
static u32 *reference(const u8 *p, size_t n, u32 *w, u32 *h)
{
    png_structp s = png_create_read_struct(PNG_LIBPNG_VER_STRING, 0, quiet, quiet_w);
    png_infop i = png_create_info_struct(s);
    u32 *volatile px = 0; png_bytep *volatile rows = 0; rd r = { p, n, 0 }; u32 y;
    if (setjmp(png_jmpbuf(s))) { png_destroy_read_struct(&s, &i, 0); free(px); free(rows); return 0; }
    png_set_read_fn(s, &r, rd_fn);
    png_read_info(s, i);
    *w = png_get_image_width(s, i); *h = png_get_image_height(s, i);
    png_set_expand(s); png_set_strip_16(s); png_set_gray_to_rgb(s); png_set_bgr(s);
    png_set_filler(s, 0xff, PNG_FILLER_AFTER);
    png_set_interlace_handling(s);
    png_read_update_info(s, i);
    px = malloc((size_t)*w * *h * 4); rows = malloc(*h * sizeof *rows);
    for (y = 0; y < *h; y++) rows[y] = (u8 *)(px + (size_t)y * *w);
    png_read_image(s, rows);
    png_destroy_read_struct(&s, &i, 0); free(rows);
    return px;
}

/* Memory followed by a protected page */
static u8 *guarded(size_t n, u8 **base, size_t *size)
{
    size_t pages = (n + 4095) / 4096 + 1; u8 *m;
    *size = pages * 4096;
    m = mmap(0, *size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) { perror("mmap"); exit(2); }
    mprotect(m + (pages - 1) * 4096, 4096, PROT_NONE);
    *base = m;
    return m + (pages - 1) * 4096 - n;
}

static u32 morton(u32 x, u32 y, u32 w, u32 h)
{
    u32 o = 0, k = 1, b;
    for (b = 1; b < w || b < h; b <<= 1) {
        if (b < w) { if (x & b) o |= k; k <<= 1; }
        if (b < h) { if (y & b) o |= k; k <<= 1; }
    }
    return o;
}

static void bad(const char *name, const char *what) { fails++; if (fails < 30) printf("FAIL %s: %s\n", name, what); }

static void check(const char *name, const u8 *png, size_t n)
{
    u32 w, h, x, y, tw, th, v; rpng_info in, in2; u32 *ref = reference(png, n, &w, &h);
    int r = rpng_get_info(png, n, &in), k;
    images++;
    if (!ref) { printf("libpng refuses %s\n", name); return; }
    if (w > 4096 || h > 4096) { if (r != RPNG_ERR_SIZE) bad(name, "size"); free(ref); return; }
    if (r || in.width != w || in.height != h) { bad(name, "info"); free(ref); return; }
    c_get_info(png, n, &in2);
    if (in.work_size != in2.work_size) bad(name, "work size");
    for (tw = 1; tw < w; tw *= 2) ;
    for (th = 1; th < h; th *= 2) ;
    if (rnd() % 4 == 0 && tw < 2048) tw *= 2;
    if (rnd() % 4 == 0 && th < 2048) th *= 2;
    for (k = 0; k < 2; k++) {
        u8 *b1, *b2, *b3, *work, *dst; size_t s1, s2, s3; u32 pitch = (w * 4 + 63) & ~63u;
        u8 *file = guarded(n, &b3, &s3);
        memcpy(file, png, n);
        work = guarded(in.work_size, &b1, &s1); memset(work, 0xcd, in.work_size);
        dst = guarded(pitch * h, &b2, &s2); memset(dst, 0x5a, pitch * h);
        r = (k ? c_decode_linear : rpng_decode_linear)(file, n, dst, pitch, work);
        if (r) bad(name, k ? "C: error" : "asm: error");
        else for (y = 0; y < h; y++)
            if (memcmp(dst + y * pitch, ref + (size_t)y * w, w * 4)) { bad(name, k ? "C: pixels" : "asm: pixels"); break; }
            else for (x = w * 4; x < pitch; x++) if (dst[y * pitch + x] != 0x5a) { bad(name, "outside the row"); y = h; break; }
        munmap(b2, s2);
        dst = guarded((size_t)tw * th * 4, &b2, &s2); memset(dst, 0x5a, (size_t)tw * th * 4);
        r = (k ? c_decode_swizzled : rpng_decode_swizzled)(file, n, dst, tw, th, work);
        if (r) bad(name, k ? "C: swizzled error" : "asm: swizzled error");
        else for (y = 0; y < h + 1 && y < th; y++) for (x = 0; x < w + 1 && x < tw; x++) {
            v = ((u32 *)dst)[morton(x, y, tw, th)];
            if (v != ref[(size_t)(y < h ? y : h - 1) * w + (x < w ? x : w - 1)]) { bad(name, k ? "C: swizzled pixels" : "asm: swizzled pixels"); y = h + 1; break; }
        }
        munmap(b1, s1); munmap(b2, s2); munmap(b3, s3);
    }
    free(ref);
}

/* Corrupted files: assembly and C must agree and stay inside the buffers */
static void breakit(const u8 *png, size_t n)
{
    rpng_info in; u8 *b1, *b2, *b3, *file, *work, *dst; size_t s1, s2, s3; u32 i, m = n; int r, r2;
    if (rnd() % 3 == 0) m = rnd() % n;
    file = guarded(m, &b3, &s3); memcpy(file, png, m);
    if (m == n || rnd() % 2) for (i = 1 + rnd() % 6; i && m > 40; i--) file[(rnd() % 3 ? 33 : 8) + rnd() % (m - 33)] = rnd();
    broken++;
    if (!rpng_get_info(file, m, &in) && in.width * in.height < 4000000) {
        u32 pitch = in.width * 4, *a = 0;
        work = guarded(in.work_size, &b1, &s1); memset(work, 0, in.work_size);
        dst = guarded(pitch * in.height, &b2, &s2);
        r = rpng_decode_linear(file, m, dst, pitch, work);
        if (!r) { a = malloc(pitch * in.height); memcpy(a, dst, pitch * in.height); broken_ok++; }
        memset(work, 0, in.work_size);
        r2 = c_decode_linear(file, m, dst, pitch, work);
        if (r != r2) bad("broken", "C and assembly give other results");
        else if (a && memcmp(a, dst, pitch * in.height)) bad("broken", "C and assembly give other pixels");
        free(a); munmap(b1, s1); munmap(b2, s2);
    }
    munmap(b3, s3);
}

typedef struct { u8 *p; size_t n, cap; } wr;
static void wr_fn(png_structp s, png_bytep d, size_t n)
{
    wr *w = png_get_io_ptr(s);
    if (w->n + n > w->cap) w->p = realloc(w->p, w->cap = (w->n + n) * 2);
    memcpy(w->p + w->n, d, n); w->n += n;
}
static void wr_flush(png_structp s) { (void)s; }

static void make(wr *o, char *name)
{
    static const u8 kinds[][2] = { {0,1},{0,2},{0,4},{0,8},{0,16},{2,8},{2,16},{3,1},{3,2},{3,4},{3,8},{4,8},{4,16},{6,8},{6,16},{2,8},{6,8} };
    const u8 *kd = kinds[rnd() % 17]; u32 big = rnd() % 8 == 0, w = 1 + rnd() % (big ? 900 : 70), h = 1 + rnd() % (big ? 400 : 70);
    int lace = rnd() % 4 == 0, look = rnd() % 5, filt = rnd() % 7, lvl = rnd() % 10, strat = rnd() % 5, trns = rnd() % 2; u32 x, y, bytes;
    png_structp s = png_create_write_struct(PNG_LIBPNG_VER_STRING, 0, quiet, quiet_w); png_infop i = png_create_info_struct(s);
    png_bytep *rows; u8 *px; png_color pal[256]; u8 ta[256]; png_color_16 tc;
    if (setjmp(png_jmpbuf(s))) { puts("cannot write"); exit(2); }
    sprintf(name, "type %d depth %d %ux%u lace %d look %d filter %d level %d strat %d trns %d", kd[0], kd[1], w, h, lace, look, filt, lvl, strat, trns);
    o->n = 0; png_set_write_fn(s, o, wr_fn, wr_flush);
    png_set_IHDR(s, i, w, h, kd[1], kd[0], lace, 0, 0);
    if (kd[0] == 3) { int nc = 1 << kd[1]; for (x = 0; x < 256; x++) { pal[x].red = rnd(); pal[x].green = rnd(); pal[x].blue = rnd(); ta[x] = rnd(); } png_set_PLTE(s, i, pal, nc); if (trns) png_set_tRNS(s, i, ta, 1 + rnd() % nc, 0); }
    bytes = png_get_rowbytes(s, i); px = malloc(bytes * h + 1); rows = malloc(h * sizeof *rows);
    for (y = 0; y < h; y++) { rows[y] = px + y * bytes; for (x = 0; x < bytes; x++) rows[y][x] = look == 0 ? rnd() : look == 1 ? x / 3 + y : look == 2 ? (x / 24 ^ y / 8) * 17 : look == 3 ? (rnd() % 16 ? 0 : rnd()) : (x + y) / 5 + rnd() % 4; }
    if (trns && (kd[0] == 0 || kd[0] == 2)) { memset(&tc, 0, sizeof tc); if (kd[1] == 16) { tc.red = px[0] << 8 | px[1]; tc.gray = tc.red; if (kd[0] == 2) { tc.green = px[2] << 8 | px[3]; tc.blue = px[4] << 8 | px[5]; } } else if (kd[0] == 2) { tc.red = px[0]; tc.green = px[1]; tc.blue = px[2]; } else tc.gray = px[0] >> (8 - kd[1]); png_set_tRNS(s, i, 0, 0, &tc); }
    png_set_filter(s, 0, filt < 5 ? filt : filt == 5 ? PNG_ALL_FILTERS : PNG_FILTER_NONE | PNG_FILTER_PAETH);
    png_set_compression_level(s, lvl); png_set_compression_strategy(s, strat);
    if (rnd() % 3) png_set_compression_buffer_size(s, 6 + rnd() % (rnd() % 2 ? 60 : 9000));
    png_write_info(s, i); png_write_image(s, rows); png_write_end(s, 0); png_destroy_write_struct(&s, &i); free(px); free(rows);
}

int main(int c, char **v)
{
    int i, k; wr o = { 0, 0, 0 }; char name[200]; int n = getenv("N") ? atoi(getenv("N")) : 4000;
    if (getenv("SEED")) seed = atoi(getenv("SEED"));     /* to run more in parallel */
    for (i = 0; i < n; i++) { make(&o, name); check(name, o.p, o.n); for (k = 0; k < 10; k++) breakit(o.p, o.n); }
    free(o.p);
    printf("made here: %lu images, %lu broken ones (%lu still decode), %lu failures\n", images, broken, broken_ok, fails);
    images = broken = broken_ok = 0;
    for (i = 1; i < c; i++) {
        FILE *f = fopen(v[i], "rb"); long z; u8 *p;
        if (!f) continue;
        fseek(f, 0, SEEK_END); z = ftell(f); rewind(f); p = malloc(z + 1); z = fread(p, 1, z, f); fclose(f);
        if (z > 8) { check(v[i], p, z); if (z < 300000) for (k = 0; k < 3; k++) breakit(p, z); }
        free(p);
    }
    if (c > 1) printf("files: %lu images, %lu broken ones (%lu still decode), %lu failures in all\n", images, broken, broken_ok, fails);
    return fails != 0;
}
