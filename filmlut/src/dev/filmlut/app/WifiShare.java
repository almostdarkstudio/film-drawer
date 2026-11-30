package dev.filmlut.app;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.net.InetAddress;
import java.net.NetworkInterface;
import java.net.ServerSocket;
import java.net.Socket;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Enumeration;
import java.util.List;

/**
 * 0.78 research prototype (docs/research/WIFI.md): MENU > Send to phone (DEBUG.TXT only). While its screen is open the
 * camera runs its own Wi-Fi network (Wi-Fi Direct group owner, as probe 3 showed works for an app) and a small READ-ONLY
 * web page: the converted photos (FILMDRAW only), newest first, each with its embedded preview; tap for the full photo.
 * Files are addressed only by their number in that list (no paths), only GET. Everything stops when the screen closes
 * or the app is left: server closed, group removed, Wi-Fi Direct off, the radio back as it was.
 */
final class WifiShare {
    interface Listener { void onStatus(String ssid, String pass, String url, String state, int sent); }

    private WifiShare() {}

    static final int PORT = 8080;
    private static Object mgr, channel;
    private static Class<?> chanC, actionL;
    private static android.net.wifi.WifiManager wm;
    private static boolean radioWasOn, running;
    private static Handler ui;
    private static Listener listener;
    private static String ssid, pass, url, state = "Starting Wi-Fi...";
    private static volatile int sent;
    private static ServerSocket server;
    private static volatile List<File> photos = new ArrayList<File>();

    static boolean running() { return running; }

    static void start(Context ctx, Listener l) {
        if (running) return;
        running = true;
        listener = l;
        ssid = pass = url = null;
        sent = 0;
        ui = new Handler(Looper.getMainLooper());
        status("Starting Wi-Fi...");
        try {
            mgr = ctx.getSystemService("wifip2p");
            if (mgr == null) { status("This camera has no Wi-Fi Direct for apps."); return; }
            chanC = Class.forName("android.net.wifi.p2p.WifiP2pManager$Channel");
            Class<?> chanL = Class.forName("android.net.wifi.p2p.WifiP2pManager$ChannelListener");
            actionL = Class.forName("android.net.wifi.p2p.WifiP2pManager$ActionListener");
            channel = mgr.getClass().getMethod("initialize", Context.class, Looper.class, chanL)
                    .invoke(mgr, ctx, Looper.getMainLooper(), quiet(chanL));
            // a group left by an earlier run (the camera slept, the app was closed) made the next start "busy": clear it
            mgr.getClass().getMethod("removeGroup", chanC, actionL).invoke(mgr, channel, quiet(actionL));
            wm = (android.net.wifi.WifiManager) ctx.getSystemService(Context.WIFI_SERVICE);
            radioWasOn = wm != null && wm.isWifiEnabled();
            if (wm != null && !radioWasOn) wm.setWifiEnabled(true);
            ui.postDelayed(new Runnable() { public void run() { waitRadio(0); } }, 1000);
        } catch (Throwable e) {
            status("Could not start Wi-Fi: " + e.getClass().getSimpleName());
            Diag.trace("wifishare start " + e);
        }
    }

    private static void waitRadio(final int tries) {
        if (!running) return;
        if (wm != null && wm.getWifiState() != android.net.wifi.WifiManager.WIFI_STATE_ENABLED && tries < 30) {
            ui.postDelayed(new Runnable() { public void run() { waitRadio(tries + 1); } }, 500);
            return;
        }
        try {
            mgr.getClass().getMethod("setDirectEnabled", chanC, boolean.class, actionL).invoke(mgr, channel, true, reporting(actionL, "Wi-Fi Direct"));
        } catch (Throwable e) {
            Diag.trace("wifishare direct " + e);
        }
        status("Starting the camera's network...");
        ui.postDelayed(new Runnable() {
            public void run() {
                try { mgr.getClass().getMethod("createGroup", chanC, actionL).invoke(mgr, channel, reporting(actionL, "the network")); }
                catch (Throwable e) { Diag.trace("wifishare group " + e); }
                pollGroup(0);
            }
        }, 3000);
    }

    /** Every 2 s until the group exists: its name and passphrase, then the camera's address and the server. */
    private static void pollGroup(final int tries) {
        if (!running) return;
        try {
            Class<?> gl = Class.forName("android.net.wifi.p2p.WifiP2pManager$GroupInfoListener");
            Object cb = Proxy.newProxyInstance(gl.getClassLoader(), new Class<?>[] {gl}, new InvocationHandler() {
                public Object invoke(Object p, Method m, Object[] a) {
                    if (m.getDeclaringClass() == Object.class) return m.getName().equals("hashCode") ? (Object) 0 : m.getName().equals("equals") ? (Object) (p == a[0]) : "group";
                    Object g = a != null && a.length > 0 ? a[0] : null;
                    if (g == null) {
                        if (tries < 15) ui.postDelayed(new Runnable() { public void run() { pollGroup(tries + 1); } }, 2000);
                        else status("The camera's network did not start. MENU: back");
                        return null;
                    }
                    ssid = call(g, "getNetworkName");
                    pass = call(g, "getPassphrase");
                    startServer();
                    return null;
                }
            });
            mgr.getClass().getMethod("requestGroupInfo", chanC, gl).invoke(mgr, channel, cb);
        } catch (Throwable e) {
            status("Could not read the network: " + e.getClass().getSimpleName());
        }
    }

    private static String call(Object o, String m) {
        try { Object r = o.getClass().getMethod(m).invoke(o); return r == null ? null : r.toString(); } catch (Throwable e) { return null; }
    }

    /** The camera's address on its own network: the first IPv4 address that is not loopback (the p2p interface). */
    private static String address() {
        try {
            String any = null;
            for (Enumeration<NetworkInterface> en = NetworkInterface.getNetworkInterfaces(); en != null && en.hasMoreElements(); ) {
                NetworkInterface ni = en.nextElement();
                for (Enumeration<InetAddress> as = ni.getInetAddresses(); as.hasMoreElements(); ) {
                    InetAddress a = as.nextElement();
                    String h = a.getHostAddress();
                    if (a.isLoopbackAddress() || h.indexOf(':') >= 0) continue;
                    if (ni.getName().toLowerCase().contains("p2p")) return h;
                    if (any == null) any = h;
                }
            }
            return any;
        } catch (Throwable e) {
            return null;
        }
    }

    private static void startServer() {
        String ip = address();
        url = "http://" + (ip != null ? ip : "?") + ":" + PORT;
        try {
            server = new ServerSocket(PORT);
        } catch (Throwable e) {
            status("Could not start the page: " + e.getClass().getSimpleName());
            return;
        }
        refresh();
        status("Ready");
        Thread t = new Thread(new Runnable() {
            public void run() {
                while (running && server != null) {
                    try {
                        final Socket s = server.accept();
                        Thread h = new Thread(new Runnable() { public void run() { serve(s); } }, "filmlut-send");
                        h.setDaemon(true);
                        h.setPriority(Thread.NORM_PRIORITY);   // was near the lowest: behind conversions, slow
                        h.start();
                    } catch (Throwable e) {
                        if (running) Diag.trace("wifishare accept " + e);
                        return;
                    }
                }
            }
        }, "filmlut-server");
        t.setDaemon(true);
        t.start();
    }

    /** Converted photos, newest first (Photos.allOutputs is oldest first). */
    private static void refresh() {
        List<File> l = new ArrayList<File>(Photos.allOutputs());
        Collections.reverse(l);
        photos = l;
    }

    private static void serve(Socket s) {
        try {
            s.setSoTimeout(15000);
            try { s.setSendBufferSize(256 * 1024); s.setTcpNoDelay(true); } catch (Throwable ignored) {}
            InputStream in = s.getInputStream();
            StringBuilder line = new StringBuilder();
            int c;
            while ((c = in.read()) >= 0 && c != '\n' && line.length() < 300) if (c != '\r') line.append((char) c);
            // the rest of the request (headers, to the blank line): closing with it unread reset the connection and
            // the browser threw the answer away (a blank page once the send buffer was larger)
            int run = 0, n = 0;
            while (run < 2 && n < 16384 && (c = in.read()) >= 0) { n++; if (c == '\n') run++; else if (c != '\r') run = 0; }
            String[] p = line.toString().split(" ");
            OutputStream out = s.getOutputStream();
            if (p.length < 2 || !p[0].equals("GET")) { head(out, "405 Method Not Allowed", "text/plain", 0, null); return; }
            String path = p[1];
            if (path.equals("/") || path.startsWith("/?")) { refresh(); page(out); return; }
            List<File> l = photos;
            int i = -1;
            try { i = Integer.parseInt(path.substring(3)); } catch (Throwable ignored) {}
            if ((path.startsWith("/p/") || path.startsWith("/f/")) && i >= 0 && i < l.size()) {
                File f = l.get(i);
                if (path.startsWith("/p/")) preview(out, f);
                else { file(out, f); sent++; status("Ready"); }
                return;
            }
            head(out, "404 Not Found", "text/plain", 0, null);
        } catch (Throwable e) {
            // a phone that gave up mid-photo: nothing to do
        } finally {
            // a gentle close: our side done, let the browser read to the end, then close
            try { s.getOutputStream().flush(); s.shutdownOutput(); } catch (Throwable ignored) {}
            try {
                s.setSoTimeout(2000);
                InputStream rest = s.getInputStream();
                byte[] b = new byte[1024];
                while (rest.read(b) > 0) { }
            } catch (Throwable ignored) {}
            try { s.close(); } catch (Throwable ignored) {}
        }
    }

    private static void head(OutputStream out, String code, String type, long len, String extra) throws Exception {
        out.write(("HTTP/1.0 " + code + "\r\nContent-Type: " + type + "\r\nContent-Length: " + len
                + "\r\nCache-Control: no-store\r\nConnection: close\r\n" + (extra != null ? extra : "") + "\r\n").getBytes("US-ASCII"));
    }

    private static void page(OutputStream out) throws Exception {
        List<File> l = photos;
        StringBuilder h = new StringBuilder("<!doctype html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" "
                + "content=\"width=device-width,initial-scale=1\"><title>Film Drawer</title><style>body{margin:0;background:#111;"
                + "color:#ddd;font:15px sans-serif}h1{font-size:17px;margin:12px}p{margin:0 12px 10px;color:#999}"
                + ".g{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:6px;padding:6px}"
                + "a{color:#ddd;text-decoration:none;font-size:12px}img{width:100%;display:block;background:#222;aspect-ratio:3/2;object-fit:cover}"
                + "</style></head><body><h1>Film Drawer</h1><p>").append(l.size()).append(" converted photos, newest first. "
                + "Tap one for the full photo, then save it (long-press, or share).</p><div class=\"g\">");
        for (int i = 0; i < l.size(); i++) {
            File f = l.get(i);
            h.append("<a href=\"/f/").append(i).append("\"><img loading=\"lazy\" src=\"/p/").append(i).append("\" alt=\"\">")
                    .append(f.getParentFile().getName()).append('/').append(f.getName()).append("</a>");
        }
        h.append("</div></body></html>");
        byte[] b = h.toString().getBytes("UTF-8");
        head(out, "200 OK", "text/html; charset=utf-8", b.length, null);
        out.write(b);
    }

    /** The small preview the engine appends to each converted photo (MPF, at the end of the file); else the photo. */
    private static void preview(OutputStream out, File f) throws Exception {
        long len = f.length();
        int tail = (int) Math.min(len, 280000);   // the preview is ~60-250 KB at the end
        byte[] b = new byte[tail];
        RandomAccessFile r = new RandomAccessFile(f, "r");
        try { r.seek(len - tail); r.readFully(b); } finally { r.close(); }
        for (int i = tail - 4; i > 2; i--) {
            if ((b[i] & 0xFF) == 0xFF && (b[i + 1] & 0xFF) == 0xD8 && (b[i + 2] & 0xFF) == 0xFF && (b[i - 2] & 0xFF) == 0xFF && (b[i - 1] & 0xFF) == 0xD9) {
                head(out, "200 OK", "image/jpeg", tail - i, null);
                out.write(b, i, tail - i);
                return;
            }
        }
        file(out, f);
    }

    private static void file(OutputStream out, File f) throws Exception {
        head(out, "200 OK", "image/jpeg", f.length(), "Content-Disposition: inline; filename=\"" + f.getName() + "\"\r\n");
        FileInputStream in = new FileInputStream(f);
        try {
            byte[] buf = new byte[128 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        } finally {
            in.close();
        }
    }

    private static void status(String s) {
        state = s;
        final Listener l = listener;
        if (l == null || ui == null) return;
        ui.post(new Runnable() { public void run() { if (running) l.onStatus(ssid, pass, url, state, sent); } });
    }

    /** Stops everything: page, network, Wi-Fi Direct, the radio back as it was. Safe to call twice. */
    static void stop() {
        if (!running) return;
        running = false;
        listener = null;
        if (ui != null) ui.removeCallbacksAndMessages(null);
        try { if (server != null) server.close(); } catch (Throwable ignored) {}
        server = null;
        try {
            if (mgr != null && channel != null) {
                mgr.getClass().getMethod("removeGroup", chanC, actionL).invoke(mgr, channel, quiet(actionL));
                mgr.getClass().getMethod("setDirectEnabled", chanC, boolean.class, actionL).invoke(mgr, channel, false, quiet(actionL));
            }
        } catch (Throwable e) {
            Diag.trace("wifishare stop " + e);
        }
        if (wm != null && !radioWasOn) wm.setWifiEnabled(false);
    }

    /** A listener that shows a refusal on the screen (with the camera's reason: 0 error, 1 unsupported, 2 busy). */
    private static Object reporting(Class<?> iface, final String what) {
        return Proxy.newProxyInstance(iface.getClassLoader(), new Class<?>[] {iface}, new InvocationHandler() {
            public Object invoke(Object p, Method m, Object[] a) {
                if (m.getDeclaringClass() == Object.class) return m.getName().equals("hashCode") ? (Object) 0 : m.getName().equals("equals") ? (Object) (p == a[0]) : "listener";
                Diag.trace("wifishare " + what + " " + m.getName() + (a != null && a.length > 0 ? " " + a[0] : ""));
                if (m.getName().equals("onFailure") && a != null && a.length > 0) {
                    int r = a[0] instanceof Integer ? (Integer) a[0] : -1;
                    if (r != 2) status("The camera refused " + what + " (" + (r == 0 ? "error" : r == 1 ? "not supported" : "code " + r) + "). Trying on...");
                }
                return null;
            }
        });
    }

    private static Object quiet(Class<?> iface) {
        return Proxy.newProxyInstance(iface.getClassLoader(), new Class<?>[] {iface}, new InvocationHandler() {
            public Object invoke(Object p, Method m, Object[] a) {
                if (m.getDeclaringClass() == Object.class) return m.getName().equals("hashCode") ? (Object) 0 : m.getName().equals("equals") ? (Object) (p == a[0]) : "listener";
                Diag.trace("wifishare " + m.getName() + (a != null && a.length > 0 ? " " + a[0] : ""));
                return null;
            }
        });
    }
}
