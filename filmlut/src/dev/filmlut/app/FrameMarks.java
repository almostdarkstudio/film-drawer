package dev.filmlut.app;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.View;

/**
 * 0.75: Controls > Viewfinder: Corner marks. Four thin L-shaped marks just inside the picture's corners, ticks at the
 * thirds and a small centre cross, as on a ground glass screen; drawn once over the live view (no blending per frame, so the preview keeps its frame rate).
 * Clean (no marks) is the default: the preview is for judging the look, and nothing drawn on it should suggest
 * something the photo will not have (outside review of the mock-ups: no vignette, no texture, no ornamental prism).
 */
final class FrameMarks extends View {
    private static final int WHITE = 0xFFE8E8E8, DARK = 0xFF101010;
    private final Paint paint = new Paint();
    private final Focus.BoxView box;              // its aspect (3:2 or 16:9): the picture's place on the screen

    private int mode = 1;                         // 1 corner marks, 2 frame lines (MainActivity.CROP_PCT)
    private static final int LINES = 0xFFFFECBE;                      // a Leica's warm bright lines

    void setMode(int m) { if (m != mode) { mode = m; invalidate(); } }

    /** 0.89: MENU > Format: long / short side of the format the photo is cut to (0 = the whole frame). */
    private float format;
    private static final int SHADE = 0x8C000000;                      // what the format cuts away: dimmed, still visible
    void setFormat(float r) { if (r != format) { format = r; invalidate(); } }

    FrameMarks(Context c, Focus.BoxView box) {
        super(c);
        this.box = box;
        box.marks = this;
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeCap(Paint.Cap.SQUARE);
    }

    @Override
    protected void onDraw(Canvas c) {
        // 0.76: the camera draws its live picture from the top of the screen (3:2: 640x427 of 640x480), with its black
        // strip at the bottom only (the user, on the camera: frame lines "near the bottom", the rounded corners under the
        // top bar, "a full-width strip" of black at the bottom). Centred, everything sat 27 px low.
        float w = getWidth(), h = w / box.aspect, x0 = 0, y0 = 0;
        if (h > getHeight()) { h = getHeight(); w = h * box.aspect; x0 = (getWidth() - w) / 2; }
        // 0.89: a Format: its frame, centred, long side along the picture's; what it cuts away is shaded
        float fx = x0, fy = y0, fw = w, fh = h;
        if (format > 0) {
            if (w / h > format) fw = h * format; else fh = w / format;
            fx = x0 + (w - fw) / 2; fy = y0 + (h - fh) / 2;
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(SHADE);
            if (fx > x0) { c.drawRect(x0, y0, fx, y0 + h, paint); c.drawRect(fx + fw, y0, x0 + w, y0 + h, paint); }
            if (fy > y0) { c.drawRect(fx, y0, fx + fw, fy, paint); c.drawRect(fx, fy + fh, fx + fw, y0 + h, paint); }
            paint.setStyle(Paint.Style.STROKE);
        }
        if (mode == 2) { frameLines(c, x0, y0, w, h, fx, fy, fw, fh); return; }
        if (mode == 0) return;                      // Clean: the shade only
        float in = w * 0.07f, arm = w * 0.03f;     // 7% in from each edge, arms 3% of the width
        if (format > 0) { in = Math.min(fw * 0.07f, fh * 0.105f); arm = Math.min(fw, fh * 1.5f) * 0.03f; }   // a wide format: by its height
        float l = fx + in, r = fx + fw - in, t = fy + in, b = fy + fh - in;
        w = fw; h = fh; x0 = fx; y0 = fy;
        for (int pass = 0; pass < 2; pass++) {
            paint.setColor(pass == 0 ? DARK : WHITE);
            paint.setStrokeWidth(pass == 0 ? 4 : 2);
            mark(c, l, t, 1, 1, arm);
            mark(c, r, t, -1, 1, arm);
            mark(c, l, b, 1, -1, arm);
            mark(c, r, b, -1, -1, arm);
            // 0.75: short ticks on the same frame at the thirds and a small centre cross, as engraved on old focusing
            // screens: thirds to compose by without lines across the picture (a full grid "looks too digital", the user)
            float tk = w * 0.016f, cr = w * 0.008f;
            for (int i = 1; i <= 2; i++) {
                float x = x0 + w * i / 3, y = y0 + h * i / 3;
                c.drawLine(x, t, x, t + tk, paint);
                c.drawLine(x, b, x, b - tk, paint);
                c.drawLine(l, y, l + tk, y, paint);
                c.drawLine(r, y, r - tk, y, paint);
            }
            float cx = x0 + w / 2, cy = y0 + h / 2;
            c.drawLine(cx - cr, cy, cx + cr, cy, paint);
            c.drawLine(cx, cy - cr, cx, cy + cr, paint);
        }
    }

    /**
     * Rangefinder (Leica M style, the user's choice of the mock-ups): the view at full brightness inside a finder window
     * with rounded corners, thin warm bright lines with the Leica's small inward ticks round the part that is kept (the
     * converted photo is cropped to it), so what is about to come into the frame shows round them. No focusing patch: it
     * could not show a real double image, and the focus box already shows focus. The red readout is the exposure line
     * (MainActivity). Drawn once, like the marks.
     */
    private void frameLines(Canvas c, float x0, float y0, float w, float h, float fx, float fy, float fw0, float fh0) {
        // the finder window: black rounded corners over the live view's own
        float rad = w * 0.035f;
        android.graphics.Path win = new android.graphics.Path();
        win.setFillType(android.graphics.Path.FillType.EVEN_ODD);
        win.addRect(x0, y0, x0 + w, y0 + h, android.graphics.Path.Direction.CW);
        win.addRoundRect(new android.graphics.RectF(x0, y0, x0 + w, y0 + h), rad, rad, android.graphics.Path.Direction.CW);
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(0xFF000000);
        c.drawPath(win, paint);
        float k = 100f / MainActivity.CROP_PCT, fw = fw0 * k, fh = fh0 * k;   // 0.89: of the format's frame
        float l = fx + (fw0 - fw) / 2, t = fy + (fh0 - fh) / 2, r = l + fw, b = t + fh, tk = w * 0.014f, tl = w * 0.008f;
        paint.setStyle(Paint.Style.STROKE);
        for (int pass = 0; pass < 2; pass++) {
            paint.setColor(pass == 0 ? 0x80000000 : LINES);
            paint.setStrokeWidth(pass == 0 ? 3.5f : 1.6f);
            c.drawRect(l, t, r, b, paint);
            tick(c, l, t, 1, 1, tk, tl);
            tick(c, r, t, -1, 1, tk, tl);
            tick(c, l, b, 1, -1, tk, tl);
            tick(c, r, b, -1, -1, tk, tl);
        }
    }

    /** The Leica's corner ticks: a short line into the frame from each side, just in from the corner. */
    private void tick(Canvas c, float x, float y, int sx, int sy, float at, float len) {
        c.drawLine(x + sx * at, y, x + sx * at, y + sy * len, paint);
        c.drawLine(x, y + sy * at, x + sx * len, y + sy * at, paint);
    }

    private void mark(Canvas c, float x, float y, int sx, int sy, float arm) {
        c.drawLine(x, y, x + sx * arm, y, paint);
        c.drawLine(x, y, x, y + sy * arm, paint);
    }
}
