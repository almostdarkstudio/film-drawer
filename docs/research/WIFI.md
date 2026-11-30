# Wi-Fi transfer to a phone: a first look (not a feature)

Question (30 Nov 2026): can Film Drawer send its converted photos to a phone itself? Sony's own app is slow and
unpredictable, and it only sees DCIM, so it cannot send Film Drawer's photos (they are in FILMDRAW) at all.

## What the platform offers
- Sony's own camera apps use Wi-Fi: Smart Remote (srctrl), Sync to Smartphone and Digital Filter declare INTERNET,
  ACCESS/CHANGE_WIFI_STATE and ACCESS_NETWORK_STATE. So apps on these bodies may use the network.
- The OpenMemories framework (vendor/OpenMemories-Framework, stubs only, no examples) lists Sony's Wi-Fi APIs:
  - `com.sony.wifi.direct.DirectManager` (service "wifi-direct"): Wi-Fi Direct groups (the camera as "group owner",
    the DIRECT-xxxx network phones join), with broadcasts for group created, a phone (station) connected or gone.
  - `com.sony.wifi.p2p.WifiP2pExtManager`, `android.app.WifiSettingManager` (Sony's Wi-Fi setting service),
    `com.sony.scalar.sysnetutil.ScalarWifiInfo`.
- Plain Android networking (java.net sockets) comes with the INTERNET permission.

## A possible design
1. MENU > Send to phone: the camera starts a Wi-Fi Direct group and shows its network name and password.
2. The phone joins that network, opens its browser at the address shown (e.g. http://192.168.122.1/).
3. Film Drawer serves a small read-only web page: the converted photos (FILMDRAW only), newest first, tap to save.
No phone app needed. Read-only, only FILMDRAW, only on the camera's own password-protected network, only while
that screen is open.

## Unknowns (why this is a first look, not a plan)
- Whether a third-party app may start a Wi-Fi Direct group: the API is undocumented, and no open-source app shows it.
- How fast it is: Sony's slowness may be its protocol rather than the radio; a plain HTTP download could be faster.
- Battery and heat while it runs.
- Project rules: the CLAUDE.md ban on pmca-console's `wifi` command is about configuring the camera over USB, not
  this, but any network feature needs the user's explicit go-ahead first.

## Next step, if wanted
A probe build (DEBUG.TXT only): look up the "wifi-direct" service and the Wi-Fi state and write what is there to
FILMDRAW\WIFI.TXT. It turns nothing on and sends nothing. That answers the first unknown before any real work.
