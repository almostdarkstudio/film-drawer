package dev.filmlut.app;

/** Bridge to libfilmlut.so (film-app/native). Methods are registered in JNI_OnLoad. */
public final class Native {
    public static final Throwable LOAD_ERROR;

    static {
        Throwable err = null;
        try {
            System.loadLibrary("filmlut");
        } catch (Throwable t) {
            err = t;
        }
        LOAD_ERROR = err;
    }

    private Native() {}

    /** Full-size conversion (4 threads). Returns null on success, otherwise the reason. One at a time. */
    public static native String apply(String inPath, String outPath, byte[] lut, int quality);

    /** Progress of the running conversion, 0..1000. */
    public static native int progress();

    /** Film grain for the next conversion, 0 (off) .. 100. */
    public static native void setGrain(int strength);

    /** Colour grain kept in light tones for the next conversion, 0 (default fade) .. 100 (soft): fast and pastel stocks. */
    public static native void setGrainTop(int amount);

    /** 0.75: the next conversions keep the centre 1/(pct/100) of the frame (Viewfinder: Frame lines, 140); 0 = all. */
    public static native void setCrop(int pct);
    /** 0.89: Format: 0 35 mm (whole frame), 1 4:3, 2 6x4.5, 3 6x6, 4 6x7, 5 6x9, 6 XPan (MainActivity.FORMAT_NAMES). */
    public static native void setFormat(int format);
    /** 0.90: starts this photo's glow map now (after setHalation and setFormat); the next apply() of it takes it.
     *  bloom (1.08): for a black and white look or Aerochrome, whose glow comes from another map. */
    public static native void glowStart(String path, boolean bloom);
    public static native void glowCancel();
    /** 0.89: written into the converted photo's EXIF description (the look); "" leaves the camera's. Max 31 characters. */
    public static native void setDescription(String d);

    /** Grain size for the next conversion, % of the standard (50..200; 0 = 100). */
    public static native void setGrainSize(int pct);
    /** 1.05: black-and-white grain on a colour look (looks.txt field 12 "grain=bw": Colour Ortho). */
    public static native void setGrainBw(boolean on);

    /** Halation (CineStill glow around light sources) for the next conversion, 0 (off) .. 100. */
    public static native void setHalation(int strength);

    /** 1.09: added to a glow strength (setHalation, previewHalation, zoomLoad): CineStill 800T's and 50D's ring (FILMLUT_GLOW_RING). */
    public static final int GLOW_RING = 256;
    /** 1.09: added with the ring: 800T's redder rim round tubes (FILMLUT_GLOW_RIM). */
    public static final int GLOW_RIM = 512;

    /** Stage timings of the last conversion (for LOG.TXT). */
    public static native String stats();

    /** Asks the running conversion to stop (it then deletes its temp file). */
    public static native void cancel();

    /** Stops the preview() decodes running now (they return null). */
    public static native void previewAbort();

    /** Small decode that fits maxW x maxH: [w, h, argb...], or null. */
    public static native int[] preview(String path, int maxW, int maxH);

    /**
     * 1.01, the zoomed view, kept in native memory: decodes `path` to fit maxW x maxH, applies `lut` (null: as is) and
     * the glow (glow > 0, from glowPath, the original photo). Returns [w, h], or null. One image at a time.
     */
    public static native int[] zoomLoad(String path, int maxW, int maxH, byte[] lut, String glowPath, int glow);

    /** A w x h rectangle at (x, y) of the zoomLoad image: [w, h, argb...], or null. */
    public static native int[] zoomCrop(int x, int y, int w, int h);

    /** Frees the zoomLoad image. */
    public static native void zoomFree();

    /**
     * Adds the glow (0..100) to a w x h ARGB preview of `path` (px[offset..]) that already has the look
     * `lut` applied, as the full conversion does: halation (map cached for the last photo), or for black
     * and white and colour infrared looks a bloom from their own bright areas. Preview thread only.
     */
    public static native boolean previewHalation(String path, int[] px, int offset, int w, int h, int strength, byte[] lut);

    /** The photo's scene exposure value at ISO 100 from its EXIF, or NaN (0.74: the daylight filter of tungsten looks). */
    public static native float photoEv(String path);

    /** True if the photo is Adobe RGB (apply() handles that itself; previews use adobeLut). */
    public static native boolean isAdobe(String path);

    /** The LUT for Adobe RGB input, or null. */
    public static native byte[] adobeLut(byte[] lut);

    /** Applies a LUT to ARGB pixels src[offset..offset+count) into dst. */
    public static native boolean lutArgb(int[] src, int[] dst, int offset, int count, byte[] lut);
}
