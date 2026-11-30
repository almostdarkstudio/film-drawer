package dev.filmlut.app;

/**
 * 0.75: a coloured filter on the lens for the black and white looks (Controls > B&W filter), as photographers use them:
 * yellow for a slightly darker sky, orange for a dark sky and smooth skin, red for a dramatic near-black sky and light
 * reds, green for lighter foliage and darker reds. The camera records colour, so the filter can act on it before the look
 * turns it to grey, as it does on the lens before the film.
 *
 * The look's LUT is rebuilt: each grid colour is taken to linear light, multiplied by the filter's transmission and by
 * the filter factor (found so that mid grey comes out of the look as before: the photographer opens up for the filter),
 * then looked up in the look itself. Plain Java (tested on the PC with BwFilterTest), no Android.
 */
public final class BwFilter {
    private BwFilter() {}

    public static final String[] NAMES = {"None", "Yellow (8)", "Orange (21)", "Red (25)", "Green (11)"};

    /**
     * Linear transmission per camera channel (R, G, B), after Kodak Wratten 8 / 21 / 25 / 11 against the sensor's
     * channels (which overlap: a red filter leaves a little green, a yellow one a third of the blue).
     */
    private static final double[][] T = {
            {1, 1, 1},
            {1.00, 0.92, 0.30},
            {1.00, 0.55, 0.06},
            {1.00, 0.15, 0.02},
            {0.40, 1.00, 0.45},
    };

    /** How much further apart colours are taken before the filter (see apply). */
    private static final double SEP = 2.0;

    /** A black and white look (every entry neutral). */
    public static boolean isMono(byte[] lut) {
        for (int v = 5; v + 2 < lut.length; v += 3)
            if (lut[v] != lut[v + 1] || lut[v] != lut[v + 2]) return false;
        return true;
    }

    /**
     * Does this filter change this look? Black and white looks. Infrared (Kodak HIE through an R72, the full infrared
     * effect) takes the warm filters the other way: HIE was most often shot through a red 25, which lets visible light in
     * too, so red, orange and yellow give progressively less of the infrared effect; green was never used on it.
     */
    public static boolean applies(int filter, String lookId, byte[] lut) {
        if (filter <= 0 || filter >= NAMES.length || !isMono(lut)) return false;
        return !isInfrared(lookId) || IR_SHARE[filter] < 1;
    }

    public static boolean isInfrared(String lookId) { return "infrared".equals(lookId); }

    /** Infrared: the share of the light that is infrared through each filter (the rest visible, through the filter). */
    private static final double[] IR_SHARE = {1, 0.30, 0.45, 0.60, 1};

    /** HIE's visible sensitivity: blue and red, little green (its gap), against the camera's R, G, B. */
    private static final double[] HIE_VIS = {0.45, 0.15, 0.40};

    private static double toLin(double v) { return v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); }
    private static double toSrgb(double v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * Math.pow(v, 1 / 2.4) - 0.055; }

    /** The look's output (channel 0, 0..255) for an sRGB colour 0..1, trilinear. */
    private static double sample(byte[] lut, int n, double r, double g, double b) {
        double fr = clamp(r) * (n - 1), fg = clamp(g) * (n - 1), fb = clamp(b) * (n - 1);
        int r0 = Math.min((int) fr, n - 2), g0 = Math.min((int) fg, n - 2), b0 = Math.min((int) fb, n - 2);
        double wr = fr - r0, wg = fg - g0, wb = fb - b0, out = 0;
        for (int db = 0; db < 2; db++)
            for (int dg = 0; dg < 2; dg++)
                for (int dr = 0; dr < 2; dr++) {
                    double w = (dr == 1 ? wr : 1 - wr) * (dg == 1 ? wg : 1 - wg) * (db == 1 ? wb : 1 - wb);
                    if (w == 0) continue;
                    out += w * (lut[5 + (((b0 + db) * n + g0 + dg) * n + r0 + dr) * 3] & 0xFF);
                }
        return out;
    }

    /** The sRGB grey (0..1) the non-decreasing curve nx maps to o. */
    private static double inverse(double[] nx, double o) {
        int lo = 0, hi = nx.length - 1;
        if (o <= nx[lo]) return 0;
        if (o >= nx[hi]) return 1;
        while (hi - lo > 1) { int m = (lo + hi) >>> 1; if (nx[m] < o) lo = m; else hi = m; }
        double f = nx[hi] > nx[lo] ? (o - nx[lo]) / (nx[hi] - nx[lo]) : 0;
        return (lo + f) / (nx.length - 1);
    }

    /** Solves A x = y (3 x 3, Cramer); equal weights if singular. */
    private static double[] solve3(double[][] A, double[] y) {
        double d = det(A[0], A[1], A[2]);
        if (Math.abs(d) < 1e-12) return new double[] {1 / 3.0, 1 / 3.0, 1 / 3.0};
        double[] x = new double[3];
        for (int c = 0; c < 3; c++) {
            double[][] B = {A[0].clone(), A[1].clone(), A[2].clone()};
            for (int r = 0; r < 3; r++) B[r][c] = y[r];
            x[c] = det(B[0], B[1], B[2]) / d;
        }
        return x;
    }

    private static double det(double[] a, double[] b, double[] c) {
        return a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0]);
    }

    private static double clamp(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

    /** The look as seen through the filter (a new LUT), or the same LUT when the filter does not apply. */
    public static byte[] apply(byte[] lut, int filter, String lookId) {
        if (filter <= 0 || filter >= NAMES.length || lut.length < 6) return lut;
        boolean ir = isInfrared(lookId);
        if (ir && IR_SHARE[filter] >= 1) return lut;
        int n = lut[4] & 0xFF;
        if (lut.length < 5 + n * n * n * 3) return lut;
        double[] t = T[filter];
        // The look's grey curve (sRGB grey in -> grey out), made non-decreasing, and its inverse.
        final int M = 1024;
        double[] nx = new double[M + 1];
        for (int i = 0; i <= M; i++) {
            double v = i / (double) M;
            nx[i] = Math.max(i > 0 ? nx[i - 1] : 0, sample(lut, n, v, v, v));
        }
        double[] lin = new double[n];
        for (int i = 0; i < n; i++) lin[i] = toLin(i / (double) (n - 1));
        // The film's own sensitivity to the camera's R, G and B (Tri-X leans blue, like the real film): fitted from the look,
        // the linear light each entry's grey stands for against its colour (least squares, entries not at black or white).
        double[][] A = new double[3][3];
        double[] y = new double[3];
        for (int bi = 0; bi < n; bi++)
            for (int gi = 0; gi < n; gi++)
                for (int ri = 0; ri < n; ri++) {
                    double o = lut[5 + ((bi * n + gi) * n + ri) * 3] & 0xFF;
                    if (o <= nx[0] + 3 || o >= nx[M] - 3) continue;
                    double e = toLin(inverse(nx, o));
                    double[] x = {lin[ri], lin[gi], lin[bi]};
                    for (int i = 0; i < 3; i++) {
                        y[i] += x[i] * e;
                        for (int j = 0; j < 3; j++) A[i][j] += x[i] * x[j];
                    }
                }
        double[] w = ir ? HIE_VIS.clone() : solve3(A, y);   // infrared: its visible part is HIE's, not the fitted IR mix
        double ws = 0;
        for (int i = 0; i < 3; i++) { w[i] = Math.max(0.01, w[i]); ws += w[i]; }
        for (int i = 0; i < 3; i++) w[i] /= ws;
        // Filter factor: the photographer opens up so a grey gets the same light as without the filter.
        double k = 1 / (w[0] * t[0] + w[1] * t[1] + w[2] * t[2]);
        byte[] out = lut.clone();
        for (int bi = 0; bi < n; bi++)
            for (int gi = 0; gi < n; gi++)
                for (int ri = 0; ri < n; ri++) {
                    // The sensor's channels overlap (its "red" holds some of a blue sky's light, which a red filter stops
                    // before the film): colours are separated first, SEP times further from their grey, so a filter acts
                    // as on film (first try without: a red filter left a pale sky lighter than orange did). Greys as before.
                    double l = w[0] * lin[ri] + w[1] * lin[gi] + w[2] * lin[bi];
                    double r = Math.max(0, l + (lin[ri] - l) * SEP), g = Math.max(0, l + (lin[gi] - l) * SEP), b = Math.max(0, l + (lin[bi] - l) * SEP);
                    // The light the film gets through the filter, one number, then the look's grey curve: fed to the look as
                    // a colour, a red the camera had clipped came out darker through a red filter (no channel could rise).
                    double e = k * (w[0] * t[0] * r + w[1] * t[1] * g + w[2] * t[2] * b);
                    if (ir) {   // infrared: the look's own (infrared) light, mixed with the visible light the filter lets in
                        double a = IR_SHARE[filter];
                        double eir = toLin(inverse(nx, lut[5 + ((bi * n + gi) * n + ri) * 3] & 0xFF));
                        e = a * eir + (1 - a) * e;
                    }
                    double sv = toSrgb(Math.min(1, e)) * M;
                    int i0 = Math.min((int) sv, M - 1);
                    double v = nx[i0] + (nx[i0 + 1] - nx[i0]) * (sv - i0);
                    byte o = (byte) Math.max(0, Math.min(255, (int) Math.round(v)));
                    int p = 5 + ((bi * n + gi) * n + ri) * 3;
                    out[p] = out[p + 1] = out[p + 2] = o;
                }
        return out;
    }
}
