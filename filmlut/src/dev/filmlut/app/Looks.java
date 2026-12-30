package dev.filmlut.app;

import android.content.res.AssetManager;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.util.ArrayList;
import java.util.List;

/** The film looks bundled in assets/luts (looks.txt: id|TAG|Name|grain|halation|group|sharpness|white balance K:lab %:red push %[:daylight K]|grain top|grain size %|helper). */
public final class Looks {
    public static final class Look {
        public final String id, tag, name;
        public final int grain;          // default grain 0..100 for "Grain: Auto"
        public final int halation;       // 0..100, CineStill-style glow around light sources
        public final String group;       // menu group, e.g. "Kodak negative" (left/right jump)
        public final String groupShort;  // e.g. "Kodak", for the group strip on the look card
        public int sharpness;            // camera sharpness -3..3 while shooting this look (0 = Standard)
        public int wb;                   // the film's own balance in kelvin (Controls > White balance: Film); 0 = camera's
        public int wbShare;              // % of each frame's cast a lab scan took out (Film; Film (full) keeps it all)
        public int grainSize;            // grain size, % of the standard (0 = 100; looks.txt field 10)
        public boolean grainBw;          // 1.05: black-and-white grain on a colour look (looks.txt field 12 "grain=bw")
        public int grainTop;             // colour grain kept in light tones, 0..100 (fast and pastel stocks; looks.txt field 9)
        public int wbRed;                // % push of the cast put back towards amber (FilmBalance redPush; Portra 100)
        public int wbDay;                // 0.74: tungsten looks in daylight, kelvin (the 85 filter); 0 = none
        public String helper = "";       // 0.93: one line of character for the look card (looks.txt field 11)
        private byte[] lut;
        private Look original;           // in Favourites: the look in its own group

        public boolean isFavourite() { return original != null; }

        /**
         * The film's balance for this photo (White balance: Film). 0.74: a tungsten look with a daylight balance (wbDay)
         * gets it in daylight, as a cinematographer puts an 85 filter on tungsten film by day: without it, faces went
         * lavender and backgrounds cyan (Almost Dark). From the photo's exposure: none up to EV 8 (night, dusk, lit
         * interiors: the test set's are 7.8 and under), all from 9.5 (daylight, shade included: 9.6 and up).
         */
        public int filmK(String path) {
            if (wbDay <= 0 || wbDay == wb) return wb;
            float ev;
            try { ev = Native.photoEv(path); } catch (Throwable t) { return wb; }
            if (Float.isNaN(ev)) return wb;
            double t = Math.max(0, Math.min(1, (ev - 8.0) / 1.5));
            t = t * t * (3 - 2 * t);
            return (int) Math.round(wb + (wbDay - wb) * t);
        }

        /** The glow as the native code takes it: the strength, with the two CineStill films' tight red-orange ring marked (1.09:
         *  both are sold without the layer that stops light bouncing off the film's back), and 800T's redder rim round tubes. */
        public int glow() {
            if (halation <= 0) return halation;
            if ("cs800t".equals(id)) return halation + Native.GLOW_RING + Native.GLOW_RIM;
            return "cs50d".equals(id) ? halation + Native.GLOW_RING : halation;
        }

        /** The same look, as a member of Favourites. */
        private Look asFavourite() {
            Look f = new Look(id, tag, name, grain, halation, FAVOURITES, "Fav");
            f.sharpness = sharpness;
            f.wb = wb;
            f.wbShare = wbShare;
            f.wbRed = wbRed;
            f.wbDay = wbDay;
            f.grainTop = grainTop;
            f.grainSize = grainSize;
            f.grainBw = grainBw;
            f.helper = helper;
            f.original = this;
            return f;
        }

        Look(String id, String tag, String name, int grain, int halation, String group, String groupShort) {
            this.id = id;
            this.tag = tag;
            this.name = name;
            this.grain = grain;
            this.halation = halation;
            this.group = group;
            this.groupShort = groupShort;
        }
    }

    private final AssetManager assets;
    public static final String FAVOURITES = "Favourites";

    /** Every look once, in menu order. */
    public final List<Look> all = new ArrayList<Look>();

    /** What the wheel and left / right go through: the favourites (if any), then all. Replaced, never changed. */
    public volatile List<Look> nav = all;

    /** Marks the favourites, by id (unknown ones are ignored): nav starts with them, in menu order. */
    public void setFavourites(java.util.Collection<String> ids) {
        List<Look> out = new ArrayList<Look>();
        for (Look l : all) if (ids.contains(l.id)) out.add(l.asFavourite());
        out.addAll(all);
        nav = out;
    }

    /** Where this look is in nav: among the favourites if asked for and it is one, else in its own group. */
    public int navIndex(String id, boolean favourite) {
        int found = 0;
        for (int i = nav.size() - 1; i >= 0; i--) {
            Look l = nav.get(i);
            if (!l.id.equals(id)) continue;
            if (l.isFavourite() == favourite) return i;
            if (!l.isFavourite()) found = i;
        }
        return found;
    }

    public Looks(AssetManager assets) throws Exception {
        this.assets = assets;
        BufferedReader r = new BufferedReader(new InputStreamReader(assets.open("luts/looks.txt"), "UTF-8"));
        String line;
        while ((line = r.readLine()) != null) {
            String[] p = line.split("\\|");
            if (p.length >= 3) {
                String g = p.length > 5 ? p[5].trim() : "", gs = g;
                int semi = g.indexOf(';');                       // "Full name;Short"
                if (semi >= 0) { gs = g.substring(semi + 1).trim(); g = g.substring(0, semi).trim(); }
                Look lk = new Look(p[0].trim(), p[1].trim(), p[2].trim(), num(p, 3), num(p, 4), g, gs);
                if (p.length > 6) {
                    try { lk.sharpness = Math.max(-3, Math.min(3, Integer.parseInt(p[6].trim()))); } catch (NumberFormatException ignored) {}
                }
                if (p.length > 7) {                              // "<kelvin>:<lab share %>[:<red push %>]"
                    String[] k = p[7].trim().split(":");
                    lk.wb = kelvin(k[0]);
                    try { lk.wbShare = k.length > 1 ? Math.max(0, Math.min(100, Integer.parseInt(k[1].trim()))) : 65; } catch (NumberFormatException e) { lk.wbShare = 65; }
                    try { lk.wbRed = k.length > 2 ? Math.max(0, Math.min(150, Integer.parseInt(k[2].trim()))) : 0; } catch (NumberFormatException e) { lk.wbRed = 0; }
                    lk.wbDay = k.length > 3 ? kelvin(k[3]) : 0;      // 0.74: ":<daylight K>"
                }
                lk.grainTop = num(p, 8);                         // 0.70: colour grain kept in light tones
                if (p.length > 9) {                              // 0.72: grain size %
                    try { lk.grainSize = Math.max(50, Math.min(300, Integer.parseInt(p[9].trim()))); } catch (NumberFormatException e) { lk.grainSize = 0; }   // 1.05: to 300
                }
                if (p.length > 10) lk.helper = p[10].trim();     // 0.93: character helper
                if (p.length > 11) lk.grainBw = p[11].trim().equals("grain=bw");   // 1.05
                all.add(lk);
            }
        }
        r.close();
        if (all.isEmpty()) throw new Exception("no looks in assets/luts/looks.txt");
    }

    /** A colour temperature within the camera's range (2500-9900 K, PARAMS.TXT), else 0 (= the camera's own). */
    private static int kelvin(String s) {
        try {
            int k = Integer.parseInt(s.trim());
            return k >= 2500 && k <= 9900 ? k : 0;
        } catch (NumberFormatException e) {
            return 0;
        }
    }

    /** The look with this 3-letter file tag (e.g. "P40"), or null. */
    public Look byTag(String tag) {
        for (Look l : all) if (l.tag.equalsIgnoreCase(tag)) return l;
        return null;
    }

    /** The look with this id, or null. */
    public Look byId(String id) {
        for (Look l : all) if (l.id.equals(id)) return l;
        return null;
    }

    /** Groups in the order of nav (one Look per group: its first). */
    public List<Look> groupHeads() { return heads(nav); }

    /** The same without Favourites. */
    public List<Look> ownGroupHeads() { return heads(all); }

    /** The looks of this head's own group. */
    public List<Look> inGroup(Look head) {
        List<Look> out = new ArrayList<Look>();
        for (Look l : all) if (l.group.equals(head.group)) out.add(l);
        return out;
    }

    private static List<Look> heads(List<Look> all) {
        List<Look> out = new ArrayList<Look>();
        for (int i = 0; i < all.size(); i++)
            if (i == 0 || !all.get(i).group.equals(all.get(i - 1).group)) out.add(all.get(i));
        return out;
    }

    /** {position within its group (1-based), group size} for the look at index i. */
    public int[] posInGroup(int i) {
        List<Look> all = nav;
        String g = all.get(i).group;
        int start = i, end = i;
        while (start > 0 && all.get(start - 1).group.equals(g)) start--;
        while (end < all.size() - 1 && all.get(end + 1).group.equals(g)) end++;
        return new int[] {i - start + 1, end - start + 1};
    }

    /** Index of the first look of the next (dir 1) or previous (dir -1) group, wrapping around. */
    public int groupJump(int from, int dir) {
        List<Look> all = nav;
        int n = all.size(), i = from;
        String g = all.get(from).group;
        if (dir > 0) {
            do { i = (i + 1) % n; } while (i != from && all.get(i).group.equals(g));
            return i;
        }
        // Back: to the start of the current group, or, if already there, the start of the previous one.
        int start = from;
        while (start > 0 && all.get(start - 1).group.equals(g)) start--;
        if (start != from) return start;
        i = (start - 1 + n) % n;
        String pg = all.get(i).group;
        while (i > 0 && all.get(i - 1).group.equals(pg)) i--;
        return i;
    }

    private static int num(String[] p, int i) {
        if (p.length <= i) return 0;
        try { return Math.max(0, Math.min(100, Integer.parseInt(p[i].trim()))); } catch (NumberFormatException e) { return 0; }
    }

    /** LUT bytes (~108 KB), loaded on first use and kept. */
    public synchronized byte[] lut(Look look) throws Exception {
        if (look.original != null) look = look.original;
        if (look.lut == null) {
            InputStream in = assets.open("luts/" + look.id + ".lut");
            ByteArrayOutputStream bo = new ByteArrayOutputStream(110000);
            byte[] buf = new byte[16384];
            int n;
            while ((n = in.read(buf)) > 0) bo.write(buf, 0, n);
            in.close();
            look.lut = bo.toByteArray();
        }
        return look.lut;
    }
}
