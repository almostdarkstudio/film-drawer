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

## Probe result (a7R II, firmware 4.01, 30 Nov 2026)
- Wi-Fi off (state 1, not connected); the probe changed nothing.
- System services include `wifi`, `wifip2p` and `wifisetting` (68 services in all).
- `getSystemService("wifip2p")` gives `com.sony.wifi.p2p.WifiP2pExtManager`: Android's Wi-Fi Direct manager
  (WifiP2pManager API) on this 2.3-based system, plus Sony extras. Methods include `initialize`, `createGroup` (the
  camera as group owner: its own network), `requestGroupInfo` (network name and passphrase), `requestConnectionInfo`
  (its address), `removeGroup`, `setDirectEnabled`, `isDirectEnabled`, `setSsidPostfix`, `setDeviceName`.
- `wifi-direct` (DirectManager) is not a service an app gets, though the class is there; WifiP2pExtManager is the way.
- Present: com.sony.wifi.direct.DirectManager, com.sony.wifi.p2p.WifiP2pExtManager, android.app.WifiSettingManager,
  com.sony.scalar.sysnetutil.ScalarWifiInfo.

## Next
Probe 2 (needs the user's go-ahead: it switches the radio on): initialize a channel, setDirectEnabled(true),
createGroup, log the group's name, passphrase and address, wait 60 s, removeGroup, setDirectEnabled(false). Needs
CHANGE_WIFI_STATE (and INTERNET only once a page is served). No server yet.

## Probe 2 result (30 Nov 2026)
- initialize: a channel (OK). setDirectEnabled(true): onFailure 0 (ERROR). createGroup: onFailure 2 (BUSY).
- No group at 8, 30, 55 s (groupFormed false); the phone saw no DIRECT- network. removeGroup: onFailure 2 (none);
  setDirectEnabled(false): onSuccess. Left clean.
- NetworkInterface listing: SocketException (no INTERNET permission; harmless).
- Likely: the Wi-Fi radio itself was off (probe 1: WifiManager state 1, disabled), and Wi-Fi Direct needs it on; or the
  camera's Airplane Mode. Sony's own apps may also switch Wi-Fi on through WifiSettingManager rather than directly.

## Next
Probe 3: WifiManager.setWifiEnabled(true), wait for WIFI_STATE_ENABLED (up to 15 s), then setDirectEnabled(true) and
createGroup as before; at the end restore the radio to how it was. First check Airplane Mode is off on the camera.
