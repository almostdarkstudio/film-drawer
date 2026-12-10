/* White balance: Film, in C (1.05): a line-for-line port of the camera app's FilmBalance.java and Looks.filmK, so the
 * camera, the browser (Film Drawer Darkroom) and any later app share one implementation. Checked byte for byte
 * against the Java on the look test set (luts/balance_check.py); keep the two identical until the camera calls this.
 *
 * Real film has a fixed balance (800T 3200 K, daylight stocks 5500 K); a lab scan then took out part of each frame's
 * cast. The camera's auto white balance plays the lab scanner: it has already neutralised the frame, and the JPEG
 * records what it chose (Sony maker note 0x9408). This puts back the share of the film's cast a lab left in: a
 * per-photo copy of the look's LUT, with the colour shift folded into its input. Only the a7R II's maker note layout
 * and colour matrix are known; any other body keeps the camera's white balance. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "filmlut.h"

/* Same arithmetic as Java: no fused multiply-adds (an ARM or x86 compiler may otherwise contract a * b + c). */
#pragma STDC FP_CONTRACT OFF

static const double XYZ2CAM_7RM2[3][3] = {{0.6629, -0.1900, -0.0483}, {-0.4618, 1.2349, 0.2550}, {-0.0622, 0.1381, 0.6514}};
static const double SRGB2XYZ[3][3] = {{0.4124, 0.3576, 0.1805}, {0.2126, 0.7152, 0.0722}, {0.0193, 0.1192, 0.9505}};
#define SCALE_K 150.0
#define TINT_ZERO (-0.02)
#define TINT_MAX 0.6

static double jround(double v) { return floor(v + 0.5); }           /* Java's Math.round */
static double sq(double v) { return v * v; }
static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static void mul_v(const double a[3][3], const double v[3], double out[3])
{
    double r[3];
    r[0] = a[0][0] * v[0] + a[0][1] * v[1] + a[0][2] * v[2];
    r[1] = a[1][0] * v[0] + a[1][1] * v[1] + a[1][2] * v[2];
    r[2] = a[2][0] * v[0] + a[2][1] * v[1] + a[2][2] * v[2];
    memcpy(out, r, sizeof r);
}

static void mul_m(const double a[3][3], const double b[3][3], double c[3][3])
{
    double r[3][3];
    int i, j, k;
    for (i = 0; i < 3; i++) for (j = 0; j < 3; j++) { r[i][j] = 0; for (k = 0; k < 3; k++) r[i][j] += a[i][k] * b[k][j]; }
    memcpy(c, r, sizeof r);
}

static void inv_m(const double a[3][3], double r[3][3])
{
    double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0])
            + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    r[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) / det; r[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det;
    r[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det; r[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) / det;
    r[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det; r[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det;
    r[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) / det; r[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det;
    r[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det;
}

/* ---------------------------------------------------------------- the JPEG's as-shot levels */

static int g_decipher[256], g_decipher_ready;

static void decipher_init(void)
{
    int i;
    if (g_decipher_ready) return;
    for (i = 0; i < 256; i++) g_decipher[i] = i;
    for (i = 0; i < 249; i++) g_decipher[(i * i * i) % 249] = i;
    g_decipher_ready = 1;
}

static int u16(const unsigned char *b, long o) { return b[o] | (b[o + 1] << 8); }
static int u16be(const unsigned char *b, long o) { return (b[o] << 8) | b[o + 1]; }
static long u32(const unsigned char *b, long o) { return (long)((unsigned long)u16(b, o) | ((unsigned long)u16(b, o + 2) << 16)); }
static int u16d(const unsigned char *b, long o) { return g_decipher[b[o]] | (g_decipher[b[o + 1]] << 8); }

/* R, G, B as-shot white balance levels from an a7R II JPEG: 1 if found. Bounds are checked against the bytes read,
 * where Java relied on exceptions (any of which also meant "none"). */
int filmlut_wb_levels(const char *path, int lv[3])
{
    FILE *f = fopen(path, "rb");
    unsigned char *b;
    long n, i, app1 = -1, t, ifd0, exif = -1, mn = -1, ifd, k, cnt;
    int ok = 0, model_ok = 0;
    if (!f) return 0;
    b = (unsigned char *)malloc(256 * 1024);
    if (!b) { fclose(f); return 0; }
    n = (long)fread(b, 1, 256 * 1024, f);
    fclose(f);
    decipher_init();
#define IN(o, len) ((o) >= 0 && (o) + (len) <= n)
    for (i = 2; i + 10 < n; ) {                                  /* walk the JPEG segments to APP1 "Exif" */
        int marker, len;
        if (b[i] != 0xFF) goto done;
        marker = b[i + 1]; len = u16be(b, i + 2);
        if (marker == 0xE1 && b[i + 4] == 'E' && b[i + 5] == 'x' && b[i + 6] == 'i' && b[i + 7] == 'f') { app1 = i + 10; break; }
        if (marker == 0xDA) goto done;
        i += 2 + len;
    }
    if (app1 < 0) goto done;
    t = app1;                                                    /* TIFF header: offsets are relative to it */
    if (!IN(t, 8) || b[t] != 'I') goto done;                     /* Sony writes little-endian */
    ifd0 = t + u32(b, t + 4);
    if (!IN(ifd0, 2)) goto done;
    for (k = 0, cnt = u16(b, ifd0); k < cnt; k++) {
        long e = ifd0 + 2 + 12 * k;
        int tag;
        if (!IN(e, 12)) goto done;
        tag = u16(b, e);
        if (tag == 0x0110) {                                     /* Model, compared as Java's trimmed ASCII */
            long o = t + u32(b, e + 8), len = u32(b, e + 4), j, s = 0;
            char m[64];
            for (j = 0; j < len && o + j < n && o + j >= 0 && b[o + j] != 0 && s < 63; j++) m[s++] = (char)b[o + j];
            m[s] = 0;
            while (s > 0 && (unsigned char)m[s - 1] <= ' ') m[--s] = 0;
            { char *p = m; while (*p && (unsigned char)*p <= ' ') p++; model_ok = !strcmp(p, "ILCE-7RM2"); }
        }
        if (tag == 0x8769) exif = t + u32(b, e + 8);
    }
    if (!model_ok || exif < 0 || !IN(exif, 2)) goto done;        /* other bodies: layout not known */
    for (k = 0, cnt = u16(b, exif); k < cnt; k++) {
        long e = exif + 2 + 12 * k;
        if (!IN(e, 12)) goto done;
        if (u16(b, e) == 0x927C) mn = t + u32(b, e + 8);
    }
    if (mn < 0 || mn + 14 > n) goto done;
    ifd = (b[mn] == 'S' && b[mn + 1] == 'O' && b[mn + 2] == 'N' && b[mn + 3] == 'Y') ? mn + 12 : mn;
    for (k = 0, cnt = u16(b, ifd); k < cnt; k++) {
        long e = ifd + 2 + 12 * k, c, off;
        int r, g, bl;
        if (!IN(e, 12)) goto done;
        if (u16(b, e) != 0x9408) continue;
        c = u32(b, e + 4); off = t + u32(b, e + 8);
        if (c < 704 || off < 0 || off + 704 > n) goto done;
        r = u16d(b, off + 698); g = u16d(b, off + 700); bl = u16d(b, off + 702);
        /* plausible as-shot multipliers (G ~1024): R/G and B/G between 0.6 and 5 */
        if (g < 256 || g > 8192 || r < 0.6 * g || r > 5 * g || bl < 0.6 * g || bl > 5 * g) goto done;
        lv[0] = r; lv[1] = g; lv[2] = bl; ok = 1;
        goto done;
    }
#undef IN
done:
    free(b);
    return ok;
}

/* ---------------------------------------------------------------- colour */

static void cct_xy(double T, double *x, double *y)
{
    if (T < 4000) {
        *x = -0.2661239e9 / (T * T * T) - 0.2343589e6 / (T * T) + 0.8776956e3 / T + 0.179910;
        *y = -0.9549476 * *x * *x * *x - 1.37418593 * *x * *x + 2.09137015 * *x - 0.16748867;
    } else {
        *x = T <= 7000 ? -4.6070e9 / (T * T * T) + 2.9678e6 / (T * T) + 0.09911e3 / T + 0.244063
                       : -2.0064e9 / (T * T * T) + 1.9018e6 / (T * T) + 0.24748e3 / T + 0.237040;
        *y = -3.000 * *x * *x + 2.870 * *x - 0.275;
    }
}

/* Camera multipliers (G = 1) that make a light of T kelvin neutral. */
static void mult(double T, double out[3])
{
    double x, y, xyz[3], cam[3], m[3];
    int i;
    cct_xy(T, &x, &y);
    xyz[0] = x / y; xyz[1] = 1; xyz[2] = (1 - x - y) / y;
    mul_v(XYZ2CAM_7RM2, xyz, cam);
    for (i = 0; i < 3; i++) m[i] = 1 / cam[i];
    out[0] = m[0] / m[1]; out[1] = 1; out[2] = m[2] / m[1];
}

/* The kelvin whose multipliers are nearest these (log R/G, B/G). */
static double kelvin_of(const double m[3])
{
    double best = 5000, be = 1e9, T, k[3], e;
    for (T = 2000; T <= 12000; T += 25) {
        mult(T, k);
        e = sq(log(k[0] / m[0])) + sq(log(k[2] / m[2]));
        if (e < be) { be = e; best = T; }
    }
    return best;
}

static double tint_of(const double awb[3], double t_awb)
{
    double k[3];
    mult(t_awb, k);
    return (log(awb[0] / k[0]) + log(awb[2] / k[2])) / 2 - TINT_ZERO;
}

static double spike_weight(double tint) { double t = clamp01((tint - 0.07) / 0.05); return t * t * (3 - 2 * t); }
static double lamp_weight(double camera_k) { double t = clamp01((5200 - camera_k) / 1000); return t * t * (3 - 2 * t); }

static void shift(double from, double to, double red_push, double tint, double out[3][3])
{
    double cam_rgb[3][3], rgb_cam[3][3], a[3], b[3], t, d[3][3] = {{0}}, tmp[3][3], s;
    int i, j;
    mul_m(XYZ2CAM_7RM2, SRGB2XYZ, cam_rgb);
    for (i = 0; i < 3; i++) {                                    /* rows normalised to 1, as LibRaw does */
        s = cam_rgb[i][0] + cam_rgb[i][1] + cam_rgb[i][2];
        for (j = 0; j < 3; j++) cam_rgb[i][j] /= s;
    }
    inv_m(cam_rgb, rgb_cam);
    mult(from, a); mult(to, b);
    t = exp(-tint);
    d[0][0] = pow(b[0] / a[0], 1 + red_push / 2) * t;
    d[1][1] = 1;
    d[2][2] = pow(b[2] / a[2], 1 - red_push / 2) * t;
    mul_m(rgb_cam, d, tmp);
    mul_m(tmp, cam_rgb, out);
}

/* ---------------------------------------------------------------- folding the shift into the LUT */

static double g_lin[256];
static int g_lin_ready;

static double enc(double l)
{
    l = l < 0 ? 0 : l > 1 ? 1 : l;
    return l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1 / 2.4) - 0.055;
}

static void sample(const unsigned char *lut, int n, int hdr, double r, double g, double b, unsigned char *out)
{
    int r0 = (int)r < n - 2 ? (int)r : n - 2, g0 = (int)g < n - 2 ? (int)g : n - 2, b0 = (int)b < n - 2 ? (int)b : n - 2;
    double fr = r - r0, fg = g - g0, fb = b - b0, v, w;
    int c, db, dg, dr, q;
    for (c = 0; c < 3; c++) {
        v = 0;
        for (db = 0; db < 2; db++)
            for (dg = 0; dg < 2; dg++)
                for (dr = 0; dr < 2; dr++) {
                    w = (db == 1 ? fb : 1 - fb) * (dg == 1 ? fg : 1 - fg) * (dr == 1 ? fr : 1 - fr);
                    v += w * lut[hdr + 3 * (((b0 + db) * n + g0 + dg) * n + r0 + dr) + c];
                }
        q = (int)jround(v);
        out[c] = (unsigned char)(q < 0 ? 0 : q > 255 ? 255 : q);
    }
}

static unsigned char *fold(const unsigned char *lut, size_t len, double m[3][3])
{
    int n = lut[4], hdr = 5, bi, gi, ri, i;
    double step = 255.0 / (n - 1), r, g, bl, r2, g2, b2;
    unsigned char *out = (unsigned char *)malloc(len);
    if (!out) return NULL;
    if (!g_lin_ready) {
        for (i = 0; i < 256; i++) { double v = i / 255.0; g_lin[i] = v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); }
        g_lin_ready = 1;
    }
    memcpy(out, lut, len);                                       /* header (and anything after the cube) as it was */
    for (bi = 0; bi < n; bi++)
        for (gi = 0; gi < n; gi++)
            for (ri = 0; ri < n; ri++) {
                r = g_lin[(int)jround(ri * step)]; g = g_lin[(int)jround(gi * step)]; bl = g_lin[(int)jround(bi * step)];
                r2 = enc(m[0][0] * r + m[0][1] * g + m[0][2] * bl) * (n - 1);
                g2 = enc(m[1][0] * r + m[1][1] * g + m[1][2] * bl) * (n - 1);
                b2 = enc(m[2][0] * r + m[2][1] * g + m[2][2] * bl) * (n - 1);
                sample(lut, n, hdr, r2, g2, b2, out + hdr + 3 * ((bi * n + gi) * n + ri));
            }
    return out;
}

/* ---------------------------------------------------------------- the API (filmlut.h) */

int filmlut_film_k(const char *path, int wb, int wb_day)
{
    float ev;
    double t;
    if (wb_day <= 0 || wb_day == wb) return wb;
    if (!filmlut_photo_ev(path, &ev) || ev != ev) return wb;
    t = clamp01((ev - 8.0) / 1.5);
    t = t * t * (3 - 2 * t);
    return (int)jround(wb + (wb_day - wb) * t);
}

unsigned char *filmlut_film_balance(const unsigned char *lut, size_t lut_len, const char *path, int film_k,
                                    double share, double red_push, char *note, size_t note_len)
{
    int lv[3];
    double awb[3], t_awb, t_film, m_final, t_final, tint, keep, m[3][3];
    if (note && note_len) note[0] = 0;
    if (film_k <= 0 || !lut || lut_len < 5 || lut_len < 5 + 3 * (size_t)lut[4] * lut[4] * lut[4] || lut[4] < 2) return NULL;
    if (!filmlut_wb_levels(path, lv)) {
        if (note) snprintf(note, note_len, "film balance: no as-shot white balance in this photo (camera's kept)");
        return NULL;
    }
    awb[0] = lv[0] / (double)lv[1]; awb[1] = 1; awb[2] = lv[2] / (double)lv[1];
    t_awb = kelvin_of(awb);
    t_film = film_k - SCALE_K;
    m_final = 1e6 / t_film + share * (1e6 / t_awb - 1e6 / t_film);    /* mired: the lab's correction */
    t_final = 1e6 / m_final;
    tint = tint_of(awb, t_awb);
    keep = (1 - share < TINT_MAX ? 1 - share : TINT_MAX) * (tint > 0 ? tint : 0) * lamp_weight(t_awb + SCALE_K) * spike_weight(tint);
    shift(t_awb, t_final, red_push, keep, m);
    if (note) {
        char red[32] = "";
        if (red_push != 0) snprintf(red, sizeof red, ", red %+.0f%%", red_push * 100);
        snprintf(note, note_len, "film balance: auto %.0f K -> %.0f K (film %d K, lab %.0f%%%s), tint %+.3f kept %+.3f",
                 t_awb + SCALE_K, t_final + SCALE_K, film_k, share * 100, red, tint, keep);
    }
    return fold(lut, lut_len, m);
}
