package dev.filmlut.app;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;

import java.io.File;
import java.io.FileWriter;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

/**
 * 0.78 research probe 2 (docs/research/WIFI.md), with the user's go-ahead: does Wi-Fi Direct actually start for an app?
 * With FILMDRAW\DEBUG.TXT on the card, ONCE per install (prefs), on the app's start: switch Wi-Fi Direct on, create a
 * group (the camera's own network), log its name, passphrase, address and any phone that joins to FILMDRAW\WIFI2.TXT,
 * and after 60 s remove the group and switch Wi-Fi Direct off again (also when the app is left earlier: stop()).
 * No server, no socket, nothing sent. The camera's Android (2.3) has no public WifiP2pManager, so all by reflection.
 */
final class WifiProbe2 {
    private WifiProbe2() {}

    private static final String PREF = "wifiProbe3Done76";
    private static final long RUN_MS = 60000;
    private static Object mgr, channel;
    private static Class<?> actionL;
    private static Handler ui;
    private static File out;
    private static boolean stopped;
    private static android.net.wifi.WifiManager wm;   // probe 3: the radio first
    private static boolean radioWasOn;

    static void maybeRun(Context ctx, SharedPreferences prefs) {
        if (!Diag.verbose() || prefs.getBoolean(PREF, false)) return;
        prefs.edit().putBoolean(PREF, true).commit();          // once, even if this run crashes
        ui = new Handler(Looper.getMainLooper());
        out = new File(Photos.appDir(), "WIFI2.TXT");
        try {
            out.getParentFile().mkdirs();
            FileWriter w = new FileWriter(out, false);
            w.write(new java.util.Date() + "  Film Drawer Wi-Fi probe 3 (Wi-Fi radio on, then Wi-Fi Direct for 60 s, then all back)\n");
            w.close();
        } catch (Throwable ignored) {}
        try { start(ctx); } catch (Throwable e) { log("start failed: " + e); stop(); }
    }

    private static void start(Context ctx) throws Exception {
        mgr = ctx.getSystemService("wifip2p");
        if (mgr == null) { log("no wifip2p service"); return; }
        Class<?> m = mgr.getClass();
        Class<?> chanC = Class.forName("android.net.wifi.p2p.WifiP2pManager$Channel");
        Class<?> chanL = Class.forName("android.net.wifi.p2p.WifiP2pManager$ChannelListener");
        actionL = Class.forName("android.net.wifi.p2p.WifiP2pManager$ActionListener");
        channel = m.getMethod("initialize", Context.class, Looper.class, chanL)
                .invoke(mgr, ctx, Looper.getMainLooper(), listener(chanL, "channel"));
        log("channel " + channel);
        // probe 3: Wi-Fi Direct was refused with the radio off (probe 2): switch the radio on first and wait for it
        wm = (android.net.wifi.WifiManager) ctx.getSystemService(Context.WIFI_SERVICE);
        radioWasOn = wm != null && wm.isWifiEnabled();
        log("radio was " + (radioWasOn ? "on" : "off") + ", state " + (wm == null ? "?" : wm.getWifiState()));
        if (wm != null && !radioWasOn) log("setWifiEnabled(true): " + wm.setWifiEnabled(true));
        waitRadio(0);
    }

    /** Polls the radio every 0.5 s, up to 15 s, then starts Wi-Fi Direct either way (logging how far the radio got). */
    private static void waitRadio(final int tries) {
        if (stopped) return;
        int st = wm == null ? -1 : wm.getWifiState();
        if (st != android.net.wifi.WifiManager.WIFI_STATE_ENABLED && tries < 30) {
            ui.postDelayed(new Runnable() { public void run() { waitRadio(tries + 1); } }, 500);
            return;
        }
        log("radio state " + st + " after " + tries * 500 + " ms" + (st == android.net.wifi.WifiManager.WIFI_STATE_ENABLED ? " (on)" : " (NOT on)"));
        try {
            Class<?> chanC = Class.forName("android.net.wifi.p2p.WifiP2pManager$Channel");
            mgr.getClass().getMethod("setDirectEnabled", chanC, boolean.class, actionL).invoke(mgr, channel, true, listener(actionL, "setDirectEnabled(true)"));
        } catch (Throwable e) {
            log("setDirectEnabled: " + e);
        }
        ui.postDelayed(new Runnable() { public void run() { step("createGroup"); } }, 3000);
        ui.postDelayed(new Runnable() { public void run() { info("after 8 s"); } }, 8000);
        ui.postDelayed(new Runnable() { public void run() { info("after 30 s"); } }, 30000);
        ui.postDelayed(new Runnable() { public void run() { info("after 55 s"); } }, 55000);
        ui.postDelayed(new Runnable() { public void run() { stop(); } }, RUN_MS);
    }

    private static void step(String name) {
        if (stopped) return;
        try {
            Class<?> chanC = Class.forName("android.net.wifi.p2p.WifiP2pManager$Channel");
            mgr.getClass().getMethod(name, chanC, actionL).invoke(mgr, channel, listener(actionL, name));
        } catch (Throwable e) {
            log(name + ": " + e);
        }
    }

    /** The group (name, passphrase, owner, clients), the connection (address) and the camera's network addresses. */
    private static void info(final String when) {
        if (stopped) return;
        try {
            Class<?> chanC = Class.forName("android.net.wifi.p2p.WifiP2pManager$Channel");
            Class<?> gl = Class.forName("android.net.wifi.p2p.WifiP2pManager$GroupInfoListener");
            Class<?> cl = Class.forName("android.net.wifi.p2p.WifiP2pManager$ConnectionInfoListener");
            mgr.getClass().getMethod("requestGroupInfo", chanC, gl).invoke(mgr, channel, listener(gl, "group " + when));
            mgr.getClass().getMethod("requestConnectionInfo", chanC, cl).invoke(mgr, channel, listener(cl, "connection " + when));
        } catch (Throwable e) {
            log("info " + when + ": " + e);
        }
        try {
            StringBuilder sb = new StringBuilder("interfaces " + when + ":");
            java.util.Enumeration<java.net.NetworkInterface> en = java.net.NetworkInterface.getNetworkInterfaces();
            while (en != null && en.hasMoreElements()) {
                java.net.NetworkInterface ni = en.nextElement();
                sb.append(' ').append(ni.getName()).append('=');
                java.util.Enumeration<java.net.InetAddress> as = ni.getInetAddresses();
                while (as.hasMoreElements()) sb.append(as.nextElement().getHostAddress()).append(',');
            }
            log(sb.toString());
        } catch (Throwable e) {
            log("interfaces " + when + ": " + e);
        }
    }

    /** Switches it all off: remove the group, Wi-Fi Direct off. Also when the app is left before the 60 s. */
    static void stop() {
        if (mgr == null || channel == null || stopped) return;
        stopped = true;
        if (ui != null) ui.removeCallbacksAndMessages(null);
        try {
            Class<?> chanC = Class.forName("android.net.wifi.p2p.WifiP2pManager$Channel");
            mgr.getClass().getMethod("removeGroup", chanC, actionL).invoke(mgr, channel, listener(actionL, "removeGroup"));
            mgr.getClass().getMethod("setDirectEnabled", chanC, boolean.class, actionL).invoke(mgr, channel, false, listener(actionL, "setDirectEnabled(false)"));
            log("stop requested");
            if (wm != null && !radioWasOn) log("setWifiEnabled(false), as it was: " + wm.setWifiEnabled(false));
        } catch (Throwable e) {
            log("stop: " + e);
        }
    }

    /** A listener of any of the WifiP2pManager listener interfaces that logs each call and its arguments (and their getters). */
    private static Object listener(Class<?> iface, final String what) {
        return Proxy.newProxyInstance(iface.getClassLoader(), new Class<?>[] {iface}, new InvocationHandler() {
            public Object invoke(Object proxy, Method method, Object[] args) {
                if (method.getDeclaringClass() == Object.class) {
                    if (method.getName().equals("hashCode")) return System.identityHashCode(proxy);
                    if (method.getName().equals("equals")) return proxy == args[0];
                    return what;
                }
                StringBuilder sb = new StringBuilder(what + ": " + method.getName());
                if (args != null) for (Object a : args) sb.append(" | ").append(describe(a));
                log(sb.toString());
                return null;
            }
        });
    }

    private static String describe(Object a) {
        if (a == null) return "null";
        StringBuilder sb = new StringBuilder(String.valueOf(a).replace('\n', ' '));
        for (Method g : a.getClass().getMethods()) {
            String n = g.getName();
            if (g.getParameterTypes().length == 0 && (n.startsWith("get") || n.startsWith("is")) && g.getDeclaringClass() != Object.class) {
                try { sb.append(" [").append(n).append('=').append(g.invoke(a)).append(']'); } catch (Throwable ignored) {}
            }
        }
        return sb.toString();
    }

    private static synchronized void log(String s) {
        try {
            FileWriter w = new FileWriter(out, true);
            w.write(String.format("%tT  %s%n", new java.util.Date(), s));
            w.close();
        } catch (Throwable ignored) {}
    }
}
