/* rpng: A PNG decoder for the original Xbox.
 *
 * Copyright (c) 2026 Marckey2007
 * SPDX-License-Identifier: Zlib
 * 
 * The following code unpacks data into windows of 64KB that stay in L2 cache, avoiding the
 * unpacked image to go into RAM as a whole.
 *
 * The inner loops are in rpng_x86.asm. RPNG_NO_ASM takes the C ones below instead, which
 * are slower, but achieve the same results.
 */
#include "rpng.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;

#if defined(_MSC_VER) && !defined(__clang__)
#define CDECL __cdecl
#elif defined(__GNUC__) && defined(__i386__)
#define CDECL __attribute__((cdecl))
#else
#define CDECL
#endif

#ifndef RPNG_LITBITS
#define RPNG_LITBITS 10         /* rpng_x86.asm must be built with the same */
#endif
#define DISTBITS 8
#if RPNG_LITBITS == 9
#define LITN 864
#elif RPNG_LITBITS == 10
#define LITN 1344
#else
#define LITN 2352
#endif
#define DISTN 416

#ifndef RPNG_STEP
#define RPNG_STEP 32768u        /* the window moves back after X output */
#endif
#define HISTORY 32768u
#define SLACK 320u              /* the inner loop may write this far past its limit */
#define MAXDIM 4096u

/*
 * Table entries:
 * - Literals: bits 0-7 bits used, 8-15 and 16-23 one or two bytes, 24-30 how many
 * - Others have bit 31: bits 0-7 code length, 8-15 extra bits, 16+ base value
 */
#define E_LEN  0x80000000u
#define E_SPEC 0x40000000u      /* with bit 31: end, bad or a second table */
#define E_EOB  0x20000000u
#define E_BAD  0x10000000u
#define E_DSUB 0x80000000u      /* distance table */
#define E_DBAD 0x40000000u

/* rpng_x86.asm depends on this layout */
typedef struct fast {
    const u8 *in, *in_lim;
    u8 *out, *out_lim;
    u32 bits, cnt;
    u8 *base;
    u32 save;
    u32 mask[32];
    u32 lit[LITN];
    u32 dist[DISTN];
} fast;

#ifdef RPNG_NO_ASM
static void unfilter_c(u8 *d, const u8 *s, const u8 *p, u32 n, u32 bpp, u32 type);
#else
#ifdef __cplusplus
extern "C" {
#endif
int  CDECL rpng_inflate_fast(fast *f);  /* 0: a limit is reached, 1: end of block, -1: bad */
/* n pixels of 3 or 4 bytes to pixels of 4. Rows are 8-byte aligned */
void CDECL rpng_unfilter3(u8 *d, const u8 *s, const u8 *p, u32 n, u32 type);
void CDECL rpng_unfilter4(u8 *d, const u8 *s, const u8 *p, u32 n, u32 type);
void CDECL rpng_up(u8 *d, const u8 *s, const u8 *p, u32 n);     /* n bytes */
void CDECL rpng_emit(void *d, const u32 *s, u32 n, u32 alpha);
void CDECL rpng_emit_swz(void *d, const u32 *const *rows, u32 blocks, u32 mask, u32 alpha);
void CDECL rpng_move(void *d, const void *s, u32 n);            /* n is rounded up to 32 */
void CDECL rpng_palette(u32 *d, const u8 *s, u32 n, const u32 *pal);
void CDECL rpng_end(void);
#ifdef __cplusplus
}
#endif
#endif

typedef struct ctx {
    fast f;                     /* must stay first */
    /* Input: rest of the file after the current IDAT */
    const u8 *file, *file_end;
    u8 *buf, *buf_end;
    const u8 *rd;               /* first byte not yet unfiltered */
    /* Image */
    u32 w, h, depth, type, bits_pp, bpp, alpha, lace;
    u32 pass, pw, ph, y, rowbytes;
    u32 *row[4];
    u8 *raw[2];
    u32 *full;
    /* Output */
    u8 *dst;
    s32 pitch;
    u32 tw, th, mx, my, swz;
    int fixed, done;
    u8 lens[320];
    u32 pal[256];
    u32 key[3];
    int has_key;
} ctx;

static const u8 lace_x0[7] = { 0, 4, 0, 2, 0, 1, 0 }, lace_y0[7] = { 0, 0, 4, 0, 2, 0, 1 };
static const u8 lace_dx[7] = { 8, 8, 4, 4, 2, 2, 1 }, lace_dy[7] = { 8, 8, 8, 4, 4, 2, 2 };

/* Length and distance codes as entries: extra bits << 8 | base << 16 */
#define L(b, x) (E_LEN | (x) << 8 | (u32)(b) << 16)
#define LBAD (E_LEN | E_SPEC | E_BAD)
static const u32 len_ent[32] = {
    E_LEN | E_SPEC | E_EOB,
    L(3,0), L(4,0), L(5,0), L(6,0), L(7,0), L(8,0), L(9,0), L(10,0), L(11,1), L(13,1),
    L(15,1), L(17,1), L(19,2), L(23,2), L(27,2), L(31,2), L(35,3), L(43,3), L(51,3), L(59,3),
    L(67,4), L(83,4), L(99,4), L(115,4), L(131,5), L(163,5), L(195,5), L(227,5), L(258,0),
    LBAD, LBAD
};
#undef L
#define D(b, x) ((x) << 8 | (u32)(b) << 16)
#define DBAD (E_DSUB | E_DBAD)
static const u32 dist_ent[32] = {
    D(1,0), D(2,0), D(3,0), D(4,0), D(5,1), D(7,1), D(9,2), D(13,2), D(17,3), D(25,3),
    D(33,4), D(49,4), D(65,5), D(97,5), D(129,6), D(193,6), D(257,7), D(385,7), D(513,8),
    D(769,8), D(1025,9), D(1537,9), D(2049,10), D(3073,10), D(4097,11), D(6145,11),
    D(8193,12), D(12289,12), D(16385,13), D(24577,13), DBAD, DBAD
};
#undef D

static u32 be32(const u8 *p)
{
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

static void copy_bytes(u8 *d, const u8 *s, u32 n)
{
    while (n--) *d++ = *s++;
}

static void clear(void *d, u32 n)
{
    u32 *p = (u32 *)d;
    for (n = (n + 3) / 4; n; n--) *p++ = 0;
}

/* HUFFMAN TABLES */

static u32 entry_of(u32 sym, int dist)
{
    if (dist) return dist_ent[sym];
    return sym < 256 ? 1u << 24 | sym << 8 : len_ent[sym - 256];
}

/* Next code of the same length, bit-reversed */
#define NEXT(code, len) do { u32 b_ = 1u << ((len) - 1); \
    while ((code) & b_) b_ >>= 1; \
    (code) = ((code) & (b_ - 1)) | b_; } while (0)

static int build(u32 *tab, u32 root, u32 limit, const u8 *lens, u32 n, int dist)
{
    u16 count[16], offs[17], sorted[320];
    const u16 *sp = sorted;
    u32 i, len, code = 0, size, left, used = 0, c, bad = dist ? DBAD : LBAD;

    for (i = 0; i < 16; i++) count[i] = 0;
    for (i = 0; i < n; i++) count[lens[i]]++;
    offs[1] = 0;
    for (i = 1; i < 16; i++) offs[i + 1] = (u16)(offs[i] + count[i]);
    for (i = 0; i < n; i++) if (lens[i]) sorted[offs[lens[i]]++] = (u16)i;
    left = 1;
    for (i = 1; i < 16; i++) {
        left <<= 1;
        if (count[i] > left) return 0;
        left -= count[i];
        used += count[i];
    }
    if (left) {                 /* incomplete: only valid with one 1-bit code or none */
        if (used > 1 || (used == 1 && count[1] != 1)) return 0;
        for (i = 0; i < 1u << root; i++) tab[i] = bad + 1;
        if (used) {
            c = entry_of(sorted[0], dist) + 1;
            for (i = 0; i < 1u << root; i += 2) tab[i] = c;
        }
        return 1;
    }

    len = 1;
    while (!(c = count[len])) len++;
    size = 1u << len;
    while (len <= root) {       /* fill this length, double the table for the next */
        do {
            tab[code] = entry_of(*sp++, dist) + len;
            if (code == size - 1) {
                for (; size < 1u << root; size *= 2)
                    for (i = 0; i < size; i++) tab[size + i] = tab[i];
                return 1;
            }
            NEXT(code, len);
        } while (--c);
        do {
            if (++len <= root) {
                for (i = 0; i < size; i++) tab[size + i] = tab[i];
                size *= 2;
            }
        } while (!(c = count[len]));
    }
    {                           /* second tables for codes longer than root */
        u32 prefix = ~0u, start = 0, end = 1u << root, m = end - 1;
        for (;;) {
            if ((code & m) != prefix) {
                u32 sb = len - root, space = c;
                prefix = code & m;
                start = end;
                while (space < 1u << sb) {
                    sb++;
                    space = (space << 1) + count[root + sb];
                }
                end = start + (1u << sb);
                if (end > limit) return 0;
                tab[prefix] = (dist ? E_DSUB : E_LEN | E_SPEC) | start << 16 | sb << 8 | root;
            }
            {
                u32 e = entry_of(*sp++, dist) + (len - root), stride = 1u << (len - root);
                for (i = start + (code >> root); i < end; i += stride) tab[i] = e;
            }
            if (code == (1u << len) - 1) return 1;
            NEXT(code, len);
            c--;
            while (!c) c = count[++len];
        }
    }
}

/* Merge two literals that fit the index together into one entry */
static void pair_literals(u32 *tab)
{
    u32 i = 1u << RPNG_LITBITS;
    while (i--) {
        u32 e = tab[i], l = e & 255, e2;
        if ((s32)e < 0 || l >= RPNG_LITBITS) continue;
        e2 = tab[i >> l];       /* never above i, so not merged yet */
        if ((s32)e2 >= 0 && l + (e2 & 255) <= RPNG_LITBITS)
            tab[i] = (2u << 24) | (e2 & 0xff00) << 8 | (e & 0xff00) | (l + (e2 & 255));
    }
}

/* ROWS */

#ifdef RPNG_NO_ASM
static u32 paeth(s32 a, s32 b, s32 c)
{
    s32 pa = b - c, pb = a - c, pc = pa + pb;
    if (pa < 0) pa = -pa;
    if (pb < 0) pb = -pb;
    if (pc < 0) pc = -pc;
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

/* Pixels of bpp bytes to pixels of 4 */
static void unfilter_c(u8 *d, const u8 *s, const u8 *p, u32 n, u32 bpp, u32 type)
{
    u32 i, k;
    for (i = 0; i < n; i++, d += 4, s += bpp, p += 4)
        for (k = 0; k < bpp; k++) {
            u32 a = i ? d[(s32)k - 4] : 0, b = p[k], c = i ? p[(s32)k - 4] : 0;
            d[k] = (u8)(s[k] + (type == 0 ? 0 : type == 1 ? a : type == 2 ? b
                                : type == 3 ? (a + b) >> 1 : paeth(a, b, c)));
        }
}

static int rpng_inflate_fast(fast *f)
{
    const u8 *in = f->in;
    u8 *out = f->out;
    u32 bits = f->bits, cnt = f->cnt, e, len, dist, n;
    int ret = 0;
#define FILL while (cnt <= 24) bits |= (u32)*in++ << cnt, cnt += 8
#define TAKE(k) (bits >>= (k), cnt -= (k))
    while (in < f->in_lim && out < f->out_lim) {
        FILL;
        e = f->lit[bits & f->mask[RPNG_LITBITS]];
        if ((e & (E_LEN | E_SPEC)) == (E_LEN | E_SPEC) && !(e & (E_EOB | E_BAD))) {
            TAKE(e & 255);
            e = f->lit[(e >> 16 & 0xfff) + (bits & f->mask[e >> 8 & 31])];
        }
        TAKE(e & 255);
        if ((s32)e >= 0) {
            out[0] = (u8)(e >> 8);
            out[1] = (u8)(e >> 16);
            out += e >> 24;
            continue;
        }
        if (e & E_SPEC) {
            ret = e & E_EOB ? 1 : -1;
            break;
        }
        n = e >> 8 & 31;
        len = (e >> 16 & 0x1ff) + (bits & f->mask[n]);
        TAKE(n);
        FILL;
        e = f->dist[bits & f->mask[DISTBITS]];
        if ((e & (E_DSUB | E_DBAD)) == E_DSUB) {
            TAKE(e & 255);
            e = f->dist[(e >> 16 & 0x3fff) + (bits & f->mask[e >> 8 & 31])];
        }
        TAKE(e & 255);
        if ((s32)e < 0) {
            ret = -1;
            break;
        }
        FILL;
        n = e >> 8 & 31;
        dist = (e >> 16) + (bits & f->mask[n]);
        TAKE(n);
        if (dist > (u32)(out - f->base)) {
            ret = -1;
            break;
        }
        for (; len; len--, out++) *out = out[-(s32)dist];
    }
#undef FILL
#undef TAKE
    f->in = in;
    f->out = out;
    f->bits = bits;
    f->cnt = cnt;
    return ret;
}

static u32 to_argb(u32 v, u32 alpha)
{
    return (v & 0xff00ff00u) | (v & 0xff) << 16 | (v >> 16 & 0xff) | alpha;
}

static void rpng_emit(void *d, const u32 *s, u32 n, u32 alpha)
{
    u32 *p = (u32 *)d;
    while (n--) *p++ = to_argb(*s++, alpha);
}

static void rpng_emit_swz(void *d, const u32 *const *rows, u32 blocks, u32 mask, u32 alpha)
{
    u32 x, y, i, ox = 0;
    for (i = 0; i < blocks; i++) {
        u32 *p = (u32 *)((u8 *)d + ox);
        for (y = 0; y < 4; y++)
            for (x = 0; x < 4; x++)
                p[(x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2] =
                    to_argb(rows[y][i * 4 + x], alpha);
        ox = (ox - mask) & mask;
    }
}

static void rpng_up(u8 *d, const u8 *s, const u8 *p, u32 n)
{
    while (n--) *d++ = (u8)(*s++ + *p++);
}

static void rpng_move(void *d, const void *s, u32 n)
{
    copy_bytes((u8 *)d, (const u8 *)s, n);
}

static void rpng_palette(u32 *d, const u8 *s, u32 n, const u32 *pal)
{
    while (n--) *d++ = pal[*s++];
}

#define rpng_unfilter3(d, s, p, n, t) unfilter_c(d, s, p, n, 3, t)
#define rpng_unfilter4(d, s, p, n, t) unfilter_c(d, s, p, n, 4, t)
#define rpng_end() ((void)0)
#endif

/* Unfilter for all the other pixel sizes */
static void unfilter_bytes(u8 *d, const u8 *s, const u8 *p, u32 n, u32 bpp, u32 type)
{
    u32 i;
    switch (type) {
    case 0:
        rpng_move(d, s, n);             /* both have 31 spare bytes */
        break;
    case 1:
        for (i = 0; i < bpp; i++) d[i] = s[i];
        for (; i < n; i++) d[i] = (u8)(s[i] + d[i - bpp]);
        break;
    case 2:
        rpng_up(d, s, p, n);
        break;
    case 3:
        for (i = 0; i < bpp; i++) d[i] = (u8)(s[i] + (p[i] >> 1));
        for (; i < n; i++) d[i] = (u8)(s[i] + ((d[i - bpp] + p[i]) >> 1));
        break;
    default:
        for (i = 0; i < bpp; i++) d[i] = (u8)(s[i] + p[i]);
        for (; i < n; i++) {
            s32 a = d[i - bpp], b = p[i], c = p[i - bpp], pa = b - c, pb = a - c, pc = pa + pb;
            if (pa < 0) pa = -pa;
            if (pb < 0) pb = -pb;
            if (pc < 0) pc = -pc;
            d[i] = (u8)(s[i] + (pa <= pb && pa <= pc ? a : pb <= pc ? b : c));
        }
    }
}

/* Row of any other format to RGBA bytes */
static void expand(const ctx *c, u32 *d, const u8 *s, u32 n)
{
    u32 i;
    if (c->depth == 16) {
        u32 r, g, b, a = 255;
        for (i = 0; i < n; i++) {
            r = s[0] << 8 | s[1];
            g = b = r;
            s += 2;
            if (c->type & 2) {
                g = s[0] << 8 | s[1];
                b = s[2] << 8 | s[3];
                s += 4;
            }
            if (c->type & 4) {
                a = s[0];
                s += 2;
            } else if (c->has_key) {
                a = r == c->key[0] && g == c->key[1] && b == c->key[2] ? 0 : 255;
            }
            *d++ = r >> 8 | (g >> 8) << 8 | (b >> 8) << 16 | a << 24;
        }
    } else if (c->type == 4) {
        for (i = 0; i < n; i++, s += 2) *d++ = s[0] * 0x010101u | (u32)s[1] << 24;
    } else if (c->type == 2) {          /* RGB8 with a transparent colour */
        u32 k = c->key[0] | c->key[1] << 8 | c->key[2] << 16;
        for (i = 0; i < n; i++, s += 3) {
            u32 v = s[0] | s[1] << 8 | (u32)s[2] << 16;
            *d++ = v == k && c->key[0] < 256 && c->key[1] < 256 && c->key[2] < 256
                   ? v : v | 0xff000000u;
        }
    } else if (c->depth == 8) {
        rpng_palette(d, s, n, c->pal);
    } else {
        u32 b = c->depth, m = (1u << b) - 1, sh = 8;
        for (i = 0; i < n; i++) {
            sh -= b;
            *d++ = c->pal[*s >> sh & m];
            if (!sh) {
                sh = 8;
                s++;
            }
        }
    }
}

/* Four rows to a swizzled texture. The last one repeats if there are less */
static void swizzle_rows(ctx *c, u32 y, u32 rows)
{
    const u32 *r[4];
    u32 i, x, oy = 0, k, cols = (c->w / 4 + 1) * 4;

    if (cols > c->tw) cols = c->tw;
    for (i = 0; i < rows; i++) {
        u32 *p = c->row[i], v = p[c->w - 1];
        for (x = c->w; x < cols; x++) p[x] = v;
    }
    for (i = 0; i < 4; i++) r[i] = c->row[i < rows ? i : rows - 1];
    if (c->tw >= 4 && c->th >= 4) {
        for (k = 1, i = y; i; k <<= 1) {
            if (!(c->my & k)) continue;
            if (i & 1) oy |= k;
            i >>= 1;
        }
        rpng_emit_swz(c->dst + oy * 4, r, cols / 4, (c->mx & ~5u) * 4, c->alpha);
    } else {
        for (i = 0; i < 4 && y + i < c->th; i++)
            for (x = 0; x < cols; x++) {
                u32 o = 0, a = x, b = y + i, v = r[i][x];
                for (k = 1; a | b; k <<= 1) {
                    if (c->mx & k) { if (a & 1) o |= k; a >>= 1; }
                    else { if (b & 1) o |= k; b >>= 1; }
                }
                ((u32 *)c->dst)[o] = (v & 0xff00ff00u) | (v & 0xff) << 16 | (v >> 16 & 0xff)
                                     | c->alpha;
            }
    }
}

static void put_row(ctx *c, u32 y)
{
    if (!c->swz) {
        rpng_emit(c->dst + (s32)y * c->pitch, c->row[y & 3], c->w, c->alpha);
        return;
    }
    if ((y & 3) == 3) swizzle_rows(c, y - 3, 4);
    if (y == c->h - 1) {                /* leftover rows, then repeat the last one */
        if ((y & 3) != 3) {
            swizzle_rows(c, y & ~3u, (y & 3) + 1);
        } else if (y + 1 < c->th) {
            u32 *t = c->row[0];
            c->row[0] = c->row[3];
            swizzle_rows(c, y + 1, 1);
            c->row[0] = t;
        }
    }
}

static void start_pass(ctx *c)
{
    u32 i;
    if (!c->lace) {
        c->pw = c->w;
        c->ph = c->h;
    } else {
        for (;; c->pass++) {
            if (c->pass == 7) {
                c->done = 1;
                return;
            }
            c->pw = (c->w + lace_dx[c->pass] - 1 - lace_x0[c->pass]) / lace_dx[c->pass];
            c->ph = (c->h + lace_dy[c->pass] - 1 - lace_y0[c->pass]) / lace_dy[c->pass];
            if (c->w > lace_x0[c->pass] && c->h > lace_y0[c->pass]) break;
        }
    }
    c->rowbytes = (c->pw * c->bits_pp + 7) / 8;
    c->y = 0;
    for (i = 0; i < 4; i++) clear(c->row[i], c->pw * 4);
    if (c->raw[0]) for (i = 0; i < 2; i++) clear(c->raw[i], c->rowbytes);
}

/* Unfilter and output the complete rows, then move the window back. Returns 0 on a bad filter */
static int flush(ctx *c)
{
    u8 *out = c->f.out;
    const u8 *keep;
    u32 shift;

    while (!c->done && (u32)(out - c->rd) > c->rowbytes) {
        u32 y = c->y, type = c->rd[0];
        const u8 *s = c->rd + 1;
        u32 *d = c->row[y & 3];
        if (type > 4) return 0;
        if (c->raw[0]) {
            unfilter_bytes(c->raw[y & 1], s, c->raw[~y & 1], c->rowbytes, c->bpp, type);
            expand(c, d, c->raw[y & 1], c->pw);
        } else if (c->bpp == 3) {
            rpng_unfilter3((u8 *)d, s, (u8 *)c->row[(y - 1) & 3], c->pw, type);
        } else {
            rpng_unfilter4((u8 *)d, s, (u8 *)c->row[(y - 1) & 3], c->pw, type);
        }
        c->rd += c->rowbytes + 1;
        if (c->lace) {
            u32 x, dx = lace_dx[c->pass];
            u32 *q = c->full + (lace_y0[c->pass] + y * lace_dy[c->pass]) * c->w + lace_x0[c->pass];
            for (x = 0; x < c->pw; x++, q += dx) *q = d[x];
        } else {
            put_row(c, y);
        }
        if (++c->y == c->ph) {
            if (c->lace) {
                c->pass++;
                start_pass(c);
            } else {
                c->done = 1;
            }
        }
    }
    if (c->done || out < c->f.out_lim) return 1;
    keep = c->rd;
    if ((u32)(out - c->buf) > HISTORY && out - HISTORY < keep) keep = out - HISTORY;
    if ((u32)(out - c->buf) <= HISTORY) keep = c->buf;
    shift = (u32)(keep - c->buf) & ~31u;
    if (shift) {
        rpng_move(c->buf, c->buf + shift, (u32)(out - c->buf) - shift);
        c->rd -= shift;
        c->f.out -= shift;
    }
    return 1;
}

/* INFLATE */

/* Move to the next IDAT. Returns 0 if there are none left */
static int next_idat(ctx *c)
{
    while (c->file_end - c->file >= 12) {
        u32 n = be32(c->file), t = be32(c->file + 4);
        const u8 *p = c->file + 8;
        u32 room = (u32)(c->file_end - p);
        if (t != 0x49444154u) return 0;
        if (n > room) n = room;         /* truncated file */
        c->f.in = p;
        c->f.in_lim = p + n;
        c->file = room - n >= 4 ? p + n + 4 : c->file_end;
        if (n) return 1;
    }
    return 0;
}

static void fill(ctx *c)
{
    while (c->f.cnt <= 24) {
        if (c->f.in == c->f.in_lim && !next_idat(c)) return;
        c->f.bits |= (u32)*c->f.in++ << c->f.cnt;
        c->f.cnt += 8;
    }
}

/* Read n bits (up to 16), -1 if the data ends */
static s32 get(ctx *c, u32 n)
{
    u32 v;
    if (c->f.cnt < n) fill(c);
    if (c->f.cnt < n) return -1;
    v = c->f.bits & c->f.mask[n];
    c->f.bits >>= n;
    c->f.cnt -= n;
    return (s32)v;
}

/* Decode one table entry, 0 if the data ends */
static u32 decode(ctx *c, const u32 *tab, u32 root, u32 spec, u32 stop)
{
    u32 e, n;
    fill(c);
    e = tab[c->f.bits & c->f.mask[root]];
    if ((e & spec) == spec && !(e & stop)) {
        n = e & 255;
        if (c->f.cnt < n) return 0;
        c->f.bits >>= n;
        c->f.cnt -= n;
        e = tab[(e >> 16 & 0xfff) + (c->f.bits & c->f.mask[e >> 8 & 31])];
    }
    n = e & 255;
    if (c->f.cnt < n) {
        return 0;
    }
    c->f.bits >>= n;
    c->f.cnt -= n;
    return e;
}

static int block_codes(ctx *c)
{
    static const u8 order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    u8 cl[19];
    s32 nl = get(c, 5), nd = get(c, 5), nc = get(c, 4), v;
    u32 i, n, e, prev, *tab = c->f.dist;        /* temporarily holds the code length table */

    if ((nl | nd | nc) < 0) return RPNG_ERR_TRUNCATED;
    nl += 257;
    nd += 1;
    if (nl > 286) return RPNG_ERR_FORMAT;
    for (i = 0; i < 19; i++) cl[i] = 0;
    for (i = 0; i < (u32)nc + 4; i++) {
        if ((v = get(c, 3)) < 0) return RPNG_ERR_TRUNCATED;
        cl[order[i]] = (u8)v;
    }
    {   /* 7-bit table: symbol << 8 | length */
        u32 count[8], code = 0, len, s, left = 1, used = 0;
        for (i = 0; i < 8; i++) count[i] = 0;
        for (i = 0; i < 19; i++) count[cl[i]]++;
        for (i = 1; i < 8; i++) {
            left <<= 1;
            if (count[i] > left) return RPNG_ERR_FORMAT;
            left -= count[i];
            used += count[i];
        }
        if (left && !(used == 1 && count[1])) return RPNG_ERR_FORMAT;
        for (i = 0; i < 128; i++) tab[i] = 0;
        for (len = 1; len < 8; len++)
            for (s = 0; s < 19; s++) {
                if (cl[s] != len) continue;
                for (i = code; i < 128; i += 1u << len) tab[i] = s << 8 | len;
                if (code != (1u << len) - 1) NEXT(code, len);
            }
    }
    prev = 0;
    for (i = 0; i < (u32)(nl + nd);) {
        if (c->f.cnt < 14) fill(c);
        e = tab[c->f.bits & 127];
        if (!e) return RPNG_ERR_FORMAT;
        n = e & 255;
        if (c->f.cnt < n) return RPNG_ERR_TRUNCATED;
        c->f.bits >>= n;
        c->f.cnt -= n;
        e >>= 8;
        if (e < 16) {
            c->lens[i++] = (u8)(prev = e);
            continue;
        }
        v = get(c, e == 16 ? 2 : e == 17 ? 3 : 7);
        if (v < 0) return RPNG_ERR_TRUNCATED;
        if (e == 16 && !i) return RPNG_ERR_FORMAT;
        if (e != 16) prev = 0;
        n = (u32)v + (e == 18 ? 11 : 3);
        if (i + n > (u32)(nl + nd)) return RPNG_ERR_FORMAT;
        while (n--) c->lens[i++] = (u8)prev;
    }
    if (!c->lens[256]) return RPNG_ERR_FORMAT;
    c->fixed = 0;
    if (!build(c->f.lit, RPNG_LITBITS, LITN, c->lens, (u32)nl, 0) ||
        !build(c->f.dist, DISTBITS, DISTN, c->lens + nl, (u32)nd, 1)) return RPNG_ERR_FORMAT;
    if (c->file_end - c->f.in >= 4096) pair_literals(c->f.lit);     /* too slow for small files */
    return 0;
}

static int block_fixed(ctx *c)
{
    u32 i;
    if (c->fixed) return 0;
    for (i = 0; i < 144; i++) c->lens[i] = 8;
    for (; i < 256; i++) c->lens[i] = 9;
    for (; i < 280; i++) c->lens[i] = 7;
    for (; i < 288; i++) c->lens[i] = 8;
    build(c->f.lit, RPNG_LITBITS, LITN, c->lens, 288, 0);
    pair_literals(c->f.lit);
    for (i = 0; i < 32; i++) c->lens[i] = 5;
    build(c->f.dist, DISTBITS, DISTN, c->lens, 32, 1);
    c->fixed = 1;
    return 0;
}

static int stored(ctx *c)
{
    s32 n, m;
    get(c, c->f.cnt & 7);
    n = get(c, 16);
    m = get(c, 16);
    if ((n | m) < 0) return RPNG_ERR_TRUNCATED;
    if ((n ^ m) != 0xffff) return RPNG_ERR_FORMAT;
    while (n) {
        u32 k;
        if (c->f.out >= c->f.out_lim) {
            if (!flush(c)) return RPNG_ERR_FORMAT;
            if (c->done) return 0;
        }
        if (c->f.cnt) {                 /* bytes still in the bit buffer */
            *c->f.out++ = (u8)c->f.bits;
            c->f.bits >>= 8;
            c->f.cnt -= 8;
            n--;
            continue;
        }
        if (c->f.in == c->f.in_lim && !next_idat(c)) return RPNG_ERR_TRUNCATED;
        k = (u32)(c->f.in_lim - c->f.in);
        if (k > (u32)n) k = (u32)n;
        if (k > (u32)(c->f.out_lim - c->f.out)) k = (u32)(c->f.out_lim - c->f.out);
        copy_bytes(c->f.out, c->f.in, k);
        c->f.in += k;
        c->f.out += k;
        n -= (s32)k;
    }
    return 0;
}

static int inflate_block(ctx *c)
{
    for (;;) {
        u32 e, n, len, dist;
        if (c->f.out >= c->f.out_lim) {
            if (!flush(c)) return RPNG_ERR_FORMAT;
            if (c->done) return 0;
        }
        if (c->f.in_lim - c->f.in > 16) {
            const u8 *end = c->f.in_lim;
            int r;
            c->f.in_lim = end - 16;
            r = rpng_inflate_fast(&c->f);
            c->f.in_lim = end;
            if (r < 0) return RPNG_ERR_FORMAT;
            if (r) return 0;
            if (c->f.out >= c->f.out_lim) continue;
        }
        /* One code at a time near the end of an IDAT */
        e = decode(c, c->f.lit, RPNG_LITBITS, E_LEN | E_SPEC, E_EOB | E_BAD);
        if (!e) return RPNG_ERR_TRUNCATED;
        if ((s32)e >= 0) {
            c->f.out[0] = (u8)(e >> 8);
            c->f.out[1] = (u8)(e >> 16);
            c->f.out += e >> 24;
            continue;
        }
        if (e & E_SPEC) return e & E_EOB ? 0 : RPNG_ERR_FORMAT;
        n = e >> 8 & 31;
        len = (u32)get(c, n);
        if ((s32)len < 0) return RPNG_ERR_TRUNCATED;
        len += e >> 16 & 0x1ff;
        e = decode(c, c->f.dist, DISTBITS, E_DSUB, E_DBAD);
        if (!e) return RPNG_ERR_TRUNCATED;
        if ((s32)e < 0) return RPNG_ERR_FORMAT;
        n = e >> 8 & 31;
        dist = (u32)get(c, n);
        if ((s32)dist < 0) return RPNG_ERR_TRUNCATED;
        dist += e >> 16;
        if (dist > (u32)(c->f.out - c->f.base)) return RPNG_ERR_FORMAT;
        for (; len; len--, c->f.out++) *c->f.out = c->f.out[-(s32)dist];
    }
}

static int inflate(ctx *c)
{
    s32 a, b, last, type;
    int r;
    a = get(c, 8);
    b = get(c, 8);
    if ((a | b) < 0) return RPNG_ERR_TRUNCATED;
    if ((a & 15) != 8 || (a << 8 | b) % 31 || (b & 32)) return RPNG_ERR_FORMAT;
    do {
        last = get(c, 1);
        type = get(c, 2);
        if ((last | type) < 0) return RPNG_ERR_TRUNCATED;
        if (type == 3) return RPNG_ERR_FORMAT;
        if (type == 0) {
            r = stored(c);
        } else {
            r = type == 1 ? block_fixed(c) : block_codes(c);
            if (!r) r = inflate_block(c);
        }
        if (r || c->done) return r;
    } while (!last);
    return 0;
}

/* PNG FILE */

typedef struct head {
    u32 w, h, depth, type, lace, bits_pp;
    const u8 *plte, *trns, *idat;
    u32 nplte, ntrns;
} head;

static int parse(const u8 *p, u32 size, head *h)
{
    static const u8 sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    static const u8 chans[7] = { 1, 0, 3, 1, 2, 0, 4 };
    const u8 *end = p + size;
    u32 i;

    if (size < 8 + 25) return RPNG_ERR_FORMAT;
    for (i = 0; i < 8; i++) if (p[i] != sig[i]) return RPNG_ERR_FORMAT;
    if (be32(p + 8) != 13 || be32(p + 12) != 0x49484452u) return RPNG_ERR_FORMAT;
    h->w = be32(p + 16);
    h->h = be32(p + 20);
    h->depth = p[24];
    h->type = p[25];
    h->lace = p[28];
    if (!h->w || !h->h || h->type > 6 || !chans[h->type] || p[26] || p[27] || h->lace > 1)
        return RPNG_ERR_FORMAT;
    if (h->w > MAXDIM || h->h > MAXDIM) return RPNG_ERR_SIZE;
    switch (h->depth) {
    case 1: case 2: case 4:
        if (h->type != 0 && h->type != 3) return RPNG_ERR_FORMAT;
        break;
    case 8:
        break;
    case 16:
        if (h->type == 3) return RPNG_ERR_FORMAT;
        break;
    default:
        return RPNG_ERR_FORMAT;
    }
    h->bits_pp = h->depth * chans[h->type];
    h->plte = h->trns = h->idat = 0;
    h->nplte = h->ntrns = 0;
    for (p += 33; end - p >= 12;) {
        u32 n = be32(p), t = be32(p + 4), room = (u32)(end - p) - 12;
        if (t == 0x49444154u) {                         /* IDAT */
            h->idat = p;
            break;
        }
        if (n > room) return RPNG_ERR_TRUNCATED;
        if (t == 0x504c5445u) {                         /* PLTE */
            h->plte = p + 8;
            h->nplte = n / 3 > 256 ? 256 : n / 3;
        } else if (t == 0x74524e53u) {                  /* tRNS */
            h->trns = p + 8;
            h->ntrns = n;
        }
        p += n + 12;
    }
    if (!h->idat) return RPNG_ERR_TRUNCATED;
    if (h->type == 3 && !h->plte) return RPNG_ERR_FORMAT;
    if (h->type != 3 && h->ntrns < (h->type == 0 ? 2u : 6u)) h->trns = 0;
    if (h->type & 4) h->trns = 0;
    return 0;
}

#define ROW_SIZE(w) (((w) * 4 + 16 + 63) & ~31u)
#define UP32(x) (((x) + 31) & ~31u)

/* Everything except RGB8 and RGBA8 needs a buffer for the raw rows */
static int needs_raw(const head *h)
{
    return !(h->depth == 8 && (h->type == 6 || (h->type == 2 && !h->trns)));
}

static u32 raw_size(const head *h)
{
    return UP32((h->w * h->bits_pp + 7) / 8 + 16);
}

static u32 window_size(const head *h)
{
    u32 row = (h->w * h->bits_pp + 7) / 8 + 1, step = row > RPNG_STEP ? row : RPNG_STEP;
    u32 all = (row + 7) * h->h;         /* + 7: filter bytes of the interlace passes */
    u32 win = HISTORY + 64 + step;
    if (h->lace) all += h->w * 4 + 4096;
    if (all < win) win = all + 32;      /* small images fit without moving */
    return UP32(win + SLACK);
}

static u32 work_size(const head *h)
{
    u32 n = UP32(sizeof(ctx)) + 4 * ROW_SIZE(h->w) + window_size(h) + 32;
    if (needs_raw(h)) n += 2 * raw_size(h);
    if (h->lace) n += h->w * h->h * 4;
    return n;
}

int rpng_get_info(const void *png, unsigned size, rpng_info *info)
{
    head h;
    int r = parse((const u8 *)png, size, &h);
    if (r) return r;
    info->width = h.w;
    info->height = h.h;
    info->has_alpha = (h.type & 4) || h.trns;
    info->work_size = work_size(&h);
    return RPNG_OK;
}

static int decode_png(const head *h, const u8 *end, ctx *c)
{
    u8 *m = (u8 *)c + UP32(sizeof(ctx));
    u32 i, win = window_size(h);
    int r;

    c->w = h->w;
    c->h = h->h;
    c->depth = h->depth;
    c->type = h->type;
    c->lace = h->lace;
    c->bits_pp = h->bits_pp;
    c->bpp = (h->bits_pp + 7) / 8;
    c->alpha = (h->type & 4) || h->trns ? 0 : 0xff000000u;
    c->has_key = 0;
    for (i = 0; i < 4; i++, m += ROW_SIZE(h->w)) c->row[i] = (u32 *)m;
    c->raw[0] = c->raw[1] = 0;
    if (needs_raw(h)) {
        for (i = 0; i < 2; i++, m += raw_size(h)) c->raw[i] = m;
        if (h->type == 3) {
            for (i = 0; i < 256; i++) c->pal[i] = 0xff000000u;
            for (i = 0; i < h->nplte; i++)
                c->pal[i] = h->plte[i * 3] | h->plte[i * 3 + 1] << 8 |
                            (u32)h->plte[i * 3 + 2] << 16 | 0xff000000u;
            if (h->trns)
                for (i = 0; i < h->ntrns && i < 256; i++)
                    c->pal[i] = (c->pal[i] & 0xffffff) | (u32)h->trns[i] << 24;
        } else {
            if (h->trns) {
                c->has_key = 1;
                for (i = 0; i < 3; i++) {
                    u32 k = h->type == 0 ? 0 : i * 2;
                    c->key[i] = h->trns[k] << 8 | h->trns[k + 1];
                }
            }
            if (h->type == 0 && h->depth <= 8) {
                u32 top = (1u << h->depth) - 1;
                for (i = 0; i <= top; i++) c->pal[i] = i * (255 / top) * 0x010101u | 0xff000000u;
                if (c->has_key && c->key[0] <= top) c->pal[c->key[0]] &= 0xffffff;
            }
        }
    }
    c->buf = m;
    c->buf_end = m + win;
    m += win;
    c->full = h->lace ? (u32 *)m : 0;
    c->rd = c->buf;
    c->pass = 0;
    c->done = 0;
    c->fixed = 0;
    c->file = h->idat;
    c->file_end = end;
    c->f.in = c->f.in_lim = h->idat;
    c->f.out = c->f.base = c->buf;
    c->f.out_lim = c->buf_end - SLACK;
    c->f.bits = c->f.cnt = 0;
    for (i = 0; i < 32; i++) c->f.mask[i] = (1u << i) - 1;
    start_pass(c);

    r = inflate(c);
    if (!c->done && r != RPNG_ERR_FORMAT) {
        if (!flush(c)) r = RPNG_ERR_FORMAT;
        else if (!c->done && !r) r = RPNG_ERR_TRUNCATED;
    }
    if (c->done) r = RPNG_OK;
    if (c->lace && r == RPNG_OK) {
        for (i = 0; i < c->h; i++) {
            u32 x, *d = c->row[i & 3];
            const u32 *s = c->full + i * c->w;
            for (x = 0; x < c->w; x++) d[x] = s[x];
            put_row(c, i);
        }
    }
    rpng_end();
    return r;
}

static ctx *align_work(void *work)
{
    u8 *p = (u8 *)work;
    return (ctx *)(p + ((0u - (u32)(unsigned long)p) & 31));
}

int rpng_decode_linear(const void *png, unsigned size, void *dst, int pitch, void *work)
{
    head h;
    ctx *c = align_work(work);
    int r = parse((const u8 *)png, size, &h);
    if (r) return r;
    c->dst = (u8 *)dst;
    c->pitch = pitch;
    c->swz = 0;
    return decode_png(&h, (const u8 *)png + size, c);
}

int rpng_decode_swizzled(const void *png, unsigned size, void *dst,
                         unsigned tex_w, unsigned tex_h, void *work)
{
    head h;
    ctx *c = align_work(work);
    u32 x, y, k;
    int r = parse((const u8 *)png, size, &h);
    if (r) return r;
    if (!tex_w || !tex_h || (tex_w & (tex_w - 1)) || (tex_h & (tex_h - 1)) ||
        h.w > tex_w || h.h > tex_h) return RPNG_ERR_SIZE;
    c->dst = (u8 *)dst;
    c->tw = tex_w;
    c->th = tex_h;
    c->swz = 1;
    c->mx = c->my = 0;                  /* interleave x and y bits, then the longer side */
    for (x = tex_w >> 1, y = tex_h >> 1, k = 1; x | y;) {
        if (x) {
            c->mx |= k;
            k <<= 1;
            x >>= 1;
        }
        if (y) {
            c->my |= k;
            k <<= 1;
            y >>= 1;
        }
    }
    return decode_png(&h, (const u8 *)png + size, c);
}
