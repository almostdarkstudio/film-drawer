/* Browser bridge (Film Drawer Darkroom): the same engine as the camera, compiled by Emscripten.
 * Plays the part filmlut_jni.c plays on the camera: it only passes calls through.
 * Photos live in Emscripten's in-memory file system: the page writes /in/<name>.jpg, calls fd_apply,
 * reads /out/<name>.jpg back and deletes both. Nothing leaves the browser.
 * The filmlut_set_* setters and filmlut_progress/cancel are exported as they are (see build-web.sh). */
#include <emscripten/emscripten.h>
#include <stdlib.h>
#include <string.h>
#include "../filmlut.h"

static char g_msg[256];

/* Converts in_path to out_path with the look (a FLUT file in memory). Returns "" on success, else the reason. */
EMSCRIPTEN_KEEPALIVE const char *fd_apply(const char *in_path, const char *out_path,
                                          const unsigned char *lut, int lut_len, int quality)
{
    g_msg[0] = 0;
    if (filmlut_apply(in_path, out_path, lut, (size_t)lut_len, quality, g_msg, sizeof g_msg) != 0 && !g_msg[0])
        strcpy(g_msg, "conversion failed");
    return g_msg;
}

/* A small preview of path with the look applied (lut NULL: as shot) and the glow (0..100).
 * Returns a malloc'd [w, h, argb...] array (free with fd_free), or NULL (reason: fd_message). */
EMSCRIPTEN_KEEPALIVE int *fd_preview(const char *path, int max_w, int max_h,
                                     const unsigned char *lut, int lut_len, int glow)
{
    int w = 0, h = 0, *px, *out;
    g_msg[0] = 0;
    px = filmlut_preview(path, max_w, max_h, &w, &h, g_msg, sizeof g_msg);
    if (!px) return NULL;
    out = (int *)malloc(((size_t)w * h + 2) * sizeof(int));
    if (!out) { free(px); strcpy(g_msg, "out of memory"); return NULL; }
    out[0] = w; out[1] = h;
    memcpy(out + 2, px, (size_t)w * h * sizeof(int));
    free(px);
    if (lut) {
        lut3d l;
        if (!filmlut_lut_init(&l, lut, (size_t)lut_len)) { free(out); strcpy(g_msg, "bad look file"); return NULL; }
        filmlut_lut_argb(&l, out + 2, out + 2, (unsigned)(w * h));
        if (glow > 0) filmlut_preview_halation(path, out + 2, w, h, glow, lut, (size_t)lut_len);
    }
    return out;
}

/* Adobe RGB photos: the look as it must be given for them (malloc'd, same length; free with fd_free), or NULL. */
EMSCRIPTEN_KEEPALIVE unsigned char *fd_adobe_lut(const char *path, const unsigned char *lut, int lut_len)
{
    return filmlut_is_adobe(path) ? filmlut_lut_adobe(lut, (size_t)lut_len) : NULL;
}

/* The crop for `format` (0..6) as [x, y, w, h] fractions of the stored image, in a static buffer. */
EMSCRIPTEN_KEEPALIVE float *fd_crop_window(const char *path, int format)
{
    static float r[4];
    filmlut_set_format(format);
    filmlut_crop_window(path, &r[0], &r[1], &r[2], &r[3]);
    return r;
}

/* Film white balance: the look for this photo (malloc'd, same length; free with fd_free), or NULL = the look as it
 * is (no a7R II white balance in the photo, or the look keeps the camera's). mode: 1 Film (lab scan), 2 Film (full).
 * wb, wb_share, wb_red, wb_day: looks.txt's white balance field. The note is left in fd_message. */
EMSCRIPTEN_KEEPALIVE unsigned char *fd_film_balance(const char *path, const unsigned char *lut, int lut_len, int mode,
                                                    int wb, int wb_share, int wb_red, int wb_day)
{
    g_msg[0] = 0;
    if (mode <= 0 || wb <= 0) return NULL;
    return filmlut_film_balance(lut, (size_t)lut_len, path, filmlut_film_k(path, wb, wb_day),
                                mode == 1 ? wb_share / 100.0 : 0, wb_red / 100.0, g_msg, sizeof g_msg);
}

EMSCRIPTEN_KEEPALIVE const char *fd_message(void) { return g_msg; }
EMSCRIPTEN_KEEPALIVE void fd_free(void *p) { free(p); }
