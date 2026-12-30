package dev.filmlut.app;

import android.content.SharedPreferences;
import android.os.Process;

import java.io.File;
import java.util.ArrayList;
import java.util.LinkedList;
import java.util.List;
import java.util.concurrent.LinkedBlockingQueue;

/**
 * Converts photos one at a time on a low-priority background thread, so shooting and
 * the live view keep priority. (Native worker threads inherit the low priority.)
 *
 * Unfinished jobs (queued + running) are kept in the app's private preferences (internal
 * storage, never the card), so photos still waiting when the app is closed are converted the
 * next time it starts (see restore()).
 */
public final class JobQueue {
    public interface Listener {
        /** Called on the worker thread. error == null means success. */
        void onJobDone(Job job, String error, long millis);
        /** Queue went from idle to busy (busy=true) or back to idle (false). */
        void onBusyChanged(boolean busy);
    }

    public static final class Job {
        public final File in, out;
        public final Looks.Look look;
        public final int grain;          // 0..100, resolved when the job was queued
        public int wbMode;               // White balance when queued: 0 camera, 1 Film (lab scan), 2 Film (full)
        public int bwFilter;             // 0.75: B&W filter when queued (BwFilter.NAMES), black and white looks
        public int crop;                 // 0.75: shot with Viewfinder: Frame lines: % (140), else 0
        public int format;               // 0.89: MENU > Format when queued (MainActivity.FORMAT_NAMES)
        int restores;                    // times resumed after the app was closed (crash-loop guard)

        Job wb(int mode) { wbMode = mode; return this; }
        Job bw(int filter) { bwFilter = filter; return this; }
        Job crop(int pct) { crop = pct; return this; }
        Job format(int f) { format = f; return this; }

        public Job(File in, File out, Looks.Look look, int grain) {
            this.in = in;
            this.out = out;
            this.look = look;
            this.grain = grain;
        }
    }

    private final LinkedBlockingQueue<Job> queue = new LinkedBlockingQueue<Job>();
    private final Looks looks;
    private final Listener listener;
    private volatile Job current;
    private volatile int pending;        // queued + running
    private volatile boolean stopping;
    private volatile int done, failed;   // read by the UI twice a second: no lock
    private final SharedPreferences prefs;
    private final LinkedList<Job> outstanding = new LinkedList<Job>();   // queued + running, oldest first

    private static final String KEY = "pendingJobs";
    /** A converted photo smaller than this is not a photo (the smallest real ones are hundreds of KB). */
    private static final long MIN_OUTPUT = 16 * 1024;

    public JobQueue(Looks looks, Listener listener, SharedPreferences prefs) {
        this.looks = looks;
        this.listener = listener;
        this.prefs = prefs;
        Thread t = new Thread(new Runnable() {
            public void run() { loop(); }
        }, "filmlut-queue");
        t.setDaemon(true);
        t.start();
    }

    public synchronized void add(Job job) {
        // 0.80: no folder is made here any more. This runs the moment the photo's JPEG appears, while the camera may still
        // be writing (its RAW comes after): every empty conversion so far was in a day folder made at that moment. The
        // folder is made in loop(), once the camera has finished writing (waitQuiet).
        if (pending++ == 0) listener.onBusyChanged(true);
        outstanding.add(job);
        save();
        Diag.trace("queued " + job.in.getName() + " " + job.look.tag + " (pending " + pending + ")");
        queue.add(job);
    }

    /** One line per unfinished job: input path, look id, grain, output path, restores, white balance mode, B&W filter, crop, format (tab-separated). */
    private void save() {
        StringBuilder sb = new StringBuilder();
        for (Job j : outstanding) {
            sb.append(j.in.getAbsolutePath()).append('\t').append(j.look.id).append('\t')
              .append(j.grain).append('\t').append(j.out.getAbsolutePath()).append('\t')
              .append(j.restores).append('\t').append(j.wbMode).append('\t').append(j.bwFilter).append('\t').append(j.crop).append('\t').append(j.format).append('\n');
        }
        // apply(): written in the background, in order (never blocks a thread holding this lock).
        try { prefs.edit().putString(KEY, sb.toString()).apply(); } catch (Throwable ignored) {}
    }

    /**
     * Jobs left unfinished by an earlier session whose photo still exists and has no output yet
     * (a job that finished just before the app closed is skipped). Clears the saved list; the
     * caller re-adds what it wants with add().
     */
    public static List<Job> restore(SharedPreferences prefs, Looks looks) {
        List<Job> out = new ArrayList<Job>();
        String s = prefs.getString(KEY, "");
        for (String line : s.split("\n")) {
            String[] p = line.split("\t");
            if (p.length < 4) continue;
            Looks.Look lk = looks.byId(p[1]);
            File in = new File(p[0]), o = new File(p[3]);
            if (lk == null || !in.isFile() || o.exists()) continue;
            int g;
            try { g = Math.max(0, Math.min(100, Integer.parseInt(p[2]))); } catch (NumberFormatException e) { continue; }
            int r = 0;
            try { r = p.length > 4 ? Integer.parseInt(p[4]) : 0; } catch (NumberFormatException ignored) {}
            if (r >= 3) continue;        // resumed 3 times without finishing: give up on it
            Job j = new Job(in, o, lk, g);
            j.restores = r + 1;
            try { j.wbMode = p.length > 5 ? Math.max(0, Math.min(2, Integer.parseInt(p[5].trim()))) : 0; } catch (NumberFormatException ignored) {}
            try { j.crop = p.length > 7 ? Math.max(0, Math.min(300, Integer.parseInt(p[7].trim()))) : 0; } catch (NumberFormatException ignored) {}
            try { j.format = p.length > 8 ? Math.max(0, Math.min(MainActivity.FORMAT_NAMES.length - 1, Integer.parseInt(p[8].trim()))) : 0; } catch (NumberFormatException ignored) {}
            try { j.bwFilter = p.length > 6 ? Math.max(0, Math.min(BwFilter.NAMES.length - 1, Integer.parseInt(p[6].trim()))) : 0; } catch (NumberFormatException ignored) {}
            out.add(j);
        }
        prefs.edit().remove(KEY).commit();
        return out;
    }

    /** 0.89: what the converted photo's EXIF description says: the look, its B&W filter, its format ("Tri-X 400, Red (25), 6x6"). */
    private static String description(Job job, boolean filtered) {
        StringBuilder d = new StringBuilder(job.look.name);
        if (filtered && job.bwFilter > 0 && job.bwFilter < BwFilter.NAMES.length) d.append(", ").append(BwFilter.NAMES[job.bwFilter]);
        if (job.format > 0) d.append(", ").append(MainActivity.FORMAT_NAMES[job.format]);
        return d.length() > 31 ? d.substring(0, 31) : d.toString();
    }

    /** Is a queued or running conversion going to write this file? */
    public synchronized boolean writes(File out) {
        for (Job j : outstanding) if (j.out.equals(out)) return true;
        return false;
    }

    public int pending() { return pending; }
    public Job current() { return current; }
    public int done() { return done; }
    public int failed() { return failed; }

    /** Drops queued jobs and asks the running one to stop. They stay saved for the next start. */
    public synchronized void stopAll() {
        stopping = true;
        pending -= queue.size();
        queue.clear();
        if (current != null) Native.cancel();
    }

    /** One line per conversion in FILMDRAW/LOG.TXT (time, result, priority, NEON) for tuning. */
    private static void log(String line) {
        if (!Diag.verbose()) return;   // FILMDRAW/DEBUG.TXT on the card turns LOG.TXT on
        try {
            java.io.File f = new java.io.File(Photos.appDir(), "LOG.TXT");
            f.getParentFile().mkdirs();
            java.io.FileWriter w = new java.io.FileWriter(f, true);
            w.write(line + "\n");
            w.close();
        } catch (Throwable ignored) {
        }
    }

    /** What a folder holds, names and sizes (for LOG.TXT). */
    private static String listing(File dir) {
        try {
            File[] fs = dir.listFiles();
            if (fs == null) return "unreadable";
            StringBuilder sb = new StringBuilder();
            for (File f : fs) sb.append(sb.length() > 0 ? " " : "").append(f.getName()).append('=').append(f.length());
            return fs.length + " files" + (sb.length() > 0 ? " [" + (sb.length() > 300 ? sb.substring(0, 300) + "..." : sb) + "]" : "");
        } catch (Throwable t) {
            return t.toString();
        }
    }

    private static String cpuFeatures() {
        try {
            java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader("/proc/cpuinfo"));
            String l;
            while ((l = r.readLine()) != null) {
                if (l.startsWith("Features")) { r.close(); return l.substring(l.indexOf(':') + 1).trim(); }
            }
            r.close();
        } catch (Throwable ignored) {
        }
        return "?";
    }

    /**
     * 0.80: waits until the camera has finished writing to the card, before a folder is made or a conversion written.
     * The camera's own system and the app share the card; a day folder made while the camera was still writing a photo
     * (four times, 27 Nov - 1 Dec, always the first conversion into a new day folder, a few seconds after the shot)
     * left a folder whose files then came out empty, until the folder was deleted on a computer. Quiet = the photo's
     * folder holds the same number of files and the photo and its RAW have the same sizes for at least 3.5 s and four
     * readings in a row (checked every 0.5 s, at most 30 s; 0.91). Returns a note for LOG.TXT if it had to wait, else null.
     */
    private static final long QUIET_MS = 3500;   // 0.91: see waitQuiet

    private static String waitQuiet(File in) { return waitQuiet(in, null); }

    /** changed[0] (0.90): set if the folder or the files changed while this watched (what was prepared meanwhile is redone). */
    private static String waitQuiet(File in, boolean[] changed) {
        File dir = in.getParentFile();
        String base = in.getName().replaceFirst("\\.[^.]*$", "");
        File raw = new File(dir, base + ".ARW");
        long start = System.currentTimeMillis();
        String last = null;
        int same = 0;
        // 0.91: quiet = four equal readings after the first AND at least 3.5 s since the files last changed. 0.80's four
        // readings 0.5 s apart took ~3.4 s on the camera (listing the folder takes ~0.35 s), and that is the window that
        // has run without an empty conversion since. 0.90 counted 2 s by the clock instead (the comment's figure, not
        // what the camera did): a shorter wait than the proven one, published as "unchanged". Back to at least the
        // proven window, in both readings and time; the look is still prepared alongside, so the wait costs no more.
        long since = 0;
        boolean quiet = false;
        for (int i = 0; i < 60 && System.currentTimeMillis() - start < 30000; i++) {
            String[] names = dir == null ? null : dir.list();
            String now = (names == null ? -1 : names.length) + "/" + in.length() + "/" + raw.length();
            long t = System.currentTimeMillis();
            if (now.equals(last)) { same++; if (same >= 4 && t - since >= QUIET_MS) { quiet = true; break; } }
            else { if (last != null && changed != null) changed[0] = true; same = 0; last = now; since = t; }
            try { Thread.sleep(500); } catch (InterruptedException e) { break; }
        }
        long ms = System.currentTimeMillis() - start;
        return ms > 2600 ? "waited " + ms / 100 / 10.0 + " s for the camera to finish writing" + (!quiet ? " (gave up)" : "") : null;
    }

    /** The job's settings for the native code (before the halation map is started, and again before the conversion). */
    private static void setJob(Job job) {
        Diag.mem("job start");
        Native.setGrain(job.grain);
        Native.setHalation(job.look.halation);
        Native.setGrainTop(job.look.grainTop);
        Native.setGrainSize(job.look.grainSize);
        Native.setGrainBw(job.look.grainBw);
        Native.setCrop(job.crop);
        Native.setFormat(job.format);
    }

    /** A job's look as the conversion gets it: film balance and filter applied. */
    private static final class Prep { byte[] lut; String note; boolean filtered; }

    /** Reads the photo only. glow (0.90): also start its glow map (Native.apply takes it). */
    private Prep prepare(Job job, boolean glow) throws Exception {
        Prep p = new Prep();
        byte[] lut = looks.lut(job.look);
        if (glow && job.look.halation > 0)                 // 1.08: the bloom looks (Infrared, Aerochrome) too
            Native.glowStart(job.in.getAbsolutePath(), BwFilter.isMono(lut) || "aerochrome".equals(job.look.id));
        if (job.wbMode > 0 && job.look.wb > 0) {
            // White balance: Film (0.64): the film's cast put back from what auto chose (FilmBalance)
            FilmBalance.Result fb = FilmBalance.apply(lut, job.in, job.look.filmK(job.in.getAbsolutePath()), job.wbMode == 1 ? job.look.wbShare / 100.0 : 0, job.look.wbRed / 100.0);
            if (fb.lut != null) lut = fb.lut;
            p.note = fb.note;
        }
        if (BwFilter.applies(job.bwFilter, job.look.id, lut)) {   // 0.75: the filter on the lens
            lut = BwFilter.apply(lut, job.bwFilter, job.look.id);
            p.note = (p.note != null ? p.note + ", " : "") + "filter " + BwFilter.NAMES[job.bwFilter];
            p.filtered = true;
        }
        p.lut = lut;
        return p;
    }

    // Nice +5: below the UI and the camera's own work, but not starved like BACKGROUND (+10),
    // which made a conversion take ~2 min with live view running. Native threads inherit it.
    private static final int PRIORITY = 5;

    private void loop() {
        Process.setThreadPriority(PRIORITY);
        String feats = cpuFeatures();
        log("# " + new java.util.Date() + "  nice=" + PRIORITY + "  neon=" + (feats.contains("neon") ? "yes" : "NO") + "  features: " + feats);
        for (;;) {
            Job job;
            try {
                job = queue.take();
            } catch (InterruptedException e) {
                return;
            }
            current = job;
            String err = null;
            long t0 = System.currentTimeMillis(), size = 0;
            String retried = "", wbNote = null;
            // 0.90: while the card is watched, what only READS the photo is done alongside: the look is prepared (film
            // balance, filter) and the halation map started. Nothing is written until the card is quiet, as before. If
            // the files changed meanwhile (the camera was still writing), all of it is thrown away and done again.
            setJob(job);
            final Job fj = job;
            final Prep[] early = new Prep[1];
            Thread pt = new Thread("prep") {
                @Override public void run() {
                    Process.setThreadPriority(PRIORITY);
                    try { early[0] = prepare(fj, true); } catch (Throwable t) { early[0] = null; }
                }
            };
            pt.start();
            boolean[] changed = new boolean[1];
            String quiet = waitQuiet(job.in, changed);
            long tq = System.currentTimeMillis();
            try { pt.join(); } catch (InterruptedException e) { return; }
            if (changed[0]) { try { Native.glowCancel(); } catch (Throwable t) { } early[0] = null; }
            if (quiet != null) retried += "  (" + quiet + ")";
            retried += "  (ready " + (System.currentTimeMillis() - t0) + " ms: card " + (tq - t0) + (changed[0] ? ", redone" : "") + ")";
            // 0.58: once (on the a7R II) a conversion into a new folder reported OK but left an empty file. The result is
            // checked: an empty or tiny file is deleted and converted once more; if it is still bad, the job fails.
            for (int attempt = 0; attempt < 2; attempt++) {
                try {
                    File dir = job.out.getParentFile();
                    if (!dir.isDirectory() && !dir.mkdirs()) err = "cannot create " + dir;
                    else {
                        setJob(job);
                        Prep pr = attempt == 0 && early[0] != null ? early[0] : prepare(job, false);
                        early[0] = null;
                        wbNote = pr.note;
                        Native.setDescription(description(job, pr.filtered));   // 0.89: the look in the photo's EXIF description
                        err = Native.apply(job.in.getAbsolutePath(), job.out.getAbsolutePath(), pr.lut, 95);
                    }
                } catch (Throwable t) {
                    err = t.toString();
                }
                if (err != null) break;
                size = job.out.length();
                if (size >= MIN_OUTPUT) break;
                // 0.75: the camera can report a just-written file in a new folder as empty for a moment (27 and 28 Nov: the
                // first conversion into a new day folder, fine on the second try; 30 Nov: all three, both tries, and the
                // folder left empty, so files this code deleted may have been good). Look again before giving up on it,
                // and log what the folder holds.
                for (int look = 0; look < 10 && size < MIN_OUTPUT; look++) {   // 0.80: 4 s (was 1.6)
                    try { Thread.sleep(400); } catch (InterruptedException e) { break; }
                    size = new File(job.out.getPath()).length();
                }
                if (size >= MIN_OUTPUT) { retried += "  (size showed late)"; break; }
                retried += "  (written " + size + " bytes, exists " + job.out.exists() + ", folder: " + listing(job.out.getParentFile())
                        + (attempt == 0 ? ", converting again)" : ")");
                if (!job.out.delete() && job.out.exists()) { err = "empty file written, cannot delete it"; break; }
                if (attempt == 1) err = "the converted file came out empty (" + size + " bytes)";
                else try { Thread.sleep(500); } catch (InterruptedException e) { break; }
            }
            try { Native.glowCancel(); } catch (Throwable t) { }   // 0.90: a map no conversion took
            long ms = System.currentTimeMillis() - t0;
            String st;
            try { st = Native.stats(); } catch (Throwable t) { st = "?"; }
            log(job.in.getName() + "  " + job.look.tag + " grain " + job.grain
                    + (job.look.halation > 0 ? " halation " + job.look.halation : "") + "  " + ms + " ms  "
                    + (err == null ? "OK -> " + job.out.getParentFile().getName() + "/" + job.out.getName() + " " + size / 1024 + " KB" : "FAILED: " + err)
                    + retried + "  (queued after: " + (pending - 1) + ")" + (wbNote != null ? "\n    " + wbNote : "") + "\n    " + st);
            synchronized (this) {
                current = null;
                if (err == null) done++; else failed++;
                pending--;
                // A job cancelled by stopAll() stays saved, to be resumed next time.
                if (!stopping) { outstanding.remove(job); save(); }
            }
            if (!stopping) listener.onJobDone(job, err, ms);
            synchronized (this) {
                if (pending == 0) listener.onBusyChanged(false);
            }
        }
    }
}
