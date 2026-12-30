/*
 * Streaming 3D-LUT for JPEGs, pipelined across cores:
 *
 *   decoder (calling thread) -> LUT workers (2 threads) -> encoder (1 thread)
 *
 * Strips of ~16 rows travel through a small ring of buffers, so memory stays
 * around 3 MB for any image size. The encoder writes strips strictly in order.
 *
 * LUT format (see film-app/luts/convert.py): "FLUT", N, then N^3 RGB triples,
 * red index fastest, then green, then blue.
 */
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>

/* 0.77: write to the card now, not later. The camera keeps file and folder changes in memory for a while; an interruption
 * then (the app closed by an install, the camera switched to USB or off) left a new day folder whose files came out
 * empty or went missing (30 Nov). After making a folder, finishing a file and renaming it into place, they are flushed.
 * Errors are ignored: a flush never fails a conversion. */
static void sync_file(FILE *f)
{
#ifndef _WIN32
    if (f && fflush(f) == 0) fsync(fileno(f));
#else
    if (f) fflush(f);
#endif
}

static void sync_dir_of(const char *path, int up)
{
#ifndef _WIN32
    char d[1024];
    size_t n = strlen(path);
    int fd, i;
    if (n >= sizeof d) return;
    memcpy(d, path, n + 1);
    for (i = 0; i <= up; i++) {                       /* up = 0: the file's folder; 1: also its parent */
        char *slash = strrchr(d, '/');
        if (!slash || slash == d) return;
        *slash = 0;
        if ((fd = open(d, O_RDONLY)) >= 0) { fsync(fd); close(fd); }
    }
#else
    (void)path; (void)up;
#endif
}

#include "jpeglib.h"
#include "jerror.h"
#include "jpegint.h"       /* 1.07: the encoder's stages (enc_fast) */
#include "filmlut.h"

/* ---- LUT ------------------------------------------------------------- */

static inline void lut_px(const lut3d *l, int r, int g, int b, unsigned char *o);

int filmlut_lut_init(lut3d *l, const unsigned char *lut_file, size_t lut_len)
{
    int v, s;
    if (lut_len < 5 || memcmp(lut_file, "FLUT", 4) != 0) return 0;
    l->n = lut_file[4];
    if (l->n < 2 || lut_len != 5 + (size_t)l->n * l->n * l->n * 3) return 0;
    l->t = lut_file + 5;
    l->pack = NULL;
    l->mono = 1;                        /* a black and white look: every entry neutral */
    for (v = 5; v < (int)lut_len && l->mono; v += 3)
        if (lut_file[v] != lut_file[v + 1] || lut_file[v] != lut_file[v + 2]) l->mono = 0;
    s = l->n - 1;
    for (v = 0; v < 256; v++) {
        int p = v * s * 256 / 255;      /* fixed point, 8 fractional bits */
        int i = p >> 8, f = p & 255;
        if (i >= s) { i = s - 1; f = 256; }
        l->idx[v] = i;
        l->frac[v] = f;
        l->roff[v] = i * 3;
        l->goff[v] = i * 3 * l->n;
        l->boff[v] = i * 3 * l->n * l->n;
    }
    {
        /* 0.59: a colour infrared look (Aerochrome), told from its content like mono: mid-green foliage comes out
         * strongly red. Gets the pink foliage glow (bloom_build) instead of light-source halation. */
        unsigned char o[3];
        lut_px(l, 70, 115, 45, o);
        l->irc = !l->mono && o[0] > o[1] + 80 && o[0] > o[2] + 60;
        /* Black and white infrared (Infrared), told the same way: foliage comes out light (191; the other black and
         * white looks 76-103) and blue sky dark (9; the others 139-186). Gets its own grain curve (ir_weight). */
        l->ir = l->mono && o[0] > 150;
        if (l->ir) { lut_px(l, 110, 150, 210, o); l->ir = o[0] < 60; }
    }
    return 1;
}

/* Tetrahedral interpolation of one RGB pixel. */
static inline void lut_px(const lut3d *l, int r, int g, int b, unsigned char *o)
{
    const int n = l->n, dr = 3, dg = 3 * n, db = 3 * n * n;
    int fr = l->frac[r], fg = l->frac[g], fb = l->frac[b];
    const unsigned char *c000 = l->t + l->boff[b] + l->goff[g] + l->roff[r];
    const unsigned char *c111 = c000 + dr + dg + db;
    const unsigned char *ca, *cb;
    int f1, f2, f3, k;
    if (fr >= fg) {
        if (fg >= fb)      { ca = c000 + dr; cb = ca + dg; f1 = fr; f2 = fg; f3 = fb; }  /* r>g>b */
        else if (fr >= fb) { ca = c000 + dr; cb = ca + db; f1 = fr; f2 = fb; f3 = fg; }  /* r>b>g */
        else               { ca = c000 + db; cb = ca + dr; f1 = fb; f2 = fr; f3 = fg; }  /* b>r>g */
    } else {
        if (fb >= fg)      { ca = c000 + db; cb = ca + dg; f1 = fb; f2 = fg; f3 = fr; }  /* b>g>r */
        else if (fb >= fr) { ca = c000 + dg; cb = ca + db; f1 = fg; f2 = fb; f3 = fr; }  /* g>b>r */
        else               { ca = c000 + dg; cb = ca + dr; f1 = fg; f2 = fr; f3 = fb; }  /* g>r>b */
    }
    (void)k;
    /* Same arithmetic as before (byte-identical output), unrolled over R, G, B. */
#define FL_CH(k) do { \
        int v = (c000[k] << 8) + f1 * (ca[k] - c000[k]) + f2 * (cb[k] - ca[k]) + f3 * (c111[k] - cb[k]); \
        v = (v + 128) >> 8; \
        o[k] = (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v); \
    } while (0)
    FL_CH(0); FL_CH(1); FL_CH(2);
#undef FL_CH
}

/* 1.07: the look packed for the conversion (lut_pack; the previews use lut_px). Same result as lut_px for every colour:
 * its sum c000*256 + f1*(ca-c000) + f2*(cb-ca) + f3*(c111-cb) is c000*(256-f1) + ca*(f1-f2) + cb*(f2-f3) + c111*f3, four
 * weights >= 0 that add up to 256. So it never leaves 0..255 (no clamp), and red and blue fit side by side in one word
 * (each at most 255*256 + 128 < 65536). A black and white look has one channel: one byte per grid point.
 * at[c][v]: channel c's grid offset << 16 | weight for value v.
 * NOINLINE below and elsewhere: the hot loops as functions of their own, so that each has ARM's registers to itself. */
#define NOINLINE __attribute__((noinline))

/* 0..255: one instruction on ARMv6 and up; the compiler makes five of the C */
static inline int clamp8(int v)
{
#if defined(__ARM_ARCH_7A__)
    __asm__("usat %0, #8, %1" : "=r"(v) : "r"(v));
    return v;
#else
    return v < 0 ? 0 : v > 255 ? 255 : v;
#endif
}

struct lut_pack {
    unsigned int at[3][256];
    unsigned int *rgb;                  /* n^3: R | G << 8 | B << 16 (colour) */
    unsigned char *grey;                /* n^3 (black and white) */
};

static void lut_unpack(lut3d *l)
{
    if (l->pack) { free(l->pack->rgb); free(l->pack->grey); free(l->pack); l->pack = NULL; }
}

/* Without memory for it: l->pack stays NULL and lut_px does the work. */
static void lut_pack(lut3d *l)
{
    const int n = l->n, n3 = n * n * n;
    struct lut_pack *k;
    int i;
    if (n3 > 65535 || !(k = (struct lut_pack *)calloc(1, sizeof *k))) return;
    if (l->mono) k->grey = (unsigned char *)malloc(n3);
    else k->rgb = (unsigned int *)malloc((size_t)n3 * 4);
    if (!k->grey && !k->rgb) { free(k); return; }
    for (i = 0; i < n3; i++) {
        const unsigned char *e = l->t + i * 3;
        if (k->grey) k->grey[i] = e[0];
        else k->rgb[i] = e[0] | (unsigned int)e[1] << 8 | (unsigned int)e[2] << 16;
    }
    for (i = 0; i < 256; i++) {
        k->at[0][i] = (unsigned int)l->idx[i] << 16 | (unsigned int)l->frac[i];
        k->at[1][i] = (unsigned int)(l->idx[i] * n) << 16 | (unsigned int)l->frac[i];
        k->at[2][i] = (unsigned int)(l->idx[i] * n * n) << 16 | (unsigned int)l->frac[i];
    }
    l->pack = k;
}

/* ar, ag, ab: at[] of the three channels. The branches are lut_px's; ties give the same sum either way. */
#define PACK_PATH(dr, dg, db) \
    const unsigned int at = (ar + ag + ab) >> 16; \
    int fr = ar & 0xFFFF, fg = ag & 0xFFFF, fb = ab & 0xFFFF, f1, f2, f3, da, dc; \
    if (fr >= fg) { \
        if (fg >= fb)      { da = dr; dc = dr + dg; f1 = fr; f2 = fg; f3 = fb; } \
        else if (fr >= fb) { da = dr; dc = dr + db; f1 = fr; f2 = fb; f3 = fg; } \
        else               { da = db; dc = dr + db; f1 = fb; f2 = fr; f3 = fg; } \
    } else { \
        if (fb >= fg)      { da = db; dc = dg + db; f1 = fb; f2 = fg; f3 = fr; } \
        else if (fb >= fr) { da = dg; dc = dg + db; f1 = fg; f2 = fb; f3 = fr; } \
        else               { da = dg; dc = dr + dg; f1 = fg; f2 = fr; f3 = fb; } \
    } \
    f1 -= f2; f2 -= f3;

static inline void pack_rgb(const unsigned int *t, int n, int nn, unsigned int ar, unsigned int ag, unsigned int ab, unsigned char *o)
{
    PACK_PATH(1, n, nn)
    const unsigned int *c = t + at;
    const unsigned int e0 = c[0], e1 = c[da], e2 = c[dc], e3 = c[1 + n + nn];
    const unsigned int f0 = 256 - f1 - f2 - f3;
    unsigned int rb = (e0 & 0xFF00FFu) * f0 + (e1 & 0xFF00FFu) * f1 + (e2 & 0xFF00FFu) * f2 + (e3 & 0xFF00FFu) * f3 + 0x800080u;
    unsigned int g = (e0 >> 8 & 0xFF) * f0 + (e1 >> 8 & 0xFF) * f1 + (e2 >> 8 & 0xFF) * f2 + (e3 >> 8 & 0xFF) * f3 + 128;
    o[0] = (unsigned char)(rb >> 8);
    o[1] = (unsigned char)(g >> 8);
    o[2] = (unsigned char)(rb >> 24);
}

static inline void pack_grey(const unsigned char *t, int n, int nn, unsigned int ar, unsigned int ag, unsigned int ab, unsigned char *o)
{
    PACK_PATH(1, n, nn)
    const unsigned char *c = t + at;
    o[0] = o[1] = o[2] = (unsigned char)((c[0] * (256 - f1 - f2 - f3) + c[da] * f1 + c[dc] * f2 + c[1 + n + nn] * f3 + 128) >> 8);
}

static NOINLINE void look_rgb(const unsigned int *at, const unsigned int *t, int n, int nn, unsigned char *px, unsigned int count)
{
    for (; count; count--, px += 3) pack_rgb(t, n, nn, at[px[0]], at[256 + px[1]], at[512 + px[2]], px);
}

static NOINLINE void look_grey(const unsigned int *at, const unsigned char *t, int n, int nn, unsigned char *px, unsigned int count)
{
    for (; count; count--, px += 3) pack_grey(t, n, nn, at[px[0]], at[256 + px[1]], at[512 + px[2]], px);
}

/* 1.07: one row from the decoder's planes (4:2:2: cb, cr half as wide, dw samples) to RGB, with libjpeg's integers: its
 * h2v1_fancy_upsample (3/4 the nearer sample + 1/4 the further) and ycc_rgb_convert (FIX(1.40200) = 91881,
 * 1.77200 = 116130, 0.71414 = 46802, 0.34414 = 22554), multiplied instead of looked up. */
static NOINLINE void ycc_row(const unsigned char *y, const unsigned char *cb, const unsigned char *cr,
                             unsigned int dw, unsigned int width, unsigned char *o)
{
    int k, last = (int)dw - 1;
#define YCC_PX(u, v) do { \
        const int yy = *y++, b_ = (u), r_ = (v); \
        o[0] = (unsigned char)clamp8(yy + ((91881 * r_ + 32768 - 91881 * 128) >> 16)); \
        o[1] = (unsigned char)clamp8(yy + ((32768 + (22554 + 46802) * 128 - 22554 * b_ - 46802 * r_) >> 16)); \
        o[2] = (unsigned char)clamp8(yy + ((116130 * b_ + 32768 - 116130 * 128) >> 16)); \
        o += 3; \
    } while (0)
    YCC_PX(cb[0], cr[0]);
    YCC_PX((3 * cb[0] + cb[1] + 2) >> 2, (3 * cr[0] + cr[1] + 2) >> 2);
    for (k = 1; k < last; k++) {
        const int b = 3 * *++cb, r = 3 * *++cr;
        YCC_PX((b + cb[-1] + 1) >> 2, (r + cr[-1] + 1) >> 2);
        YCC_PX((b + cb[1] + 2) >> 2, (r + cr[1] + 2) >> 2);
    }
    YCC_PX((3 * cb[1] + cb[0] + 1) >> 2, (3 * cr[1] + cr[0] + 1) >> 2);
    if (!(width & 1)) YCC_PX(cb[1], cr[1]);
#undef YCC_PX
}

void filmlut_lut_rgb(const lut3d *l, unsigned char *px, unsigned int count)
{
    unsigned int x;
    if (l->pack) {
        const int n = l->n;
        if (l->pack->grey) look_grey(l->pack->at[0], l->pack->grey, n, n * n, px, count);
        else look_rgb(l->pack->at[0], l->pack->rgb, n, n * n, px, count);
        return;
    }
    for (x = 0; x < count; x++, px += 3) lut_px(l, px[0], px[1], px[2], px);
}

void filmlut_lut_argb(const lut3d *l, const int *src, int *dst, unsigned int count)
{
    unsigned int x;
    unsigned char o[3];
    for (x = 0; x < count; x++) {
        unsigned int p = (unsigned int)src[x];
        lut_px(l, (p >> 16) & 255, (p >> 8) & 255, p & 255, o);
        dst[x] = (int)(0xFF000000u | ((unsigned int)o[0] << 16) | ((unsigned int)o[1] << 8) | o[2]);
    }
}

/* ---- Adobe RGB input ------------------------------------------------- */

/* Tetrahedral interpolation at a float position (grid units 0..n-1), one channel. */
static float lut_at(const lut3d *l, const float *pos, int k)
{
    const int step[3] = { 3, 3 * l->n, 3 * l->n * l->n };
    const unsigned char *c = l->t + k;
    float f[3], v;
    int o[3] = { 0, 1, 2 }, i, j;
    for (i = 0; i < 3; i++) {
        int b = (int)pos[i];
        if (b > l->n - 2) b = l->n - 2;
        f[i] = pos[i] - b;
        c += b * step[i];
    }
    for (i = 0; i < 2; i++)                       /* axes by descending fraction */
        for (j = 0; j < 2 - i; j++)
            if (f[o[j]] < f[o[j + 1]]) { int t = o[j]; o[j] = o[j + 1]; o[j + 1] = t; }
    v = c[0];
    for (i = 0; i < 3; i++) {
        const unsigned char *d = c + step[o[i]];
        v += f[o[i]] * ((float)d[0] - c[0]);
        c = d;
    }
    return v;
}

unsigned char *filmlut_lut_adobe(const unsigned char *lut_file, size_t lut_len)
{
    lut3d l;
    unsigned char *out;
    float lin[256];
    int n, r, g, b, k;
    size_t i = 5;
    if (!filmlut_lut_init(&l, lut_file, lut_len) || !(out = (unsigned char *)malloc(lut_len))) return NULL;
    memcpy(out, lut_file, 5);
    n = l.n;
    for (r = 0; r < n; r++) lin[r] = (float)pow(r / (double)(n - 1), 563.0 / 256.0);
    for (b = 0; b < n; b++)
        for (g = 0; g < n; g++)
            for (r = 0; r < n; r++) {
                float p[3];
                /* Adobe RGB -> sRGB, both linear and D65; out-of-gamut colours are clipped. */
                p[0] = 1.3982832f * lin[r] - 0.3982831f * lin[g];
                p[1] = lin[g];
                p[2] = 1.0429383f * lin[b] - 0.0429383f * lin[g];
                for (k = 0; k < 3; k++) {
                    float v = p[k] < 0 ? 0 : p[k] > 1 ? 1 : p[k];
                    v = v <= 0.0031308f ? 12.92f * v : 1.055f * (float)pow(v, 1 / 2.4) - 0.055f;
                    p[k] = (v < 0 ? 0 : v > 1 ? 1 : v) * (n - 1);
                }
                for (k = 0; k < 3; k++) {
                    float v = lut_at(&l, p, k) + 0.5f;
                    out[i++] = (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
                }
            }
    return out;
}

static unsigned int ex16(const unsigned char *p, int le) { return le ? p[0] | p[1] << 8 : p[0] << 8 | p[1]; }
static unsigned long ex32(const unsigned char *p, int le)
{
    return le ? (unsigned long)p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24
              : (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | p[3];
}

/* The 12-byte entry for `tag` in the IFD at `ifd`, or NULL. */
static unsigned char *exif_entry(unsigned char *t, size_t len, unsigned long ifd, unsigned int tag, int le)
{
    unsigned int i, cnt;
    if (len < 2 || ifd > len - 2) return NULL;
    cnt = ex16(t + ifd, le);
    for (i = 0; i < cnt && ifd + 2 + 12ul * (i + 1) <= len; i++) {
        unsigned char *e = t + ifd + 2 + 12ul * i;
        if (ex16(e, le) == tag) return e;
    }
    return NULL;
}

/* APP1 data (from "Exif"): 1 if the photo is Adobe RGB (ColorSpace 2, or uncalibrated with interop "R03",
 * as cameras write it). mark_srgb: rewrites those two entries in place to sRGB (ColorSpace 1, "R98"). */
static int exif_adobe(unsigned char *a, size_t n, int mark_srgb)
{
    unsigned char *t, *e, *cs, *ip;
    int le, adobe;
    if (n < 14 || memcmp(a, "Exif\0\0", 6)) return 0;
    t = a + 6; n -= 6;
    if (!((t[0] == 'I' && t[1] == 'I') || (t[0] == 'M' && t[1] == 'M'))) return 0;
    le = t[0] == 'I';
    if (!(e = exif_entry(t, n, ex32(t + 4, le), 0x8769, le))) return 0;
    {
        unsigned long sub = ex32(e + 8, le);
        cs = exif_entry(t, n, sub, 0xA001, le);
        ip = exif_entry(t, n, sub, 0xA005, le);
    }
    if (ip) ip = exif_entry(t, n, ex32(ip + 8, le), 1, le);
    if (!cs) return 0;
    adobe = ex16(cs + 8, le) == 2 || (ex16(cs + 8, le) == 0xFFFF && ip && !memcmp(ip + 8, "R03", 3));
    if (adobe && mark_srgb) {
        cs[8] = le ? 1 : 0; cs[9] = le ? 0 : 1;
        if (ip) memcpy(ip + 8, "R98", 3);
    }
    return adobe;
}

/* The photo's first APP1 segment (EXIF), malloc'd, or NULL. */
static unsigned char *app1_load(const char *path, size_t *n)
{
    unsigned char hdr[4], *seg = NULL;
    int i;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fread(hdr, 1, 2, f) == 2 && hdr[0] == 0xFF && hdr[1] == 0xD8) {
        for (i = 0; i < 8; i++) {                     /* EXIF is one of the first segments */
            unsigned int len;
            if (fread(hdr, 1, 4, f) != 4 || hdr[0] != 0xFF || hdr[1] == 0xDA) break;
            len = hdr[2] << 8 | hdr[3];
            if (len < 2) break;
            if (hdr[1] != 0xE1) { if (fseek(f, (long)len - 2, SEEK_CUR)) break; continue; }
            if ((seg = (unsigned char *)malloc(len)) != NULL && fread(seg, 1, len - 2, f) != len - 2) { free(seg); seg = NULL; }
            if (seg) *n = len - 2;
            break;
        }
    }
    fclose(f);
    return seg;
}

int filmlut_is_adobe(const char *path)
{
    size_t n;
    int res = 0;
    unsigned char *seg = app1_load(path, &n);
    if (seg) { res = exif_adobe(seg, n, 0); free(seg); }
    return res;
}

/* Scene brightness from the exposure (EV at ISO 100): log2(N^2 / t) - log2(ISO / 100). 1 if found. */
static int photo_ev(const char *path, float *ev)
{
    size_t n;
    unsigned char *a = app1_load(path, &n), *t, *e, *et, *fn, *is;
    int le, ok = 0;
    if (!a) return 0;
    if (n >= 14 && !memcmp(a, "Exif\0\0", 6)) {
        t = a + 6; n -= 6;
        le = t[0] == 'I';
        if ((t[0] == 'I' && t[1] == 'I') || (t[0] == 'M' && t[1] == 'M')) {
            if ((e = exif_entry(t, n, ex32(t + 4, le), 0x8769, le)) != NULL) {
                unsigned long sub = ex32(e + 8, le), o1, o2;
                et = exif_entry(t, n, sub, 0x829A, le);       /* ExposureTime, RATIONAL */
                fn = exif_entry(t, n, sub, 0x829D, le);       /* FNumber, RATIONAL */
                is = exif_entry(t, n, sub, 0x8827, le);       /* ISO, SHORT */
                if (et && fn && is && (o1 = ex32(et + 8, le)) + 8 <= n && (o2 = ex32(fn + 8, le)) + 8 <= n) {
                    double tn = ex32(t + o1, le), td = ex32(t + o1 + 4, le), fnn = ex32(t + o2, le), fd = ex32(t + o2 + 4, le);
                    double iso = ex16(is + 8, le);
                    if (tn > 0 && td > 0 && fnn > 0 && fd > 0 && iso > 0) {
                        double N = fnn / fd, sec = tn / td;
                        *ev = (float)((log(N * N / sec) - log(iso / 100.0)) / log(2.0));
                        ok = 1;
                    }
                }
            }
        }
    }
    free(a);
    return ok;
}

int filmlut_photo_ev(const char *path, float *ev)
{
    return photo_ev(path, ev);
}

static void markers_to_srgb(jpeg_saved_marker_ptr m)
{
    for (; m; m = m->next)
        if (m->marker == JPEG_APP0 + 1) exif_adobe(m->data, m->data_length, 1);
}

/* ---- film grain ------------------------------------------------------ */

static int g_grain = 0;
/* 0.70: each photo its own grain (outside review: Delta 3200's few bright specks would sit in the same place in every
 * frame, like hot pixels). Up to 0.69 the seeds were fixed: every photo of a size had the same pattern. Now mixed with
 * a hash of the photo's file name (filmlut_apply): the same photo converts the same, no two photos share a pattern. */
static unsigned int g_seed = 0;

static unsigned int name_seed(const char *path)
{
    const char *b = path, *p;
    unsigned int h = 2166136261u;                                 /* FNV-1a of the file name */
    for (p = path; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
    for (p = b; *p; p++) { h ^= (unsigned char)*p; h *= 16777619u; }
    return h;
}

#ifndef GR_MONO_SCALE
#define GR_MONO_SCALE 345.0f   /* black and white looks' grain scale (colour: 240), see grain_tables */
#endif

static float knots(const float *px, const float *pw, int n, float t)
{
    int i = 0;
    while (i < n - 2 && t > px[i + 1]) i++;
    return pw[i] + (pw[i + 1] - pw[i]) * (t - px[i]) / (px[i + 1] - px[i]);
}

/* 0.59, tone t from the look's own black (0) to its own white (1).
 * Colour, as in negative scans: most visible in the lower mids, softer in the shadows (0.42 in deep black), cleaning up
 * steadily from just above mid grey (0.55 at t 0.55, 0.20 at 0.75) to almost nothing in dense highlights (0.04 at
 * white). Until 0.58 it only fell to 0.45, on absolute values: 800T's white is ~245, so its highlights and pale skies kept
 * two-thirds of the grain and it read as the same noise everywhere. A first 0.59 kept full grain up to t 0.45: a lit
 * facade at night (~100 of 255, t 0.4) was as gritty as the dark street (outside review). */
static float colour_weight(float t)
{
    static const float px[10] = { 0, 0.06f, 0.15f, 0.22f, 0.32f, 0.45f, 0.55f, 0.65f, 0.80f, 1 };
    static const float pw[10] = { 0.42f, 0.60f, 0.88f, 1, 1, 0.78f, 0.55f, 0.35f, 0.14f, 0.04f };
    return knots(px, pw, 10, t);
}

/* Black and white, from real Tri-X and Delta 3200 scans: full grain in the mids AND the light tones, less in the darks;
 * 0.59: the deepest blacks nearly clean (0.40 -> 0.10 at black), as the thin negative prints smooth (outside review:
 * "the black clothing is noisy all the way down"), and fading towards white as well, a bell around the mids and light
 * greys: near-white fur looked "sparkly, gritty" (same review; a Kodak HP4 roll of the user's also keeps ~0.35x the mid
 * grain in its brightest tones). Was 0.75 / 0.50 at 0.9 / 1.
 * (A first 0.59 lowered the densest highlights, 0.60 / 0.25 at 0.9 / 1, without evidence: back to the measured curve.) */
/* 0.59, Infrared: full in the mids, then fading from light grey to almost nothing at white, as colour does. With
 * mono_weight (full up to 0.65), an indoor frame at ISO 6400 had pale walls, a white scarf and a bottle covered in
 * fine speckle that read as sensor noise (outside review; the camera's own JPEG is smooth there: it is our grain).
 * Infrared makes much of a frame light grey (foliage, skin), so the light tones carry most of the picture. */
static float ir_weight(float t)
{
    static const float px[9] = { 0, 0.05f, 0.12f, 0.25f, 0.42f, 0.55f, 0.68f, 0.82f, 1 };
    static const float pw[9] = { 0.10f, 0.28f, 0.52f, 0.80f, 1, 0.80f, 0.45f, 0.15f, 0.03f };
    return knots(px, pw, 9, t);
}

static float mono_weight(float t)
{
    static const float px[9] = { 0, 0.05f, 0.12f, 0.25f, 0.42f, 0.65f, 0.80f, 0.90f, 1 };
    static const float pw[9] = { 0.10f, 0.28f, 0.52f, 0.76f, 1, 1, 0.62f, 0.35f, 0.12f };
    return knots(px, pw, 9, t);
}

void filmlut_set_grain(int strength) { g_grain = strength < 0 ? 0 : strength > 100 ? 100 : strength; }

/* 0.70: how much of the colour grain a look keeps in its light tones, 0 (colour_weight) .. 100 (soft_top_weight). Fast
 * and pastel stocks: "a white top is in the upper midtones ... on 800-1600 film you'd still see a faint texture"
 * (outside review, three rounds: 800T and Superia 1600 smooth there, 400H's bright pastel sky cleaner than Portra 400). */
static int g_gtop = 0;
/* 1.05: black-and-white grain on a colour look (Colour Ortho, looks.txt grain=bw): the mono grain, its weights and strength,
 * added to all three channels by the pixel's luminance, so the grain has no colour and the look keeps its own. */
static int g_grain_bw = 0;
/* x1.75 (/256): the grain of Colour Ortho's reference film, measured on official stills at 1600 px (flat patches, luma minus blur), is 6-9;
 * the mono strength, matched to Tri-X and Delta 3200 scans, gave 3-4.4 there even at grain 100, size 300. */
#ifndef GR_BW_BOOST
#define GR_BW_BOOST 448
#endif
void filmlut_set_grain_bw(int on) { g_grain_bw = on ? 1 : 0; }
void filmlut_set_grain_top(int amount) { g_gtop = amount < 0 ? 0 : amount > 100 ? 100 : amount; }

/* 0.72: grain size per look, % of the standard (larger = bigger grains). Superia 1600 against Superia 400: "the grains
 * are visibly larger ... that's what really reads as fast film" (outside review). 0 = 100. */
static int g_gsize = 100;
/* 0.75: Viewfinder: Frame lines: the converted photo is the centre 1/(g_crop/100) of the frame (140: as a 50 mm frame on
 * a 35 mm lens). 100 = the whole frame. Its grain is the negative's, enlarged with it: cells across the crop / crop. */
static int g_crop = 100;
void filmlut_set_crop(int pct) { g_crop = pct <= 100 ? 100 : pct > 300 ? 300 : pct; }
/* 0.89: Format: the converted photo is cut to a film format's shape (centred, inside the frame lines' crop if any), and
 * for 120 film looks as from its larger negative: grain and halation are physical sizes on the film, so on a negative
 * neg times taller they are 1/neg of the frame (finer grain, a tighter halo). 4:3 and XPan are on 35 mm film (neg 1).
 * ratio: long side / short side of the frame (6x4.5 56 x 41.5 mm, 6x7 56 x 69.5, 6x9 56 x 84, XPan 65 x 24). */
typedef struct { float ratio, neg; } film_format;
static const film_format FORMATS[] = {
    {1.5f, 1.0f},                        /* 0 35 mm, 3:2: the whole frame */
    {4.0f / 3.0f, 1.0f},                 /* 1 4:3 */
    {56.0f / 41.5f, 41.5f / 24.0f},      /* 2 6x4.5 */
    {1.0f, 56.0f / 24.0f},               /* 3 6x6 */
    {69.5f / 56.0f, 56.0f / 24.0f},      /* 4 6x7 */
    {84.0f / 56.0f, 56.0f / 24.0f},      /* 5 6x9 */
    {65.0f / 24.0f, 1.0f},               /* 6 XPan */
};
static int g_format = 0;
static float g_fscale = 1.0f;            /* grain cells x this: the format's cut (crop_start) and its negative */
void filmlut_set_format(int f) { g_format = f < 0 || f >= (int)(sizeof FORMATS / sizeof FORMATS[0]) ? 0 : f; g_fscale = 1.0f; }
static float fmt_neg(void) { return FORMATS[g_format].neg; }
/* 0.89: the film look written into the photo's description (EXIF ImageDescription), in place: the a7R II leaves
 * 31 spaces there for it, so nothing in the file moves. Empty: left as the camera wrote it. */
static char g_desc[64];
void filmlut_set_description(const char *d)
{
    size_t i = 0;
    if (d) for (; d[i] && i < sizeof g_desc - 1; i++) g_desc[i] = (d[i] >= 32 && d[i] < 127) ? d[i] : ' ';
    g_desc[i] = 0;
}
void filmlut_set_grain_size(int pct) { g_gsize = pct <= 0 ? 100 : pct < 50 ? 50 : pct > 300 ? 300 : pct; }   /* 1.05: to 300 (was 200) */

/* 0.72, black and white: Delta 3200's bright skies "should still show texture" (outside review of camera frames). */
static float mono_soft_top_weight(float t)
{
    static const float px[4] = { 0.65f, 0.80f, 0.90f, 1 };
    static const float pw[4] = { 1, 0.90f, 0.72f, 0.40f };
    return knots(px, pw, 4, t);
}

static float soft_top_weight(float t)
{
    static const float px[5] = { 0.45f, 0.55f, 0.65f, 0.80f, 1 };
    static const float pw[5] = { 0.86f, 0.78f, 0.66f, 0.45f, 0.15f };
    return knots(px, pw, 5, t);
}

/* Strength x tone weight per output value and channel, for this look: tones are measured between what the look makes of
 * black and of white (its corners), per channel, so faded and capped looks get the same curve over their own range. */
static void bspline_init(void);

static void grain_tables(lut3d *l)
{
    const unsigned char *lo = l->t, *hi = l->t + ((size_t)l->n * l->n * l->n - 1) * 3;
    int c, v;
    bspline_init();
    int mono = l->mono || (g_grain_bw && !l->ir);     /* 1.05: grain=bw uses the black and white curve and strength */
    for (c = 0; c < 3; c++) {
        int b = lo[c], wt = hi[c];
        if (wt - b < 96) { b = 0; wt = 255; }       /* not a usable range (an odd look): absolute tones */
        for (v = 0; v < 256; v++) {
            float t = (float)(v - b) / (float)(wt - b), w;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            w = l->ir ? ir_weight(t) : mono ? mono_weight(t) : colour_weight(t);
            if (g_gtop && !l->ir && !mono && t > 0.45f) w += (soft_top_weight(t) - w) * (float)g_gtop / 100.0f;
            if (g_gtop && mono && !l->ir && t > 0.65f) w += (mono_soft_top_weight(t) - w) * (float)g_gtop / 100.0f;
            /* 0.59: colour 378 -> 240. The larger, clumped grain shows more at screen size than 0.58's at the same
             * strength: a stop heavier than an 800T scan, "pushed two stops" (outside review). 250 -> 240 after
             * 800T's lifted floor moved its tones up the curve (sky +5%). Black and white keeps 0.58's level, which
             * matched real Delta 3200 and Tri-X scans at screen size: the colour cut left it ~40% under. */
            l->gtab[c][v] = (int)(g_grain * w * (mono ? GR_MONO_SCALE : 240.0f) + 0.5f);   /* <= 100 * 400 */
        }
    }
}

/* Triangular noise -65535..65535 from a position hash. */
static inline int tri_noise(unsigned int x, unsigned int y, unsigned int seed)
{
    unsigned int h = x * 0x8da6b343u ^ y * 0xd8163841u ^ seed;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return (int)(h & 0xFFFF) + (int)(h >> 16) - 65535;
}

#ifndef GR_LUMA
#define GR_LUMA 76       /* shared by the three layers (1/256) */
#endif
#ifndef GR_FINE
#define GR_FINE 10       /* per pixel (0.58: 30, which read as even digital noise) */
#endif
/* Black and white grain size (cells along the long side). */
#ifndef GR_CELLS_MONO
#define GR_CELLS_MONO 1500
#endif
#ifndef GR_COARSE_MONO
#define GR_COARSE_MONO 0      /* 0.71: 0 (0.70: 45, added low-frequency mottle: "plasma or cloud noise" on flat light areas) */
#endif
#ifndef GR_CW
#define GR_CW 2         /* colour cells, in eighths of the shared ones (0.99: 3; real scans' colour mottle spreads wider: two pixels
                           out, correlation 0.30 real, 0.12 at 3, 0.31 at 2) */
#endif
#ifndef GR_TAIL
#define GR_TAIL 70        /* 0.58: 160; with the clumps it made white specks */
#endif

/* Adds grain to one row of RGB pixels at absolute row y (same noise wherever the row is processed).
 * The size follows the photo, as on film: smooth clumps from two offset grids of interpolated noise, plus a little fine
 * noise (0.53). 0.55, from real scans: each colour layer also has grain of its own, and each layer's grain depends on that
 * layer's own tone (a layer with little dye has little grain). Before, the same amount was added to R, G and B: no colour
 * variation, and dark grey dots on saturated colours. Black and white looks: one layer.
 * 0.59: larger and softer (bigger cells, a third of the per-pixel noise), and clumped: a coarser grid adds slow mottle
 * and also sets how strong the grain is around it, so it gathers in patches instead of sitting evenly. The amplitude
 * per tone comes from grain_tables(): the shared grain by the pixel's luminance, each layer's own by its tone. */
#ifndef GR_OCT_MONO
#define GR_OCT_MONO 13          /* the second octave's cells, in tenths of the first's (0.70: 6, coarser: soft clouds in flat light areas) */
#endif
#ifndef GR_W0_MONO
#define GR_W0_MONO 250          /* first octave (1/256) */
#endif
#ifndef GR_W1_MONO
#define GR_W1_MONO 178          /* second octave (1/256) */
#endif
#ifndef GR_CLUMP2_MONO
#define GR_CLUMP2_MONO 1050     /* clump modulation (0.69: GR_CLUMP_MONO 620 on one octave; 0.70: 380; 0.72: 200). After 0.99: real grain
                                   gathers in patches, excess kurtosis 0.4-0.6 in scans, ours 0.12 -> 0.34, strength +1% */
#endif

/* Cubic B-spline weights (1/1024) for a position 0..255 between two cells: smooth, no plateaus, no creases. */
static int g_bsw[256][4];
static int g_bsw_ready = 0;
static void bspline_init(void)
{
    int i;
    if (g_bsw_ready) return;
    for (i = 0; i < 256; i++) {
        double t = i / 256.0, t2 = t * t, t3 = t2 * t;
        g_bsw[i][0] = (int)(1024 * (1 - t) * (1 - t) * (1 - t) / 6 + 0.5);
        g_bsw[i][1] = (int)(1024 * (3 * t3 - 6 * t2 + 4) / 6 + 0.5);
        g_bsw[i][2] = (int)(1024 * (-3 * t3 + 3 * t2 + 3 * t + 1) / 6 + 0.5);
        g_bsw[i][3] = 1024 - g_bsw[i][0] - g_bsw[i][1] - g_bsw[i][2];
    }
    g_bsw_ready = 1;
}

/* One octave of B-spline value noise along a row: four column values (each already blended over four rows). */
typedef struct { unsigned int pos, step, seed, c, cy; const int *wy; int col[4]; } bs_oct;

static inline int bs_col(const bs_oct *o, unsigned int cx)
{
    return (o->wy[0] * tri_noise(cx, o->cy - 1, o->seed) + o->wy[1] * tri_noise(cx, o->cy, o->seed) +
            o->wy[2] * tri_noise(cx, o->cy + 1, o->seed) + o->wy[3] * tri_noise(cx, o->cy + 2, o->seed)) >> 10;
}

static void bs_start(bs_oct *o, unsigned int y, unsigned int step, unsigned int ystep, unsigned int xoff, unsigned int yoff,
                     unsigned int seed)
{
    unsigned int v = y * ystep + yoff;
    int j;
    o->pos = xoff; o->step = step; o->seed = seed; o->c = xoff >> 16;
    o->cy = v >> 16; o->wy = g_bsw[(v >> 8) & 255];
    for (j = 0; j < 4; j++) o->col[j] = bs_col(o, o->c - 1 + j);
}

static inline int bs_next(bs_oct *o)
{
    const int *w = g_bsw[(o->pos >> 8) & 255];
    int n = (w[0] * o->col[0] + w[1] * o->col[1] + w[2] * o->col[2] + w[3] * o->col[3]) >> 10;
    o->pos += o->step;
    while (o->pos >> 16 != o->c) {
        o->c++; o->col[0] = o->col[1]; o->col[1] = o->col[2]; o->col[2] = o->col[3]; o->col[3] = bs_col(o, o->c + 2);
    }
    return n;
}

/* 0.70, black and white: two octaves of value noise at different scales (the second coarser), cubic B-spline blended
 * over 4 x 4 cells, with gentler clumping. Up to 0.69 B&W used the colour path: one scale twice (two grids half a cell
 * apart), linear blends, and the clump field raising and lowering it 0.4-1.6x; at 100% HP5 and Delta 3200 showed curls
 * and strands "like short curls of thread", and faint diagonal creases (outside review: "looks procedural ... real
 * silver grain is irregular clumps with no direction"). A first 0.70 blended with smoothstep: the strands went, but
 * each cell flattened into a small square plateau, "stair-stepped edges ... a coarse pixel lattice" (same review).
 * The B-spline has neither. Colour is unchanged (byte-identical). */
/* bw (1.05, grain=bw): a colour image; the same grain value is added to each channel, scaled by the pixel's luminance. */
static inline void mono_put(unsigned char *px, int nn, const int *tr, int bw)
{
    if (!bw) {
        int r = px[0] + ((nn * tr[px[0]] + (1 << 20)) >> 21);
        px[0] = px[1] = px[2] = (unsigned char)(r < 0 ? 0 : r > 255 ? 255 : r);
    } else {
        int v = (px[0] * 77 + px[1] * 150 + px[2] * 29) >> 8, d = (nn * tr[v] + (1 << 20)) >> 21, c, r;
        d = (d * GR_BW_BOOST + (d < 0 ? -128 : 128)) / 256;    /* after the product: tr * nn stays inside an int */
        for (c = 0; c < 3; c++) { r = px[c] + d; px[c] = (unsigned char)(r < 0 ? 0 : r > 255 ? 255 : r); }
    }
}

static void grain_row_mono_ref(const lut3d *lut, unsigned char *px, unsigned int width, unsigned int height, unsigned int y, int bw)
{
    const int *tr = lut->gtab[0];
    unsigned int x, size = width > height ? width : height;
    unsigned int cells = GR_CELLS_MONO * 10000 / (g_gsize * g_crop);   /* = * 100 / g_gsize uncropped */
    if (g_fscale != 1.0f) cells = (unsigned int)(cells * g_fscale + 0.5f);   /* 0.89: Format */
    unsigned int step = size > cells * 3 / 2 ? (cells << 16) / size : 43690;
    unsigned int step1 = step * GR_OCT_MONO / 10, zstep = step * 2 / 5;
    bs_oct o0, o1, oz;
    bs_start(&o0, y, step, step, 0, 0, 0x5bd1e995u ^ g_seed);
    bs_start(&o1, y, step1, step1, 0x3700u, 0x5300u, 0x27d4eb2fu ^ g_seed);
    bs_start(&oz, y, zstep, zstep, 0x6000u, 0x6000u, 0x85ebca6bu ^ g_seed);
    for (x = 0; x < width; x++, px += 3) {
        int n0 = bs_next(&o0), n1 = bs_next(&o1), cl = bs_next(&oz);
        int n = (n0 * GR_W0_MONO + n1 * GR_W1_MONO) >> 8;
        n = (n * GR_LUMA + tri_noise(x, y, 0x165667b1u) * GR_FINE) >> 12;
        n = (n * (1024 + (cl * GR_CLUMP2_MONO >> 16)) >> 10) + (cl * GR_COARSE_MONO >> 12);
        n += (n * (n < 0 ? -n : n) >> 10) * GR_TAIL >> 8;
        mono_put(px, n, tr, bw);
    }
}

/* 0.72, colour: the black and white shape. Shared grain: two B-spline octaves (the second finer), no slow clump layer
 * added, light clumping; each layer's own grain (colour): B-spline too. Up to 0.71 colour used one scale twice (two grids
 * half a cell apart, linear blends), a clump field 0.6-1.4x and a slow layer added: at 100% "larger, blotchier clumps
 * that read as mottling", 800T's dusk sky "patchy colour mottle", Superia 1600 "coarse, coloured speckle" (outside
 * review, blind A / B on 800T, Portra 400, Superia 1600: this one, "smaller, lower-chroma grain is right across the
 * set"). Calibrated to the approved strengths (sky patch within 2%) and colour amount. */
#ifndef GR_CELLS_CBS
#define GR_CELLS_CBS 1900
#endif
#ifndef GR_OCT_CBS
#define GR_OCT_CBS 13
#endif
#ifndef GR_W0_CBS
#define GR_W0_CBS 330
#endif
#ifndef GR_W1_CBS
#define GR_W1_CBS 235
#endif
#ifndef GR_CLUMP_CBS
#define GR_CLUMP_CBS 1000        /* after 0.99 (was 150): as GR_CLUMP2_MONO, kurtosis 0.12 -> 0.34, strength +1% */
#endif
#ifndef GR_CHROMA_CBS
#define GR_CHROMA_CBS 32
#endif
static void grain_row_colour_ref(const lut3d *lut, unsigned char *px, unsigned int width, unsigned int height, unsigned int y)
{
    const int *tr = lut->gtab[0], *tg = lut->gtab[1], *tb = lut->gtab[2];
    unsigned int x, size = width > height ? width : height;
    unsigned int cells = GR_CELLS_CBS * 10000 / (g_gsize * g_crop);
    if (g_fscale != 1.0f) cells = (unsigned int)(cells * g_fscale + 0.5f);   /* 0.89: Format */
    /* larger colour grains are smoother: their colour scaled by size^1.5 keeps it in proportion to the brightness grain */
    int chroma = (int)(GR_CHROMA_CBS * (g_gsize / 100.0) * sqrt(g_gsize / 100.0) + 0.5);
    unsigned int step = size > cells * 3 / 2 ? (cells << 16) / size : 43690;
    unsigned int step1 = step * GR_OCT_CBS / 10, wstep = step * GR_CW / 8, zstep = step * 2 / 5;
    bs_oct o0, o1, ou, ov, oz;
    bs_start(&o0, y, step, step, 0, 0, 0x5bd1e995u ^ g_seed);
    bs_start(&o1, y, step1, step1, 0x3700u, 0x5300u, 0x27d4eb2fu ^ g_seed);
    bs_start(&ou, y, wstep, wstep, 0x2100u, 0x4400u, 0x3c6ef372u ^ g_seed);
    bs_start(&ov, y, wstep, wstep, 0x9100u, 0xa400u, 0x1b873593u ^ g_seed);
    bs_start(&oz, y, zstep, zstep, 0x6000u, 0x6000u, 0x85ebca6bu ^ g_seed);
    for (x = 0; x < width; x++, px += 3) {
        int n0 = bs_next(&o0), n1 = bs_next(&o1), cl = bs_next(&oz);
        int cu = bs_next(&ou) * chroma >> 11, cv = bs_next(&ov) * chroma >> 11;
        int n = (n0 * GR_W0_CBS + n1 * GR_W1_CBS) >> 8, ln, r, g, b;
        n = (n * GR_LUMA + tri_noise(x, y, 0x165667b1u) * GR_FINE) >> 12;
        n = n * (1024 + (cl * GR_CLUMP_CBS >> 16)) >> 10;
        n += (n * (n < 0 ? -n : n) >> 10) * GR_TAIL >> 8;
        ln = n * tg[(px[0] * 77 + px[1] * 150 + px[2] * 29) >> 8];
        r = px[0] + ((ln + cu * tr[px[0]] + (1 << 20)) >> 21);
        g = px[1] + ((ln - ((cu + cv) >> 1) * tg[px[1]] + (1 << 20)) >> 21);
        b = px[2] + ((ln + cv * tb[px[2]] + (1 << 20)) >> 21);
        px[0] = (unsigned char)(r < 0 ? 0 : r > 255 ? 255 : r);
        px[1] = (unsigned char)(g < 0 ? 0 : g > 255 ? 255 : g);
        px[2] = (unsigned char)(b < 0 ? 0 : b > 255 ? 255 : b);
    }
}

/* 0.90: the same grain, computed in tight passes. The rows above (kept as the reference, and for a look whose cells
 * would be smaller than a pixel) walk five octaves at once, each with its position, cell and four column values:
 * about 30 values alive per pixel. Compiled for the camera that loop keeps them all in memory: ~300 instructions and
 * ~200 loads and stores per pixel, 1.6-2.0 microseconds per pixel measured on the a7R II, four times what its
 * arithmetic takes alone (0.90 test build, LOG.TXT "grain ns/px": row 1586-1999, its hashes 120, its blends 284-343).
 * Here: GR_CH pixels at a time, one octave after the other. For each, first the column values the chunk needs (the
 * four-row blend of the cell noise, exactly bs_col), then per pixel the four-column blend (exactly bs_next: at pixel x
 * the octave's position is xoff + x * step, its cell that >> 16, its columns cell - 1 .. cell + 2). Then one loop
 * puts the octaves together as before. Every value is the same integer as before: the output is byte-identical. */
#define GR_CH 512
static inline void oct_run(int *out, unsigned int n, unsigned int pos, unsigned int step, unsigned int seed,
                           unsigned int cy, const int *wy)
{
    int cv[GR_CH + 8];
    const unsigned int c0 = pos >> 16, nc = ((pos + (n - 1) * step) >> 16) - c0 + 4;
    const int w0 = wy[0], w1 = wy[1], w2 = wy[2], w3 = wy[3];
    unsigned int k;
    for (k = 0; k < nc; k++) {
        unsigned int cx = c0 - 1 + k;
        cv[k] = (w0 * tri_noise(cx, cy - 1, seed) + w1 * tri_noise(cx, cy, seed) +
                 w2 * tri_noise(cx, cy + 1, seed) + w3 * tri_noise(cx, cy + 2, seed)) >> 10;
    }
    for (k = 0; k < n; k++) {
        const int *w = g_bsw[(pos >> 8) & 255], *q = cv + ((pos >> 16) - c0);
        out[k] = (w[0] * q[0] + w[1] * q[1] + w[2] * q[2] + w[3] * q[3]) >> 10;
        pos += step;
    }
}

/* one octave's row: where it starts, its step, seed, cell row and row weights (as bs_start) */
typedef struct { unsigned int xoff, step, seed, cy; const int *wy; } oct_row;
static inline void oct_row_set(oct_row *o, unsigned int y, unsigned int step, unsigned int xoff, unsigned int yoff, unsigned int seed)
{
    unsigned int v = y * step + yoff;
    o->xoff = xoff; o->step = step; o->seed = seed; o->cy = v >> 16; o->wy = g_bsw[(v >> 8) & 255];
}

static void grain_row_mono(const lut3d *lut, unsigned char *px, unsigned int width, unsigned int height, unsigned int y, int bw)
{
    const int *tr = lut->gtab[0];
    unsigned int x, x0, size = width > height ? width : height;
    unsigned int cells = GR_CELLS_MONO * 10000 / (g_gsize * g_crop);   /* = * 100 / g_gsize uncropped */
    if (g_fscale != 1.0f) cells = (unsigned int)(cells * g_fscale + 0.5f);   /* 0.89: Format */
    unsigned int step = size > cells * 3 / 2 ? (cells << 16) / size : 43690;
    unsigned int step1 = step * GR_OCT_MONO / 10, zstep = step * 2 / 5;
    oct_row o0, o1, oz;
    int b0[GR_CH], b1[GR_CH], bz[GR_CH];
    if (step1 > 65536 || step > 65536) { grain_row_mono_ref(lut, px, width, height, y, bw); return; }
    oct_row_set(&o0, y, step, 0, 0, 0x5bd1e995u ^ g_seed);
    oct_row_set(&o1, y, step1, 0x3700u, 0x5300u, 0x27d4eb2fu ^ g_seed);
    oct_row_set(&oz, y, zstep, 0x6000u, 0x6000u, 0x85ebca6bu ^ g_seed);
    for (x0 = 0; x0 < width; x0 += GR_CH) {
        unsigned int n = width - x0 < GR_CH ? width - x0 : GR_CH, i;
        oct_run(b0, n, o0.xoff + x0 * o0.step, o0.step, o0.seed, o0.cy, o0.wy);
        oct_run(b1, n, o1.xoff + x0 * o1.step, o1.step, o1.seed, o1.cy, o1.wy);
        oct_run(bz, n, oz.xoff + x0 * oz.step, oz.step, oz.seed, oz.cy, oz.wy);
        for (i = 0, x = x0; i < n; i++, x++, px += 3) {
            int n0 = b0[i], n1 = b1[i], cl = bz[i];
            int nn = (n0 * GR_W0_MONO + n1 * GR_W1_MONO) >> 8;
            nn = (nn * GR_LUMA + tri_noise(x, y, 0x165667b1u) * GR_FINE) >> 12;
            nn = (nn * (1024 + (cl * GR_CLUMP2_MONO >> 16)) >> 10) + (cl * GR_COARSE_MONO >> 12);
            nn += (nn * (nn < 0 ? -nn : nn) >> 10) * GR_TAIL >> 8;
            mono_put(px, nn, tr, bw);
        }
    }
}

static void grain_row_colour(const lut3d *lut, unsigned char *px, unsigned int width, unsigned int height, unsigned int y)
{
    const int *tr = lut->gtab[0], *tg = lut->gtab[1], *tb = lut->gtab[2];
    unsigned int x, x0, size = width > height ? width : height;
    unsigned int cells = GR_CELLS_CBS * 10000 / (g_gsize * g_crop);
    if (g_fscale != 1.0f) cells = (unsigned int)(cells * g_fscale + 0.5f);   /* 0.89: Format */
    /* larger colour grains are smoother: their colour scaled by size^1.5 keeps it in proportion to the brightness grain */
    const int chroma = (int)(GR_CHROMA_CBS * (g_gsize / 100.0) * sqrt(g_gsize / 100.0) + 0.5);
    unsigned int step = size > cells * 3 / 2 ? (cells << 16) / size : 43690;
    unsigned int step1 = step * GR_OCT_CBS / 10, wstep = step * GR_CW / 8, zstep = step * 2 / 5;
    oct_row o0, o1, ou, ov, oz;
    int b0[GR_CH], b1[GR_CH], bu[GR_CH], bv[GR_CH], bz[GR_CH];
    if (step1 > 65536 || step > 65536) { grain_row_colour_ref(lut, px, width, height, y); return; }
    oct_row_set(&o0, y, step, 0, 0, 0x5bd1e995u ^ g_seed);
    oct_row_set(&o1, y, step1, 0x3700u, 0x5300u, 0x27d4eb2fu ^ g_seed);
    oct_row_set(&ou, y, wstep, 0x2100u, 0x4400u, 0x3c6ef372u ^ g_seed);
    oct_row_set(&ov, y, wstep, 0x9100u, 0xa400u, 0x1b873593u ^ g_seed);
    oct_row_set(&oz, y, zstep, 0x6000u, 0x6000u, 0x85ebca6bu ^ g_seed);
    for (x0 = 0; x0 < width; x0 += GR_CH) {
        unsigned int n = width - x0 < GR_CH ? width - x0 : GR_CH, i;
        oct_run(b0, n, o0.xoff + x0 * o0.step, o0.step, o0.seed, o0.cy, o0.wy);
        oct_run(b1, n, o1.xoff + x0 * o1.step, o1.step, o1.seed, o1.cy, o1.wy);
        oct_run(bu, n, ou.xoff + x0 * ou.step, ou.step, ou.seed, ou.cy, ou.wy);
        oct_run(bv, n, ov.xoff + x0 * ov.step, ov.step, ov.seed, ov.cy, ov.wy);
        oct_run(bz, n, oz.xoff + x0 * oz.step, oz.step, oz.seed, oz.cy, oz.wy);
        for (i = 0, x = x0; i < n; i++, x++, px += 3) {
            int n0 = b0[i], n1 = b1[i], cl = bz[i];
            int cu = bu[i] * chroma >> 11, cv = bv[i] * chroma >> 11;
            int nn = (n0 * GR_W0_CBS + n1 * GR_W1_CBS) >> 8, ln, r, g, b;
            nn = (nn * GR_LUMA + tri_noise(x, y, 0x165667b1u) * GR_FINE) >> 12;
            nn = nn * (1024 + (cl * GR_CLUMP_CBS >> 16)) >> 10;
            nn += (nn * (nn < 0 ? -nn : nn) >> 10) * GR_TAIL >> 8;
            ln = nn * tg[(px[0] * 77 + px[1] * 150 + px[2] * 29) >> 8];
            r = px[0] + ((ln + cu * tr[px[0]] + (1 << 20)) >> 21);
            g = px[1] + ((ln - ((cu + cv) >> 1) * tg[px[1]] + (1 << 20)) >> 21);
            b = px[2] + ((ln + cv * tb[px[2]] + (1 << 20)) >> 21);
            px[0] = (unsigned char)(r < 0 ? 0 : r > 255 ? 255 : r);
            px[1] = (unsigned char)(g < 0 ? 0 : g > 255 ? 255 : g);
            px[2] = (unsigned char)(b < 0 ? 0 : b > 255 ? 255 : b);
        }
    }
}

static int g_bench_grain = 0;        /* test builds: 1 = time the grain rows after a conversion (LOG.TXT) */
void filmlut_set_bench_grain(int on) { g_bench_grain = on; }
static int g_grain_ref = 0;          /* test harness: 1 = the reference rows */
void filmlut_set_grain_ref(int on) { g_grain_ref = on; }

/* 0.90 TEST BUILD ONLY: what a grain row costs on the camera, ns per pixel, appended to LOG.TXT's line: the reference
 * row (A) and the passes (B). Rows as a thread gets them: 8 in a row, then 16 skipped. */
static double tnow(void);
static void grain_bench(const lut3d *lut, unsigned int width, unsigned int height, char *out, size_t outlen)
{
    enum { SLOTS = 6 };
    unsigned char *row = (unsigned char *)malloc((size_t)width * 3);
    double t[2], tf;
    unsigned int x, s8, i;
    int v, save = g_grain;
    if (!row || lut->mono) { free(row); return; }
    if (!g_grain) g_grain = 50;
    tf = tnow();
    for (s8 = 0; s8 < SLOTS * 8; s8++) for (x = 0; x < width * 3; x++) row[x] = (unsigned char)(96 + (x & 63));
    tf = tnow() - tf;
    for (v = 0; v < 2; v++) {
        double t0 = tnow();
        for (s8 = 0; s8 < SLOTS; s8++)
            for (i = 0; i < 8; i++) {
                unsigned int y = 1000 + s8 * 24 + i;
                for (x = 0; x < width * 3; x++) row[x] = (unsigned char)(96 + (x & 63));
                if (v == 0) grain_row_colour_ref(lut, row, width, height, y);
                else grain_row_colour(lut, row, width, height, y);
            }
        t[v] = (tnow() - t0 - tf) * 1e9 / ((double)width * SLOTS * 8);
    }
    g_grain = save;
    free(row);
    snprintf(out, outlen, " | grain ns/px: A %.0f B %.0f", t[0], t[1]);
}

static void grain_row(const lut3d *lut, unsigned char *px, unsigned int width, unsigned int height, unsigned int y)
{
    if (!g_grain) return;
    int bw = !lut->mono && !lut->ir && g_grain_bw;                 /* 1.05: black-and-white grain on a colour look */
    if (g_grain_ref) { if (lut->mono || bw) grain_row_mono_ref(lut, px, width, height, y, bw); else grain_row_colour_ref(lut, px, width, height, y); return; }
    if (lut->mono || bw) grain_row_mono(lut, px, width, height, y, bw);
    else grain_row_colour(lut, px, width, height, y);
}

/* 1.07: the same grain again, for the rows of one MCU row together, in tiles of GR_TW pixels x up to 8 rows. Byte-identical
 * to the rows above. What a tile saves:
 * - the noise of a cell is hashed once per tile, not once per picture row (a cell is 2-11 rows high);
 * - the blend weights across depend on x only: loaded once for the tile's 8 rows.
 * (0.90 tried keeping cell rows for a whole picture row: slower, they fell out of the cache. A tile's stay in it.)
 * Noise is kept as 0..131070 (tri_noise + 65535). The weights add up to 1024 exactly, so after each >> 10 the offset is
 * still exactly 65535, and it is taken off once, in the constants of the last step. */
#define GR_TW 64
#define GR_TH 8
#define GR_TS (GR_TW + 8)               /* cells a tile can touch: at most one per pixel, + 4 */
#define GR_TN (GR_TW * GR_TH)           /* values in a tile */
#define GR_OFF 65535

typedef struct { unsigned int xoff, yoff, step, seed; } oct_def;

static void oct_tile(int *out, const oct_def *o, unsigned int x0, unsigned int n, unsigned int y0, unsigned int nr)
{
    int noise[4][GR_TS], cv[GR_TH][GR_TS];
    unsigned int have[4], pos = o->xoff + x0 * o->step, i, j, k;
    const unsigned int step = o->step, c0 = pos >> 16, nc = ((pos + (n - 1) * step) >> 16) - c0 + 4;
    for (i = 0; i < nr; i++) {
        const unsigned int v = (y0 + i) * step + o->yoff, cy = v >> 16;
        const int *wy = g_bsw[(v >> 8) & 255];
        const int w0 = wy[0], w1 = wy[1], w2 = wy[2], w3 = wy[3];
        const int *a, *b, *c, *d;
        int *q = cv[i];
        for (j = 0; j < 4; j++) {
            const unsigned int row = cy - 1 + j;
            int *t = noise[row & 3];
            unsigned int hx, hy;
            if (i && have[row & 3] == row) continue;
            have[row & 3] = row;
            hx = (c0 - 1) * 0x8da6b343u; hy = row * 0xd8163841u ^ o->seed;
            for (k = 0; k < nc; k++, hx += 0x8da6b343u) {
                unsigned int h = hx ^ hy;                          /* tri_noise */
                h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
                t[k] = (int)((h & 0xFFFF) + (h >> 16));
            }
        }
        a = noise[(cy - 1) & 3]; b = noise[cy & 3]; c = noise[(cy + 1) & 3]; d = noise[(cy + 2) & 3];
        for (k = 0; k < nc; k++) q[k] = (w0 * a[k] + w1 * b[k] + w2 * c[k] + w3 * d[k]) >> 10;
    }
    for (k = 0; k < n; k++, pos += step) {
        const int *w = g_bsw[(pos >> 8) & 255], *q = cv[0] + ((pos >> 16) - c0);
        const int w0 = w[0], w1 = w[1], w2 = w[2], w3 = w[3];
        int *p = out + k * GR_TH;
#define OCT1 *p++ = (w0 * q[0] + w1 * q[1] + w2 * q[2] + w3 * q[3]) >> 10; q += GR_TS
        if (nr == GR_TH) { OCT1; OCT1; OCT1; OCT1; OCT1; OCT1; OCT1; OCT1; }
        else for (i = nr; i; i--) { OCT1; }
#undef OCT1
    }
}

/* One row of a tile: the two octaves, the fine noise, the clumping and the tail (as in grain_row_mono / _colour), into b0. */
/* p: the row in b1; bz is GR_TN before it, b0 GR_TN after it (one pointer: short of registers). */
#define GR_MIX(W0, W1, CL, COARSE) \
    for (; n; n--, p += GR_TH, hx += 0x8da6b343u) { \
        unsigned int h = hx ^ hy;                                  /* tri_noise(x, y, 0x165667b1u) */ \
        int nn = (p[GR_TN] * (W0) + p[0] * (W1) - GR_OFF * ((W0) + (W1))) >> 8; \
        h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15; \
        nn = (nn * GR_LUMA + (int)((h & 0xFFFF) + (h >> 16)) * GR_FINE - GR_OFF * GR_FINE) >> 12; \
        nn = nn * ((p[-GR_TN] * (CL) + (1024 << 16) - GR_OFF * (CL)) >> 16) >> 10; \
        if (COARSE) nn += (p[-GR_TN] - GR_OFF) * (COARSE) >> 12; \
        nn += (nn * (nn < 0 ? -nn : nn) >> 10) * GR_TAIL >> 8; \
        p[GR_TN] = nn; \
    }
static NOINLINE void grain_mix_mono(int *p, unsigned int n, unsigned int hx, unsigned int hy)
{
    GR_MIX(GR_W0_MONO, GR_W1_MONO, GR_CLUMP2_MONO, GR_COARSE_MONO)
}
static NOINLINE void grain_mix_colour(int *p, unsigned int n, unsigned int hx, unsigned int hy)
{
    GR_MIX(GR_W0_CBS, GR_W1_CBS, GR_CLUMP_CBS, 0)
}
#undef GR_MIX

/* p: the row in bu; the grain (b0) is GR_TN before it, bv GR_TN after it. t: gtab[0] (gtab[1] = t + 256, [2] = t + 512). */
static NOINLINE void grain_add(unsigned char *px, const int *p, unsigned int n, int chroma, const int *t)
{
    const int off = GR_OFF * chroma;
    for (; n; n--, p += GR_TH, px += 3) {
        const int p0 = px[0], p1 = px[1], p2 = px[2];
        const int cu = (p[0] * chroma - off) >> 11, cv = (p[GR_TN] * chroma - off) >> 11;
        const int ln = p[-GR_TN] * t[256 + ((p0 * 77 + p1 * 150 + p2 * 29) >> 8)] + (1 << 20);
        px[0] = (unsigned char)clamp8(p0 + ((ln + cu * t[p0]) >> 21));
        px[1] = (unsigned char)clamp8(p1 + ((ln - ((cu + cv) >> 1) * t[256 + p1]) >> 21));
        px[2] = (unsigned char)clamp8(p2 + ((ln + cv * t[512 + p2]) >> 21));
    }
}

static NOINLINE void grain_add_mono(unsigned char *px, const int *p, unsigned int n, const int *t)
{
    for (; n; n--, p += GR_TH, px += 3) {
        const int v = px[0];
        px[0] = px[1] = px[2] = (unsigned char)clamp8(v + ((*p * t[v] + (1 << 20)) >> 21));
    }
}

/* rows: nr (<= 8) rows of `width` pixels, picture rows y0.. of a picture of width x height. */
static void grain_rows(const lut3d *lut, JSAMPARRAY rows, unsigned int nr, unsigned int width, unsigned int pw, unsigned int height, unsigned int y0)
{
    const int bw = !lut->mono && !lut->ir && g_grain_bw, mono = lut->mono || bw;      /* as grain_row */
    const int *tr = lut->gtab[0];
    const unsigned int size = pw > height ? pw : height;
    unsigned int cells = (mono ? GR_CELLS_MONO : GR_CELLS_CBS) * 10000 / (g_gsize * g_crop), step, step1, x0, i, k;
    const int chroma = (int)(GR_CHROMA_CBS * (g_gsize / 100.0) * sqrt(g_gsize / 100.0) + 0.5);
    int buf[5 * GR_TN], *const bz = buf, *const b1 = buf + GR_TN, *const b0 = b1 + GR_TN, *const bu = b0 + GR_TN, *const bv = bu + GR_TN;
    oct_def o0, o1, oz, ou, ov;
    if (!g_grain) return;
    if (g_fscale != 1.0f) cells = (unsigned int)(cells * g_fscale + 0.5f);   /* 0.89: Format */
    step = size > cells * 3 / 2 ? (cells << 16) / size : 43690;
    step1 = step * (mono ? GR_OCT_MONO : GR_OCT_CBS) / 10;
    if (step > 65536 || step1 > 65536 || g_grain_ref || nr > GR_TH) {
        for (i = 0; i < nr; i++) grain_row(lut, rows[i], pw, height, y0 + i);
        return;
    }
    o0.xoff = 0;       o0.yoff = 0;       o0.step = step;             o0.seed = 0x5bd1e995u ^ g_seed;
    o1.xoff = 0x3700u; o1.yoff = 0x5300u; o1.step = step1;            o1.seed = 0x27d4eb2fu ^ g_seed;
    oz.xoff = 0x6000u; oz.yoff = 0x6000u; oz.step = step * 2 / 5;     oz.seed = 0x85ebca6bu ^ g_seed;
    ou.xoff = 0x2100u; ou.yoff = 0x4400u; ou.step = step * GR_CW / 8; ou.seed = 0x3c6ef372u ^ g_seed;
    ov.xoff = 0x9100u; ov.yoff = 0xa400u; ov.step = step * GR_CW / 8; ov.seed = 0x1b873593u ^ g_seed;
    for (x0 = 0; x0 < width; x0 += GR_TW) {
        const unsigned int n = width - x0 < GR_TW ? width - x0 : GR_TW;
        oct_tile(b0, &o0, x0, n, y0, nr);
        oct_tile(b1, &o1, x0, n, y0, nr);
        oct_tile(bz, &oz, x0, n, y0, nr);
        if (!mono) { oct_tile(bu, &ou, x0, n, y0, nr); oct_tile(bv, &ov, x0, n, y0, nr); }
        for (i = 0; i < nr; i++) {
            unsigned char *px = rows[i] + (size_t)x0 * 3;
            const unsigned int hx = x0 * 0x8da6b343u, hy = (y0 + i) * 0xd8163841u ^ 0x165667b1u;
            if (!mono) {
                grain_mix_colour(b1 + i, n, hx, hy);
                grain_add(px, bu + i, n, chroma, tr);
            } else {
                grain_mix_mono(b1 + i, n, hx, hy);
                if (!bw) grain_add_mono(px, b0 + i, n, tr);
                else for (k = i; k < n * GR_TH; k += GR_TH, px += 3) mono_put(px, b0[k], tr, bw);
            }
        }
    }
}

/* ---- reading the photo ------------------------------------------------ */

/* 1.07: libjpeg's own file source, with a 64 KB buffer. libjpeg decodes a 4:2:2 MCU by its fast Huffman path only while
 * 2 KB are in the buffer: with the library's 4 KB one, about half of a photo went through the slow path (and Android
 * 2.3 read it 1 KB at a time). Reads from the file's current position, past stdio. */
#define SRC_BUF 65536
typedef struct { struct jpeg_source_mgr pub; int fd; int start; JOCTET *buf; } file_src;

static void src_nop(j_decompress_ptr c) { (void)c; }

static boolean src_fill(j_decompress_ptr c)
{
    file_src *s = (file_src *)c->src;
    long n;
    do n = (long)read(s->fd, s->buf, SRC_BUF); while (n < 0 && errno == EINTR);
    if (n <= 0) {                                      /* as jdatasrc.c: an error for an empty file, else a warning */
        if (s->start) ERREXIT(c, JERR_INPUT_EMPTY);
        WARNMS(c, JWRN_JPEG_EOF);
        s->buf[0] = 0xFF; s->buf[1] = JPEG_EOI;
        n = 2;
    }
    s->pub.next_input_byte = s->buf;
    s->pub.bytes_in_buffer = (size_t)n;
    s->start = 0;
    return TRUE;
}

static void src_skip(j_decompress_ptr c, long n)
{
    struct jpeg_source_mgr *s = c->src;
    if (n <= 0) return;
    while (n > (long)s->bytes_in_buffer) { n -= (long)s->bytes_in_buffer; src_fill(c); }
    s->next_input_byte += n;
    s->bytes_in_buffer -= (size_t)n;
}

static void src_file(j_decompress_ptr c, FILE *f)
{
    file_src *s = (file_src *)(*c->mem->alloc_small)((j_common_ptr)c, JPOOL_PERMANENT, sizeof *s);
    s->buf = (JOCTET *)(*c->mem->alloc_large)((j_common_ptr)c, JPOOL_PERMANENT, SRC_BUF);
    s->fd = fileno(f);
    s->start = 1;
    lseek(s->fd, ftell(f), SEEK_SET);                  /* where stdio is, whatever it has read ahead */
    s->pub.init_source = src_nop;
    s->pub.fill_input_buffer = src_fill;
    s->pub.skip_input_data = src_skip;
    s->pub.resync_to_restart = jpeg_resync_to_restart;
    s->pub.term_source = src_nop;
    s->pub.next_input_byte = NULL;
    s->pub.bytes_in_buffer = 0;
    c->src = &s->pub;
}

/* ---- embedded preview (MPF) ------------------------------------------ */

static unsigned int rd16(const unsigned char *p, int le) { return le ? p[0] | p[1] << 8 : p[0] << 8 | p[1]; }
static unsigned long rd32(const unsigned char *p, int le)
{
    return le ? (unsigned long)p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24
              : (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | p[3];
}

/* Sony (and most cameras) store a screen-size preview (a7R II: 1616x1080) as a second image in the
 * file, listed in the APP2 "MPF" segment. Returns its file offset (validated: starts with SOI), or 0
 * if there is none. Leaves the file position undefined. Only the header segments are read. */
static long mpf_preview_offset(FILE *f)
{
    unsigned char hdr[4], *seg = NULL;
    long pos = 2, found = 0;
    if (fseek(f, 0, SEEK_SET) || fread(hdr, 1, 2, f) != 2 || hdr[0] != 0xFF || hdr[1] != 0xD8) return 0;
    for (;;) {
        unsigned int len;
        if (fread(hdr, 1, 4, f) != 4 || hdr[0] != 0xFF) break;
        if (hdr[1] == 0xDA || hdr[1] == 0xD9) break;               /* image data: no MPF before it */
        len = rd16(hdr + 2, 0);
        if (len < 2) break;
        if (hdr[1] == 0xE2 && len >= 16) {
            size_t n = len - 2;
            seg = (unsigned char *)malloc(n);
            if (!seg || fread(seg, 1, n, f) != n) break;
            if (!memcmp(seg, "MPF", 4) && n >= 12) {
                const unsigned char *t = seg + 4;                   /* TIFF header: offsets are from here */
                size_t tl = n - 4;
                int le = t[0] == 'I';
                unsigned long ifd = rd32(t + 4, le), i, cnt;
                long base = pos + 8;                                /* FF E2 LL LL 'MPF\0' */
                if (ifd + 2 <= tl) {
                    cnt = rd16(t + ifd, le);
                    for (i = 0; i < cnt && ifd + 2 + 12 * (i + 1) <= tl; i++) {
                        const unsigned char *e = t + ifd + 2 + 12 * i;
                        unsigned long count = rd32(e + 4, le), val = rd32(e + 8, le), k;
                        if (rd16(e, le) != 0xB002) continue;            /* MP Entry list, 16 bytes each */
                        for (k = 1; k < count / 16 && val + 16 * (k + 1) <= tl; k++) {
                            const unsigned char *m = t + val + 16 * k;
                            unsigned long type = rd32(m, le) & 0xFFFFFFul, off = rd32(m + 8, le);
                            if ((type == 0x010001ul || type == 0x010002ul) && off) { found = base + (long)off; break; }
                        }
                    }
                }
            }
            free(seg);
            seg = NULL;
            if (found) break;
        } else if (fseek(f, (long)len - 2, SEEK_CUR)) {
            break;
        }
        pos += 2 + (long)len;
    }
    free(seg);
    if (found && (fseek(f, found, SEEK_SET) || fread(hdr, 1, 2, f) != 2 || hdr[0] != 0xFF || hdr[1] != 0xD8)) found = 0;
    return found;
}

/* ---- halation -------------------------------------------------------- */

static int g_halation = 0;
/* a strength as the callers give it (0..100, + FILMLUT_GLOW_RING, + _RIM): clean; the flags stay only on a glow, the
 * tubes' redder rim only with the ring */
static int glow_arg(int s)
{
    int ring = s > 0 && (s & FILMLUT_GLOW_RING) ? s & FILMLUT_GLOW_FLAGS : 0, v = s < 0 ? 0 : s & ~FILMLUT_GLOW_FLAGS;
    v = v > 100 ? 100 : v;
    return v ? v | ring : v;
}
void filmlut_set_halation(int strength) { g_halation = glow_arg(strength); }

typedef struct {
    int w, h;          /* map size (about 1/8 of the image) */
    float *g;          /* outward glow map, 0..1 */
    float *c;          /* light-source cores (widely softened), 0..1: glow colour amber near lights */
    float *k;          /* light-source cores (tightly softened), 0..1: lifted to neutral white */
    float s;           /* strength 0..1 */
    float tint[4];     /* 1.09: the glow's colour for this map (g_tint, or RING_TINT) */
    int bloom;         /* 0.59: 0 the red-orange halo; bloom_build: 1 a white glow (black and white looks), 2 a pink
                        * one that keeps blacks (colour infrared) */
    /* 0.56, from halo_prepare() for one output width: where each column falls on the map (the same on every row),
     * and the largest glow and core value of each map row (rows without either are skipped). */
    unsigned int cw;
    int win;                    /* 0.75: the output is a crop: it covers [wx, wx + ww] x [wy, wy + wh] of the frame (fractions) */
    float wx, wy, ww, wh;
    int *cx;
    float *cwx, *gmax, *kmax;
    float *sf;                  /* 0.88: share of the glow that is a strip light's band (NULL: none) */
    int *cs;                    /* 1.08: cs[j]: the first column of map cell j or later (halo_cells) */
    float *kd;                  /* 0.88: white-hot cores dilated one cell (the band starts outside them) */
    float *kn;                  /* 0.94 test: nearness to a white-hot core, 0..1 (NULL: not built) */
    double t_dec;               /* 0.90: seconds the reduced decode took (LOG.TXT) */
    double tp[5];               /* 0.90 test: of which libjpeg; then sources/labels, stages, final loop, core blur */
} halo_t;

static void halo_free(halo_t *H)
{
    free(H->cs); H->cs = NULL;
    free(H->g); free(H->c); free(H->k); free(H->cx); free(H->cwx); free(H->gmax); free(H->kmax); free(H->sf); free(H->kd); free(H->kn);
    H->g = H->c = H->k = H->cwx = H->gmax = H->kmax = H->sf = H->kd = H->kn = NULL;
    H->cx = NULL;
    H->cw = 0;
}

/* Before any halo_row() for this width, on one thread. Without memory, halo_row() works it out per pixel as before. */
static void glow_tables(void);
static void halo_prepare(halo_t *H, unsigned int width)
{
    unsigned int x;
    int i, j;
    float sx;
    if (!H->g || H->cw == width) return;
    free(H->cx); free(H->cwx); free(H->gmax); free(H->kmax);
    H->cw = 0;
    H->cx = (int *)malloc(width * sizeof(int));
    H->cwx = (float *)malloc(width * sizeof(float));
    H->gmax = (float *)malloc(H->h * sizeof(float));
    H->kmax = (float *)malloc(H->h * sizeof(float));
    if (!H->cx || !H->cwx || !H->gmax || !H->kmax) {
        free(H->cx); free(H->cwx); free(H->gmax); free(H->kmax);
        H->cx = NULL; H->cwx = H->gmax = H->kmax = NULL;
        return;
    }
    sx = (float)H->w / width;
    for (x = 0; x < width; x++) {                      /* the same expressions as in halo_row() */
        float fx = H->win ? (H->wx + ((float)x + 0.5f) / width * H->ww) * H->w - 0.5f : ((float)x + 0.5f) * sx - 0.5f;
        if (fx < 0) fx = 0;
        if (fx > H->w - 1) fx = (float)(H->w - 1);
        H->cx[x] = (int)fx;
        H->cwx[x] = fx - H->cx[x];
    }
    for (i = 0; i < H->h; i++) {
        float g = 0, k = 0;
        for (j = 0; j < H->w; j++) {
            if (H->g[(size_t)i * H->w + j] > g) g = H->g[(size_t)i * H->w + j];
            if (H->k && H->k[(size_t)i * H->w + j] > k) k = H->k[(size_t)i * H->w + j];
        }
        H->gmax[i] = g;
        H->kmax[i] = k;
    }
    free(H->cs);
    if ((H->cs = (int *)malloc((H->w + 1) * sizeof(int))) != NULL)
        for (i = 0, x = 0; i <= H->w; i++) {
            while (x < width && H->cx[x] < i) x++;
            H->cs[i] = (int)x;
        }
    glow_tables();
    H->cw = width;
}

/* Separable box blur (3 passes ~ Gaussian), in place, radius r. */
static void box_blur(float *a, float *tmp, int w, int h, int r)
{
    int pass, x, y;
    float *col = (float *)malloc(((size_t)w * h + w) * sizeof(float));   /* 0.90: column sums, then the output */
    unsigned char *empty = (unsigned char *)calloc(h, 1);   /* 1.08: rows of zeros (most of a map at night): nothing to blur or add */
    for (pass = 0; pass < 3; pass++) {
        for (y = 0; y < h; y++) {                       /* horizontal */
            float *row = a + (size_t)y * w, acc = 0;
            int n = 0;
            if (empty) {
                for (x = 0; x < w && row[x] == 0; x++) ;
                if ((empty[y] = x == w)) { memset(row, 0, (size_t)w * sizeof(float)); continue; }
            }
            for (x = -r; x <= r; x++) if (x >= 0 && x < w) { acc += row[x]; n++; }
            for (x = 0; x < w; x++) {
                tmp[x] = acc / n;
                if (x - r >= 0) { acc -= row[x - r]; n--; }
                if (x + r + 1 < w) { acc += row[x + r + 1]; n++; }
            }
            memcpy(row, tmp, (size_t)w * sizeof(float));
        }
        if (col) {
            /* 0.90: the vertical pass row by row, with one running sum per column: the same additions, subtractions
             * and divisions in the same order for every cell as the column-by-column loop below (the output is the
             * same bit for bit), but the map is read and written in memory order. Column by column, every step
             * landed on a different cache line: on the camera most of a blur's time went there. */
            float *o = col + w;
            int n = 0;
            for (x = 0; x < w; x++) col[x] = 0;
            for (y = 0; y <= r && y < h; y++) {
                const float *row = a + (size_t)y * w;
                if (!(empty && empty[y])) for (x = 0; x < w; x++) col[x] += row[x];
                n++;
            }
            for (y = 0; y < h; y++) {
                float *out = o + (size_t)y * w;
                for (x = 0; x < w; x++) out[x] = col[x] / n;
                if (y - r >= 0) { const float *row = a + (size_t)(y - r) * w; if (!(empty && empty[y - r])) for (x = 0; x < w; x++) col[x] -= row[x]; n--; }
                if (y + r + 1 < h) { const float *row = a + (size_t)(y + r + 1) * w; if (!(empty && empty[y + r + 1])) for (x = 0; x < w; x++) col[x] += row[x]; n++; }
            }
            memcpy(a, o, (size_t)w * h * sizeof(float));
        } else
        for (x = 0; x < w; x++) {                       /* vertical (no memory for the above) */
            float acc = 0;
            int n = 0;
            for (y = -r; y <= r; y++) if (y >= 0 && y < h) { acc += a[(size_t)y * w + x]; n++; }
            for (y = 0; y < h; y++) {
                tmp[y] = acc / n;
                if (y - r >= 0) { acc -= a[(size_t)(y - r) * w + x]; n--; }
                if (y + r + 1 < h) { acc += a[(size_t)(y + r + 1) * w + x]; n++; }
            }
            for (y = 0; y < h; y++) a[(size_t)y * w + x] = tmp[y];
        }
    }
    free(col); free(empty);
}

typedef struct { struct jpeg_error_mgr pub; jmp_buf jump; } halo_err;
static void on_error_halo(j_common_ptr c) { longjmp(((halo_err *)c->err)->jump, 1); }
static void on_message_halo(j_common_ptr c) { (void)c; }

/* 0.60: halation as one model, after two outside reviews of 0.59's 800T (25 night frames): the 0.23-0.59 halation was a
 * stack of fixes (outward-only glow, discs for small lamps, damping by area and by bright surroundings, a fade on bright
 * pixels, a wide ring for white-hot lamps), and it followed edges and contrast rather than light: flat red discs round
 * street lamps, a floodlight with no red, a tube glowing at one end, orange-lit shirt stripes glowing like neon while
 * the windows behind did not.
 * Now: the source is luminance near white (HAL_LO..HAL_HI, max-pooled to 1/8 so small lamps survive); all-channel
 * clipped cores (white-hot) count 1 + HAL_HOT times. Its light is spread by three blurs, tight / mid / wide, each
 * growing with the light it gathers as (light)^HAL_P, so a bigger source glows more but less than in proportion (a
 * big window glows without flooding the frame), and the sum saturates softly (1 - exp). Brightest and amber next to
 * the source, red further out, no edge. halo_row then screens it on, except inside blown areas (tubes and lamps stay
 * white), and also pulls what it covers towards the glow colour (HAL_COL; less on pixels already bright, HAL_COLB),
 * since over a bright bloom a screen alone only goes pinkish-white.
 * Daylight (EXIF exposure, as 0.59): the glow falls to HAL_DAY of itself and the wide part further (DAY_WIDE), steeply
 * from EV 8 to 11, so sunlit whites and overcast skies get only a trace. */
#define HOT_EV_FULL 8.0f    /* scene EV (ISO 100) up to which halation is in full (night streets here are EV 5-6, */
#define HOT_EV_NONE 11.0f   /* ... lit interiors up to 8); from here it is daylight */
#define DAY_WIDE 0.25f      /* in daylight: what is left of the wide part, */
#define HAL_DAY 0.10f       /* ... and of the whole glow */
#define HAL_MILD_LO 30.0f   /* halation strength below which no daylight trace is kept, */
#define HAL_MILD_HI 45.0f   /* ... and from which all of it */
#define HAL_LO 0.75f        /* luminance where a pixel starts to count as a source (yellow flame ~0.8), */
#define HAL_HI 0.95f        /* ... and counts fully; orange-lit cloth (~0.7) does not */
#define HAL_HOT 2.0f        /* white-hot cores (clipped in all channels) count 1 + this times */
#define HAL_R1 300.0f       /* blur radii per pass = map width / these: tight, */
#define HAL_R2 100.0f       /* ... mid, */
#define HAL_R3 35.0f        /* ... wide */
#define HAL_C1 0.52f        /* glow per (source light)^HAL_P: tight, */
#define HAL_C2 0.20f        /* ... mid, */
#define HAL_C3 0.045f       /* ... wide */
#define HAL_P 0.4f          /* growth with the source's light: 1 = in proportion */
#define HAL_CORE_LO 205.0f  /* output luminance where the glow starts to fade out (inside blown areas), */
#define HAL_CORE_HI 240.0f  /* ... and is gone */
#define HAL_COL 0.33f       /* how far the glow pulls what it covers towards its colour, */
#define HAL_ROUND_K 0.82f   /* 0.81: the round glow's total matched to 0.80's on the 800T night frames */
#define HAL_AREA_LO 0.15f   /* 0.81: near-white share of the wide neighbourhood from which a bright area stops counting, */
#define HAL_AREA_HI 0.40f   /* ... and where only white-hot cells count */
#define HAL_RED_LO 0.45f    /* 0.82: a source's red where it starts to give halation, */
#define HAL_RED_HI 0.80f    /* ... and gives all of it */
#define HAL_COLB 0.5f       /* ... less by this much on pixels already at white */

static float smooth01(float lo, float hi, float v);

static int g_halo_round = 1;    /* 0.81: round glows (0 = 0.80's, for comparison in the test harness) */
void filmlut_set_halo_round(int on) { g_halo_round = on; }
/* Glow colour: green far + extra near the source, blue far + extra near. 0.83: 0.28/0.30/0.03/0.12 measured far redder than
 * real 800T round lamps (G/R of the light added round 361 lamps in 64 scans ~1.0, ours 0.5); reviewer: "orange near the
 * source, a slightly redder edge": C's 0.50/0.25/0.10/0.15 a quarter of the way back towards the old. */
static float g_tint[4] = { 0.445f, 0.2625f, 0.0825f, 0.1425f };
/* 0.83: the mid and wide glow grow with gathered light as ^0.2 (tight part still ^HAL_P), scaled so a source of 150 map
 * cells keeps its glow, and never more than ^HAL_P gives (a first try let small lamps glow 40% MORE: 100% check): lone lamps unchanged, a ceiling of downlights or a canopy
 * band builds far less haze (forecourts 88%). A knee on the summed glow could not tell them apart (it cut lone lamps too). */
static float g_pwide = 0.2f, g_qref = 150.0f;
/* 0.85: light is counted in map cells, and the map is 1/8 of the photo: the same scene had more cells at L size (7952
 * px) than at M (5168), and as glow grows as light^HAL_P, L frames glowed 24-37% more (an outside reviewer's L-size
 * set still read "too strong"; the globe sign on a canopy, 1712 cells at L, got the big-core boost as if 2.4x larger).
 * Light is now counted per M-size cell: (g_ref_w / map width)^2. M frames (the tuning set, README examples): x1; L
 * frames ~20% less glow than 0.84, matching real 800T scans better. (Anchoring to L was tried and reverted.) */
static float g_ref_w = 646.0f;
/* 0.87: a steeper halo, closer to real 800T. A tester: "800T may be too subtle now"; against 64 real scans (red added
 * round lamps, rings next to / a little out / far: real 75.8 / 40.8 / 29.5) 0.86 gave 65.0 / 48.8 / 31.5: the ring at
 * the lamp too weak, the haze round it too strong. More strength raised both (55: 75.7 / 55.1 / 35.8, the cloud back).
 * Stronger mid + weaker wide (outside review: "right direction") tightened it but drew a visible RIM on large sources
 * (a globe sign in a "bubble"): cutting the wide stage cut the glow's long tail, and a disc spread by a kernel without
 * a tail shows its edge (fade per 100 px above the globe dipped to 0.40). Real halation keeps the tail (far ring ~3/4
 * of the near one). So: the mid stage concentrated (x1.6 at 0.6 of the radius), the wide tail kept, a touch weaker
 * (0.9): 69.6 / 46.8 / 29.0, the fade even (spread of per-100 px ratios 0.074, 0.86 0.100). Picked over x2.2 / 0.5 /
 * wide 1.0 by the outside review ("K is the one": N2 put the 0.86 haze back above the canopy and on a facade; measured:
 * wide 1.0 = 0.86's haze at 400-600 px above the globe). Quiet single lamps lose 5-18% at the light (car park 6%,
 * garage tube 5%, fire 18%), none "barely there". Shared by every glow look (800T, 50D, Almost Dark). */
/* 0.88: strip lights. Real 800T strips (tubes, a lit window's edges, sparks; 16 in the 64 reference scans) show a tight
 * red-orange rim hugging the light, white core inside, and almost no haze: the glow beside a strip falls to ~8% of its
 * peak by 1.5-3% of the frame width (round lamps keep a far tail of ~40%). 0.84-0.87 gave tubes the opposite: no rim and
 * a brown haze growing outward (garage tube: 5 next to it, 34 at 3-6%). Two causes: the glow faded out on the bright
 * pixels right beside a tube (HAL_CORE_LO, the coloured-light rule), exactly where film draws the rim; and 0.84's
 * big-source boost raised all three stages, the wide one too. Now, for core blobs above g_big_ref cells, by how
 * ELONGATED they are (second moments; length/width STRIP_EL_LO..HI, so a globe or a sign keeps 0.87's glow):
 * - their extra weight goes to the tight stage (exponent STRIP_E[0]) and a faint wide one (STRIP_E[2]), not the mid;
 * - the tight light of strips (and of their dimmer, unclipped stretches nearby: STRIP_RAMP, so the rim fades in with
 *   brightness instead of switching on where clipping starts) is the "band"; its share of the glow (x STRIP_BAND)
 *   colours the glow red-orange (c = STRIP_C + STRIP_GRAD x the usual amber share: orange nearest the tube), pulls
 *   what it covers towards that colour (STRIP_PULL: over the near-white surround a screen alone went salmon-pink), and
 *   inside it the glow fades only on clipped and coloured pixels (STRIP_CORE_LO/HI, white-hot at full resolution,
 *   the coloured-light rule on saturated pixels only), blended by STRIP_FADE x the share; elsewhere 0.87's fade;
 * - not inside the core's own soft edge (the core map dilated one cell): the tube and its edge render as in 0.87 and
 *   the rim starts beyond them (lifting that edge to white made tubes look fatter; shielding it drew a grey line);
 * - scaled for weaker glows by (strength / 45)^STRIP_SPOW: 50D a soft peach rim, Almost Dark about unchanged.
 * Outside review, four rounds (pink, orange tubes, fat tubes, then "V is the one"). Measured: strips' added green/red
 * next to the light 0.18 (real 0.23, 0.87 0.45); round lamps at the same positions unchanged on the other night frames,
 * a reviewer's set +2.8 at the light (towards real), mid/far within 0.6. Known limit: a tube with a lit side face
 * (a reviewer's pineapples frame) gets the rim only on its open side; past the face it arrives as amber. */
#define STRIP_EL_LO 3.0f
#define STRIP_EL_HI 6.0f
#define STRIP_RAMP 0.02f
#define STRIP_BAND 1.5f
#define STRIP_C (-0.8f)
#define STRIP_GRAD 0.5f
#define STRIP_PULL 0.6f
#define STRIP_SPOW 3.0f
#define STRIP_FADE 3.0f
#define STRIP_CORE_LO 230.0f
#define STRIP_CORE_HI 250.0f
#define STRIP_WH_LO 0.86f
#define STRIP_WH_HI 0.96f
#define STRIP_SAT_LO 0.15f
#define STRIP_SAT_HI 0.35f
static const float STRIP_E[3] = {0.4f, 0.0f, 0.05f};
/* 1.09: CineStill 800T's ring (FILMLUT_GLOW_RING). Radial profiles outward from isolated lamps, 64 real scans (26 photos
 * with such lamps, both halves agree) against ours: real glow is tight (14% of it left at 10-20 px of 1024, ours 30%) and
 * turns red outward (G/R 0.54 at 5-10 px, ours 0.74); only its edge is near neutral, which is what 0.83 measured. With
 * these 20% and 0.55. Per map, not global: a preview and a conversion of different looks run at the same time. */
static const float RING_TINT[4] = { 0.05f, 0.33f, 0.0f, 0.08f }, RING_KSCALE[3] = { 1.1f, 0.35f, 0.05f };
/* 1.09: 800T's tubes, redder (FILMLUT_GLOW_RIM): STRIP_C and STRIP_GRAD with it. Added green/red at 4, 6, 8 px of 1024 on
 * a tube's dark side: 4 tubes in real scans 0.27 0.21 0.18, before 0.36 0.33 0.32, now 0.25 0.21 0.21; same width. More
 * strength made the rim wide and hard-edged, more STRIP_PULL coral. Not 50D: its one scan with tubes is more orange. */
#define RIM_C (-1.0f)
#define RIM_GRAD 0.3f
static int g_strips = 1;                     /* 0 = 0.87's halation (test harness) */
void filmlut_set_strips(int on) { g_strips = on; }
/* 0.94: lamp edges. A lamp with a wide lens bloom (a kitchen downlight shining into the lens) stayed cyan-white while the
 * lamps round it glowed: the bloom is near-white in the look's output, so the glow faded on it (HAL_CORE_LO, the
 * coloured-light rule). Real 800T (22 night scans with blown lights): mid-tones beside a light are +31 R-B warmer than
 * the frame's far surroundings; 0.93 -11, now +5. Round lamps get the strip rule (glow fades only on what is clipped in
 * the photo or saturated, pulled towards its colour) at this share, by nearness to a white-hot core; 0 = 0.93 (test
 * harness: FILMLUT_LAMPRIM=0) */
static float g_lamp_rim = 0.6f, g_lamp_near = 1.0f;   /* near: exponent on the nearness map (0 = everywhere) */
static float g_lamp_core = 0.02f, g_lamp_gain = 4.0f;  /* core > 0: nearness = white-hot cores blurred by this share of the
                                                        * map width, x gain (else the soft source map c, which also holds
                                                        * bright walls and windows: a lit doorway went cream) */
static int g_lamp_konly = 1;   /* 1: on lamp-rim pixels the glow fades only on what was clipped in the PHOTO (core map) and on
                                * saturated lights, not on what the look itself lifted to near-white (a lamp's lens bloom) */
/* a lamp, not a blown AREA (sky behind a building, a window, a lamp filling the frame): where white-hot cells cover
 * more than lo..hi of the neighbourhood within `area` of the map width, the lamp rule is off (brickwork against a blown
 * sky went orange, test set DSC0012). area 0 = no such guard */
static float g_lamp_area = 0.08f, g_lamp_alo = 0.10f, g_lamp_ahi = 0.30f;
/* not on coloured surfaces: the lamp rule fades out as the pixel's own saturation goes slo..shi (a green sign face beside
 * its white rim went olive, hue 90 -> 75, web-004); shi 0 = no such guard */
static float g_lamp_slo = 0.20f, g_lamp_shi = 0.45f;
/* not in gaps enclosed by a light: a lit sign is one clipped blob with unclipped pockets (and the gaps between its
 * letters); each pocket counted as "beside a lamp" and went orange, a blotchy sign face (a tester's forecourt,
 * _DSC0029). The core map is closed (grown, then shrunk, by this share of the map width): what fills in is a pocket
 * and gets no lamp rule; the light's outer edge keeps it. 0 = off */
static float g_lamp_close = 0.025f;
void filmlut_set_lamp_close(float c) { g_lamp_close = c; }
/* separable max (grow) or min (shrink) over 2r+1 cells; a sliding window kept as a monotonic queue: one pass per line
 * whatever r is (a first version compared all 2r+1 cells per cell: seconds on the camera) */
static void lamp_rank1(const float *src, int stride, int n, int r, int grow, float *out, int *dq)
{
    int i, head = 0, tail = 0;
    for (i = 0; i < n + r; i++) {
        int c = i - r;
        if (i < n) {
            float v = src[(size_t)i * stride];
            while (tail > head && (grow ? src[(size_t)dq[tail - 1] * stride] <= v : src[(size_t)dq[tail - 1] * stride] >= v)) tail--;
            dq[tail++] = i;
        }
        if (c >= 0) {
            while (dq[head] < c - r) head++;
            out[c] = src[(size_t)dq[head] * stride];
        }
    }
}
static void lamp_rank(float *a, float *tmp, int w, int h, int r, int grow)
{
    int x, y, *dq = (int *)malloc((size_t)(w > h ? w : h) * sizeof(int));
    if (!dq) return;
    for (y = 0; y < h; y++) {
        float *row = a + (size_t)y * w;
        lamp_rank1(row, 1, w, r, grow, tmp, dq);
        memcpy(row, tmp, (size_t)w * sizeof(float));
    }
    for (x = 0; x < w; x++) {
        lamp_rank1(a + x, w, h, r, grow, tmp, dq);
        for (y = 0; y < h; y++) a[(size_t)y * w + x] = tmp[y];
    }
    free(dq);
}
void filmlut_set_lamp_sat(float lo, float hi) { g_lamp_slo = lo; g_lamp_shi = hi; }
void filmlut_set_lamp_rim(float s, float near, float core, float gain, int konly, float area, float alo, float ahi) { g_lamp_rim = s; g_lamp_near = near; g_lamp_core = core; if (gain > 0) g_lamp_gain = gain; g_lamp_konly = konly; g_lamp_area = area; if (ahi > alo) { g_lamp_alo = alo; g_lamp_ahi = ahi; } }
static float g_rmid2 = 1.0f;                 /* test: mid SPREAD (second) blur radius scale */
void filmlut_set_rmid2(float r) { g_rmid2 = r > 0 ? r : 1.0f; }
static float g_rmid = 0.6f;                  /* mid blur radius scale (0.86: 1) */
void filmlut_set_rmid(float r) { g_rmid = r > 0 ? r : 1.0f; }
static float g_kscale[3] = {1.0f, 1.6f, 0.9f};   /* tight / mid / wide glow scale (0.86: 1, 1, 1) */
void filmlut_set_kscale(float a, float b, float c) { g_kscale[0] = a > 0 ? a : 1; g_kscale[1] = b > 0 ? b : 1; g_kscale[2] = c > 0 ? c : 1; }
/* 1.09: what counts as a light.
 * - Specks: glow grows as light^HAL_P, which holds large sources back but also LIFTS sources of less than one cell's
 *   light: a glint that barely counted (boot eyelets, a scaffolding joint, car paint) glowed half as much as a lamp.
 *   Below SMALL_Q cells of gathered light the glow falls in proportion to the light instead (^(HAL_P + SMALL_E)).
 *   Not for mild glows (Almost Dark, 25): its specks barely glowed anyway, and its lamps lost a fifth.
 * - Sky behind branches: 0.81's area rule took the plain share of near-white cells, which branches cut below its limit,
 *   and a whole tree went orange. The share is now taken with gaps up to SKY_GAP of the map width closed, and in a
 *   large COOL near-white area (sky, not a lamplit wall) blown patches do not count as lamps either. */
#define SMALL_Q 5.0f
#define SMALL_E 0.6f
#define SMALL_S0 25.0f      /* glow strength up to which the speck rule is off, */
#define SMALL_S1 40.0f      /* ... and from which it is full */
#define SKY_GAP 0.012f
#define SKY_FULL 0.3f       /* source value from which a cell is part of an area */
#define SKY_LO 0.30f        /* share of the neighbourhood where the area rule starts, */
#define SKY_HI 0.60f        /* ... and is full */
#define SKY_COOL 14.0f      /* blue minus red (of 255) that counts as fully cool */
/* 1.09: red lights (tail lamps, red neon, red signs): pure red never reaches HAL_LO in luminance, so they gave no halation,
 * though red light is what halates most. A clipped, clearly red cell counts if its surroundings are dark in red
 * (red-lit cloth and skin sit in their own light); its glow is one tight, plain blur (no lift for specks), red. */
#define RED_DOM_LO 0.35f    /* red above the next channel where a light starts to count as red, */
#define RED_DOM_HI 0.55f    /* ... and counts fully */
#define RED_BG_LO 0.45f     /* mean red of the neighbourhood from which it fades out, */
#define RED_BG_HI 0.65f     /* ... and is gone */
#define RED_LIT_LO 0.07f    /* share of the photo that is red-lit (a stage, a red room) from which the rule fades out, */
#define RED_LIT_HI 0.14f    /* ... and is off: there the clipped red is cloth and skin */
#define RED_C (-1.1f)       /* colour (see g_tint): red, hardly any green */
static float g_red_gain = 5.0f;              /* glow per share of red light nearby; 0 = off */
void filmlut_set_red_light(float g) { g_red_gain = g; }
static int g_target = 1;                     /* 0 = 1.08's glow (test harness) */
void filmlut_set_target(int on) { g_target = on; }
static int g_res_norm = 1;
void filmlut_set_res_norm(int on) { g_res_norm = on; }
void filmlut_set_ref_w(float w) { if (w > 0) g_ref_w = w; }
static int g_cluster_by_count = 1, g_core_lab = 1;
static float g_big_p = 0.55f, g_big_ref = 120.0f;   /* 0.84: garage tube red 3.9 -> 6.2 (review target); lamps 100% */
void filmlut_set_big(float p, float ref) { g_big_p = p; if (ref > 0) g_big_ref = ref; }   /* 0.84: compress by the number of separate sources (0 = 0.83's size rule) */
void filmlut_set_cluster_by_count(int on) { g_cluster_by_count = on > 0; g_core_lab = on != 2; }   /* 2: label every source cell */
void filmlut_set_pwide(float p, float q) { g_pwide = p > 0 ? p : HAL_P; g_qref = q > 0 ? q : 1.0f; }
static float g_knee = 2.0f, g_kmax = 3.0f;                 /* glow above the knee levels off towards kmax (knee >= 1: off) */
void filmlut_set_glow_tint(float g0, float g1, float b0, float b1) { g_tint[0] = g0; g_tint[1] = g1; g_tint[2] = b0; g_tint[3] = b1; }
void filmlut_set_glow_knee(float k, float m) { if (k > 0 && m > k) { g_knee = k; g_kmax = m; } else { g_knee = 2.0f; g_kmax = 3.0f; } }
static int g_red_src = 1;            /* 0.82: sources weighted by their red (0 = 0.81, test harness) */
void filmlut_set_red_src(int on) { g_red_src = on; }
static int g_core_any = 1;           /* 0.82: no glow on coloured light sources either (0 = 0.81, test harness) */
static float g_core_any_lo = 185.0f, g_core_any_hi = 230.0f;
void filmlut_set_core_any(int on, float lo, float hi) { g_core_any = on; if (hi > lo) { g_core_any_lo = lo; g_core_any_hi = hi; } }
static float g_area_lo = HAL_AREA_LO, g_area_hi = HAL_AREA_HI;
void filmlut_set_halo_area(float lo, float hi) { g_area_lo = lo; g_area_hi = hi; }   /* test harness only */

/* Pre-pass: 1/8-scale decode -> source map -> glow. Returns 1 if built (H->g set). Any failure just means no halation.
 * use_preview: build it from the embedded preview instead (fast; for screen previews only). */
/* 0.90: one stage (tight, mid or wide) of the round glow, as its own job: the three run side by side on the camera's
 * cores (halo_build). Each works on its own map from shared, read-only inputs, so the result is the same bit for bit
 * as one after the other; before, the whole map was built on one core while three stood idle. */
typedef struct {
    int k, w, h, r;                     /* stage 0..2, map size, first blur's radius */
    size_t n;
    float A, C, rs, ks;                 /* ks: this stage's scale (g_kscale or RING_KSCALE) */
    float se;                           /* 1.09: the speck rule's exponent (0 = off) */
    const float *src, *blob, *strip, *prox;
    const int *lab;
    int band;                       /* 1.08: a strip band to work out */
    float *a;                           /* in: the sources; out: this stage's glow */
    float *tmp;                         /* its own blur line */
    float *sbm;                         /* stage 0, out: the strips' band (malloc'd) or NULL */
} halo_stage_t;

static void *halo_stage(void *arg)
{
    halo_stage_t *S = (halo_stage_t *)arg;
    const int k = S->k;
    const size_t n = S->n;
    const float *src = S->src, *blob = S->blob, *strip = S->strip, *prox = S->prox, rs = S->rs;
    const int *lab = S->lab;
    float *a = S->a, *tmp = S->tmp, *sbm = NULL;
    size_t i;
    int r2k = (int)(S->r / 0.6325f * (k == 1 ? g_rmid2 : 1.0f) + 0.5f);          /* 1 / sqrt(0.4) */
    float A2k = 6.2832f * 3.0f * ((2 * r2k + 1) * (2 * r2k + 1) - 1) / 12.0f;
    box_blur(a, tmp, S->w, S->h, S->r);         /* light gathered round each cell */
    float Pk = k == 0 ? HAL_P : g_pwide;       /* 0.83: mid and wide parts grow less with gathered light */
    float comp = (float)pow(g_qref, HAL_P - Pk); /* ... a lamp of g_qref cells keeps its glow */
    for (i = 0; i < n; i++) {
        float q, qq, wo, wn;
        /* 0.90: a cell that is no source gets 0 below whatever its weight: skip the weight's pow() calls (most cells,
         * and most of the map's time on the camera, which has no fast maths) */
        if (!(src[i] > 0)) { a[i] = 0.0f; continue; }
        q = S->A * a[i] * rs;
        qq = q > 0.05f ? q : 0.05f; wo = (float)pow(qq, HAL_P - 1.0f);
        if (qq < SMALL_Q && S->se > 0) wo *= (float)pow(qq / SMALL_Q, S->se);        /* 1.09: specks */
        if (lab) {
            /* 0.84: how many sources' worth of light is gathered here: all of it / this source's own (at most
             * its whole blob). One source, however large: 1, the weight as in 0.82. N similar sources: the
             * extra compression (ratio)^(Pk - HAL_P) makes their glow grow as N^Pk, not N^HAL_P. */
            float own = lab[i] >= 0 ? blob[lab[i]] : qq, ratio;
            if (own > qq) own = qq;
            ratio = qq / (own > 0.05f ? own : 0.05f);
            wn = wo * (k == 0 ? 1.0f : (float)pow(ratio, Pk - HAL_P));
            /* 0.84: one LARGE source (a strip light) glows closer to in proportion to its light than a small
             * lamp: above g_big_ref cells of its own core, its weight grows as (own / ref)^(g_big_p - HAL_P).
             * Small lamps (below ref) are untouched. 0.83's garage tube had lost most of its halo (review). */
            if (g_strips) {
                /* 0.88: a strip's extra weight to the tight and (faintly) the wide stage, by its elongation */
                if (lab[i] >= 0 && blob[lab[i]] > g_big_ref) {
                    float sh = strip ? strip[6 * lab[i]] : 1.0f, e = (g_big_p - HAL_P) + sh * (STRIP_E[k] - (g_big_p - HAL_P));
                    wn *= (float)pow(blob[lab[i]] / g_big_ref, e);
                }
            }
            else if (g_big_p > HAL_P && lab[i] >= 0 && blob[lab[i]] > g_big_ref)
                wn *= (float)pow(blob[lab[i]] / g_big_ref, g_big_p - HAL_P);
        } else {
            wn = comp * (float)pow(qq, Pk - 1.0f);
            if (wn > wo) wn = wo;                       /* 0.83: never more than before */
        }
        a[i] = src[i] > 0 ? src[i] * wn : 0.0f;
    }
    if (k == 0 && g_strips && lab && S->band && (sbm = S->sbm = (float *)malloc(n * sizeof(float))) != NULL) {
        /* 0.88: the strips' band: their share of the tight light, spread the same way */
        for (i = 0; i < n; i++) sbm[i] = prox ? a[i] * prox[i]
                                     : lab[i] >= 0 && blob[lab[i]] > g_big_ref ? a[i] * (strip ? strip[6 * lab[i]] : 1.0f) : 0.0f;
        box_blur(sbm, tmp, S->w, S->h, r2k);
        for (i = 0; i < n; i++) sbm[i] = sbm[i] > 0 ? HAL_ROUND_K * S->C * S->ks * A2k * rs * sbm[i] : 0.0f;
    }
    box_blur(a, tmp, S->w, S->h, r2k);
    for (i = 0; i < n; i++) a[i] = a[i] > 0 ? HAL_ROUND_K * S->C * S->ks * A2k * rs * a[i] : 0.0f;
    return NULL;
}

static double tnow(void);
static int halo_build(const char *path, halo_t *H, int strength, int use_preview)
{
    struct jpeg_decompress_struct d;
    halo_err e;
    FILE *f;
    JSAMPARRAY row;
    float *volatile m = NULL;
    float *volatile km = NULL;
    unsigned char *volatile cool = NULL;        /* 1.09: how cool a source cell is, x its source value */
    unsigned char *volatile redl = NULL, *volatile redb = NULL;     /* red lights; mean red of each cell / 4 x 4 */
    volatile int red_any = 0, red_lit = 0;
    float *tmp, *t, *w, *mid, *sbm = NULL, *rg = NULL;
    volatile double t_dec = 0, t_jpg = 0;
    double tq[5];
    int x, y;
    const int ring = strength & FILMLUT_GLOW_FLAGS;
    const float rim_c = ring & FILMLUT_GLOW_RIM ? RIM_C : STRIP_C, rim_g = ring & FILMLUT_GLOW_RIM ? RIM_GRAD : STRIP_GRAD;
    strength &= ~FILMLUT_GLOW_FLAGS;
    memset(H, 0, sizeof *H);
    memcpy(H->tint, ring ? RING_TINT : g_tint, sizeof H->tint);
    if (!strength || !(f = fopen(path, "rb"))) return 0;
    jpeg_std_error(&e.pub);
    e.pub.error_exit = on_error_halo;
    e.pub.output_message = on_message_halo;
    d.err = &e.pub;
    if (setjmp(e.jump)) { jpeg_destroy_decompress(&d); fclose(f); free(m); free(km); free(cool); free(redl); free(redb); return 0; }
    {
        long off = use_preview ? mpf_preview_offset(f) : 0;
        if (fseek(f, off, SEEK_SET)) off = -1;
        if (off < 0) { fclose(f); return 0; }
        use_preview = off > 0;
    }
    t_dec = tnow();
    jpeg_create_decompress(&d);
    if (use_preview) jpeg_stdio_src(&d, f); else src_file(&d, f);
    jpeg_read_header(&d, TRUE);
    d.out_color_space = JCS_RGB;
    d.dct_method = JDCT_IFAST;
    d.do_fancy_upsampling = FALSE;
    d.scale_num = 1;
    /* Full photo: 1/4 decode, then 2x2 MAX-pool to 1/8, so small lights survive. Embedded preview
     * (1616 wide): 1/2 decode, pooled to ~400 wide; the blur radii scale with the map width. */
    d.scale_denom = use_preview ? 2 : 4;
    jpeg_start_decompress(&d);
    H->w = (int)(d.output_width + 1) / 2;
    H->h = (int)(d.output_height + 1) / 2;
    m = (float *)calloc((size_t)H->w * H->h, sizeof(float));
    km = (float *)calloc((size_t)H->w * H->h, sizeof(float));
    if (g_target && g_halo_round) cool = (unsigned char *)calloc((size_t)H->w * H->h, 1);     /* without it: no cool rule */
    if (g_red_gain > 0) { redl = (unsigned char *)calloc((size_t)H->w * H->h, 1); redb = (unsigned char *)calloc((size_t)H->w * H->h, 1); }
    if (!m || !km) longjmp(e.jump, 1);
    row = (*d.mem->alloc_sarray)((j_common_ptr)&d, JPOOL_IMAGE, d.output_width * 3, 1);
    for (y = 0; d.output_scanline < d.output_height; y++) {
        const JSAMPLE *p;
        float *cell = m + (size_t)(y / 2) * H->w, *kcell = km + (size_t)(y / 2) * H->w;
        { double tj = tnow(); jpeg_read_scanlines(&d, row, 1); t_jpg += tnow() - tj; }
        p = row[0];
        for (x = 0; x < (int)d.output_width; x++, p += 3) {
            float L, v;
            int mn = p[0] < p[1] ? p[0] : p[1], mx = p[0] > p[1] ? p[0] : p[1];
            mn = mn < p[2] ? mn : p[2];
            mx = mx > p[2] ? mx : p[2];
            /* 0.90: luminance is at most the brightest channel: well below HAL_LO (191.25 of 255) neither value below
             * can be above 0, so the cell keeps what it has; most pixels, without any float maths */
            if (redb) redb[(size_t)(y / 2) * H->w + x / 2] += p[0] >> 2;
            if (redb && p[0] > 89 && p[0] - 64 > p[1] && p[0] - 64 > p[2]) red_lit++;
            if (mx < 190) continue;
            if (redl && p[0] > 224 && p[0] - (p[1] > p[2] ? p[1] : p[2]) > (int)(RED_DOM_LO * 255)) {
                float q = smooth01(0.88f, 0.98f, p[0] / 255.0f) * smooth01(RED_DOM_LO, RED_DOM_HI, (p[0] - (p[1] > p[2] ? p[1] : p[2])) / 255.0f);
                unsigned char *rc = redl + (size_t)(y / 2) * H->w + x / 2, qb = (unsigned char)(255.0f * q);
                if (qb > *rc) { *rc = qb; red_any = 1; }
            }
            L = (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / 255.0f;
            v = smooth01(HAL_LO, HAL_HI, L);
            /* 0.82: halation is light that crossed every layer, bounced off the base and came back into the red-sensitive
             * layer: green and blue light are mostly absorbed on the way, so a green or blue neon gives little of it,
             * a white or orange lamp a lot. A source counts as far as it has red (white lamps unchanged). Before, green
             * neon glowed orange over itself and its surroundings: cream-yellow signs (outside review, web-004/006). */
            if (g_red_src) v *= smooth01(HAL_RED_LO, HAL_RED_HI, p[0] / 255.0f);
            if (v > cell[x / 2]) {
                cell[x / 2] = v;
                if (cool) {
                    float cb = (p[2] - p[0]) / SKY_COOL;
                    cool[(size_t)(y / 2) * H->w + x / 2] = cb > 0 ? (unsigned char)(255.0f * v * (cb > 1 ? 1 : cb)) : 0;
                }
            }
            /* white-hot: clipped in ALL channels, 0.94 -> 0.99 on the darkest one */
            v = (mn / 255.0f - 0.94f) / 0.05f;
            v = v < 0 ? 0 : v > 1 ? 1 : v;
            if (v > kcell[x / 2]) kcell[x / 2] = v;
        }
    }
    jpeg_finish_decompress(&d);
    jpeg_destroy_decompress(&d);
    fclose(f);
    H->t_dec = tnow() - t_dec; H->tp[0] = t_jpg;
    tq[0] = tnow();
    {
        size_t n = (size_t)H->w * H->h, i;
        float ev, day = 1.0f, A1, A2, A3, dmild;
        float hn = fmt_neg();                  /* 0.89: Format: a larger negative, a tighter halo */
        int r1 = (int)(H->w / HAL_R1 / hn + 0.5f), r2 = (int)(H->w / HAL_R2 * g_rmid / hn + 0.5f), r3 = (int)(H->w / HAL_R3 / hn + 0.5f), r;
        if (r1 < 1) r1 = 1;
        if (r2 < 2) r2 = 2;
        if (r3 < 3) r3 = 3;
        t = (float *)malloc(n * sizeof(float));
        w = (float *)malloc(n * sizeof(float));
        mid = (float *)malloc(n * sizeof(float));
        tmp = (float *)malloc((size_t)(H->w > H->h ? H->w : H->h) * sizeof(float));
        if (!t || !w || !mid || !tmp) { free(t); free(w); free(mid); free(tmp); free(m); free(km); free(cool); free(redl); free(redb); return 0; }
        /* 0.73: a mild glow (Almost Dark, 25) is a night effect: none of the daylight trace below HAL_MILD_LO, all of it
         * from HAL_MILD_HI (50D 50, 800T 80 unchanged). By day Almost Dark's 10% bled round white fur (review). */
        dmild = smooth01(HAL_MILD_LO, HAL_MILD_HI, (float)strength);
        if (photo_ev(path, &ev)) {             /* no EXIF: night */
            day = (HOT_EV_NONE - ev) / (HOT_EV_NONE - HOT_EV_FULL);
            day = day < 0 ? 0 : day > 1 ? 1 : day;
            day *= day;                        /* steep: overcast daylight (EV 9-10) is daylight too */
        }
        /* area of each blur (3-pass box ~ Gaussian, 2 pi sigma^2): blurred value x area = light gathered */
        A1 = 6.2832f * 3.0f * ((2 * r1 + 1) * (2 * r1 + 1) - 1) / 12.0f;
        A2 = 6.2832f * 3.0f * ((2 * r2 + 1) * (2 * r2 + 1) - 1) / 12.0f;
        A3 = 6.2832f * 3.0f * ((2 * r3 + 1) * (2 * r3 + 1) - 1) / 12.0f;
        /* 0.73: and its light comes only from white-hot sources (lamps, clipped in every channel): near-white snow
         * (L 0.75-0.85) counted as a source and laid a red-orange veil over whole snowfields, lilac on cool snow
         * (review). Full-strength glows (50D, 800T) keep every near-white source. (Counting lamps clipped in one
         * channel too, for sodium: lamplit walls counted as well, and tungsten interiors glowed over a third of the
         * frame.) m itself is kept: the glow still stays off every bright cell (w below), snow next to a lamp too. */
        for (i = 0; i < n; i++) {
            float src = m[i];
            if (dmild < 1.0f) src *= dmild + (1.0f - dmild) * km[i];
            mid[i] = src * (1.0f + HAL_HOT * day * km[i]);
        }
        memcpy(t, mid, n * sizeof(float));
        memcpy(w, mid, n * sizeof(float));
        if (g_halo_round) {
            /* 0.81: round glows. Before, each blur's result went through pow(gathered, HAL_P): that lifts a blur's faint
             * outer tail, and a 3-pass box blur ends in a SQUARE (it is zero past 3 radii), so small lamps got soft
             * orange squares (outside review of a reviewer's 800T night set; also in our own frames). Now the "glows
             * less than in proportion" rule is applied to the light at its source (each source cell weighted by
             * gathered^(HAL_P - 1)), and that is blurred once more, linearly, so the glow keeps the blur's smooth,
             * near-Gaussian falloff. The second blur is wider (1/sqrt(HAL_P)): pow(kernel, HAL_P) of a Gaussian is a
             * Gaussian that much wider, so a small lamp's glow keeps its size and brightness. */
            float *src = (float *)malloc(n * sizeof(float));
            float *acc[3]; int rk[3]; float Ak[3], Ck[3];
            int k;
            if (!src) { free(t); free(w); free(mid); free(tmp); free(m); free(km); free(cool); free(redl); free(redb); return 0; }
            memcpy(src, mid, n * sizeof(float));
            /* 0.81: a large bright AREA (a dusk or daylight sky, a lit wall) is not a lamp: where near-white cells cover
             * much of the wide neighbourhood, only white-hot cells (clipped in every channel) still count. Before, a
             * bright sky glowed as a whole, and as the glow is kept off source cells, all of it landed on the dark wires
             * and branches inside it: solid orange power lines (review). Lamps, signs and lit windows are clipped and
             * small next to the wide radius: unchanged. */
            if (g_target) {
                int rc = (int)(H->w * SKY_GAP + 0.5f);
                if (rc < 1) rc = 1;
                for (i = 0; i < n; i++) w[i] = m[i] > 0 ? smooth01(0.0f, SKY_FULL, m[i]) : 0.0f;
                lamp_rank(w, tmp, H->w, H->h, rc, 1);
                lamp_rank(w, tmp, H->w, H->h, rc, 0);
                box_blur(w, tmp, H->w, H->h, r3);
                if (cool) {                    /* t, mid: free until the stages below */
                    for (i = 0; i < n; i++) t[i] = cool[i] / 255.0f;
                    memcpy(mid, m, n * sizeof(float));
                    box_blur(t, tmp, H->w, H->h, r3);
                    box_blur(mid, tmp, H->w, H->h, r3);
                }
                for (i = 0; i < n; i++) {
                    float area, cl;
                    if (!(src[i] > 0)) continue;
                    area = smooth01(SKY_LO, SKY_HI, w[i]);
                    cl = cool && mid[i] > 1e-4f ? smooth01(0.4f, 0.8f, t[i] / mid[i]) : 0.0f;
                    src[i] *= 1.0f - area * (1.0f - km[i] * (1.0f - cl));
                }
                free(cool); cool = NULL;
            } else {
            memcpy(w, m, n * sizeof(float));
            box_blur(w, tmp, H->w, H->h, r3);
            for (i = 0; i < n; i++) {
                float area = smooth01(g_area_lo, g_area_hi, w[i]);
                src[i] *= 1.0f - area * (1.0f - km[i]);
            }
            }
            /* 0.84: separate light sources. Each connected group of CORE cells (white-hot: clipped in every channel; a
             * lamp, a whole tube) is one source; blob[] = its total light. Cores, not every source cell: downlights in a
             * lit ceiling joined up with the ceiling into one blob and the forecourts counted as one source (review). Used below so that only SEVERAL sources near each other are
             * compressed, never one large source (0.83 trimmed a lone strip light as if it were a cluster: review). */
            int *lab = g_cluster_by_count ? (int *)malloc(n * sizeof(int)) : NULL;
            float *blob = NULL;
            int nbl = 0;
            float *strip = NULL;
            if (lab) {
                int *stk = (int *)malloc(n * sizeof(int)), nb = 0;
                size_t j;
                for (j = 0; j < n; j++) lab[j] = -1;
                if (stk) {
                    for (j = 0; j < n; j++) {
                        int sp = 0;
                        if (!(g_core_lab ? km[j] > 0.5f : src[j] > 0.05f) || lab[j] >= 0) continue;
                        lab[j] = nb; stk[sp++] = (int)j;
                        while (sp) {
                            int c = stk[--sp], cx = c % H->w, cy = c / H->w, d;
                            for (d = 0; d < 8; d++) {
                                int dx = d == 0 ? 1 : d == 1 ? -1 : d == 2 ? 0 : d == 3 ? 0 : d == 4 ? 1 : d == 5 ? 1 : -1;
                                int dy = d == 0 ? 0 : d == 1 ? 0 : d == 2 ? 1 : d == 3 ? -1 : d == 4 ? 1 : d == 5 ? -1 : d == 6 ? 1 : -1;
                                int nx = cx + dx, ny = cy + dy, nc;
                                if (nx < 0 || ny < 0 || nx >= H->w || ny >= H->h) continue;
                                nc = ny * H->w + nx;
                                if (lab[nc] < 0 && (g_core_lab ? km[nc] > 0.5f : src[nc] > 0.05f)) { lab[nc] = nb; stk[sp++] = nc; }
                            }
                        }
                        nb++;
                    }
                    free(stk);
                    blob = (float *)calloc(nb > 0 ? nb : 1, sizeof(float));
                    nbl = nb;
                    if (blob) for (j = 0; j < n; j++) if (lab[j] >= 0) blob[lab[j]] += src[j];
                    if (blob && g_strips && (strip = (float *)calloc((size_t)(nb > 0 ? nb : 1) * 6, sizeof(float))) != NULL) {
                        /* elongation from the blob's second moments: sqrt(largest / smallest eigenvalue) */
                        for (j = 0; j < n; j++) if (lab[j] >= 0) {
                            float *M = strip + 6 * lab[j], xx = (float)(j % H->w), yy = (float)(j / H->w);
                            M[0] += 1; M[1] += xx; M[2] += yy; M[3] += xx * xx; M[4] += yy * yy; M[5] += xx * yy;
                        }
                        for (j = 0; j < (size_t)nb; j++) {
                            float *M = strip + 6 * j, c = M[0], mx = M[1] / c, my = M[2] / c;
                            float a = M[3] / c - mx * mx + 1.0f / 12, b = M[4] / c - my * my + 1.0f / 12, d = M[5] / c - mx * my;
                            float tr = a + b, det = a * b - d * d, disc = (float)sqrt(tr * tr / 4 - det > 0 ? tr * tr / 4 - det : 0);
                            float l1 = tr / 2 + disc, l2 = tr / 2 - disc, el = l2 > 1e-6f ? (float)sqrt(l1 / l2) : 100.0f;
                            M[0] = smooth01(STRIP_EL_LO, STRIP_EL_HI, el);
                        }
                    }
                }
                if (!blob) { free(lab); lab = NULL; }
            }
            /* 1.08: the strip band (prox, sbm) is 0 everywhere unless one light is larger than g_big_ref
             * (before blob is scaled by rs below, as prox takes it): no blurs for it */
            int big_any = 0;
            for (i = 0; blob && i < (size_t)nbl; i++) if (blob[i] > g_big_ref) big_any = 1;
            float *prox = NULL;
            if (big_any && g_strips && lab && blob && (prox = (float *)malloc(n * sizeof(float))) != NULL) {
                /* 0.88: how much each cell belongs to a strip light: its own core's elongation; a cell outside any core
                 * (a dimmer stretch of the tube) the strips' weight nearby, fading out with distance; a lamp of its own 0 */
                float *bsw = (float *)malloc(n * sizeof(float)), *bc = (float *)malloc(n * sizeof(float));
                if (bsw && bc) {
                    for (i = 0; i < n; i++) {
                        int big = lab[i] >= 0 && blob[lab[i]] > g_big_ref;
                        bsw[i] = big ? (strip ? strip[6 * lab[i]] : 1.0f) : 0.0f; bc[i] = big ? 1.0f : 0.0f;
                    }
                    box_blur(bsw, tmp, H->w, H->h, r3); box_blur(bc, tmp, H->w, H->h, r3);
                    for (i = 0; i < n; i++) {
                        int big = lab[i] >= 0 && blob[lab[i]] > g_big_ref;
                        prox[i] = big ? (strip ? strip[6 * lab[i]] : 1.0f)
                                : lab[i] >= 0 ? 0.0f                 /* a lamp of its own: not part of a strip */
                                : bc[i] > 1e-4f ? (bsw[i] / bc[i]) * smooth01(0.0f, STRIP_RAMP, bc[i]) : 0.0f;
                    }
                } else { free(prox); prox = NULL; }
                free(bsw); free(bc);
            }
            tq[1] = tnow();
            memcpy(t, src, n * sizeof(float));
            memcpy(mid, src, n * sizeof(float));
            memcpy(w, src, n * sizeof(float));
            acc[0] = t; acc[1] = mid; acc[2] = w;
            rk[0] = r1; rk[1] = r2; rk[2] = r3;
            Ak[0] = A1; Ak[1] = A2; Ak[2] = A3;
            Ck[0] = HAL_C1; Ck[1] = HAL_C2; Ck[2] = HAL_C3;
            float rs = g_res_norm ? (g_ref_w / H->w) * (g_ref_w / H->w) : 1.0f;
            if (blob) for (i = 0; i < (size_t)nbl; i++) blob[i] *= rs;
            {
                /* 0.90: the three stages side by side (halo_stage); one that cannot get a thread runs here */
                halo_stage_t st[3];
                pthread_t th[3];
                int started[3] = {0, 0, 0};
                float *tm[3];
                tm[0] = tmp;
                tm[1] = (float *)malloc((size_t)(H->w > H->h ? H->w : H->h) * sizeof(float));
                tm[2] = (float *)malloc((size_t)(H->w > H->h ? H->w : H->h) * sizeof(float));
                for (k = 0; k < 3; k++) {
                    st[k].k = k; st[k].w = H->w; st[k].h = H->h; st[k].r = rk[k]; st[k].n = n;
                    st[k].A = Ak[k]; st[k].C = Ck[k]; st[k].rs = rs; st[k].ks = ring ? RING_KSCALE[k] : g_kscale[k];
                    st[k].se = g_target ? SMALL_E * smooth01(SMALL_S0, SMALL_S1, (float)strength) : 0.0f;
                    st[k].src = src; st[k].blob = blob; st[k].strip = strip; st[k].prox = prox; st[k].lab = lab; st[k].band = big_any;
                    st[k].a = acc[k]; st[k].tmp = tm[k]; st[k].sbm = NULL;
                }
                for (k = 1; k < 3; k++)
                    started[k] = tm[k] && pthread_create(&th[k], NULL, halo_stage, &st[k]) == 0;
                halo_stage(&st[0]);
                for (k = 1; k < 3; k++) {
                    if (started[k]) pthread_join(th[k], NULL);
                    else { st[k].tmp = tmp; halo_stage(&st[k]); }
                }
                sbm = st[0].sbm;
                free(tm[1]); free(tm[2]);
            }
            free(src); free(lab); free(blob); free(strip); free(prox);
            tq[2] = tnow();
        } else {
            box_blur(t, tmp, H->w, H->h, r1);
            box_blur(mid, tmp, H->w, H->h, r2);
            box_blur(w, tmp, H->w, H->h, r3);
        }
        /* red lights: here, once the stages' maps are freed, so the peak memory stays what it was; one buffer, used twice */
        if (red_any && redl && redb && (rg = (float *)malloc(n * sizeof(float))) != NULL) {
            float lit = 1.0f - smooth01(RED_LIT_LO, RED_LIT_HI, red_lit / (4.0f * n));
            int any = 0;
            for (i = 0; i < n; i++) rg[i] = redb[i] / 252.0f;
            box_blur(rg, tmp, H->w, H->h, r3);
            for (i = 0; i < n; i++) if (redl[i]) {
                redl[i] = (unsigned char)(lit * redl[i] * (1.0f - smooth01(RED_BG_LO, RED_BG_HI, rg[i])));
                any |= redl[i];
            }
            if (any) {
                for (i = 0; i < n; i++) rg[i] = redl[i] / 255.0f;
                box_blur(rg, tmp, H->w, H->h, r2);
                for (i = 0; i < n; i++) rg[i] = rg[i] > 1e-5f ? g_red_gain * rg[i] : 0.0f;
            } else { free(rg); rg = NULL; }
        }
        free(redb); redb = NULL;
        if (sbm && (H->kd = (float *)malloc(n * sizeof(float))) != NULL) {
            /* 0.88: white-hot cores dilated by one cell: the core's own soft edge, where the band does not start */
            int xx, yy, dx, dy;
            for (yy = 0; yy < H->h; yy++)
                for (xx = 0; xx < H->w; xx++) {
                    float mx = 0;
                    for (dy = -1; dy <= 1; dy++)
                        for (dx = -1; dx <= 1; dx++) {
                            int u = xx + dx, v = yy + dy;
                            if (u < 0 || v < 0 || u >= H->w || v >= H->h) continue;
                            if (km[(size_t)v * H->w + u] > mx) mx = km[(size_t)v * H->w + u];
                        }
                    H->kd[(size_t)yy * H->w + xx] = mx;
                }
        }
        for (i = 0; i < n; i++) {
            /* (blurs can leave tiny negatives: pow of those is NaN) */
            float g1 = g_halo_round ? t[i] : HAL_C1 * (float)pow(t[i] > 0 ? A1 * t[i] : 0.0f, HAL_P);
            float g2 = g_halo_round ? mid[i] : HAL_C2 * (float)pow(mid[i] > 0 ? A2 * mid[i] : 0.0f, HAL_P);
            float g3 = (g_halo_round ? w[i] : HAL_C3 * (float)pow(w[i] > 0 ? A3 * w[i] : 0.0f, HAL_P)) * (day + (1.0f - day) * DAY_WIDE);
            float G = (g1 + g2 + g3) * (day + (1.0f - day) * HAL_DAY * dmild), g;
            float Gr = rg ? rg[i] * (day + (1.0f - day) * HAL_DAY * dmild) : 0.0f, G0 = G;
            G += Gr;
            if (G == 0 && !sbm) { t[i] = 0; w[i] = 0; continue; }       /* 1.08: what the lines below give */
            g = 1.0f - (float)exp(-G);
            if (g > g_knee) g = g_knee + (g_kmax - g_knee) * (1.0f - (float)exp(-(g - g_knee) / (g_kmax - g_knee)));
            t[i] = G0 > 0 ? (g1 + 0.5f * g2) / G0 : 0;     /* colour: amber where the tight light dominates */
            if (sbm) {
                /* 0.88: the strips' band share of the glow here; its colour red-orange (orange nearest the tube) */
                float f = G0 > 0 ? STRIP_BAND * sbm[i] / G0 : 0.0f;
                f *= strength >= 45 ? 1.0f : (float)pow(strength / 45.0f, STRIP_SPOW);
                f = f > 1 ? 1 : f;
                if (H->kd) f *= 1.0f - H->kd[i];        /* the rim starts outside the core's own soft edge */
                /* with the ring's tint: the c that gives a strip the same green */
                t[i] = t[i] * (1 - f) + (ring ? (g_tint[0] + g_tint[1] * (rim_c + rim_g * t[i]) - RING_TINT[0]) / RING_TINT[1]
                                              : STRIP_C + STRIP_GRAD * t[i]) * f;
                sbm[i] = f;                             /* kept for halo_row */
            }
            if (Gr > 0) {
                float q = Gr / G;
                t[i] += q * ((ring ? (g_tint[0] + g_tint[1] * RED_C - RING_TINT[0]) / RING_TINT[1] : RED_C) - t[i]);
                if (sbm) sbm[i] *= 1.0f - q;
            }
            w[i] = g * (1.0f - m[i]) * (rg ? 1.0f - redl[i] / 255.0f : 1.0f);                   /* not on the source cells themselves */
        }
        free(mid); free(rg); free(redl); redl = NULL;
        tq[3] = tnow();
        H->sf = sbm;
        /* 0.29: white-hot cores (km) get lifted back to white in halo_row: the 800T LUT maps white to ~224 grey */
        r = H->w / 400; if (r < 1) r = 1;
        box_blur(km, tmp, H->w, H->h, r);
        for (i = 0; i < n; i++) km[i] = km[i] > 1 ? 1 : km[i];
        if (g_lamp_rim > 0 && g_lamp_core > 0 && (H->kn = (float *)malloc(n * sizeof(float))) != NULL) {
            int rr = (int)(H->w * g_lamp_core + 0.5f);
            memcpy(H->kn, km, n * sizeof(float));
            box_blur(H->kn, tmp, H->w, H->h, rr < 1 ? 1 : rr);
            for (i = 0; i < n; i++) { float v = H->kn[i] * g_lamp_gain; H->kn[i] = v > 1 ? 1 : v; }
            if (g_lamp_close > 0) {
                float *cl = (float *)malloc(n * sizeof(float));
                if (cl) {
                    int rc = (int)(H->w * g_lamp_close + 0.5f);
                    if (rc < 1) rc = 1;
                    memcpy(cl, km, n * sizeof(float));
                    lamp_rank(cl, tmp, H->w, H->h, rc, 1);
                    lamp_rank(cl, tmp, H->w, H->h, rc, 0);
                    for (i = 0; i < n; i++) { float pk = cl[i] - km[i]; H->kn[i] *= 1.0f - (pk < 0 ? 0 : pk > 1 ? 1 : pk); }
                    free(cl);
                }
            }
            if (g_lamp_area > 0) {
                float *wa = (float *)malloc(n * sizeof(float));
                if (wa) {
                    int ra = (int)(H->w * g_lamp_area + 0.5f);
                    memcpy(wa, km, n * sizeof(float));
                    box_blur(wa, tmp, H->w, H->h, ra < 1 ? 1 : ra);
                    for (i = 0; i < n; i++) H->kn[i] *= 1.0f - smooth01(g_lamp_alo, g_lamp_ahi, wa[i]);
                    free(wa);
                }
            }
        }
        /* 0.73: a mild glow lifts white-hot cores at night only, as its glow (by day it rimmed clipped skies and fur) */
        if (dmild < 1.0f) {
            float kd = day + (1.0f - day) * dmild;
            for (i = 0; i < n; i++) km[i] *= kd;
        }
        free(tmp);
        free(m);
        H->g = w;
        H->c = t;
        H->k = km;
        tq[4] = tnow();
        if (g_halo_round) { H->tp[1] = tq[1] - tq[0]; H->tp[2] = tq[2] - tq[1]; H->tp[3] = tq[3] - tq[2]; H->tp[4] = tq[4] - tq[3]; }
    }
    H->s = strength / 100.0f;
    return 1;
}

#define BLOOM_LO 0.62f      /* black and white looks: output brightness where the glow starts, */
#define BLOOM_HI 0.92f      /* ... and where it is full */
#define BLOOM_TIGHT 200.0f  /* blur radius per pass = map width / this: a tight bloom, */
#define BLOOM_WIDE 50.0f    /* ... and a wide, dreamy one */
#define BLOOM_FADE_LO 0.59f /* area brightness where the glow starts to fade (film's shoulder), */
#define BLOOM_FADE_HI 0.98f /* ... and where it is faded most, */
#define BLOOM_FADE 0.85f    /* ... by this much */

static float smooth01(float lo, float hi, float v)
{
    float t = (v - lo) / (hi - lo);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}

/* The bloom map from a w x h map of output brightness v (0..1, overwritten): glow from what is bright, blurred tight
 * and wide, then faded where the AREA is already bright (v blurred at the tight radius), so bright foliage keeps its
 * texture. 0.59 faded by each pixel's own brightness in halo_row instead: that tone curve flattened to a slope of 0.2
 * between 165 and 200 at strength 50 (and folded back at 100), and bright foliage banded into contour lines (outside
 * review). Faded per area, every pixel gets a plain screen blend, whose slope is the same at every brightness.
 * wgt (or NULL): how much each cell may glow (colour infrared: only foliage). Returns a malloc'd map, or NULL. */
typedef struct { float *a; int w, h, r; } blur_job;
static void *blur_thread(void *arg)
{
    blur_job *j = (blur_job *)arg;
    float *tmp = (float *)malloc((size_t)(j->w > j->h ? j->w : j->h) * sizeof(float));
    if (!tmp) return arg;                       /* not done: the caller does it */
    box_blur(j->a, tmp, j->w, j->h, j->r);
    free(tmp);
    return NULL;
}

static float *bloom_map(float *v, const float *wgt, int w, int h)
{
    size_t n = (size_t)w * h, i;
    float *m = (float *)malloc(n * sizeof(float)), *wide = (float *)malloc(n * sizeof(float));
    float *tmp = (float *)malloc((size_t)(w > h ? w : h) * sizeof(float));
    int rt = (int)(w / BLOOM_TIGHT / fmt_neg() + 0.5f), rw = (int)(w / BLOOM_WIDE / fmt_neg() + 0.5f);   /* 0.89: Format */
    if (!m || !wide || !tmp) { free(m); free(wide); free(tmp); return NULL; }
    if (rt < 1) rt = 1;
    if (rw < 2) rw = 2;
    for (i = 0; i < n; i++) m[i] = smooth01(BLOOM_LO, BLOOM_HI, v[i]) * (wgt ? wgt[i] : 1.0f);
    memcpy(wide, m, n * sizeof(float));
    {
        /* 1.08: side by side (nothing else runs yet) */
        blur_job j[2] = { { wide, w, h, rw }, { v, w, h, rt } };
        pthread_t th[2];
        int k, on[2];
        for (k = 0; k < 2; k++) on[k] = pthread_create(&th[k], NULL, blur_thread, &j[k]) == 0;
        box_blur(m, tmp, w, h, rt);
        for (k = 0; k < 2; k++) {
            void *left = &j[k];
            if (on[k]) pthread_join(th[k], &left);
            if (left) box_blur(j[k].a, tmp, w, h, j[k].r);
        }
    }
    for (i = 0; i < n; i++) {
        float g = 0.6f * m[i] + 0.9f * wide[i];
        m[i] = (g > 1 ? 1 : g) * (1.0f - BLOOM_FADE * smooth01(BLOOM_FADE_LO, BLOOM_FADE_HI, v[i]));
    }
    free(wide); free(tmp);
    return m;
}

/* One cell of the bloom source from the look's output colour o: its brightness v and, for colour infrared, how much it
 * may glow: only where red (the infrared layer) stands well above green and blue, i.e. the foliage, where the IR is.
 * White toys and pale skin do not glow (review of the mock-up: the bloom round a white toy "reads as haze"). */
static void bloom_cell(const unsigned char *o, int irc, float *v, float *wgt)
{
    int mx = o[1] > o[2] ? o[1] : o[2];
    *v = o[0] / 255.0f;
    *wgt = irc ? smooth01(0.06f, 0.25f, (o[0] - mx) / 255.0f) : 1.0f;
}

/* The bloom of one pixel (in place): a screen of strength a (white, or pink for colour infrared). Colour infrared was
 * a slide film with deep blacks: there the glow fades out below 80 (by the brightest channel), so blacks stay put
 * (review: "the glow lifts the blacks ... the trousers drift towards navy-grey"). That fade only steepens the curve
 * (slope >= 1 - a, as a plain screen), so no banding. */
static void bloom_px(unsigned char *px, float a, int irc)
{
    static const float pink[3] = { 1.0f, 0.45f, 0.55f };   /* about the average colour of Aerochrome's foliage */
    int k;
    if (irc) {
        int mx = px[0] > px[1] ? px[0] : px[1];
        mx = mx > px[2] ? mx : px[2];
        a *= smooth01(0.0f, 80.0f, (float)mx);
    }
    for (k = 0; k < 3; k++) {
        float c = 255.0f - (255.0f - px[k]) * (1.0f - a * (irc ? pink[k] : 1.0f));
        px[k] = (unsigned char)(c > 255.0f ? 255 : (int)(c + 0.5f));
    }
}

/* 0.59: a white glow for black and white looks (Infrared: Kodak HIE had no anti-halation layer, so its glowing foliage
 * bled light into everything around it; outside review: "a soft, dreamy glow ... the biggest difference"). The glow
 * comes from what the LOOK makes bright, not from the source: the 1/8-scale map is run through the LUT, so infrared
 * foliage glows although it is mid-green in the camera's JPEG. Average-pooled (a glow is about areas, not small
 * lamps), two blur radii, the glow spreads over the bright areas and around them; halo_row fades it on pixels that are
 * already bright, so the foliage keeps its texture. White (neutral), so the picture stays black and white. */
/* 1.08: in two halves: the photo's 1/8-scale map (bloom_src; it does not depend on the look, so it can be made before the
 * look is ready: glow_pre_thread) and what the look makes of it. */
typedef struct { unsigned short *acc; int ow, oh, w, h; } bloom_src_t;    /* acc: 2x2 sums of R, G, B (up to 1020) */

static int bloom_src(const char *path, bloom_src_t *B, int use_preview)
{
    struct jpeg_decompress_struct d;
    halo_err e;
    FILE *f;
    JSAMPARRAY row;
    unsigned short *volatile acc = NULL;
    int x, y;
    memset(B, 0, sizeof *B);
    if (!(f = fopen(path, "rb"))) return 0;
    jpeg_std_error(&e.pub);
    e.pub.error_exit = on_error_halo;
    e.pub.output_message = on_message_halo;
    d.err = &e.pub;
    if (setjmp(e.jump)) { jpeg_destroy_decompress(&d); fclose(f); free(acc); return 0; }
    {
        long off = use_preview ? mpf_preview_offset(f) : 0;
        if (fseek(f, off, SEEK_SET)) off = -1;
        if (off < 0) { fclose(f); return 0; }
        use_preview = off > 0;
    }
    jpeg_create_decompress(&d);
    if (use_preview) jpeg_stdio_src(&d, f); else src_file(&d, f);
    jpeg_read_header(&d, TRUE);
    d.out_color_space = JCS_RGB;
    d.dct_method = JDCT_IFAST;
    d.do_fancy_upsampling = FALSE;
    d.scale_num = 1;
    d.scale_denom = use_preview ? 2 : 4;
    jpeg_start_decompress(&d);
    B->ow = (int)d.output_width; B->oh = (int)d.output_height;
    B->w = (B->ow + 1) / 2; B->h = (B->oh + 1) / 2;
    acc = (unsigned short *)calloc((size_t)B->w * B->h * 3, sizeof(unsigned short));
    if (!acc) longjmp(e.jump, 1);
    row = (*d.mem->alloc_sarray)((j_common_ptr)&d, JPOOL_IMAGE, d.output_width * 3, 1);
    for (y = 0; d.output_scanline < d.output_height; y++) {
        const JSAMPLE *p;
        unsigned short *c = acc + (size_t)(y / 2) * B->w * 3;
        jpeg_read_scanlines(&d, row, 1);
        p = row[0];
        for (x = 0; x + 1 < B->ow; x += 2, p += 6, c += 3) { c[0] += p[0] + p[3]; c[1] += p[1] + p[4]; c[2] += p[2] + p[5]; }
        if (x < B->ow) { c[0] += p[0]; c[1] += p[1]; c[2] += p[2]; }
    }
    jpeg_finish_decompress(&d);
    jpeg_destroy_decompress(&d);
    fclose(f);
    B->acc = acc;
    return 1;
}

/* Frees B's map. */
static int bloom_finish(bloom_src_t *B, halo_t *H, int strength, const lut3d *lut)
{
    const size_t n = (size_t)B->w * B->h;
    float *v = (float *)malloc(n * sizeof(float)), *wgt = lut->irc ? (float *)malloc(n * sizeof(float)) : NULL;
    int x, y;
    memset(H, 0, sizeof *H);
    if (!v || (lut->irc && !wgt)) { free(v); free(wgt); free(B->acc); B->acc = NULL; return 0; }
    H->w = B->w; H->h = B->h;
    for (y = 0; y < H->h; y++)
        for (x = 0; x < H->w; x++) {
            /* cells on the right / bottom edge may hold fewer than 4 pixels: count them; the average rounded half up */
            const int sh = (2 * x + 1 < B->ow) + (2 * y + 1 < B->oh), hf = (1 << sh) >> 1;
            const size_t i = (size_t)y * H->w + x;
            const unsigned short *c = B->acc + i * 3;
            unsigned char o[3];
            float wt;
            lut_px(lut, (c[0] + hf) >> sh, (c[1] + hf) >> sh, (c[2] + hf) >> sh, o);
            bloom_cell(o, lut->irc, &v[i], &wt);              /* black and white: R = G = B */
            if (wgt) wgt[i] = wt;
        }
    free(B->acc); B->acc = NULL;
    H->g = bloom_map(v, wgt, H->w, H->h);
    free(v); free(wgt);
    if (!H->g) return 0;
    H->s = strength / 100.0f;
    H->bloom = lut->irc ? 2 : 1;
    return 1;
}

static int bloom_build(const char *path, halo_t *H, int strength, int use_preview, const lut3d *lut)
{
    bloom_src_t B;
    memset(H, 0, sizeof *H);
    return strength && lut && bloom_src(path, &B, use_preview) && bloom_finish(&B, H, strength, lut);
}

/* The glow for this look: black and white looks bloom white from what the look makes bright, colour infrared
 * (Aerochrome) pink from its foliage; other colour looks get the halation (red-orange, from light sources). */
static int glow_build(const char *path, halo_t *H, int strength, int use_preview, const lut3d *lut)
{
    if (lut && (lut->mono || lut->irc)) return bloom_build(path, H, strength & ~FILMLUT_GLOW_FLAGS, use_preview, lut);
    return halo_build(path, H, strength, use_preview);
}

/* 0.90: the halation map started ahead of the conversion. On the a7R II the map takes 7-10 s on one core (5-7 s of it
 * the reduced decode, which cannot be split or shortened without changing the map), and it ran after the app had already
 * waited ~4 s for the camera to finish writing and ~3 s preparing the look, with three cores idle. Now the app starts it
 * as soon as the job is taken (filmlut_glow_start: it only reads the photo), and the conversion picks it up
 * (glow_take) if it was built for the same photo, strength and format; anything else, and the map is built as before.
 * The map is the same one either way. */
static struct {
    pthread_t th;
    int started, ok, strength, format;
    int bloom;                               /* 1.08: a bloom look: B, else H */
    char path[512];
    halo_t H;
    bloom_src_t B;
} g_pre;
static int g_pre_used;                       /* LOG.TXT: this conversion's map came from the early start */

static void *glow_pre_thread(void *arg)
{
    (void)arg;
    if (g_pre.bloom) g_pre.ok = bloom_src(g_pre.path, &g_pre.B, 0);
    else g_pre.ok = halo_build(g_pre.path, &g_pre.H, g_pre.strength, 0);
    return NULL;
}

void filmlut_glow_cancel(void)
{
    if (!g_pre.started) return;
    pthread_join(g_pre.th, NULL);
    halo_free(&g_pre.H);
    free(g_pre.B.acc); g_pre.B.acc = NULL;
    g_pre.started = 0; g_pre.ok = 0;
}

void filmlut_glow_start_for(const char *path, int bloom)
{
    filmlut_glow_cancel();
    if (!g_halation || !path || strlen(path) >= sizeof g_pre.path) return;
    strcpy(g_pre.path, path);
    g_pre.strength = g_halation; g_pre.format = g_format; g_pre.ok = 0; g_pre.bloom = bloom;
    memset(&g_pre.H, 0, sizeof g_pre.H);
    g_pre.started = pthread_create(&g_pre.th, NULL, glow_pre_thread, NULL) == 0;
}

void filmlut_glow_start(const char *path) { filmlut_glow_start_for(path, 0); }

/* The conversion's glow map: the one started early if it is this photo's, else built now. */
static int glow_take(const char *path, halo_t *H, int strength, const lut3d *lut)
{
    g_pre_used = 0;
    if (g_pre.started) {
        int mine, blm = lut && (lut->mono || lut->irc);
        pthread_join(g_pre.th, NULL);
        g_pre.started = 0;
        mine = g_pre.ok && strength == g_pre.strength && g_format == g_pre.format && !strcmp(path, g_pre.path)
               && blm == g_pre.bloom;
        if (mine && blm) { g_pre.ok = 0; g_pre_used = 1; return strength && bloom_finish(&g_pre.B, H, strength & ~FILMLUT_GLOW_FLAGS, lut); }
        if (mine) { *H = g_pre.H; memset(&g_pre.H, 0, sizeof g_pre.H); g_pre.ok = 0; g_pre_used = 1; return 1; }
        halo_free(&g_pre.H);
        free(g_pre.B.acc); g_pre.B.acc = NULL;
        g_pre.ok = 0;
    }
    return glow_build(path, H, strength, 0, lut);
}

/* 1.08: halo_row's loop for the usual settings, map cell by map cell instead of pixel by pixel (a cell is ~8 pixels wide).
 * The same float operations in the same order for every value that is used, so byte-identical; what it saves:
 * - the four corners of each map are read and tested once per cell, and a cell without glow or core is skipped whole;
 * - terms that depend on one 8-bit value come from tables made with the same expressions (glow_tables);
 * - a division whose result is clamped to 0 is not made, and a glow faded out completely (a = 0) changes nothing. */
static struct { float l0[256], l1[256], l2[256], any[256], hot[256], ir[256]; } g_gt;
static float smooth01(float lo, float hi, float v);

static void glow_tables(void)
{
    int i;
    for (i = 0; i < 256; i++) {
        float v = (i - g_core_any_lo) / (g_core_any_hi - g_core_any_lo);
        g_gt.l0[i] = 0.2126f * i; g_gt.l1[i] = 0.7152f * i; g_gt.l2[i] = 0.0722f * i;
        g_gt.any[i] = v < 0 ? 0 : v > 1 ? 1 : v;
        g_gt.hot[i] = smooth01(STRIP_WH_LO, STRIP_WH_HI, i / 255.0f);
        g_gt.ir[i] = smooth01(0.0f, 80.0f, (float)i);
    }
}

#define LERP4(q) ((q##00 * vx + q##01 * wx) * vy + (q##10 * vx + q##11 * wx) * wy)
#define CORNERS(q, m) const float q##00 = (m)[i0], q##01 = (m)[i0 + dx], q##10 = (m)[i1], q##11 = (m)[i1 + dx]
#define MAX4(q) max4(q##00, q##01, q##10, q##11)
static inline float max4(float a, float b, float c, float d) { a = a > b ? a : b; c = c > d ? c : d; return a > c ? a : c; }
static inline unsigned char to8(float v) { return (unsigned char)(v > 255.0f ? 255 : (int)(v + 0.5f)); }

static NOINLINE void bloom_cells(const halo_t *H, unsigned char *row, int j0, int j1, size_t r0, size_t r1, float wy)
{
    const float s9 = H->s * 0.9f, vy = 1 - wy;
    const int irc = H->bloom == 2;
    int j;
    for (j = j0; j <= j1; j++) {
        const size_t i0 = r0 + j, i1 = r1 + j;
        const int dx = j + 1 < H->w ? 1 : 0;
        const float *cw = H->cwx + H->cs[j], *ce = H->cwx + H->cs[j + 1];
        unsigned char *px = row + (size_t)H->cs[j] * 3;
        CORNERS(g, H->g);
        if (s9 * MAX4(g) * 1.001f < 0.002f) continue;
        for (; cw < ce; cw++, px += 3) {
            const float wx = *cw, vx = 1 - wx;
            float a = s9 * LERP4(g);
            const int p0 = px[0], p1 = px[1], p2 = px[2];
            if (a < 0.002f) continue;
            if (irc) {
                int mx = p0 > p1 ? p0 : p1;
                a *= g_gt.ir[mx > p2 ? mx : p2];
                px[0] = to8(255.0f - (255 - p0) * (1.0f - a));
                px[1] = to8(255.0f - (255 - p1) * (1.0f - a * 0.45f));
                px[2] = to8(255.0f - (255 - p2) * (1.0f - a * 0.55f));
            } else {
                const float va = 1.0f - a;
                px[0] = to8(255.0f - (255 - p0) * va);
                px[1] = p1 == p0 ? px[0] : to8(255.0f - (255 - p1) * va);
                px[2] = p2 == p0 ? px[0] : to8(255.0f - (255 - p2) * va);
            }
        }
    }
}

static NOINLINE void halo_cells(const halo_t *H, unsigned char *row, int j0, int j1, size_t r0, size_t r1, float wy, float ks)
{
    const float s9 = H->s * 0.9f, vy = 1 - wy;
    int j, k;
    for (j = j0; j <= j1; j++) {
        const size_t i0 = r0 + j, i1 = r1 + j;
        const int dx = j + 1 < H->w ? 1 : 0;
        const float *cw = H->cwx + H->cs[j], *ce = H->cwx + H->cs[j + 1];
        unsigned char *px = row + (size_t)H->cs[j] * 3;
        CORNERS(g, H->g); CORNERS(k, H->k); CORNERS(n, H->kn); CORNERS(c, H->c);
        const float km = MAX4(k);
        const int core = km * ks * 1.001f > 0.002f, glow = !(s9 * MAX4(g) * 1.001f < 0.002f), near = MAX4(n) > 0;
        float s00 = 0, s01 = 0, s10 = 0, s11 = 0;
        int strip = 0;
        if (!core && !glow) continue;
        if (H->sf) { s00 = H->sf[i0]; s01 = H->sf[i0 + dx]; s10 = H->sf[i1]; s11 = H->sf[i1 + dx]; strip = MAX4(s) > 0; }
        for (; cw < ce; cw++, px += 3) {
            const float wx = *cw, vx = 1 - wx;
            float a, tg, tb, sfv = 0.0f, L, u, kc = 0.0f, va;
            int p0, p1, p2, mx, mn, lampk = 0;
            if (km > 0) kc = LERP4(k);
            if (core) {
                const float lift = kc * ks;
                if (lift > 0.002f) for (k = 0; k < 3; k++) px[k] = to8(255.0f - (255.0f - px[k]) * (1.0f - lift));
            }
            if (!glow) continue;
            a = s9 * LERP4(g);
            if (a < 0.002f) continue;
            p0 = px[0]; p1 = px[1]; p2 = px[2];
            mx = p0 > p1 ? p0 : p1; mx = mx > p2 ? mx : p2;
            if (strip) sfv = LERP4(s);
            if (near) {
                float lr = g_lamp_rim, cc = LERP4(n);
                cc = cc < 0 ? 0 : cc > 1 ? 1 : cc;
                lr *= cc;
                if (g_lamp_shi > 0 && lr > 0) {
                    mn = p0 < p1 ? p0 : p1; mn = mn < p2 ? mn : p2;
                    lr *= 1.0f - smooth01(g_lamp_slo, g_lamp_shi, mx > 0 ? (float)(mx - mn) / mx : 0.0f);
                }
                if (lr > sfv) { sfv = lr; lampk = g_lamp_konly; }
            }
            L = g_gt.l0[p0] + g_gt.l1[p1] + g_gt.l2[p2];
            u = 0;
            if (L > HAL_CORE_LO) { u = (L - HAL_CORE_LO) / (HAL_CORE_HI - HAL_CORE_LO); u = u > 1 ? 1 : u; }
            if (g_gt.any[mx] > u) u = g_gt.any[mx];
            if (sfv > 0) {
                float ur = 0, v = g_gt.any[mx], sb = sfv * STRIP_FADE > 1 ? 1 : sfv * STRIP_FADE;
                mn = p0 < p1 ? p0 : p1; mn = mn < p2 ? mn : p2;
                if (!lampk && L > STRIP_CORE_LO) { ur = (L - STRIP_CORE_LO) / (STRIP_CORE_HI - STRIP_CORE_LO); ur = ur > 1 ? 1 : ur; }
                kc = kc > 1 ? 1 : kc;
                if (kc > ur) ur = kc;
                if (!lampk && g_gt.hot[mn] > ur) ur = g_gt.hot[mn];
                if (v > ur) {
                    v *= smooth01(STRIP_SAT_LO, STRIP_SAT_HI, mx > 0 ? (float)(mx - mn) / mx : 0.0f);
                    if (v > ur) ur = v;
                }
                u = u + (ur - u) * sb;
            }
            if (u != 0) a *= 1.0f - u * u * (3 - 2 * u);
            if (a == 0) continue;
            {
                const float c = LERP4(c);
                tg = H->tint[0] + H->tint[1] * c;
                tb = H->tint[2] + H->tint[3] * c;
                if (tg < 0) tg = 0;
                if (tb < 0) tb = 0;
            }
            va = 1.0f - a;
            p0 = to8(255.0f - (255 - p0) * va);
            p1 = to8(255.0f - (255 - p1) * (1.0f - a * tg));
            p2 = to8(255.0f - (255 - p2) * (1.0f - a * tb));
            {
                const float L2 = g_gt.l0[p0] + g_gt.l1[p1] + g_gt.l2[p2], tl = 0.2126f + 0.7152f * tg + 0.0722f * tb;
                float f = a * HAL_COL * (1.0f - HAL_COLB * L2 / 255.0f), c;
                if (sfv > 0) { f += a * STRIP_PULL * sfv; if (f > 1) f = 1; }
                c = p0 + f * (L2 / tl - p0);           px[0] = c < 0 ? 0 : to8(c);
                c = p1 + f * (L2 * tg / tl - p1);      px[1] = c < 0 ? 0 : to8(c);
                c = p2 + f * (L2 * tb / tl - p2);      px[2] = c < 0 ? 0 : to8(c);
            }
        }
    }
}

static int g_halo_ref = 0;           /* test harness: 1 = halo_row's own loop */
void filmlut_set_halo_ref(int on) { g_halo_ref = on; }

/* Adds the glow to one output row y (of out_h rows): screen blend of a red-orange tint.
 * 0.56: the same arithmetic in the same order (byte-identical), less of it: column positions from halo_prepare(), rows
 * without glow or cores skipped, the glow colour worked out only where there is glow. About 65% less time. */
static void halo_row(const halo_t *H, unsigned char *px, unsigned int width, unsigned int out_h, unsigned int y)
{
    static const float tint[3] = { 1.0f, 0.28f, 0.03f };   /* 0.59: orange-red (0.58: 1, .22, .06) */
    float fy, wy, sx, ks;
    int y0, y1, tables;
    unsigned int x;
    const float *r0, *r1, *c0, *c1, *k0 = NULL, *k1 = NULL;
    if (!H || !H->g) return;
    fy = H->win ? (H->wy + ((float)y + 0.5f) / out_h * H->wh) * H->h - 0.5f : ((float)y + 0.5f) * H->h / out_h - 0.5f;
    if (fy < 0) fy = 0;
    if (fy > H->h - 1) fy = (float)(H->h - 1);
    y0 = (int)fy; y1 = y0 + 1 < H->h ? y0 + 1 : y0; wy = fy - y0;
    ks = H->s * 1.25f > 1 ? 1 : H->s * 1.25f;
    tables = H->cx && H->cw == width;
    if (tables) {
        /* No glow and no core anywhere near this row (with a margin for rounding in the interpolation). */
        float gm = H->gmax[y0] > H->gmax[y1] ? H->gmax[y0] : H->gmax[y1];
        float km = H->kmax[y0] > H->kmax[y1] ? H->kmax[y0] : H->kmax[y1];
        if (H->s * 0.9f * gm * 1.001f < 0.002f && km * ks * 1.001f <= 0.002f) return;
    }
    r0 = H->g + (size_t)y0 * H->w;
    r1 = H->g + (size_t)y1 * H->w;
    c0 = H->c ? H->c + (size_t)y0 * H->w : NULL;
    c1 = H->c ? H->c + (size_t)y1 * H->w : NULL;
    if (H->k) { k0 = H->k + (size_t)y0 * H->w; k1 = H->k + (size_t)y1 * H->w; }
    if (tables && H->cs && width && !g_halo_ref) {
        const size_t i0 = (size_t)y0 * H->w, i1 = (size_t)y1 * H->w;
        const int j0 = H->cx[0], j1 = H->cx[width - 1];
        if (H->bloom) { bloom_cells(H, px, j0, j1, i0, i1, wy); return; }
        if (H->k && H->c && H->kn && g_core_any && g_lamp_rim > 0 && g_lamp_near == 1.0f) { halo_cells(H, px, j0, j1, i0, i1, wy, ks); return; }
    }
    sx = (float)H->w / width;
    for (x = 0; x < width; x++, px += 3) {
        float wx, g, a, tg = tint[1], tb = tint[2], sfv;
        int x0, x1, k, lampk = 0;
        if (tables) { x0 = H->cx[x]; wx = H->cwx[x]; }
        else {
            float fx = H->win ? (H->wx + ((float)x + 0.5f) / width * H->ww) * H->w - 0.5f : ((float)x + 0.5f) * sx - 0.5f;
            if (fx < 0) fx = 0;
            if (fx > H->w - 1) fx = (float)(H->w - 1);
            x0 = (int)fx; wx = fx - x0;
        }
        x1 = x0 + 1 < H->w ? x0 + 1 : x0;
        if (k0) {
            /* Light-source cores back to neutral white (no tint: tinted cores went khaki). */
            float kc = (k0[x0] * (1 - wx) + k0[x1] * wx) * (1 - wy) + (k1[x0] * (1 - wx) + k1[x1] * wx) * wy;
            float lift = kc * ks;
            if (lift > 0.002f)
                for (k = 0; k < 3; k++) {
                    float v = 255.0f - (255.0f - px[k]) * (1.0f - lift);
                    px[k] = (unsigned char)(v > 255.0f ? 255 : (int)(v + 0.5f));
                }
        }
        g = (r0[x0] * (1 - wx) + r0[x1] * wx) * (1 - wy) + (r1[x0] * (1 - wx) + r1[x1] * wx) * wy;
        a = H->s * 0.9f * g;
        if (a < 0.002f) continue;
        if (H->bloom) { bloom_px(px, a, H->bloom == 2); continue; }   /* faded per area in its map: see bloom_map */
        sfv = 0.0f;
        if (H->sf) {
            /* 0.88: the strip band's share here (0 almost everywhere: skip the interpolation then) */
            const float *s0 = H->sf + (size_t)y0 * H->w, *s1 = H->sf + (size_t)y1 * H->w;
            if (s0[x0] > 0 || s0[x1] > 0 || s1[x0] > 0 || s1[x1] > 0)
                sfv = (s0[x0] * (1 - wx) + s0[x1] * wx) * (1 - wy) + (s1[x0] * (1 - wx) + s1[x1] * wx) * wy;
        }
        if (g_lamp_rim > 0) {
            float lr = g_lamp_rim;
            if (g_lamp_near > 0 && (H->kn || c0)) {
                const float *n0 = H->kn ? H->kn + (size_t)y0 * H->w : c0, *n1 = H->kn ? H->kn + (size_t)y1 * H->w : c1;
                /* nowhere near a core (most glow pixels): the map is exactly 0 there, nothing to work out */
                if (n0[x0] > 0 || n0[x1] > 0 || n1[x0] > 0 || n1[x1] > 0) {
                    float cc = (n0[x0] * (1 - wx) + n0[x1] * wx) * (1 - wy) + (n1[x0] * (1 - wx) + n1[x1] * wx) * wy;
                    cc = cc < 0 ? 0 : cc > 1 ? 1 : cc;
                    lr *= g_lamp_near == 1.0f ? cc : (float)pow(cc, g_lamp_near);
                } else lr = 0;
            }
            if (g_lamp_shi > 0 && lr > 0) {
                int mx = px[0] > px[1] ? px[0] : px[1], mn = px[0] < px[1] ? px[0] : px[1];
                mx = mx > px[2] ? mx : px[2]; mn = mn < px[2] ? mn : px[2];
                lr *= 1.0f - smooth01(g_lamp_slo, g_lamp_shi, mx > 0 ? (float)(mx - mn) / mx : 0.0f);
            }
            if (lr > sfv) { sfv = lr; lampk = g_lamp_konly; }
        }
        /* Glow colour: amber close to the light (where the soft source map c is high), shading to
         * red further out, like the warm roll-off around lamps on 800T. The source itself gets no
         * glow (the outward map is ~0 there), so lamp centres stay white-hot. (0.22 tried tinting
         * the cores directly: a clipped white core turned khaki.) */
        if (c0) {
            float c = (c0[x0] * (1 - wx) + c0[x1] * wx) * (1 - wy) + (c1[x0] * (1 - wx) + c1[x1] * wx) * wy;
            /* 0.59: warmer, towards orange rather than pinky-red: more green, much less blue. Over 800T's blue
             * night the old blue share (half the green) screened to pink. */
            tg = H->tint[0] + H->tint[1] * c;
            tb = H->tint[2] + H->tint[3] * c;
            if (tg < 0) tg = 0;
            if (tb < 0) tb = 0;
        }
        {
            /* 0.60: no glow inside blown areas: tubes and lamps stay white, only the halo round them is coloured.
             * (0.30-0.59 faded it on every pixel from 150 up: no red over a lamp's own bloom, a tube glowing on its
             * dark side only.) */
            float L = 0.2126f * px[0] + 0.7152f * px[1] + 0.0722f * px[2], u = (L - HAL_CORE_LO) / (HAL_CORE_HI - HAL_CORE_LO);
            u = u < 0 ? 0 : u > 1 ? 1 : u;
            if (g_core_any) {
                /* 0.82: coloured light sources too. A green or blue neon is bright in ONE channel: 800T maps a clipped
                 * green tube to ~50,214,213, luminance 179, under HAL_CORE_LO, so the full glow went on top and the sign
                 * turned cream (outside review: "green neon goes white-orange", web-006). Its brightest channel says
                 * it is a light. */
                int mx = px[0] > px[1] ? px[0] : px[1];
                float v;
                mx = mx > px[2] ? mx : px[2];
                v = (mx - g_core_any_lo) / (g_core_any_hi - g_core_any_lo);
                v = v < 0 ? 0 : v > 1 ? 1 : v;
                if (v > u) u = v;
            }
            if (sfv > 0) {
                /* 0.88: inside a strip's band the glow fades only on what is clipped or coloured (see STRIP_*): the
                 * near-white surround of a tube is where film draws the rim */
                float ur = lampk ? 0.0f : (L - STRIP_CORE_LO) / (STRIP_CORE_HI - STRIP_CORE_LO);
                ur = ur < 0 ? 0 : ur > 1 ? 1 : ur;
                if (k0) {
                    float kc = (k0[x0] * (1 - wx) + k0[x1] * wx) * (1 - wy) + (k1[x0] * (1 - wx) + k1[x1] * wx) * wy;
                    int mn = px[0] < px[1] ? px[0] : px[1];
                    float wv;
                    kc = kc > 1 ? 1 : kc;
                    if (kc > ur) ur = kc;
                    mn = mn < px[2] ? mn : px[2];
                    wv = smooth01(STRIP_WH_LO, STRIP_WH_HI, mn / 255.0f);   /* white-hot at full resolution (thin tubes) */
                    if (wv > ur && !lampk) ur = wv;
                }
                if (g_core_any) {
                    int mx = px[0] > px[1] ? px[0] : px[1], mn = px[0] < px[1] ? px[0] : px[1];
                    float v;
                    mx = mx > px[2] ? mx : px[2];
                    mn = mn < px[2] ? mn : px[2];
                    v = (mx - g_core_any_lo) / (g_core_any_hi - g_core_any_lo);
                    v = v < 0 ? 0 : v > 1 ? 1 : v;
                    v *= smooth01(STRIP_SAT_LO, STRIP_SAT_HI, mx > 0 ? (float)(mx - mn) / mx : 0.0f);
                    if (v > ur) ur = v;
                }
                float sb = sfv * STRIP_FADE > 1 ? 1 : sfv * STRIP_FADE;
                u = u + (ur - u) * sb;
            }
            a *= 1.0f - u * u * (3 - 2 * u);
        }
        for (k = 0; k < 3; k++) {
            float tk = k == 0 ? tint[0] : k == 1 ? tg : tb;
            float c = 255.0f - (255.0f - px[k]) * (1.0f - a * tk);
            px[k] = (unsigned char)(c > 255.0f ? 255 : (int)(c + 0.5f));
        }
        {
            /* 0.60: the glow also turns what it covers towards its own colour, at the same brightness (less where it
             * is already bright, so lit brick keeps its colour): over a floodlight's bright bloom a screen alone only
             * went pinkish-white. */
            float L = 0.2126f * px[0] + 0.7152f * px[1] + 0.0722f * px[2], tl = 0.2126f + 0.7152f * tg + 0.0722f * tb;
            float f = a * HAL_COL * (1.0f - HAL_COLB * L / 255.0f);
            if (sfv > 0) {
                /* 0.88: inside a strip's band, more: the rim turns red-orange, not salmon over a near-white surround */
                f += a * STRIP_PULL * sfv;
                if (f > 1) f = 1;
            }
            for (k = 0; k < 3; k++) {
                float tk = k == 0 ? tint[0] : k == 1 ? tg : tb, v = L * tk / tl, c = px[k] + f * (v - px[k]);
                px[k] = (unsigned char)(c < 0 ? 0 : c > 255.0f ? 255 : (int)(c + 0.5f));
            }
        }
    }
}

/* ---- libjpeg error handling ------------------------------------------ */

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf jump;
    char msg[JMSG_LENGTH_MAX];
} err_mgr;

static void on_error(j_common_ptr cinfo)
{
    err_mgr *e = (err_mgr *)cinfo->err;
    (*cinfo->err->format_message)(cinfo, e->msg);
    longjmp(e->jump, 1);
}

static void on_message(j_common_ptr cinfo) { (void)cinfo; }

static void err_init(err_mgr *e)
{
    jpeg_std_error(&e->pub);
    e->pub.error_exit = on_error;
    e->pub.output_message = on_message;
    e->msg[0] = 0;
}

/* ---- progress / cancel (one conversion at a time) --------------------- */

static volatile int g_progress = 0;   /* 0..1000 */
static volatile int g_cancel = 0;
static char g_stats[700] = "";
/* 0.90 test: what the library was compiled as, in LOG.TXT */
#if defined(__ARM_ARCH_7A__) && !defined(__SOFTFP__)
#define BUILD_TAG "v7-vfp"
#elif defined(__ARM_ARCH_7A__)
#define BUILD_TAG "v7-softfp"
#elif defined(__arm__)
#define BUILD_TAG "arm5-softfloat"
#else
#define BUILD_TAG "pc"
#endif
static double g_tglow;                       /* 0.90: time to build the glow map (LOG.TXT) */

int filmlut_progress(void) { return g_progress; }
void filmlut_cancel(void) { g_cancel = 1; }
const char *filmlut_stats(void) { return g_stats; }

static int g_dec_ifast = 0, g_dec_plain = 0;
void filmlut_set_decode_options(int ifast, int plain) { g_dec_ifast = ifast; g_dec_plain = plain; }

static int g_scale8 = 8;
void filmlut_set_scale(int eighths) { g_scale8 = eighths < 1 ? 1 : eighths > 8 ? 8 : eighths; }

static void dec_options(struct jpeg_decompress_struct *d)
{
    d->dct_method = g_dec_ifast ? JDCT_IFAST : JDCT_ISLOW;
    d->do_fancy_upsampling = g_dec_plain ? FALSE : TRUE;
    d->scale_num = (unsigned)g_scale8;
    d->scale_denom = 8;
}

static long online_cpus(void)
{
#if defined(_SC_NPROCESSORS_ONLN)
    return sysconf(_SC_NPROCESSORS_ONLN);
#else
    return -1;   /* PC test build (Windows) */
#endif
}

static double tnow(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

/* ---- pipeline --------------------------------------------------------- */

#define NSLOT 6
#define NWORKERS 2
enum { S_FREE, S_DECODED, S_MAPPING, S_MAPPED };

typedef struct {
    JSAMPARRAY rows;
    int nrows;
    int seq;
    int state;
} slot_t;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    slot_t slot[NSLOT];
    int rows_per_slot;
    JDIMENSION width, height;
    JDIMENSION xs, ow;                  /* 0.89: Format: columns to skip, width written (win_t) */
    int next_map;      /* next sequence number a LUT worker will take */
    int total;         /* number of strips, known once decoding finishes (-1 before) */
    int failed;
    char msg[256];
    const lut3d *lut;
    struct jpeg_compress_struct *c;
    err_mgr *cerr;
    /* timing (seconds), added under mu */
    double lut_busy, lut_wait, enc_busy, enc_wait;
    halo_t halo;
} pipe_t;

static void pipe_fail(pipe_t *p, const char *what, const char *detail)
{
    pthread_mutex_lock(&p->mu);
    if (!p->failed) {
        p->failed = 1;
        snprintf(p->msg, sizeof p->msg, "%s%s", what, detail ? detail : "");
    }
    pthread_cond_broadcast(&p->cv);
    pthread_mutex_unlock(&p->mu);
}

static void *lut_worker(void *arg)
{
    pipe_t *p = (pipe_t *)arg;
    for (;;) {
        slot_t *s;
        int seq, i;
        double t0 = tnow(), t1;
        pthread_mutex_lock(&p->mu);
        for (;;) {
            if (p->failed || (p->total >= 0 && p->next_map >= p->total)) {
                p->lut_wait += tnow() - t0;
                pthread_mutex_unlock(&p->mu);
                return NULL;
            }
            s = &p->slot[p->next_map % NSLOT];
            if (s->state == S_DECODED && s->seq == p->next_map) break;
            pthread_cond_wait(&p->cv, &p->mu);
        }
        seq = p->next_map++;
        s->state = S_MAPPING;
        pthread_mutex_unlock(&p->mu);
        (void)seq;
        t1 = tnow();

        for (i = 0; i < s->nrows; i++) {
            unsigned y = (unsigned)(s->seq * p->rows_per_slot + i);
            filmlut_lut_rgb(p->lut, s->rows[i], p->width);
            halo_row(&p->halo, s->rows[i], p->width, p->height, y);
            grain_row(p->lut, s->rows[i], p->width, p->height, y);
        }

        pthread_mutex_lock(&p->mu);
        p->lut_wait += t1 - t0;
        p->lut_busy += tnow() - t1;
        s->state = S_MAPPED;
        pthread_cond_broadcast(&p->cv);
        pthread_mutex_unlock(&p->mu);
    }
}

/* 0.89: a Format's exact width: the rows cut to [xs, xs + ow) in place, just before they are written. */
static void rows_cut(JSAMPARRAY rows, int n, JDIMENSION width, JDIMENSION xs, JDIMENSION ow)
{
    int i;
    if (!xs && ow >= width) return;
    for (i = 0; i < n; i++) memmove(rows[i], rows[i] + (size_t)xs * 3, (size_t)ow * 3);
}

static void *encoder(void *arg)
{
    pipe_t *p = (pipe_t *)arg;
    volatile int seq = 0;
    if (setjmp(p->cerr->jump)) { pipe_fail(p, "jpeg write: ", p->cerr->msg); return NULL; }
    for (;;) {
        slot_t *s;
        double t0 = tnow(), t1;
        pthread_mutex_lock(&p->mu);
        for (;;) {
            if (p->failed || (p->total >= 0 && seq >= p->total)) {
                p->enc_wait += tnow() - t0;
                pthread_mutex_unlock(&p->mu);
                return NULL;
            }
            s = &p->slot[seq % NSLOT];
            if (s->state == S_MAPPED && s->seq == seq) break;
            pthread_cond_wait(&p->cv, &p->mu);
        }
        pthread_mutex_unlock(&p->mu);
        t1 = tnow();

        rows_cut(s->rows, s->nrows, p->width, p->xs, p->ow);
        jpeg_write_scanlines(p->c, s->rows, s->nrows);
        g_progress = (int)((long long)p->c->next_scanline * 1000 / p->height);

        pthread_mutex_lock(&p->mu);
        p->enc_wait += t1 - t0;
        p->enc_busy += tnow() - t1;
        s->state = S_FREE;
        seq++;
        pthread_cond_broadcast(&p->cv);
        pthread_mutex_unlock(&p->mu);
    }
}

/* ---- public: full-size conversion ------------------------------------- */

/* ---- preview and thumbnail inside the output --------------------------- *
 * Like the camera's own JPEGs: a screen-size preview (MPF) after the end of the main picture, so viewing a
 * converted photo does not need a full decode, and an EXIF thumbnail in the look (the original's was kept
 * until 0.40). Both come from the camera's own embedded preview: LUT and halation, no grain. Optional
 * throughout: if anything fails, the photo is written as before. One conversion at a time. */
#define PREVIEW_W 808            /* half of the cameras' 1616: an exact, fast DCT reduction */
#define MPF_LEN 86               /* APP2 data: "MPF\0", TIFF header, 3 entries, 2 picture records */
static unsigned char *g_prev, *g_thumb;
static size_t g_prev_len, g_thumb_len;
static double g_prev_s;
static int g_no_extras;
/* 0.56: the preview is built on its own thread while the photo converts, so the header's placeholder is written when a
 * preview is being made, not when it is ready. If it then fails, the "FDP" placeholder stays: ignored by every reader. */
static int g_prev_planned;
void filmlut_no_extras(int on) { g_no_extras = on; }

static void extras_free(void)
{
    free(g_prev); free(g_thumb);
    g_prev = g_thumb = NULL;
    g_prev_len = g_thumb_len = 0;
}

/* 0.75: the crop window of a conversion (g_crop), on the decoder: after jpeg_start_decompress, the centre of the frame,
 * left edge on an iMCU boundary (libjpeg-turbo widens it to one); rows above it skipped. Read rows y0 .. y0 + h. */
typedef struct { int on; JDIMENSION y0, h; float fx, fy, fw, fh; JDIMENSION xs, ow; float efx, efw; } win_t;
/* 0.89: xs, ow: a Format's exact cut inside the decoded (iMCU-widened) rows: skip xs columns, keep ow. efx, efw: the
 * same as fractions of the frame (the preview's cut). Without a Format: 0, the decoded width (as 0.75-0.88). */

static void crop_start(j_decompress_ptr d, win_t *w)
{
    JDIMENSION W = d->output_width, Hh = d->output_height, cw, ch, xo, yo;
    memset(w, 0, sizeof *w);
    w->h = Hh; w->ow = W; w->efw = 1.0f;
    g_fscale = 1.0f;
    if (g_crop <= 100 && !g_format) return;
    cw = (JDIMENSION)((unsigned long)W * 100 / g_crop);
    ch = (JDIMENSION)((unsigned long)Hh * 100 / g_crop) & ~7u;
    if (g_format) {
        /* 0.89: the format's shape, centred, long side along the frame's long side (a photo stored on its side is
         * turned by its EXIF orientation as the camera's own are) */
        JDIMENSION c0 = (JDIMENSION)((unsigned long)W * 100 / g_crop), h0 = (JDIMENSION)((unsigned long)Hh * 100 / g_crop);
        float a = FORMATS[g_format].ratio, long0 = (float)(c0 > h0 ? c0 : h0);
        cw = c0; ch = h0;
        if (c0 >= h0) { if (c0 > h0 * a) cw = (JDIMENSION)(h0 * a + 0.5f); else ch = (JDIMENSION)(c0 / a + 0.5f); }
        else          { if (h0 > c0 * a) ch = (JDIMENSION)(c0 * a + 0.5f); else cw = (JDIMENSION)(h0 / a + 0.5f); }
        ch &= ~7u;
        g_fscale = (float)(cw > ch ? cw : ch) / long0 * FORMATS[g_format].neg;
    }
    if (cw < 64 || ch < 64) return;
    xo = (W - cw) / 2;
    yo = (Hh - ch) / 2;
    {
        JDIMENSION xr = xo, cr = cw;
        jpeg_crop_scanline(d, &xo, &cw);              /* xo down to an iMCU edge, cw = d->output_width now */
        if (g_format) { w->xs = xr - xo; w->ow = cr; w->efx = (float)xr / W; w->efw = (float)cr / W; }
        else { w->xs = 0; w->ow = d->output_width; w->efx = (float)xo / W; w->efw = (float)d->output_width / W; }
    }
    if (yo) jpeg_skip_scanlines(d, yo);
    w->on = 1; w->y0 = yo; w->h = ch;
    w->fx = (float)xo / W; w->fw = (float)d->output_width / W;
    w->fy = (float)yo / Hh; w->fh = (float)ch / Hh;
}

static void halo_window(halo_t *H, const win_t *w)
{
    if (!w->on) return;
    H->win = 1; H->wx = w->fx; H->wy = w->fy; H->ww = w->fw; H->wh = w->fh;
}

static win_t g_xwin;               /* the window the preview and thumbnail are cut to (extras_build) */

/* The window crop_start() will pick for this file (header only; the same arithmetic, incl. the iMCU widening). */
static void crop_probe(const char *path, win_t *w)
{
    struct jpeg_decompress_struct d;
    err_mgr e;
    FILE *f;
    memset(w, 0, sizeof *w);
    if ((g_crop <= 100 && !g_format) || !(f = fopen(path, "rb"))) return;
    err_init(&e);
    d.err = &e.pub;
    if (setjmp(e.jump)) { jpeg_destroy_decompress(&d); fclose(f); memset(w, 0, sizeof *w); return; }
    jpeg_create_decompress(&d);
    jpeg_stdio_src(&d, f);
    jpeg_read_header(&d, TRUE);
    d.out_color_space = JCS_RGB;
    dec_options(&d);
    jpeg_start_decompress(&d);
    crop_start(&d, w);
    jpeg_abort_decompress(&d);
    jpeg_destroy_decompress(&d);
    fclose(f);
}

/* 1.05: the part of the photo the next conversion keeps (the format and Frame lines set now), as fractions of the
 * stored image: crop_probe's window, so a preview can show exactly what will be cut. 0 = all of it. */
int filmlut_crop_window(const char *path, float *x, float *y, float *w, float *h)
{
    win_t wn;
    crop_probe(path, &wn);
    if (!wn.on) { *x = 0; *y = 0; *w = 1; *h = 1; return 0; }
    *x = wn.efx; *w = wn.efw; *y = wn.fy; *h = wn.fh;
    return 1;
}

/* RGB -> JPEG in memory (malloc'd), or NULL. */
static unsigned char *encode_mem(const unsigned char *rgb, int w, int h, int quality, int h_samp, int v_samp, size_t *len)
{
    struct jpeg_compress_struct c;
    err_mgr e;
    unsigned char *volatile buf = NULL;
    unsigned char *b = NULL;
    unsigned long n = 0;
    err_init(&e);
    c.err = &e.pub;
    if (setjmp(e.jump)) { jpeg_destroy_compress(&c); free(b); return NULL; }
    jpeg_create_compress(&c);
    jpeg_mem_dest(&c, &b, &n);
    c.image_width = (JDIMENSION)w; c.image_height = (JDIMENSION)h;
    c.input_components = 3; c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, quality, TRUE);
    c.dct_method = JDCT_IFAST;
    c.comp_info[0].h_samp_factor = h_samp; c.comp_info[0].v_samp_factor = v_samp;
    c.write_JFIF_header = FALSE;
    jpeg_start_compress(&c, TRUE);
    while (c.next_scanline < c.image_height) {
        JSAMPROW r = (JSAMPROW)(rgb + (size_t)c.next_scanline * w * 3);
        jpeg_write_scanlines(&c, &r, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    buf = b;
    *len = (size_t)n;
    return buf;
}

static void extras_build(const char *in_path, const lut3d *lut)
{
    char msg[200];
    int w = 0, h = 0, x, y, *px;
    unsigned char *rgb;
    halo_t H;
    double t0 = tnow();
    extras_free();
    g_prev_s = 0;
    {   /* 0.75: a crop is cut from a larger decode, so the preview keeps its usual size */
        int pw = g_xwin.on ? PREVIEW_W * g_crop / 100 : PREVIEW_W;
        if (g_no_extras || !(px = filmlut_preview(in_path, pw, pw, &w, &h, msg, sizeof msg))) return;
    }
    rgb = (unsigned char *)malloc((size_t)w * h * 3);
    if (!rgb) { free(px); return; }
    for (y = 0; y < w * h; y++) {
        rgb[y * 3] = (unsigned char)(px[y] >> 16); rgb[y * 3 + 1] = (unsigned char)(px[y] >> 8); rgb[y * 3 + 2] = (unsigned char)px[y];
    }
    free(px);
    if (g_xwin.on) {                                  /* 0.75: cut to the conversion's crop */
        int cx0 = (int)(g_xwin.efx * w + 0.5f), cy0 = (int)(g_xwin.fy * h + 0.5f);
        int cw2 = (int)(g_xwin.efw * w + 0.5f), ch2 = (int)(g_xwin.fh * h + 0.5f);
        if (cx0 + cw2 > w) cw2 = w - cx0;
        if (cy0 + ch2 > h) ch2 = h - cy0;
        if (cw2 > 8 && ch2 > 8) {
            for (y = 0; y < ch2; y++) memmove(rgb + (size_t)y * cw2 * 3, rgb + ((size_t)(y + cy0) * w + cx0) * 3, (size_t)cw2 * 3);
            w = cw2; h = ch2;
        }
    }
    filmlut_lut_rgb(lut, rgb, (unsigned)(w * h));
    memset(&H, 0, sizeof H);
    if (g_halation && glow_build(in_path, &H, g_halation, 1, lut)) {
        halo_window(&H, &g_xwin);
        halo_prepare(&H, (unsigned)w);
        for (y = 0; y < h; y++) halo_row(&H, rgb + (size_t)y * w * 3, (unsigned)w, (unsigned)h, (unsigned)y);
        halo_free(&H);
    }
    g_prev = encode_mem(rgb, w, h, 88, 2, 1, &g_prev_len);
    {
        /* 160x120 thumbnail, letterboxed as the camera's. */
        static const int TW = 160, TH = 120;
        unsigned char *t = (unsigned char *)calloc((size_t)TW * TH, 3);
        int tw = TW, th = h * TW / w, oy;
        if (th > TH) { th = TH; tw = w * TH / h; }
        if (t && tw > 0 && th > 0) {
            int ox = (TW - tw) / 2;
            oy = (TH - th) / 2;
            for (y = 0; y < th; y++)
                for (x = 0; x < tw; x++) {
                    int x0 = x * w / tw, x1 = (x + 1) * w / tw, y0 = y * h / th, y1 = (y + 1) * h / th, sx, sy, k, s[3] = { 0, 0, 0 }, n = 0;
                    if (x1 <= x0) x1 = x0 + 1;
                    if (y1 <= y0) y1 = y0 + 1;
                    for (sy = y0; sy < y1; sy++)
                        for (sx = x0; sx < x1; sx++, n++)
                            for (k = 0; k < 3; k++) s[k] += rgb[((size_t)sy * w + sx) * 3 + k];
                    for (k = 0; k < 3; k++) t[((size_t)(y + oy) * TW + x + ox) * 3 + k] = (unsigned char)(s[k] / n);
                }
            g_thumb = encode_mem(t, TW, TH, 80, 2, 1, &g_thumb_len);
        }
        free(t);
    }
    free(rgb);
    g_prev_s = tnow() - t0;
}

/* The preview's own thread. extras_wait() before anything reads g_prev / g_thumb. */
static const char *g_xt_path;
static const lut3d *g_xt_lut;
static pthread_t g_xt;
static int g_xt_running;
static void *extras_thread(void *arg) { (void)arg; extras_build(g_xt_path, g_xt_lut); return NULL; }
static void extras_start(const char *in_path, const lut3d *lut)
{
    g_xt_path = in_path;
    g_xt_lut = lut;
    g_xt_running = pthread_create(&g_xt, NULL, extras_thread, NULL) == 0;
    if (!g_xt_running) extras_build(in_path, lut);
}
static void extras_wait(void)
{
    if (g_xt_running) pthread_join(g_xt, NULL);
    g_xt_running = 0;
}

/* Replaces the EXIF thumbnail in place, if the new one fits where the old one was. */
static void exif_set_thumb(unsigned char *a, size_t n)
{
    unsigned char *t, *off, *len;
    unsigned long ifd0, ifd1, o, l;
    int le;
    if (!g_thumb || n < 14 || memcmp(a, "Exif\0\0", 6)) return;
    t = a + 6; n -= 6;
    if (!((t[0] == 'I' && t[1] == 'I') || (t[0] == 'M' && t[1] == 'M'))) return;
    le = t[0] == 'I';
    ifd0 = ex32(t + 4, le);
    if (n < 6 || ifd0 > n - 6) return;
    o = ifd0 + 2 + 12ul * ex16(t + ifd0, le);
    if (o + 4 > n) return;
    ifd1 = ex32(t + o, le);
    if (!ifd1) return;
    off = exif_entry(t, n, ifd1, 0x0201, le);
    len = exif_entry(t, n, ifd1, 0x0202, le);
    if (!off || !len) return;
    o = ex32(off + 8, le); l = ex32(len + 8, le);
    if (o > n || l > n - o || g_thumb_len > l) return;
    memcpy(t + o, g_thumb, g_thumb_len);
    memset(t + o + g_thumb_len, 0, l - g_thumb_len);
    for (l = 0; l < 4; l++) len[8 + l] = (unsigned char)(g_thumb_len >> (le ? 8 * l : 24 - 8 * l));
}

/* 0.89: the look's name into IFD0's ImageDescription, in place (only if the camera left room for it there). */
static void exif_set_desc(unsigned char *a, size_t n)
{
    unsigned char *t, *e, *dst;
    unsigned long cnt, o;
    size_t k, len = strlen(g_desc);
    int le;
    if (!len || n < 14 || memcmp(a, "Exif\0\0", 6)) return;
    t = a + 6; n -= 6;
    if (!((t[0] == 'I' && t[1] == 'I') || (t[0] == 'M' && t[1] == 'M'))) return;
    le = t[0] == 'I';
    if (!(e = exif_entry(t, n, ex32(t + 4, le), 0x010E, le)) || ex16(e + 2, le) != 2) return;   /* ASCII */
    cnt = ex32(e + 4, le);
    if (cnt < 2) return;
    if (cnt <= 4) dst = e + 8;
    else { o = ex32(e + 8, le); if (o > n || cnt > n - o) return; dst = t + o; }
    if (len > cnt - 1) len = cnt - 1;
    for (k = 0; k < cnt; k++) dst[k] = k < len ? (unsigned char)g_desc[k] : 0;
}

static void put32(unsigned char *p, unsigned long v) { int i; for (i = 0; i < 4; i++) p[i] = (unsigned char)(v >> (8 * i)); }

/* The APP2 segment, written with the header. Until extras_append() succeeds it is named "FDP\0", which nothing
 * reads, so a failure in between leaves an ordinary JPEG. */
static void mpf_marker(struct jpeg_compress_struct *c)
{
    static const unsigned char tiff[] = {
        'F','D','P',0, 'I','I',42,0, 8,0,0,0, 3,0,
        0x00,0xB0, 7,0, 4,0,0,0, '0','1','0','0',
        0x01,0xB0, 4,0, 1,0,0,0, 2,0,0,0,
        0x02,0xB0, 7,0, 32,0,0,0, 50,0,0,0,
        0,0,0,0 };
    unsigned char m[MPF_LEN];
    if (!g_prev_planned) return;
    memset(m, 0, sizeof m);
    memcpy(m, tiff, sizeof tiff);
    put32(m + 54, 0xA0030000ul);
    put32(m + 70, 0x40010002ul);
    jpeg_write_marker(c, JPEG_APP0 + 2, m, MPF_LEN);
}

/* 0.80: the bytes the writer put in the file (ftell before fclose), and a note for the stats. The empty conversions
 * (27 Nov - 1 Dec, always in a new day folder on the camera's exFAT card) were made HERE: reopened straight after it was
 * written, the file could read as 0 bytes, no segment was found, and "cut back" truncated it to that 0. Now the file is
 * left alone unless it reads as exactly what was written, and it is never cut below that. */
static long g_written = -1;
static char g_xnote[96] = "";

/* Appends the preview to the finished file and fills in the segment. On failure the file is cut back. */
static void extras_append(const char *path)
{
    unsigned char h[4], m[MPF_LEN];
    long end, pos = 2, seg = 0;
    FILE *f;
    int ok = 0;
    if (!g_prev || !(f = fopen(path, "r+b"))) return;
    fseek(f, 0, SEEK_END);
    end = ftell(f);
    if (g_written > 0 && end != g_written) {          /* 0.80: a stale size: never touch the photo */
        snprintf(g_xnote, sizeof g_xnote, " preview skipped (file read as %ld of %ld bytes)", end, g_written);
        fclose(f);
        return;
    }
    while (pos + 4 < end && pos < 300000) {
        unsigned int len;
        if (fseek(f, pos, SEEK_SET) || fread(h, 1, 4, f) != 4 || h[0] != 0xFF || h[1] == 0xDA) break;
        len = h[2] << 8 | h[3];
        if (h[1] == 0xE2 && len == MPF_LEN + 2) {
            if (fread(m, 1, MPF_LEN, f) == MPF_LEN && !memcmp(m, "FDP", 4)) seg = pos + 4;
            break;
        }
        pos += 2 + (long)len;
    }
    if (seg && !fseek(f, end, SEEK_SET) && fwrite(g_prev, 1, g_prev_len, f) == g_prev_len && fflush(f) == 0) {
        memcpy(m, "MPF", 4);
        put32(m + 58, (unsigned long)end);                     /* main picture: size, offset 0 */
        put32(m + 74, (unsigned long)g_prev_len);
        put32(m + 78, (unsigned long)(end - (seg + 4)));       /* from the TIFF header */
        ok = !fseek(f, seg, SEEK_SET) && fwrite(m, 1, MPF_LEN, f) == MPF_LEN;
    }
    sync_file(f);                                      /* 0.77 */
    if (fclose(f)) ok = 0;
    if (!ok && end > 0 && truncate(path, end)) { /* the main picture is complete either way */ }
}

static void prepare_markers(jpeg_saved_marker_ptr m)
{
    markers_to_srgb(m);
    for (; m; m = m->next)
        if (m->marker == JPEG_APP0 + 1) exif_set_thumb(m->data, m->data_length);
}

/* Original pipeline: one encoder thread. Kept as the fallback for apply_parallel(). */
static int apply_serial(const char *in_path, const char *out_path,
                        const unsigned char *lut_file, size_t lut_len,
                        int quality, char *msg, size_t msglen)
{
    struct jpeg_decompress_struct d;
    struct jpeg_compress_struct c;
    err_mgr derr, cerr;
    lut3d lut;
    pipe_t p;
    pthread_t th_enc, th_lut[NWORKERS];
    volatile int d_ok = 0, c_ok = 0, threads = 0, seq = 0;
    volatile double t_start = tnow(), dec_busy = 0, dec_wait = 0;
    FILE *fin = NULL, *fout = NULL;
    char tmp_path[1024];
    jpeg_saved_marker_ptr m;
    int i, rc = 0;
    win_t win;

    msg[0] = 0;
    memset(&win, 0, sizeof win);
    g_progress = 0;
    g_cancel = 0;
    if (!filmlut_lut_init(&lut, lut_file, lut_len)) { snprintf(msg, msglen, "bad LUT file"); return 1; }
    grain_tables(&lut);

    /* Temp file = out_path with its extension replaced by .TMP (the card only takes 8.3 names). */
    {
        const char *slash = strrchr(out_path, '/');
        const char *dot = strrchr(out_path, '.');
        size_t stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - out_path) : strlen(out_path);
        if (stem + 5 >= sizeof tmp_path) { snprintf(msg, msglen, "path too long"); return 1; }
        memcpy(tmp_path, out_path, stem);
        memcpy(tmp_path + stem, ".TMP", 5);
        if (strcmp(tmp_path, out_path) == 0) { snprintf(msg, msglen, "output must not end in .TMP"); return 1; }
    }
    if (!(fin = fopen(in_path, "rb"))) { snprintf(msg, msglen, "cannot open %s", in_path); return 1; }
    if (!(fout = fopen(tmp_path, "wb"))) { fclose(fin); snprintf(msg, msglen, "cannot create %s", tmp_path); return 1; }
    setvbuf(fout, NULL, _IOFBF, 1 << 20);   /* Android 2.3 stdio defaults to a 1 KB buffer */

    memset(&p, 0, sizeof p);
    pthread_mutex_init(&p.mu, NULL);
    pthread_cond_init(&p.cv, NULL);
    p.total = -1;
    p.lut = &lut;
    p.c = &c;
    p.cerr = &cerr;

    err_init(&derr);
    err_init(&cerr);
    d.err = &derr.pub;
    c.err = &cerr.pub;

    /* Errors during setup (both objects, this thread) and during decoding land here. */
    if (setjmp(derr.jump)) {
        pipe_fail(&p, "jpeg read: ", derr.msg);
        goto finish;
    }
    if (setjmp(cerr.jump)) {   /* compressor errors before the encoder thread takes over */
        pipe_fail(&p, "jpeg write: ", cerr.msg);
        goto finish;
    }

    jpeg_create_decompress(&d); d_ok = 1;
    jpeg_stdio_src(&d, fin);
    jpeg_save_markers(&d, JPEG_APP0 + 1, 0xFFFF);      /* EXIF (date, settings, orientation) */
    jpeg_read_header(&d, TRUE);
    d.out_color_space = JCS_RGB;
    dec_options(&d);
    jpeg_start_decompress(&d);                          /* also initialises SIMD detection on this thread */
    crop_start(&d, &win);                              /* 0.75: Frame lines */

    jpeg_create_compress(&c); c_ok = 1;
    jpeg_stdio_dest(&c, fout);
    c.image_width = win.ow;
    c.image_height = win.h;
    c.input_components = 3;
    c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, quality, TRUE);
    c.dct_method = JDCT_ISLOW;
    c.comp_info[0].h_samp_factor = 2; c.comp_info[0].v_samp_factor = 1;   /* 4:2:2, like the camera */
    c.comp_info[1].h_samp_factor = 1; c.comp_info[1].v_samp_factor = 1;
    c.comp_info[2].h_samp_factor = 1; c.comp_info[2].v_samp_factor = 1;
    c.write_JFIF_header = FALSE;                                          /* EXIF instead, as the camera does */
    jpeg_start_compress(&c, TRUE);
    prepare_markers(d.marker_list);
    for (m = d.marker_list; m; m = m->next) {
        if (m->marker == JPEG_APP0 + 1) exif_set_desc(m->data, m->data_length);   /* 0.89 */
        jpeg_write_marker(&c, m->marker, m->data, m->data_length);
    }
    mpf_marker(&c);

    p.width = d.output_width;
    p.height = win.h;
    p.xs = win.xs; p.ow = win.ow;
    glow_take(in_path, &p.halo, g_halation, &lut);
    halo_window(&p.halo, &win);
    halo_prepare(&p.halo, d.output_width);
    p.rows_per_slot = d.rec_outbuf_height < 16 ? 16 : d.rec_outbuf_height;
    for (i = 0; i < NSLOT; i++) {
        p.slot[i].rows = (*d.mem->alloc_sarray)((j_common_ptr)&d, JPOOL_IMAGE, d.output_width * 3, p.rows_per_slot);
        p.slot[i].state = S_FREE;
        p.slot[i].seq = -1;
    }

    /* From here the encoder thread owns `c` (and its own setjmp). */
    if (pthread_create(&th_enc, NULL, encoder, &p) != 0) { pipe_fail(&p, "cannot start encoder thread", NULL); goto finish; }
    threads = 1;
    for (i = 0; i < NWORKERS; i++) {
        if (pthread_create(&th_lut[i], NULL, lut_worker, &p) != 0) { pipe_fail(&p, "cannot start LUT thread", NULL); break; }
        threads = 2 + i;
    }

    /* Decoder loop (this thread). */
    while (!p.failed && d.output_scanline < win.y0 + win.h) {
        slot_t *s = &p.slot[seq % NSLOT];
        int got;
        double t0, t1;
        if (g_cancel) { pipe_fail(&p, "cancelled", NULL); break; }
        t0 = tnow();
        pthread_mutex_lock(&p.mu);
        while (!p.failed && s->state != S_FREE) pthread_cond_wait(&p.cv, &p.mu);
        pthread_mutex_unlock(&p.mu);
        if (p.failed) break;
        t1 = tnow();
        dec_wait += t1 - t0;

        got = 0;
        while (got < p.rows_per_slot && d.output_scanline < win.y0 + win.h)
            got += jpeg_read_scanlines(&d, s->rows + got, p.rows_per_slot - got);
        dec_busy += tnow() - t1;
        /* libjpeg reports truncated/corrupt data as warnings and pads with grey: refuse instead,
         * e.g. if a file is picked up before the camera has finished writing it. */
        if (derr.pub.num_warnings > 0) { pipe_fail(&p, "damaged or incomplete JPEG", NULL); break; }

        pthread_mutex_lock(&p.mu);
        s->nrows = got;
        s->seq = seq;
        s->state = S_DECODED;
        seq++;
        pthread_cond_broadcast(&p.cv);
        pthread_mutex_unlock(&p.mu);
    }

finish:
    pthread_mutex_lock(&p.mu);
    if (p.total < 0) p.total = seq;   /* lets workers/encoder drain and exit */
    pthread_cond_broadcast(&p.cv);
    pthread_mutex_unlock(&p.mu);
    if (threads >= 1) pthread_join(th_enc, NULL);
    for (i = 0; i < threads - 1; i++) pthread_join(th_lut[i], NULL);

    if (!p.failed) {
        /* All strips written: finish both streams. Errors here are still caught. */
        if (setjmp(cerr.jump)) { pipe_fail(&p, "jpeg write: ", cerr.msg); }
        else if (setjmp(derr.jump)) { pipe_fail(&p, "jpeg read: ", derr.msg); }
        else {
            jpeg_finish_compress(&c);
            if (win.on) jpeg_abort_decompress(&d);       /* a crop leaves rows below it unread */
            else jpeg_finish_decompress(&d);
        }
    }
    if (c_ok) jpeg_destroy_compress(&c);
    if (d_ok) jpeg_destroy_decompress(&d);
    fclose(fin);
    g_written = ftell(fout);                           /* 0.80 */
    sync_file(fout);                                   /* 0.77 */
    if (fclose(fout) != 0 && !p.failed) pipe_fail(&p, "write failed (card full?)", NULL);

    snprintf(g_stats, sizeof g_stats,
             "cpus=%ld total=%.1fs | decode busy %.1f wait %.1f | lut(x%d) busy %.1f wait %.1f | encode busy %.1f wait %.1f",
             online_cpus(), tnow() - t_start, dec_busy, dec_wait, NWORKERS,
             p.lut_busy, p.lut_wait, p.enc_busy, p.enc_wait);
    if (p.failed) {
        unlink(tmp_path);
        snprintf(msg, msglen, "%s", p.msg);
        rc = 2;
    } else {
        extras_append(tmp_path);
        unlink(out_path);
        if (rename(tmp_path, out_path) != 0) { unlink(tmp_path); snprintf(msg, msglen, "rename failed"); rc = 3; }
        else { sync_dir_of(out_path, 0); g_progress = 1000; }   /* 0.77: the folder entry on the card */
    }
    halo_free(&p.halo);
    pthread_cond_destroy(&p.cv);
    pthread_mutex_destroy(&p.mu);
    return rc;
}

/* ---- parallel encoding (restart markers, rows dealt round-robin) ------- *
 *
 * The output image is cut into MCU rows (8 pixel rows: 4:2:2 has v_samp 1). Row u goes to
 * encoder u % NENC, each of which also applies the LUT to its rows. Every encoder uses
 * restart_in_rows = 1, so each MCU row is an independent restart interval (DC prediction
 * resets; 4:2:2 downsampling is horizontal only), i.e. its entropy-coded bytes do not depend
 * on the rows around it. The encoders write to memory; afterwards the rows are stitched back
 * in order behind encoder 0's header (SOF height patched), with RST markers renumbered.
 * The decoded result is pixel-identical to the serial encoder's output.
 */
#define NENC 3
#define PSLOTS (NENC * 4)
#define PSLOTS_RAW (PSLOTS - NENC - 1)  /* 1.07: with the spare rows of the 4 threads: the same memory */
#define CHUNK (256 * 1024)

typedef struct {
    struct jpeg_destination_mgr pub;
    unsigned char **chunks;
    size_t nchunks, cap;
} memdest;

static boolean md_empty(j_compress_ptr c);

/* libjpeg stores a byte before checking free space, so a buffer must exist from the start. */
static void md_init(j_compress_ptr c) { md_empty(c); }

static boolean md_empty(j_compress_ptr c)
{
    memdest *m = (memdest *)c->dest;
    unsigned char *b;
    if (m->nchunks == m->cap) {
        size_t ncap = m->cap ? m->cap * 2 : 64;
        unsigned char **nc = (unsigned char **)realloc(m->chunks, ncap * sizeof *nc);
        if (!nc) ERREXIT(c, JERR_OUT_OF_MEMORY);
        m->chunks = nc;
        m->cap = ncap;
    }
    b = (unsigned char *)malloc(CHUNK);
    if (!b) ERREXIT(c, JERR_OUT_OF_MEMORY);
    m->chunks[m->nchunks++] = b;
    m->pub.next_output_byte = b;
    m->pub.free_in_buffer = CHUNK;
    return TRUE;
}

static void md_term(j_compress_ptr c) { (void)c; }

static size_t md_size(const memdest *m)
{
    return m->nchunks ? (m->nchunks - 1) * (size_t)CHUNK + (CHUNK - m->pub.free_in_buffer) : 0;
}

static unsigned char md_byte(const memdest *m, size_t o) { return m->chunks[o / CHUNK][o % CHUNK]; }

static int md_write(const memdest *m, size_t a, size_t b, FILE *f)
{
    while (a < b) {
        size_t ci = a / CHUNK, off = a % CHUNK, n = CHUNK - off;
        if (n > b - a) n = b - a;
        if (fwrite(m->chunks[ci] + off, 1, n, f) != n) return 0;
        a += n;
    }
    return 1;
}

static void md_free(memdest *m)
{
    size_t i;
    for (i = 0; i < m->nchunks; i++) free(m->chunks[i]);
    free(m->chunks);
    m->chunks = NULL;
    m->nchunks = m->cap = 0;
}

/* 1.07: the encoder's own steps, with the same results as libjpeg's C code, put in place of them after
 * jpeg_start_compress (not where libjpeg has NEON versions):
 * - RGB to YCbCr by multiplying instead of adding up eight table entries per pixel (jccolor.c's integers);
 * - the quantiser first asks whether a coefficient rounds to 0, as most do (jcdctmgr.c divides every one). lim is the
 *   smallest size that does not, found with its own formula (enc_fast);
 * - black and white looks: R = G = B, so Y is that value and Cb and Cr are 128 everywhere, all of whose coefficients are
 *   0. Only Y is worked out. */
typedef struct { unsigned short lim, recip, corr, shift; } qcoef;
typedef struct { qcoef q[2][DCTSIZE2]; int mono; } enc_steps;

extern int jsimd_can_fdct_islow(void);
extern int jsimd_can_ycc_rgb(void);

/* One pass of jpeg_fdct_islow (jfdctint.c, the same integers) over a0..a7, results to o[0], o[st] .. o[st * 7]. Its own
 * copy because the library's works on int or short depending on how it was built; and it reads the samples directly. */
#define FDCT_PASS(a0, a1, a2, a3, a4, a5, a6, a7, o, st, DC, sh) do { \
        const int s0 = (a0) + (a7), s1 = (a1) + (a6), s2 = (a2) + (a5), s3 = (a3) + (a4); \
        int d7 = (a0) - (a7), d6 = (a1) - (a6), d5 = (a2) - (a5), d4 = (a3) - (a4); \
        const int e0 = s0 + s3, e3 = s0 - s3, e1 = s1 + s2, e2 = s1 - s2, rd = 1 << ((sh) - 1); \
        int z1 = (e2 + e3) * 4433 + rd, z2, z3, z4, z5; \
        (o)[0] = DC(e0 + e1, 1); (o)[(st) * 4] = DC(e0 - e1, 0); \
        (o)[(st) * 2] = (z1 + e3 * 6270) >> (sh); (o)[(st) * 6] = (z1 - e2 * 15137) >> (sh); \
        z1 = d4 + d7; z2 = d5 + d6; z3 = d4 + d6; z4 = d5 + d7; z5 = (z3 + z4) * 9633 + rd; \
        z1 = z1 * -7373; z2 = z2 * -20995; z3 = z3 * -16069 + z5; z4 = z4 * -3196 + z5; \
        (o)[(st) * 7] = (d4 * 2446 + z1 + z3) >> (sh); (o)[(st) * 5] = (d5 * 16819 + z2 + z4) >> (sh); \
        (o)[(st) * 3] = (d6 * 25172 + z2 + z3) >> (sh); (o)[st] = (d7 * 12299 + z1 + z4) >> (sh); \
    } while (0)
#define FDCT_DC1(v, first) (((v) - ((first) ? 8 * 128 : 0)) * 4)      /* samples are 0..255 here, -128..127 there */
#define FDCT_DC2(v, first) (((v) + 2) >> 2)

static void enc_colour(j_compress_ptr c, JSAMPARRAY in, JSAMPIMAGE out, JDIMENSION row, int nrows)
{
    for (; nrows > 0; nrows--, row++) {
        const unsigned char *p = *in++, *e = p + (size_t)c->image_width * 3;
        unsigned char *y = out[0][row], *cb = out[1][row], *cr = out[2][row];
        for (; p < e; p += 3) {
            const int r = p[0], g = p[1], b = p[2];
            *y++ = (unsigned char)((19595 * r + 38470 * g + 7471 * b + 32768) >> 16);
            *cb++ = (unsigned char)((32768 * b - 11059 * r - 21709 * g + (128 << 16) + 32767) >> 16);
            *cr++ = (unsigned char)((32768 * r - 27439 * g - 5329 * b + (128 << 16) + 32767) >> 16);
        }
    }
}

static void enc_grey(j_compress_ptr c, JSAMPARRAY in, JSAMPIMAGE out, JDIMENSION row, int nrows)
{
    for (; nrows > 0; nrows--, row++) {
        const unsigned char *p = *in++;
        unsigned char *y = out[0][row], *e = y + c->image_width;
        for (; y < e; p += 3) *y++ = *p;
    }
}

/* Y only, padded to whole blocks as jcsample.c does (4:2:2: one row at a time, Y at full size) */
static void enc_grey_down(j_compress_ptr c, JSAMPIMAGE in, JDIMENSION in_row, JSAMPIMAGE out, JDIMENSION out_row)
{
    const JDIMENSION w = c->image_width, full = c->comp_info[0].width_in_blocks * DCTSIZE;
    unsigned char *o = out[0][out_row];
    memcpy(o, in[0][in_row], w);
    if (full > w) memset(o + w, o[w - 1], full - w);
}

static void enc_dct(j_compress_ptr c, jpeg_component_info *ci, JSAMPARRAY rows, JBLOCKROW out,
                    JDIMENSION row, JDIMENSION col, JDIMENSION blocks)
{
    const enc_steps *s = (const enc_steps *)c->client_data;
    const qcoef *qt = s->q[ci->quant_tbl_no];
    memset(out, 0, blocks * sizeof(JBLOCK));
    if (s->mono && ci->component_index) return;
    for (rows += row; blocks > 0; blocks--, col += DCTSIZE, out++) {
        int ws[DCTSIZE2], *w = ws;
        const qcoef *q = qt;
        JCOEF *o = out[0];
        int i;
        for (i = 0; i < DCTSIZE; i++, w += DCTSIZE) {
            const unsigned char *p = rows[i] + col;
            FDCT_PASS(p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], w, 1, FDCT_DC1, 11);
        }
        for (i = 0, w = ws; i < DCTSIZE; i++, w++)
            FDCT_PASS(w[0], w[8], w[16], w[24], w[32], w[40], w[48], w[56], w, 8, FDCT_DC2, 15);
        for (i = 0; i < DCTSIZE2; i++, q++) {
            const int v = ws[i], a = v < 0 ? -v : v;
            if (a >= q->lim) {
                const int t = (int)((unsigned int)(a + q->corr) * q->recip >> q->shift);
                o[i] = (JCOEF)(v < 0 ? -t : t);
            }
        }
    }
}

static void enc_fast(j_compress_ptr c, enc_steps *s, int mono)
{
    int t, i;
    if (jsimd_can_fdct_islow() || c->dct_method != JDCT_ISLOW || c->num_components != 3) return;
    for (t = 0; t < 2; t++)
        for (i = 0; i < DCTSIZE2; i++) {
            /* compute_reciprocal() of jcdctmgr.c; the divisor (8 x the table's value, >= 8) is never 1 */
            const unsigned int d = (unsigned int)c->quant_tbl_ptrs[t]->quantval[i] << 3;
            unsigned int r = 16, fq, fr, corr = d / 2, a = 0;
            qcoef *q = &s->q[t][i];
            while (d >> (r - 16) > 1) r++;
            fq = (1u << r) / d; fr = (1u << r) % d;
            if (fr == 0) { fq >>= 1; r--; } else if (fr <= d / 2) corr++; else fq++;
            q->recip = (unsigned short)fq; q->corr = (unsigned short)corr; q->shift = (unsigned short)r;
            while (((a + corr) * fq >> r) == 0) a++;
            q->lim = (unsigned short)a;
        }
    s->mono = mono;
    c->client_data = s;
    c->fdct->forward_DCT = enc_dct;
    c->cconvert->color_convert = mono ? enc_grey : enc_colour;
    if (mono) c->downsample->downsample = enc_grey_down;
}

typedef struct par_s par_t;

typedef struct {
    par_t *par;
    int k;                              /* encoder index */
    struct jpeg_compress_struct c;
    err_mgr err;
    memdest dest;
    int c_ok;
    JDIMENSION height;                  /* rows this encoder receives */
    double busy, wait;
    double t[3];                        /* 0.90: where the busy time goes: look, glow, grain (the rest: encoding) */
    JSAMPARRAY spare;                   /* 1.07: raw: 8 rows to work in, swapped with the slot's */
    enc_steps steps;
    size_t *seg_start, *seg_end;        /* per MCU row, offsets in dest */
    int nseg;
} enc_t;

struct par_s {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    slot_t slot[PSLOTS];
    int nslots;                         /* 1.07: PSLOTS, or PSLOTS_RAW */
    int raw;                            /* 1.07: slots hold the decoder's planes (Y, Cb, Cr side by side in each row) */
    JDIMENSION ystride, cwidth;         /* raw: where Cb starts in a row (Cr: half of it further on); chroma samples */
    JSAMPARRAY spare;                   /* raw: the decoder thread's, for par_help */
    double t[3], help;                  /* 1.07: look, glow, grain done by the decoder thread, and their time */
    int units;                          /* MCU rows in the image */
    JDIMENSION width, height;
    JDIMENSION xs, ow;                  /* 0.89: Format: columns to skip, width written (win_t) */
    int quality;
    int failed;
    char msg[256];
    const lut3d *lut;
    jpeg_saved_marker_ptr markers;      /* EXIF etc., written by encoder 0 */
    int done_units;
    halo_t halo;
    enc_t enc[NENC];
};

static void par_fail(par_t *p, const char *what, const char *detail)
{
    pthread_mutex_lock(&p->mu);
    if (!p->failed) {
        p->failed = 1;
        snprintf(p->msg, sizeof p->msg, "%s%s", what, detail ? detail : "");
    }
    pthread_cond_broadcast(&p->cv);
    pthread_mutex_unlock(&p->mu);
}

/* Look, glow and grain on one decoded MCU row (the slot is the caller's: S_MAPPING). */
static void par_map(par_t *p, slot_t *s, JSAMPARRAY spare, double *t)
{
    const unsigned y = (unsigned)s->seq * 8;
    double ta = tnow(), tb;
    int i;
    for (i = 0; i < s->nrows; i++) {
        if (p->raw) {
            const JSAMPROW in = s->rows[i];
            ycc_row(in, in + p->ystride, in + p->ystride + p->ystride / 2, p->cwidth, p->width, spare[i]);
            s->rows[i] = spare[i];
            spare[i] = in;
        }
        filmlut_lut_rgb(p->lut, s->rows[i], p->width);
    }
    tb = tnow(); t[0] += tb - ta; ta = tb;
    for (i = 0; i < s->nrows; i++) halo_row(&p->halo, s->rows[i], p->width, p->height, y + i);
    tb = tnow(); t[1] += tb - ta; ta = tb;
    grain_rows(p->lut, s->rows, (unsigned)s->nrows, p->width, p->width, p->height, y);
    t[2] += tnow() - ta;
}

/* 1.07: the decoder thread, when every slot is full: instead of waiting (4-6 s of a colour photo) it does the look, glow
 * and grain of the decoded row that is furthest from being encoded. Called and returns with the lock held; 0: none left. */
static int par_help(par_t *p)
{
    slot_t *s = NULL;
    double t0;
    int i;
    for (i = 0; i < p->nslots; i++)
        if (p->slot[i].state == S_DECODED && (!s || p->slot[i].seq > s->seq)) s = &p->slot[i];
    if (!s) return 0;
    s->state = S_MAPPING;
    pthread_mutex_unlock(&p->mu);
    t0 = tnow();
    par_map(p, s, p->spare, p->t);
    p->help += tnow() - t0;
    pthread_mutex_lock(&p->mu);
    s->state = S_MAPPED;
    pthread_cond_broadcast(&p->cv);
    return 1;
}

static void *par_encoder(void *arg)
{
    enc_t *e = (enc_t *)arg;
    par_t *p = e->par;
    struct jpeg_compress_struct *c = &e->c;
    volatile int u = e->k;
    jpeg_saved_marker_ptr m;

    if (setjmp(e->err.jump)) { par_fail(p, "jpeg write: ", e->err.msg); return NULL; }
    jpeg_create_compress(c); e->c_ok = 1;
    c->dest = &e->dest.pub;
    e->dest.pub.init_destination = md_init;
    e->dest.pub.empty_output_buffer = md_empty;
    e->dest.pub.term_destination = md_term;
    e->dest.pub.next_output_byte = NULL;
    e->dest.pub.free_in_buffer = 0;
    c->image_width = p->ow;
    c->image_height = e->height;
    c->input_components = 3;
    c->in_color_space = JCS_RGB;
    jpeg_set_defaults(c);
    jpeg_set_quality(c, p->quality, TRUE);
    c->dct_method = JDCT_ISLOW;
    c->comp_info[0].h_samp_factor = 2; c->comp_info[0].v_samp_factor = 1;   /* 4:2:2, like the camera */
    c->comp_info[1].h_samp_factor = 1; c->comp_info[1].v_samp_factor = 1;
    c->comp_info[2].h_samp_factor = 1; c->comp_info[2].v_samp_factor = 1;
    c->write_JFIF_header = FALSE;
    c->restart_in_rows = 1;            /* one restart interval per MCU row */
    jpeg_start_compress(c, TRUE);
    enc_fast(c, &e->steps, p->lut->mono);              /* a black and white look's glow and grain are neutral too */
    if (e->k == 0)
    {
        for (m = p->markers; m; m = m->next) {
            if (m->marker == JPEG_APP0 + 1) exif_set_desc(m->data, m->data_length);   /* 0.89 */
            jpeg_write_marker(c, m->marker, m->data, m->data_length);
        }
        mpf_marker(c);
    }

    for (; u < p->units; u += NENC) {
        slot_t *s = &p->slot[u % p->nslots];
        double t0 = tnow(), t1;
        int mapped;
        pthread_mutex_lock(&p->mu);
        while (!p->failed && !(s->seq == u && (s->state == S_DECODED || s->state == S_MAPPED))) pthread_cond_wait(&p->cv, &p->mu);
        if (p->failed) { pthread_mutex_unlock(&p->mu); return NULL; }
        mapped = s->state == S_MAPPED;
        s->state = S_MAPPING;
        pthread_mutex_unlock(&p->mu);
        t1 = tnow();
        e->wait += t1 - t0;

        if (!mapped) par_map(p, s, e->spare, e->t);
        rows_cut(s->rows, s->nrows, p->width, p->xs, p->ow);
        jpeg_write_scanlines(c, s->rows, s->nrows);
        e->busy += tnow() - t1;

        pthread_mutex_lock(&p->mu);
        s->state = S_FREE;
        p->done_units++;
        g_progress = (int)((long long)p->done_units * 990 / p->units);
        pthread_cond_broadcast(&p->cv);
        pthread_mutex_unlock(&p->mu);
    }
    jpeg_finish_compress(c);
    return NULL;
}

/* Finds the entropy-coded data after SOS and splits it at RST markers into one segment per
 * MCU row. Returns the offset where scan data starts (the header is [0, that)), or 0 on error. */
static size_t split_segments(enc_t *e, int expected)
{
    const memdest *m = &e->dest;
    size_t n = md_size(m), o = 2, start;
    int s = 0;
    if (n < 4 || md_byte(m, 0) != 0xFF || md_byte(m, 1) != 0xD8) return 0;
    for (;;) {                                         /* walk header markers to SOS */
        unsigned mk, len;
        if (o + 4 > n || md_byte(m, o) != 0xFF) return 0;
        mk = md_byte(m, o + 1);
        len = ((unsigned)md_byte(m, o + 2) << 8) | md_byte(m, o + 3);
        o += 2 + len;
        if (mk == 0xDA) break;
    }
    start = o;
    e->seg_start = (size_t *)malloc(expected * sizeof(size_t));
    e->seg_end = (size_t *)malloc(expected * sizeof(size_t));
    if (!e->seg_start || !e->seg_end) return 0;
    e->seg_start[0] = o;
    while (o + 1 < n) {
        /* Jump to the next 0xFF within the current chunk (memchr is far faster than byte calls). */
        size_t ci = o / CHUNK, off = o % CHUNK, lim = CHUNK - off;
        const unsigned char *base = m->chunks[ci] + off, *hit;
        if (lim > n - o) lim = n - o;
        hit = (const unsigned char *)memchr(base, 0xFF, lim);
        if (!hit) { o += lim; continue; }
        o += (size_t)(hit - base);
        if (o + 1 >= n) break;
        {
            unsigned b = md_byte(m, o + 1);            /* may sit in the next chunk */
            if (b >= 0xD0 && b <= 0xD7) {               /* RST: end of this row's segment */
                if (s + 1 >= expected) return 0;
                e->seg_end[s++] = o;
                e->seg_start[s] = o + 2;
                o += 2;
                continue;
            }
            if (b == 0xD9) { e->seg_end[s++] = o; break; }   /* EOI */
            o += 2;                                    /* FF 00 stuffing */
        }
    }
    e->nseg = s;
    return s == expected ? start : 0;
}

/* Returns 0 OK, 2 failure (msg set), or 4 = could not run in parallel (caller falls back). */
static int apply_parallel(const char *in_path, const char *tmp_path,
                          const lut3d *lut, int quality, char *msg, size_t msglen)
{
    struct jpeg_decompress_struct d;
    err_mgr derr;
    par_t *p;
    FILE *fin, *fout = NULL;
    pthread_t th[NENC];
    volatile int d_ok = 0, nthreads = 0, u = 0, rc = 0;
    volatile double t_start = tnow(), dec_busy = 0, dec_wait = 0;
    size_t hdr_len = 0;
    int i;
    double t_dec_end = 0, t_split = 0, t_write = 0;
    win_t win;

    memset(&win, 0, sizeof win);
    p = (par_t *)calloc(1, sizeof *p);
    if (!p) return 4;
    if (!(fin = fopen(in_path, "rb"))) { free(p); snprintf(msg, msglen, "cannot open %s", in_path); return 2; }
    pthread_mutex_init(&p->mu, NULL);
    pthread_cond_init(&p->cv, NULL);
    p->lut = lut;
    p->quality = quality;

    err_init(&derr);
    d.err = &derr.pub;
    if (setjmp(derr.jump)) {
        par_fail(p, "jpeg read: ", derr.msg);
        goto finish;
    }
    jpeg_create_decompress(&d); d_ok = 1;
    src_file(&d, fin);
    jpeg_save_markers(&d, JPEG_APP0 + 1, 0xFFFF);
    jpeg_read_header(&d, TRUE);
    d.out_color_space = JCS_RGB;
    dec_options(&d);
    /* 1.07: a camera's 4:2:2 photo at full size, uncropped: take the decoder's planes as they are. Upsampling and
     * conversion to RGB, a third of the decoder thread's work, move (ycc_row) to the other threads.
     * Not with NEON, where libjpeg does them faster itself. */
    p->raw = lut->pack && d.num_components == 3 && d.jpeg_color_space == JCS_YCbCr && !d.progressive_mode &&
             d.comp_info[0].h_samp_factor == 2 && d.comp_info[0].v_samp_factor == 1 &&
             d.comp_info[1].h_samp_factor == 1 && d.comp_info[1].v_samp_factor == 1 &&
             d.comp_info[2].h_samp_factor == 1 && d.comp_info[2].v_samp_factor == 1 &&
             g_scale8 == 8 && g_crop <= 100 && !g_format && !g_dec_plain && d.image_width >= 64 && !jsimd_can_ycc_rgb();
    d.raw_data_out = p->raw ? TRUE : FALSE;
    p->nslots = p->raw ? PSLOTS_RAW : PSLOTS;
    jpeg_start_decompress(&d);                         /* also initialises SIMD detection on this thread */
    crop_start(&d, &win);                              /* 0.75: Frame lines */

    p->width = d.output_width;
    p->height = win.h;
    p->xs = win.xs; p->ow = win.ow;
    markers_to_srgb(d.marker_list);                    /* what the LUT gives is sRGB; the thumbnail goes in at the stitch */
    p->markers = d.marker_list;
    p->units = (int)((p->height + 7) / 8);
    g_tglow = tnow();
    glow_take(in_path, &p->halo, g_halation, p->lut);
    g_tglow = tnow() - g_tglow;
    halo_window(&p->halo, &win);
    halo_prepare(&p->halo, p->width);
    p->ystride = (d.output_width + 15) & ~15u;
    p->cwidth = (d.output_width + 1) / 2;
    if (p->raw) {
        p->spare = (*d.mem->alloc_sarray)((j_common_ptr)&d, JPOOL_IMAGE, d.output_width * 3, 8);
        for (i = 0; i < NENC; i++)
            p->enc[i].spare = (*d.mem->alloc_sarray)((j_common_ptr)&d, JPOOL_IMAGE, d.output_width * 3, 8);
    }
    for (i = 0; i < p->nslots; i++) {
        p->slot[i].rows = (*d.mem->alloc_sarray)((j_common_ptr)&d, JPOOL_IMAGE, d.output_width * 3, 8);
        p->slot[i].state = S_FREE;
        p->slot[i].seq = -1;
    }
    for (i = 0; i < NENC; i++) {
        enc_t *e = &p->enc[i];
        int k, cnt = 0;
        JDIMENSION h = 0;
        for (k = i; k < p->units; k += NENC) {
            JDIMENSION r = (k == p->units - 1) ? (JDIMENSION)p->height - (JDIMENSION)k * 8 : 8;
            h += r;
            cnt++;
        }
        e->par = p;
        e->k = i;
        e->height = h;
        e->nseg = 0;
        err_init(&e->err);
        e->c.err = &e->err.pub;
        if (cnt == 0) { par_fail(p, "image too small for parallel encode", NULL); rc = 4; goto finish; }
    }
    for (i = 0; i < NENC; i++) {
        if (pthread_create(&th[i], NULL, par_encoder, &p->enc[i]) != 0) {
            par_fail(p, "cannot start encoder thread", NULL);
            rc = 4;
            goto finish;
        }
        nthreads = i + 1;
    }

    /* Decoder loop: one MCU row (8 pixel rows) per slot. */
    for (u = 0; u < p->units; u++) {
        slot_t *s = &p->slot[u % p->nslots];
        int got = 0, want;
        double t0, t1, h0 = p->help;
        if (g_cancel) { par_fail(p, "cancelled", NULL); break; }
        t0 = tnow();
        pthread_mutex_lock(&p->mu);
        while (!p->failed && s->state != S_FREE)
            if (!par_help(p)) pthread_cond_wait(&p->cv, &p->mu);
        pthread_mutex_unlock(&p->mu);
        if (p->failed) break;
        t1 = tnow();
        dec_wait += t1 - t0 - (p->help - h0);
        want = (u == p->units - 1) ? (int)((JDIMENSION)p->height - (JDIMENSION)u * 8) : 8;
        if (p->raw) {
            JSAMPROW pl[3][8];
            JSAMPARRAY planes[3] = { pl[0], pl[1], pl[2] };
            for (i = 0; i < 8; i++) {
                pl[0][i] = s->rows[i];
                pl[1][i] = s->rows[i] + p->ystride;
                pl[2][i] = s->rows[i] + p->ystride + p->ystride / 2;
            }
            jpeg_read_raw_data(&d, planes, 8);
            got = want;
        } else while (got < want) got += jpeg_read_scanlines(&d, s->rows + got, want - got);
        dec_busy += tnow() - t1;
        if (derr.pub.num_warnings > 0) { par_fail(p, "damaged or incomplete JPEG", NULL); break; }
        pthread_mutex_lock(&p->mu);
        s->nrows = got;
        s->seq = u;
        s->state = S_DECODED;
        pthread_cond_broadcast(&p->cv);
        pthread_mutex_unlock(&p->mu);
    }

finish:
    t_dec_end = tnow();
    if (nthreads == NENC) {                             /* 1.07: all decoded: this thread helps with what is left */
        pthread_mutex_lock(&p->mu);
        while (!p->failed && par_help(p)) ;
        pthread_mutex_unlock(&p->mu);
    }
    for (i = 0; i < nthreads; i++) pthread_join(th[i], NULL);
    t_dec_end = tnow() - t_dec_end;     /* now: encoder tail after the decoder finished */
    if (!p->failed && d_ok) {
        if (setjmp(derr.jump)) par_fail(p, "jpeg read: ", derr.msg);
        else if (win.on) jpeg_abort_decompress(&d);     /* a crop leaves rows below it unread */
        else jpeg_finish_decompress(&d);
    }

    /* Stitch: encoder 0's header (SOF height patched), rows in order, RSTs renumbered, EOI. */
    if (!p->failed) {
        int ok = 1;
        t_split = tnow();
        for (i = 0; i < NENC && ok; i++) {
            int expected = (p->units - i + NENC - 1) / NENC;
            size_t st = split_segments(&p->enc[i], expected);
            if (!st) { par_fail(p, "internal: cannot split encoder output", NULL); ok = 0; }
            if (i == 0) hdr_len = st;
        }
        t_write = tnow();
        t_split = t_write - t_split;
        if (ok && !(fout = fopen(tmp_path, "wb"))) { par_fail(p, "cannot create ", tmp_path); ok = 0; }
        /* Android 2.3's stdio buffer is 1 KB; the stitch issues thousands of small writes
         * (one per MCU row + 2-byte RSTs), which took 4-8 s on the camera. Batch them. */
        if (ok) setvbuf(fout, NULL, _IOFBF, 1 << 20);
        if (ok) {
            memdest *m0 = &p->enc[0].dest;
            unsigned char *hdr = (unsigned char *)malloc(hdr_len);
            size_t o;
            int patched = 0;
            if (!hdr) { par_fail(p, "out of memory", NULL); rc = 4; ok = 0; }
            if (ok) {
                for (o = 0; o < hdr_len; o++) hdr[o] = md_byte(m0, o);
                for (o = 2; o + 9 < hdr_len; ) {      /* patch SOF0 height */
                    unsigned len = ((unsigned)hdr[o + 2] << 8) | hdr[o + 3];
                    if (hdr[o] == 0xFF && hdr[o + 1] == 0xC0) {
                        hdr[o + 5] = (unsigned char)(p->height >> 8);
                        hdr[o + 6] = (unsigned char)(p->height & 0xFF);
                        patched = 1;
                        break;
                    }
                    o += 2 + len;
                }
                if (!patched) { par_fail(p, "internal: no SOF0", NULL); ok = 0; }
                /* The new EXIF thumbnail, in place (same length), now that the preview thread is done. */
                extras_wait();
                for (o = 2; ok && o + 10 < hdr_len && hdr[o] == 0xFF && hdr[o + 1] != 0xDA; ) {
                    unsigned len = ((unsigned)hdr[o + 2] << 8) | hdr[o + 3];
                    if (len < 2 || o + 2 + len > hdr_len) break;
                    if (hdr[o + 1] == 0xE1) exif_set_thumb(hdr + o + 4, len - 2);
                    o += 2 + len;
                }
                if (ok && fwrite(hdr, 1, hdr_len, fout) != hdr_len) ok = 0;
                free(hdr);
            }
            for (u = 0; ok && u < p->units; u++) {
                enc_t *e = &p->enc[u % NENC];
                int j = u / NENC;
                if (!md_write(&e->dest, e->seg_start[j], e->seg_end[j], fout)) { ok = 0; break; }
                if (u < p->units - 1) {
                    unsigned char rst[2];
                    rst[0] = 0xFF;
                    rst[1] = (unsigned char)(0xD0 + (u % 8));
                    if (fwrite(rst, 1, 2, fout) != 2) { ok = 0; break; }
                }
            }
            if (ok) {
                unsigned char eoi[2] = { 0xFF, 0xD9 };
                if (fwrite(eoi, 1, 2, fout) != 2) ok = 0;
            }
            g_written = ok ? ftell(fout) : -1;         /* 0.80 */
            sync_file(fout);                           /* 0.77 */
            if (fclose(fout) != 0) ok = 0;
            fout = NULL;
            t_write = tnow() - t_write;
            if (!ok && !p->failed) par_fail(p, "write failed (card full?)", NULL);
        }
    }

    {
        double eb = 0, ew = 0, el = 0, eg = 0, er = 0;
        for (i = 0; i < NENC; i++) {
            eb += p->enc[i].busy; ew += p->enc[i].wait;
            el += p->enc[i].t[0]; eg += p->enc[i].t[1]; er += p->enc[i].t[2];
        }
        snprintf(g_stats, sizeof g_stats,
                 "parallel x%d cpus=%ld total=%.1fs | decode busy %.1f wait %.1f | lut+encode busy %.1f wait %.1f (sum of %d)"
                 " [lut %.2f glow %.2f grain %.2f encode %.2f] | glow map %.2f (decode %.2f jpeg %.2f; src %.2f stages %.2f final %.2f core %.2f)%s " BUILD_TAG ""
                 " | tail %.1f split %.2f write %.1f | decoder helped %.1f [look %.2f glow %.2f grain %.2f]%s",
                 NENC, online_cpus(), tnow() - t_start, dec_busy, dec_wait, eb, ew, NENC,
                 el, eg, er, eb - el - eg - er, g_tglow, p->halo.t_dec, p->halo.tp[0], p->halo.tp[1], p->halo.tp[2], p->halo.tp[3], p->halo.tp[4], g_pre_used ? " started early" : "",
                 t_dec_end, t_split, t_write, p->help, p->t[0], p->t[1], p->t[2], p->raw ? " raw" : "");
    }
    {
        static int benched = 0;
        size_t sn = strlen(g_stats);
        if (!p->failed && benched < 2 && g_bench_grain) { benched++; grain_bench(p->lut, p->width, p->height, g_stats + sn, sizeof g_stats - sn); }
    }
    for (i = 0; i < NENC; i++) {
        if (p->enc[i].c_ok) jpeg_destroy_compress(&p->enc[i].c);
        md_free(&p->enc[i].dest);
        free(p->enc[i].seg_start);
        free(p->enc[i].seg_end);
    }
    if (d_ok) jpeg_destroy_decompress(&d);
    fclose(fin);
    if (fout) fclose(fout);
    if (p->failed) {
        unlink(tmp_path);
        snprintf(msg, msglen, "%s", p->msg);
        if (rc != 4) rc = (strstr(p->msg, "out of memory") || strstr(p->msg, "Insufficient memory")) ? 4 : 2;
    }
    halo_free(&p->halo);
    pthread_cond_destroy(&p->cv);
    pthread_mutex_destroy(&p->mu);
    free(p);
    return rc;
}

static int g_force_serial = 0;
void filmlut_force_serial(int on) { g_force_serial = on; }

static int apply_any(const char *in_path, const char *out_path,
                     const unsigned char *lut_file, size_t lut_len,
                     int quality, char *msg, size_t msglen)
{
    lut3d lut;
    char tmp_path[1024];
    int rc;
    msg[0] = 0;
    g_progress = 0;
    g_cancel = 0;
    if (!filmlut_lut_init(&lut, lut_file, lut_len)) { snprintf(msg, msglen, "bad LUT file"); return 1; }
    grain_tables(&lut);
    {
        const char *slash = strrchr(out_path, '/');
        const char *dot = strrchr(out_path, '.');
        size_t stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - out_path) : strlen(out_path);
        if (stem + 5 >= sizeof tmp_path) { snprintf(msg, msglen, "path too long"); return 1; }
        memcpy(tmp_path, out_path, stem);
        memcpy(tmp_path + stem, ".TMP", 5);
        if (strcmp(tmp_path, out_path) == 0) { snprintf(msg, msglen, "output must not end in .TMP"); return 1; }
    }
    /* 0.56: the preview and thumbnail are made alongside the conversion (on the camera they took 1.5-6 s on one core
     * first, with the other three idle). Same pixels as before; only the order of work changes. */
    extras_free();
    g_prev_s = 0;
    g_prev_planned = !g_no_extras;
    lut_pack(&lut);                                   /* 1.07 */
    sync_dir_of(out_path, 1);                         /* 0.77: a day folder made when the photo was queued: on the card first */
    crop_probe(in_path, &g_xwin);                     /* 0.75: where the crop falls, for the preview and thumbnail */
    if (g_prev_planned) extras_start(in_path, &lut);
    rc = g_force_serial ? 4 : apply_parallel(in_path, tmp_path, &lut, quality, msg, msglen);
    extras_wait();                    /* it reads the packed look too */
    lut_unpack(&lut);                 /* before the fallback, which needs the memory: apply_serial() puts the thumbnail in at the start */
    if (rc == 4) {   /* not enough memory / threads: use the proven single-encoder pipeline */
        g_cancel = 0;
        return apply_serial(in_path, out_path, lut_file, lut_len, quality, msg, msglen);
    }
    if (rc != 0) return rc;
    extras_append(tmp_path);
    unlink(out_path);
    if (rename(tmp_path, out_path) != 0) { unlink(tmp_path); snprintf(msg, msglen, "rename failed"); return 3; }
    sync_dir_of(out_path, 0);                          /* 0.77 */
    g_progress = 1000;
    return 0;
}

int filmlut_apply(const char *in_path, const char *out_path,
                  const unsigned char *lut_file, size_t lut_len,
                  int quality, char *msg, size_t msglen)
{
    unsigned char *adobe = NULL;
    int rc;
    g_seed = name_seed(in_path);
    if (filmlut_is_adobe(in_path) && !(adobe = filmlut_lut_adobe(lut_file, lut_len))) {
        snprintf(msg, msglen, "bad LUT file or out of memory");
        return 1;
    }
    g_written = -1;
    g_xnote[0] = 0;
    rc = apply_any(in_path, out_path, adobe ? adobe : lut_file, lut_len, quality, msg, msglen);
    {
        size_t n = strlen(g_stats);
        if (rc == 0 && g_prev) snprintf(g_stats + n, sizeof g_stats - n, " preview %.1f (%lu KB)%s", g_prev_s, (unsigned long)(g_prev_len / 1024), g_xnote);
    }
    extras_free();
    free(adobe);
    return rc;
}

/* ---- test only: single-threaded stage timing --------------------------- */

int filmlut_bench(const char *in_path, const lut3d *l, const char *out_path, char *msg, size_t msglen)
{
    struct jpeg_decompress_struct d;
    struct jpeg_compress_struct c;
    err_mgr e;
    FILE *fin = fopen(in_path, "rb"), *fout = NULL;
    JSAMPARRAY rows;
    if (!fin) { snprintf(msg, msglen, "open"); return 1; }
    err_init(&e);
    d.err = c.err = &e.pub;
    if (setjmp(e.jump)) { snprintf(msg, msglen, "%s", e.msg); return 2; }
    jpeg_create_decompress(&d);
    jpeg_stdio_src(&d, fin);
    jpeg_read_header(&d, TRUE);
    d.out_color_space = JCS_RGB;
    dec_options(&d);
    jpeg_start_decompress(&d);
    if (out_path) {
        fout = fopen(out_path, "wb");
        jpeg_create_compress(&c);
        jpeg_stdio_dest(&c, fout);
        c.image_width = d.output_width; c.image_height = d.output_height;
        c.input_components = 3; c.in_color_space = JCS_RGB;
        jpeg_set_defaults(&c);
        jpeg_set_quality(&c, 95, TRUE);
        c.dct_method = JDCT_ISLOW;
        c.comp_info[0].h_samp_factor = 2; c.comp_info[0].v_samp_factor = 1;
        c.comp_info[1].h_samp_factor = 1; c.comp_info[1].v_samp_factor = 1;
        c.comp_info[2].h_samp_factor = 1; c.comp_info[2].v_samp_factor = 1;
        jpeg_start_compress(&c, TRUE);
    }
    rows = (*d.mem->alloc_sarray)((j_common_ptr)&d, JPOOL_IMAGE, d.output_width * 3, 16);
    while (d.output_scanline < d.output_height) {
        JDIMENSION got = jpeg_read_scanlines(&d, rows, 16), i;
        if (l) for (i = 0; i < got; i++) filmlut_lut_rgb(l, rows[i], d.output_width);
        if (out_path) jpeg_write_scanlines(&c, rows, got);
    }
    if (out_path) { jpeg_finish_compress(&c); jpeg_destroy_compress(&c); fclose(fout); }
    jpeg_finish_decompress(&d);
    jpeg_destroy_decompress(&d);
    fclose(fin);
    return 0;
}

/* ---- public: small preview ------------------------------------------- */

static volatile int g_pv_abort;                /* counts requests: a decode started later is not affected */
void filmlut_preview_abort(void) { g_pv_abort++; }

/* Source pixels covered by output pixel o of n, when scaling `size` down to n: first one, how many, weights summing to 256. */
static unsigned int area_weights(unsigned int size, unsigned int n, unsigned int o, unsigned int *first, unsigned short *wt)
{
    double a = (double)o * size / n, b = (double)(o + 1) * size / n;
    unsigned int i0 = (unsigned int)a, i1 = (unsigned int)b, i, cnt, done = 0;
    if (b > i1 + 1e-9) i1++;                   /* one past the last source pixel */
    if (i1 > size) i1 = size;
    if (i1 <= i0) i1 = i0 + 1;
    cnt = i1 - i0;
    for (i = 0; i < cnt; i++) {                /* differences of the rounded running total: never negative, always 256 */
        double hi = i0 + i + 1 < b && i + 1 < cnt ? i0 + i + 1 : b;
        unsigned int upto = i + 1 == cnt ? 256 : (unsigned int)((hi - a) / (b - a) * 256 + 0.5);
        wt[i] = (unsigned short)(upto - done);
        done = upto;
    }
    *first = i0;
    return cnt;
}

static int *preview_decode(const char *path, int max_w, int max_h, int *out_w, int *out_h, char *msg, size_t msglen, int abortable)
{
    const int abort0 = g_pv_abort;
    struct jpeg_decompress_struct d;
    err_mgr e;
    FILE *f;
    JSAMPARRAY row;
    unsigned char *volatile img = NULL;      /* decoded RGB at 1/1..1/8 scale */
    int *out = NULL;
    volatile int d_ok = 0;
    unsigned int w, h, y, ow, oh, ox, oy, denom;

    if (!(f = fopen(path, "rb"))) { snprintf(msg, msglen, "cannot open %s", path); return NULL; }
    err_init(&e);
    d.err = &e.pub;
    if (setjmp(e.jump)) {
        snprintf(msg, msglen, "jpeg: %s", e.msg);
        if (d_ok) jpeg_destroy_decompress(&d);
        fclose(f);
        free(img);
        return NULL;
    }
    {
        /* The camera's embedded screen-size preview (1616x1080) decodes ~10x faster than the full
         * photo and reads ~1 MB instead of the whole file; used when it is at least max_w wide. */
        long off = mpf_preview_offset(f);
        if (off > 0) {
            struct jpeg_decompress_struct p;
            err_mgr pe;
            volatile int wide = 0;
            err_init(&pe);
            p.err = &pe.pub;
            if (!setjmp(pe.jump)) {
                jpeg_create_decompress(&p);
                fseek(f, off, SEEK_SET);
                jpeg_stdio_src(&p, f);
                jpeg_read_header(&p, TRUE);
                wide = p.image_width >= (unsigned)max_w && p.image_height >= (unsigned)max_h / 2;
            }
            jpeg_destroy_decompress(&p);
            if (!wide) off = 0;
        }
        if (fseek(f, off > 0 ? off : 0, SEEK_SET)) { snprintf(msg, msglen, "seek failed"); fclose(f); return NULL; }
    }
    jpeg_create_decompress(&d); d_ok = 1;
    jpeg_stdio_src(&d, f);
    jpeg_read_header(&d, TRUE);
    d.out_color_space = JCS_RGB;
    d.dct_method = JDCT_IFAST;
    d.do_fancy_upsampling = TRUE;            /* smooth colour: without it edges were blocky on the screen (0.54) */
    /* DCT scaling (42 MP -> ~994x663 at 1/8, very fast): the largest reduction that
     * still leaves at least max_w columns to box-filter down from. */
    denom = 8;
    while (denom > 1 && d.image_width / denom < (unsigned)max_w) denom /= 2;
    d.scale_num = 1;
    d.scale_denom = denom;
    jpeg_start_decompress(&d);
    w = d.output_width;
    h = d.output_height;
    img = (unsigned char *)malloc((size_t)w * h * 3);
    if (!img) { snprintf(e.msg, sizeof e.msg, "out of memory"); longjmp(e.jump, 1); }
    row = (*d.mem->alloc_sarray)((j_common_ptr)&d, JPOOL_IMAGE, w * 3, 1);
    for (y = 0; d.output_scanline < h; y++) {
        if (abortable && g_pv_abort != abort0) { snprintf(e.msg, sizeof e.msg, "stopped"); longjmp(e.jump, 1); }
        jpeg_read_scanlines(&d, row, 1);
        memcpy(img + (size_t)y * w * 3, row[0], (size_t)w * 3);
    }
    jpeg_finish_decompress(&d);
    jpeg_destroy_decompress(&d); d_ok = 0;
    fclose(f);

    /* Down to fit max_w x max_h, keeping aspect. Area-weighted: every source pixel counts by how much of it
     * is covered. Until 0.54 whole pixels were taken, so e.g. 808 -> 640 mixed copied and averaged pixels (jagged). */
    ow = w; oh = h;
    if (ow > (unsigned)max_w) { oh = (unsigned)((unsigned long long)oh * max_w / ow); ow = max_w; }
    if (oh > (unsigned)max_h) { ow = (unsigned)((unsigned long long)ow * max_h / oh); oh = max_h; }
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;
    out = (int *)malloc((size_t)ow * oh * sizeof(int));
    if (!out) { free(img); snprintf(msg, msglen, "out of memory"); return NULL; }
    {
        /* Per output column: first source column, number of columns, and weights (sum 256). */
        unsigned int cols = w / ow + 2, rows = h / oh + 2, k;
        unsigned short *wx = (unsigned short *)malloc((size_t)(ow * cols) * sizeof *wx);
        unsigned int *fx = (unsigned int *)malloc((size_t)(ow * 2) * sizeof *fx);
        unsigned short *wy = (unsigned short *)malloc((size_t)rows * sizeof *wy);
        if (!wx || !fx || !wy) { free(wx); free(fx); free(wy); free(img); free(out); snprintf(msg, msglen, "out of memory"); return NULL; }
        for (ox = 0; ox < ow; ox++) fx[ox * 2 + 1] = area_weights(w, ow, ox, &fx[ox * 2], wx + ox * cols);
        for (oy = 0; oy < oh; oy++) {
            unsigned int y0, ny = area_weights(h, oh, oy, &y0, wy);
            for (ox = 0; ox < ow; ox++) {
                const unsigned short *cw = wx + ox * cols;
                unsigned int x0 = fx[ox * 2], nx = fx[ox * 2 + 1], sy, sr = 0, sg = 0, sb = 0;
                for (sy = 0; sy < ny; sy++) {
                    const unsigned char *px = img + ((size_t)(y0 + sy) * w + x0) * 3;
                    unsigned int rr = 0, rg = 0, rb = 0;
                    for (k = 0; k < nx; k++, px += 3) { rr += px[0] * cw[k]; rg += px[1] * cw[k]; rb += px[2] * cw[k]; }
                    sr += rr * wy[sy]; sg += rg * wy[sy]; sb += rb * wy[sy];
                }
                out[(size_t)oy * ow + ox] = (int)(0xFF000000u | (((sr + 32768) >> 16) << 16) | (((sg + 32768) >> 16) << 8) | ((sb + 32768) >> 16));
            }
        }
        free(wx); free(fx); free(wy);
    }
    free(img);
    *out_w = (int)ow;
    *out_h = (int)oh;
    return out;
}

int *filmlut_preview(const char *path, int max_w, int max_h, int *out_w, int *out_h, char *msg, size_t msglen)
{
    return preview_decode(path, max_w, max_h, out_w, out_h, msg, msglen, 0);
}

int *filmlut_preview_abortable(const char *path, int max_w, int max_h, int *out_w, int *out_h, char *msg, size_t msglen)
{
    return preview_decode(path, max_w, max_h, out_w, out_h, msg, msglen, 1);
}

/* ---- public: halation on a preview ----------------------------------- */

/* The highlight map depends on the photo and, below HAL_MILD_HI, on the strength (0.73: a mild glow is lamps only,
 * none by day), so the last one of each kind is kept: [0] full (built at 100), [1] mild (at the look's strength).
 * Scrolling looks on the same photo, Almost Dark and 800T included, costs only the cheap per-pixel blend. Preview
 * thread only. */
static char g_ph_path[2][1024];
static int g_ph_bs[2];              /* the strength the cached map was built at */
static halo_t g_ph[2];

/* 0.59: the screen preview of a black and white or colour infrared look (the LUT is already applied) gets the bloom of
 * bloom_build, worked out from the preview itself (the same source, thresholds and radii for its width). */
static int preview_bloom(int *argb, int w, int h, int strength, int irc)
{
    int mw = (w + 1) / 2, mh = (h + 1) / 2, x, y;
    size_t n = (size_t)mw * mh, i;
    float *acc = (float *)calloc(n * 3, sizeof(float)), *v = (float *)malloc(n * sizeof(float));
    float *wgt = irc ? (float *)malloc(n * sizeof(float)) : NULL, *g, s = strength / 100.0f;
    if (!acc || !v || (irc && !wgt)) { free(acc); free(v); free(wgt); return 0; }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            unsigned p = (unsigned)argb[(size_t)y * w + x];
            float *c = acc + ((size_t)(y / 2) * mw + x / 2) * 3;
            c[0] += (p >> 16) & 255; c[1] += (p >> 8) & 255; c[2] += p & 255;
        }
    for (y = 0; y < mh; y++)
        for (x = 0; x < mw; x++) {
            int cnt = ((2 * x + 1 < w) ? 2 : 1) * ((2 * y + 1 < h) ? 2 : 1), k;
            unsigned char o[3];
            float wt;
            i = (size_t)y * mw + x;
            for (k = 0; k < 3; k++) o[k] = (unsigned char)(acc[i * 3 + k] / cnt + 0.5f);
            bloom_cell(o, irc, &v[i], &wt);
            if (wgt) wgt[i] = wt;
        }
    free(acc);
    g = bloom_map(v, wgt, mw, mh);
    free(v); free(wgt);
    if (!g) return 0;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            int *p = argb + (size_t)y * w + x;
            float a = s * 0.9f * g[(size_t)(y / 2) * mw + x / 2];
            unsigned char px[3];
            if (a < 0.002f) continue;
            px[0] = (unsigned char)(*p >> 16); px[1] = (unsigned char)(*p >> 8); px[2] = (unsigned char)*p;
            bloom_px(px, a, irc);
            *p = (int)(0xFF000000u | (unsigned)px[0] << 16 | (unsigned)px[1] << 8 | px[2]);
        }
    free(g);
    return 1;
}

int filmlut_preview_halation(const char *path, int *argb, int w, int h, int strength,
                             const unsigned char *lut_file, size_t lut_len)
{
    halo_t H, *C;
    unsigned char *row;
    int x, y, bs, slot, ring;
    lut3d l;
    strength = glow_arg(strength);
    ring = strength & FILMLUT_GLOW_FLAGS;
    strength &= ~FILMLUT_GLOW_FLAGS;
    if (strength <= 0 || w <= 0 || h <= 0) return 0;
    if (lut_file && filmlut_lut_init(&l, lut_file, lut_len) && (l.mono || l.irc))
        return preview_bloom(argb, w, h, strength, l.irc);
    /* the map depends on the strength only below HAL_MILD_HI: built at the look's strength there, at 100 above */
    bs = strength >= (int)HAL_MILD_HI ? 100 : strength;
    slot = bs == 100 ? 0 : 1;
    C = &g_ph[slot];
    if (!C->g || strcmp(g_ph_path[slot], path) != 0 || g_ph_bs[slot] != (bs | ring)) {
        halo_free(C);
        memset(C, 0, sizeof *C);
        g_ph_path[slot][0] = 0;
        if (strlen(path) >= sizeof g_ph_path[slot]) return 0;
        if (!halo_build(path, C, bs | ring, 1)) return 0;       /* from the embedded preview when present */
        strcpy(g_ph_path[slot], path);
        g_ph_bs[slot] = bs | ring;
    }
    halo_prepare(C, (unsigned)w);             /* kept with the map; redone only if the width changes */
    H = *C;
    H.s = (strength > 100 ? 100 : strength) / 100.0f;
    row = (unsigned char *)malloc((size_t)w * 3);
    if (!row) return 0;
    for (y = 0; y < h; y++) {
        int *p = argb + (size_t)y * w;
        for (x = 0; x < w; x++) {
            row[x * 3] = (unsigned char)(p[x] >> 16);
            row[x * 3 + 1] = (unsigned char)(p[x] >> 8);
            row[x * 3 + 2] = (unsigned char)p[x];
        }
        halo_row(&H, row, (unsigned)w, (unsigned)h, (unsigned)y);
        for (x = 0; x < w; x++)
            p[x] = (int)(0xFF000000u | ((unsigned)row[x * 3] << 16) | ((unsigned)row[x * 3 + 1] << 8) | row[x * 3 + 2]);
    }
    free(row);
    return 1;
}
