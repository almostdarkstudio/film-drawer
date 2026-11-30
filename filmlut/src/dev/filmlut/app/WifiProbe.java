package dev.filmlut.app;

import android.content.Context;

import java.io.File;
import java.io.FileWriter;
import java.lang.reflect.Method;
import java.util.Arrays;

/**
 * 0.78 research probe (docs/research/WIFI.md): can an app on this camera use Sony's Wi-Fi Direct, so Film Drawer could
 * one day offer its photos to a phone itself? With FILMDRAW\DEBUG.TXT on the card only, once per start, it READS and
 * writes FILMDRAW\WIFI.TXT: the Wi-Fi state, the system services, and what the "wifi-direct" service offers (method
 * names; only argument-less get/is reads are called). It turns nothing on, joins nothing, sends nothing.
 */
final class WifiProbe {
    private WifiProbe() {}

    static void runInBackground(final Context ctx) {
        if (!Diag.verbose()) return;
        Thread t = new Thread(new Runnable() {
            public void run() {
                StringBuilder sb = new StringBuilder();
                sb.append(new java.util.Date()).append("  Film Drawer Wi-Fi probe (read only)\n");
                try { probe(ctx, sb); } catch (Throwable e) { sb.append("probe stopped: ").append(e).append('\n'); }
                try {
                    File f = new File(Photos.appDir(), "WIFI.TXT");
                    f.getParentFile().mkdirs();
                    FileWriter w = new FileWriter(f, false);
                    w.write(sb.toString());
                    w.close();
                } catch (Throwable ignored) {
                }
            }
        }, "filmlut-wifiprobe");
        t.setDaemon(true);
        t.setPriority(Thread.MIN_PRIORITY);
        t.start();
    }

    private static void probe(Context ctx, StringBuilder sb) {
        // 1. plain Android Wi-Fi state
        try {
            android.net.wifi.WifiManager wm = (android.net.wifi.WifiManager) ctx.getSystemService(Context.WIFI_SERVICE);
            if (wm == null) sb.append("wifi: no WifiManager\n");
            else sb.append("wifi: enabled ").append(wm.isWifiEnabled()).append(", state ").append(wm.getWifiState())
                    .append(", info ").append(wm.getConnectionInfo()).append('\n');
        } catch (Throwable e) {
            sb.append("wifi: ").append(e).append('\n');
        }
        // 2. every system service name (android.os.ServiceManager.listServices, hidden API)
        try {
            Class<?> sm = Class.forName("android.os.ServiceManager");
            String[] names = (String[]) sm.getMethod("listServices").invoke(null);
            if (names != null) { Arrays.sort(names); sb.append("services (").append(names.length).append("): ").append(Arrays.toString(names)).append('\n'); }
        } catch (Throwable e) {
            sb.append("services: ").append(e).append('\n');
        }
        // 3. Sony's Wi-Fi services, as an app sees them
        for (String name : new String[] {"wifi-direct", "wifi-setting", "wifisetting", "wifi_p2p", "wifip2p"}) {
            Object o;
            try { o = ctx.getSystemService(name); } catch (Throwable e) { sb.append(name).append(": ").append(e).append('\n'); continue; }
            sb.append(name).append(": ").append(o == null ? "none" : o.getClass().getName()).append('\n');
            if (o == null) continue;
            Method[] ms = o.getClass().getMethods();
            Arrays.sort(ms, new java.util.Comparator<Method>() {
                public int compare(Method a, Method b) { return a.getName().compareTo(b.getName()); }
            });
            for (Method m : ms) {
                if (m.getDeclaringClass() == Object.class) continue;
                sb.append("    ").append(m.getName()).append(Arrays.toString(m.getParameterTypes())).append(" -> ").append(m.getReturnType().getSimpleName());
                String n = m.getName();
                // reads only: no arguments, get/is, nothing that starts, stops, sets, creates or connects
                if (m.getParameterTypes().length == 0 && (n.startsWith("get") || n.startsWith("is"))) {
                    try { sb.append("  = ").append(m.invoke(o)); } catch (Throwable e) { sb.append("  (").append(e.getClass().getSimpleName()).append(')'); }
                }
                sb.append('\n');
            }
        }
        // 4. the Sony classes the framework stubs name: are they on this camera?
        for (String c : new String[] {"com.sony.wifi.direct.DirectManager", "com.sony.wifi.p2p.WifiP2pExtManager",
                "android.app.WifiSettingManager", "com.sony.scalar.sysnetutil.ScalarWifiInfo"}) {
            try { Class.forName(c); sb.append("class ").append(c).append(": present\n"); }
            catch (Throwable e) { sb.append("class ").append(c).append(": ").append(e.getClass().getSimpleName()).append('\n'); }
        }
    }
}
