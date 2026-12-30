#ifndef FILMLUT_H
#define FILMLUT_H
#include <stddef.h>

typedef struct {
    int n;
    const unsigned char *t;   /* n^3 * 3 bytes, red fastest */
    int idx[256];             /* lower grid index per 8-bit input */
    int frac[256];            /* 0..256 weight toward the next grid point */
    int roff[256], goff[256], boff[256];   /* idx * byte stride per axis (precomputed) */
    int mono;                 /* 1: a black and white look */
    int ir;                   /* 1: black and white infrared (Infrared: foliage light, blue sky dark) */
    int irc;                  /* 1: a colour infrared look (Aerochrome: mid-green foliage comes out red) */
    int gtab[3][256];         /* grain amplitude per output value and channel (filmlut_apply fills it) */
    struct lut_pack *pack;    /* 1.07: the look packed for speed during a conversion, else NULL */
} lut3d;

/* Stage timings of the last filmlut_apply(), for tuning (text, e.g. "cpus=4 dec=12.1s ..."). */
const char *filmlut_stats(void);

/* Parses a FLUT file (kept by reference). Returns 1 if valid. */
int filmlut_lut_init(lut3d *l, const unsigned char *lut_file, size_t lut_len);
void filmlut_lut_rgb(const lut3d *l, unsigned char *px, unsigned int count);
void filmlut_lut_argb(const lut3d *l, const int *src, int *dst, unsigned int count);

/* Adobe RGB photos (camera "Color Space: AdobeRGB", files named _DSC....JPG): the looks expect sRGB.
 * filmlut_is_adobe: 1 if the JPEG's EXIF says Adobe RGB. filmlut_lut_adobe: a malloc'd FLUT (same length)
 * that takes Adobe RGB input and gives what `lut_file` gives for the same colour in sRGB; NULL on error.
 * filmlut_apply does this itself, and marks the output as sRGB. */
int filmlut_is_adobe(const char *path);
unsigned char *filmlut_lut_adobe(const unsigned char *lut_file, size_t lut_len);

/* 0.74: the scene's exposure value at ISO 100 from the JPEG's EXIF (exposure time, f-number, ISO): 1 if found.
 * Night streets are EV 0-7, lit interiors 4-8, daylight 9.5 and up (the daylight filter of tungsten looks). */
int filmlut_photo_ev(const char *path, float *ev);

/* Applies a FLUT 3D LUT to in_path and writes out_path (via a .TMP file next to it).
 * Uses 4 threads. Returns 0 on success; otherwise writes a reason into msg.
 * Never modifies in_path. One conversion at a time. */
int filmlut_apply(const char *in_path, const char *out_path,
                  const unsigned char *lut_file, size_t lut_len,
                  int quality, char *msg, size_t msglen);

/* Progress of the running conversion, 0..1000, and a cancel request. */
int filmlut_progress(void);
void filmlut_cancel(void);

/* Fast small decode (DCT-scaled, box-filtered) into a malloc'd ARGB array that
 * fits max_w x max_h. Caller frees. NULL on error (reason in msg). */
/* Screen previews only (not the one made during a conversion): stop the decodes running now; they return NULL. */
void filmlut_preview_abort(void);
int *filmlut_preview_abortable(const char *path, int max_w, int max_h, int *out_w, int *out_h, char *msg, size_t msglen);
int *filmlut_preview(const char *path, int max_w, int max_h, int *out_w, int *out_h, char *msg, size_t msglen);

/* Decoder speed options for the full-size path: ifast = JDCT_IFAST IDCT, plain = no fancy
 * (smoothed) chroma upsampling. Default 0/0 = most accurate. */
void filmlut_set_decode_options(int ifast, int plain);

/* Output size in eighths of the original (8 = full size, 6 ~ 24 MP, 5 ~ 16 MP, 4 ~ 10.5 MP from 42 MP).
 * Done by libjpeg's DCT scaling while decoding, so every stage gets faster. */
void filmlut_set_scale(int eighths);

/* Film grain added after the LUT, 0 (off) .. 100 (heavy). Strongest in the lower mids and mids, softer in
 * the shadows, almost none in dense highlights (tones relative to the look's own black and white); soft
 * clumps rather than per-pixel noise. Deterministic per pixel position, so parallel and serial outputs
 * stay identical. */
void filmlut_set_grain(int strength);
/* Colour grain kept in the light tones, 0 (default fade) .. 100 (soft), for the next conversion (0.70). */
void filmlut_set_grain_top(int amount);
/* Grain size, % of the standard (50..200; 0 = 100), for the next conversion (0.72). */
void filmlut_set_grain_size(int pct);
void filmlut_set_grain_bw(int on);           /* 1.05: black-and-white grain on a colour look (looks.txt grain=bw) */
/* 0.75: the next conversions keep the centre 1/(pct/100) of the frame (Viewfinder: Frame lines); 100 or less = all. */
void filmlut_set_crop(int pct);
void filmlut_glow_start(const char *path);   /* 0.90: start this photo's halation map now (after the setters); the next apply takes it */
void filmlut_glow_start_for(const char *path, int bloom);   /* 1.08: bloom 1: for a black and white or colour infrared look (its glow map) */
void filmlut_glow_cancel(void);              /* ... or drop it */
void filmlut_set_format(int f);          /* 0.89: 0 35 mm, 1 4:3, 2 6x4.5, 3 6x6, 4 6x7, 5 6x9, 6 XPan */
/* 1.05: the part of path the next conversion keeps (with the format and Frame lines set now), as fractions of the
 * stored image (the preview's coordinates); 0 and the whole frame if it keeps it all. */
int filmlut_crop_window(const char *path, float *x, float *y, float *w, float *h);
void filmlut_set_description(const char *d);   /* 0.89: EXIF ImageDescription (the look), "" = leave */

/* Halation (CineStill-style red-orange glow around bright highlights), 0 (off) .. 100.
 * Black and white looks get a white glow from their own bright areas instead, and colour infrared looks
 * (Aerochrome) a pink one from their bright foliage. Uses a quick 1/8-scale pre-pass; deterministic. */
void filmlut_set_halation(int strength);
/* 1.09: added to a glow strength (here and in filmlut_preview_halation): CineStill 800T's ring, a tight glow that turns
 * red-orange outward, instead of the wider amber one. Ignored by the white and pink blooms. */
#define FILMLUT_GLOW_RING 256
/* 1.09: added as well (only with the ring): a redder rim round tubes, for 800T (50D's are more orange). */
#define FILMLUT_GLOW_RIM 512
#define FILMLUT_GLOW_FLAGS (FILMLUT_GLOW_RING | FILMLUT_GLOW_RIM)

/* Adds the glow (0..100) to a w x h ARGB preview of `path` that already has the look `lut_file` applied (the
 * look decides which glow), as the full conversion does (the halation map is cached for the last photo).
 * Returns 1 if applied. Preview thread only. */
int filmlut_preview_halation(const char *path, int *argb, int w, int h, int strength,
                             const unsigned char *lut_file, size_t lut_len);

/* Test only: 1 = no preview / thumbnail in the output. */
void filmlut_no_extras(int on);

/* Test only: 1 = always use the single-encoder pipeline (for comparisons). */
void filmlut_force_serial(int on);

/* Test only: single-threaded decode [+ LUT if l] [+ encode to out_path if set]. */
int filmlut_bench(const char *in_path, const lut3d *l, const char *out_path, char *msg, size_t msglen);

/* 1.05: White balance: Film (filmlut_balance.c, ported from the camera app's FilmBalance.java and Looks.filmK).
 * filmlut_film_k: the film's balance for this photo: wb, or towards wb_day in daylight (tungsten looks; from EXIF EV).
 * filmlut_film_balance: a malloc'd copy of the look (same length) with the film's cast put back, `share` of it taken
 * out as a lab scan would (0 = Film (full)), red_push as looks.txt's third white balance field / 100; NULL when the
 * photo has no a7R II as-shot white balance (the camera's is kept). note (optional) gets LOG.TXT's line.
 * filmlut_wb_levels: the a7R II's as-shot R, G, B levels from the JPEG's maker note; 1 if found. */
int filmlut_film_k(const char *path, int wb, int wb_day);
unsigned char *filmlut_film_balance(const unsigned char *lut, size_t lut_len, const char *path, int film_k,
                                    double share, double red_push, char *note, size_t note_len);
int filmlut_wb_levels(const char *path, int lv[3]);

#endif
