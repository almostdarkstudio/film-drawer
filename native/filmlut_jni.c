/* JNI bridge. The Java class is chosen at build time (-DFILMLUT_JNI_CLASS="pkg/Native"):
 *
 *   static native String apply(String in, String out, byte[] lut, int quality); // null = OK
 *   static native int    progress();                                            // 0..1000
 *   static native void   cancel();
 *   static native int[]  preview(String path, int maxW, int maxH);  // [w, h, argb...] or null
 *   static native boolean lutArgb(int[] src, int[] dst, int offset, int count, byte[] lut);
 *   static native int[]  zoomLoad(String path, int maxW, int maxH, byte[] lut, String glowPath, int glow); // [w, h]
 *   static native int[]  zoomCrop(int x, int y, int w, int h);       // [w, h, argb...] or null
 *   static native void   zoomFree();
 */
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "filmlut.h"

#ifndef FILMLUT_JNI_CLASS
#error "define FILMLUT_JNI_CLASS, e.g. -DFILMLUT_JNI_CLASS=\"dev/filmlut/app/Native\""
#endif

static unsigned char *copy_bytes(JNIEnv *env, jbyteArray a, jsize *len)
{
    unsigned char *buf;
    *len = (*env)->GetArrayLength(env, a);
    buf = (unsigned char *)malloc(*len > 0 ? *len : 1);
    if (buf) (*env)->GetByteArrayRegion(env, a, 0, *len, (jbyte *)buf);
    return buf;
}

static jstring j_apply(JNIEnv *env, jclass cls, jstring jin, jstring jout, jbyteArray jlut, jint quality)
{
    char msg[256];
    const char *in = (*env)->GetStringUTFChars(env, jin, NULL);
    const char *out = (*env)->GetStringUTFChars(env, jout, NULL);
    jsize len;
    unsigned char *lut = copy_bytes(env, jlut, &len);
    int rc;
    (void)cls;
    if (!lut) {
        rc = 9; snprintf(msg, sizeof msg, "out of memory");
    } else {
        rc = filmlut_apply(in, out, lut, (size_t)len, quality, msg, sizeof msg);
        free(lut);
    }
    (*env)->ReleaseStringUTFChars(env, jin, in);
    (*env)->ReleaseStringUTFChars(env, jout, out);
    return rc == 0 ? NULL : (*env)->NewStringUTF(env, msg);
}

static jint j_progress(JNIEnv *env, jclass cls) { (void)env; (void)cls; return filmlut_progress(); }
static jstring j_stats(JNIEnv *env, jclass cls) { (void)cls; return (*env)->NewStringUTF(env, filmlut_stats()); }
static void j_preview_abort(JNIEnv *env, jclass cls) { (void)env; (void)cls; filmlut_preview_abort(); }
static void j_cancel(JNIEnv *env, jclass cls) { (void)env; (void)cls; filmlut_cancel(); }
static void j_set_grain(JNIEnv *env, jclass cls, jint g) { (void)env; (void)cls; filmlut_set_grain(g); }
static void j_set_grain_top(JNIEnv *env, jclass cls, jint g) { (void)env; (void)cls; filmlut_set_grain_top(g); }
static void j_set_grain_size(JNIEnv *env, jclass cls, jint g) { (void)env; (void)cls; filmlut_set_grain_size(g); }
static void j_set_grain_bw(JNIEnv *env, jclass cls, jboolean on) { (void)env; (void)cls; filmlut_set_grain_bw(on ? 1 : 0); }
static void j_set_crop(JNIEnv *env, jclass cls, jint g) { (void)env; (void)cls; filmlut_set_crop(g); }
static void j_set_format(JNIEnv *env, jclass cls, jint f) { (void)env; (void)cls; filmlut_set_format(f); }   /* 0.89 */
static void j_set_description(JNIEnv *env, jclass cls, jstring jd)                                          /* 0.89 */
{
    const char *d = jd ? (*env)->GetStringUTFChars(env, jd, NULL) : NULL;
    (void)cls;
    filmlut_set_description(d ? d : "");
    if (d) (*env)->ReleaseStringUTFChars(env, jd, d);
}
static void j_set_halation(JNIEnv *env, jclass cls, jint h) { (void)env; (void)cls; filmlut_set_halation(h); }
static void j_glow_start(JNIEnv *env, jclass cls, jstring jp, jboolean bloom)                                               /* 0.90 */
{
    const char *p = jp ? (*env)->GetStringUTFChars(env, jp, NULL) : NULL;
    (void)cls;
    if (p) { filmlut_glow_start_for(p, bloom ? 1 : 0); (*env)->ReleaseStringUTFChars(env, jp, p); }
}
static void j_glow_cancel(JNIEnv *env, jclass cls) { (void)env; (void)cls; filmlut_glow_cancel(); }

static jintArray j_preview(JNIEnv *env, jclass cls, jstring jpath, jint max_w, jint max_h)
{
    char msg[256];
    const char *path = (*env)->GetStringUTFChars(env, jpath, NULL);
    int w = 0, h = 0;
    int *px = filmlut_preview_abortable(path, max_w, max_h, &w, &h, msg, sizeof msg);
    jintArray res = NULL;
    (void)cls;
    (*env)->ReleaseStringUTFChars(env, jpath, path);
    if (!px) return NULL;
    res = (*env)->NewIntArray(env, 2 + w * h);
    if (res) {
        jint wh[2];
        wh[0] = w; wh[1] = h;
        (*env)->SetIntArrayRegion(env, res, 0, 2, wh);
        (*env)->SetIntArrayRegion(env, res, 2, w * h, (const jint *)px);
    }
    free(px);
    return res;
}

/* 1.01: the zoomed view's image (1616 x 1080, ~7 MB) lives here, in native memory, not in the Java heap. The camera's
 * Java heap is 24 MB and never compacted: a 7 MB Java array per zoom (two with a look, until 1.00) next to the browse
 * previews ran it out ("Not enough memory to zoom"). Native memory has room (conversions use up to ~25 MB of it). Java
 * keeps only the 640 x 427 window it shows (~1 MB), cut here on every pan. One image at a time; the lock keeps a free
 * from the UI thread off a crop on the preview thread. */
static pthread_mutex_t g_zoom_lock = PTHREAD_MUTEX_INITIALIZER;
static int *g_zoom;
static int g_zoom_w, g_zoom_h;

static void zoom_free_locked(void) { free(g_zoom); g_zoom = NULL; g_zoom_w = g_zoom_h = 0; }

/* Decodes `path` to fit maxW x maxH, applies the LUT (if any) and the glow (strength > 0, worked out from glowPath, the
 * original photo, as the normal preview does), keeps it. Returns [w, h], or null if it could not be read. */
static jintArray j_zoom_load(JNIEnv *env, jclass cls, jstring jpath, jint max_w, jint max_h, jbyteArray jlut,
                             jstring jglow_path, jint glow)
{
    char msg[256];
    const char *path;
    int w = 0, h = 0, *px;
    jintArray res = NULL;
    (void)cls;
    pthread_mutex_lock(&g_zoom_lock);
    zoom_free_locked();                       /* the last one goes before the next is decoded */
    pthread_mutex_unlock(&g_zoom_lock);
    path = (*env)->GetStringUTFChars(env, jpath, NULL);
    px = filmlut_preview_abortable(path, max_w, max_h, &w, &h, msg, sizeof msg);
    (*env)->ReleaseStringUTFChars(env, jpath, path);
    if (!px) return NULL;
    if (jlut) {
        jsize len;
        unsigned char *lutbuf = copy_bytes(env, jlut, &len);
        lut3d lut;
        int ok = lutbuf && filmlut_lut_init(&lut, lutbuf, (size_t)len);
        if (ok) {
            filmlut_lut_argb(&lut, px, px, (unsigned int)(w * h));   /* per pixel: in place is fine */
            if (glow > 0 && jglow_path) {
                const char *gp = (*env)->GetStringUTFChars(env, jglow_path, NULL);
                if (gp) {
                    filmlut_preview_halation(gp, px, w, h, glow, lutbuf, (size_t)len);
                    (*env)->ReleaseStringUTFChars(env, jglow_path, gp);
                }
            }
        }
        free(lutbuf);
        if (!ok) { free(px); return NULL; }
    }
    pthread_mutex_lock(&g_zoom_lock);
    zoom_free_locked();
    g_zoom = px; g_zoom_w = w; g_zoom_h = h;
    pthread_mutex_unlock(&g_zoom_lock);
    res = (*env)->NewIntArray(env, 2);
    if (res) {
        jint wh[2];
        wh[0] = w; wh[1] = h;
        (*env)->SetIntArrayRegion(env, res, 0, 2, wh);
    }
    return res;
}

/* The w x h rectangle at (x, y) of the kept image: [w, h, argb...], or null if there is none or it does not fit. */
static jintArray j_zoom_crop(JNIEnv *env, jclass cls, jint x, jint y, jint w, jint h)
{
    jintArray res = NULL;
    jint wh[2];
    int r;
    (void)cls;
    if (w <= 0 || h <= 0 || x < 0 || y < 0) return NULL;
    res = (*env)->NewIntArray(env, 2 + w * h);
    if (!res) return NULL;                    /* OutOfMemoryError pending: the caller's catch reports it */
    pthread_mutex_lock(&g_zoom_lock);
    if (!g_zoom || x + w > g_zoom_w || y + h > g_zoom_h) {
        pthread_mutex_unlock(&g_zoom_lock);
        (*env)->DeleteLocalRef(env, res);
        return NULL;
    }
    for (r = 0; r < h; r++)
        (*env)->SetIntArrayRegion(env, res, 2 + r * w, w, (const jint *)g_zoom + (size_t)(y + r) * g_zoom_w + x);
    pthread_mutex_unlock(&g_zoom_lock);
    wh[0] = w; wh[1] = h;
    (*env)->SetIntArrayRegion(env, res, 0, 2, wh);
    return res;
}

static void j_zoom_free(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls;
    pthread_mutex_lock(&g_zoom_lock);
    zoom_free_locked();
    pthread_mutex_unlock(&g_zoom_lock);
}

static jboolean j_lut_argb(JNIEnv *env, jclass cls, jintArray jsrc, jintArray jdst, jint offset, jint count, jbyteArray jlut)
{
    jsize len;
    unsigned char *lutbuf;
    lut3d lut;
    jint *src, *dst;
    jboolean ok = JNI_FALSE;
    (void)cls;
    if (offset < 0 || count < 0 ||
        offset + count > (*env)->GetArrayLength(env, jsrc) || offset + count > (*env)->GetArrayLength(env, jdst))
        return JNI_FALSE;
    lutbuf = copy_bytes(env, jlut, &len);
    if (!lutbuf) return JNI_FALSE;
    if (filmlut_lut_init(&lut, lutbuf, (size_t)len)) {
        src = (*env)->GetIntArrayElements(env, jsrc, NULL);
        dst = (*env)->GetIntArrayElements(env, jdst, NULL);
        if (src && dst) {
            filmlut_lut_argb(&lut, (const int *)src + offset, (int *)dst + offset, (unsigned int)count);
            ok = JNI_TRUE;
        }
        if (src) (*env)->ReleaseIntArrayElements(env, jsrc, src, JNI_ABORT);
        if (dst) (*env)->ReleaseIntArrayElements(env, jdst, dst, 0);
    }
    free(lutbuf);
    return ok;
}

static jboolean j_preview_halation(JNIEnv *env, jclass cls, jstring jpath, jintArray jpx, jint offset, jint w, jint h,
                                   jint strength, jbyteArray jlut)
{
    const char *path;
    jint *px;
    jsize len = 0;
    unsigned char *lutbuf = NULL;
    int ok = 0;
    (void)cls;
    if (offset < 0 || w <= 0 || h <= 0 || offset + w * h > (*env)->GetArrayLength(env, jpx)) return JNI_FALSE;
    if (jlut) lutbuf = copy_bytes(env, jlut, &len);      /* the look: decides which glow (NULL: halation) */
    path = (*env)->GetStringUTFChars(env, jpath, NULL);
    px = (*env)->GetIntArrayElements(env, jpx, NULL);
    if (path && px) ok = filmlut_preview_halation(path, (int *)px + offset, w, h, strength, lutbuf, (size_t)len);
    if (px) (*env)->ReleaseIntArrayElements(env, jpx, px, ok ? 0 : JNI_ABORT);
    if (path) (*env)->ReleaseStringUTFChars(env, jpath, path);
    free(lutbuf);
    return ok ? JNI_TRUE : JNI_FALSE;
}

static jboolean j_is_adobe(JNIEnv *env, jclass cls, jstring jpath)
{
    const char *path = (*env)->GetStringUTFChars(env, jpath, NULL);
    int r = path ? filmlut_is_adobe(path) : 0;
    (void)cls;
    if (path) (*env)->ReleaseStringUTFChars(env, jpath, path);
    return r ? JNI_TRUE : JNI_FALSE;
}

/* 0.74: the photo's exposure value (EXIF), NaN if it has none */
static jfloat j_photo_ev(JNIEnv *env, jclass cls, jstring jpath)
{
    const char *path = (*env)->GetStringUTFChars(env, jpath, NULL);
    float ev = 0;
    int r = path ? filmlut_photo_ev(path, &ev) : 0;
    (void)cls;
    if (path) (*env)->ReleaseStringUTFChars(env, jpath, path);
    return r ? ev : (jfloat)(0.0 / 0.0);
}

static jbyteArray j_adobe_lut(JNIEnv *env, jclass cls, jbyteArray jlut)
{
    jsize len;
    unsigned char *lut = copy_bytes(env, jlut, &len), *out;
    jbyteArray res = NULL;
    (void)cls;
    if (!lut) return NULL;
    out = filmlut_lut_adobe(lut, (size_t)len);
    free(lut);
    if (!out) return NULL;
    if ((res = (*env)->NewByteArray(env, len)) != NULL) (*env)->SetByteArrayRegion(env, res, 0, len, (const jbyte *)out);
    free(out);
    return res;
}

static const JNINativeMethod methods[] = {
    { "isAdobe",  "(Ljava/lang/String;)Z",                                       (void *)j_is_adobe },
    { "photoEv",  "(Ljava/lang/String;)F",                                       (void *)j_photo_ev },
    { "adobeLut", "([B)[B",                                                      (void *)j_adobe_lut },
    { "apply",    "(Ljava/lang/String;Ljava/lang/String;[BI)Ljava/lang/String;", (void *)j_apply },
    { "progress", "()I",                                                         (void *)j_progress },
    { "stats",    "()Ljava/lang/String;",                                        (void *)j_stats },
    { "cancel",   "()V",                                                         (void *)j_cancel },
    { "setGrain", "(I)V",                                                        (void *)j_set_grain },
    { "setGrainTop", "(I)V",                                                     (void *)j_set_grain_top },
    { "setGrainSize", "(I)V",                                                    (void *)j_set_grain_size },
    { "setGrainBw", "(Z)V",                                                      (void *)j_set_grain_bw },
    { "setCrop",  "(I)V",                                                        (void *)j_set_crop },
    { "glowStart", "(Ljava/lang/String;Z)V",                                    (void *)j_glow_start },
    { "glowCancel", "()V",                                                      (void *)j_glow_cancel },
    { "setFormat", "(I)V",                                                       (void *)j_set_format },
    { "setDescription", "(Ljava/lang/String;)V",                                (void *)j_set_description },
    { "setHalation", "(I)V",                                                     (void *)j_set_halation },
    { "preview",  "(Ljava/lang/String;II)[I",                                    (void *)j_preview },
    { "previewAbort", "()V",                                                     (void *)j_preview_abort },
    { "previewHalation", "(Ljava/lang/String;[IIIII[B)Z",                        (void *)j_preview_halation },
    { "lutArgb",  "([I[III[B)Z",                                                 (void *)j_lut_argb },
    { "zoomLoad", "(Ljava/lang/String;II[BLjava/lang/String;I)[I",                (void *)j_zoom_load },
    { "zoomCrop", "(IIII)[I",                                                    (void *)j_zoom_crop },
    { "zoomFree", "()V",                                                         (void *)j_zoom_free },
};

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved)
{
    JNIEnv *env;
    jclass cls;
    (void)reserved;
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_4) != JNI_OK) return -1;
    cls = (*env)->FindClass(env, FILMLUT_JNI_CLASS);
    if (!cls) return -1;
    if ((*env)->RegisterNatives(env, cls, methods, sizeof methods / sizeof methods[0]) != 0) return -1;
    return JNI_VERSION_1_4;
}
