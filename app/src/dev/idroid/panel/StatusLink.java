// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.Manifest;
import android.annotation.SuppressLint;
import android.content.Context;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.RouteInfo;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.telephony.SignalStrength;
import android.telephony.SubscriptionManager;
import android.telephony.TelephonyCallback;
import android.telephony.TelephonyDisplayInfo;
import android.telephony.TelephonyManager;

import java.io.File;
import java.io.IOException;
import java.io.OutputStream;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;

/**
 * Mirrors real host cellular carrier, signal bars, radio technology (LTE/4G/5G), and Wi-Fi state
 * to ikernel (kernel/status.h), where idroid-statusd publishes them to iOS SystemStatus.
 */
final class StatusLink {
    private static final int MAGIC = 0x54534449;  // 'IDST'

    private static StatusLink instance;

    private final Context app;
    private final Object lock = new Object();
    private byte[] last;
    private boolean fresh;
    private LocalSocket socket;
    private boolean started;
    private volatile int overrideDisplayNetType = -1;
    private volatile boolean telephonyCallbackRegistered;

    private StatusLink(Context c) {
        app = c;
    }

    static File socketPath(Context c) {
        return new File(Kernel.home(c), "status.sock");
    }

    static synchronized void start(Context c) {
        if (instance == null) instance = new StatusLink(c.getApplicationContext());
        instance.begin();
    }

    static synchronized void refresh() {
        if (instance != null) instance.publish();
    }

    private void begin() {
        if (started) return;
        started = true;

        ConnectivityManager cm = app.getSystemService(ConnectivityManager.class);
        if (cm != null) {
            NetworkRequest req = new NetworkRequest.Builder()
                    .addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                    .build();
            try {
                cm.registerNetworkCallback(req, new ConnectivityManager.NetworkCallback() {
                    @Override public void onAvailable(Network network) { publish(); }
                    @Override public void onCapabilitiesChanged(Network network, NetworkCapabilities caps) { publish(); }
                    @Override public void onLost(Network network) { publish(); }
                });
            } catch (RuntimeException ignored) {}
        }

        if (Build.VERSION.SDK_INT >= 31) {
            registerTelephonyCallback();
        }

        Thread poll = new Thread(this::pollLoop, "status-poll");
        poll.setDaemon(true);
        poll.start();

        Thread link = new Thread(this::run, "status-link");
        link.setDaemon(true);
        link.start();
    }

    private void registerTelephonyCallback() {
        if (Build.VERSION.SDK_INT < 31) return;
        TelephonyManager tm = app.getSystemService(TelephonyManager.class);
        if (tm == null) return;
        try {
            if (Build.VERSION.SDK_INT >= 24) {
                int subId = SubscriptionManager.getDefaultDataSubscriptionId();
                if (subId != SubscriptionManager.INVALID_SUBSCRIPTION_ID) {
                    tm = tm.createForSubscriptionId(subId);
                }
            }
            tm.registerTelephonyCallback(app.getMainExecutor(), new DisplayCallback());
            telephonyCallbackRegistered = true;
        } catch (RuntimeException ignored) {}
    }

    @android.annotation.TargetApi(31)
    private final class DisplayCallback extends TelephonyCallback implements TelephonyCallback.DisplayInfoListener {
        @Override
        public void onDisplayInfoChanged(TelephonyDisplayInfo info) {
            int ov = info.getOverrideNetworkType();
            int nt = info.getNetworkType();
            overrideDisplayNetType = mapRadioType(nt, ov);
            publish();
        }
    }

    private void pollLoop() {
        while (true) {
            if (Build.VERSION.SDK_INT >= 31 && !telephonyCallbackRegistered) {
                registerTelephonyCallback();
            }
            publish();
            try { Thread.sleep(4000); }
            catch (InterruptedException e) { return; }
        }
    }

    private void publish() {
        byte[] packet = buildPacket();
        synchronized (lock) {
            if (Arrays.equals(packet, last)) return;
            last = packet;
            fresh = true;
            lock.notifyAll();
        }
        int opLen = packet[10] & 0xff;
        String op = opLen > 0 ? new String(packet, 12, opLen, StandardCharsets.UTF_8) : "";
        android.util.Log.i("iDroid", "status: sim=" + packet[4] + " cell=" + packet[5]
                + " bars=" + packet[6] + " net=" + packet[7]
                + " wifi=" + packet[8] + " wbars=" + packet[9]
                + " op=" + op);
    }

    @SuppressLint("MissingPermission")
    private byte[] buildPacket() {
        boolean wifiActive = false;
        int wifiBars = 0;
        boolean cellActive = false;
        Network cellNetwork = null;
        ConnectivityManager cm = app.getSystemService(ConnectivityManager.class);
        if (cm != null) {
            Network active = cm.getActiveNetwork();
            if (active != null) {
                NetworkCapabilities ac = cm.getNetworkCapabilities(active);
                if (ac != null && ac.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) {
                    wifiActive = true;
                } else if (ac != null && ac.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) {
                    cellActive = true;
                    cellNetwork = active;
                }
            }
            if (!cellActive || (active == null && !wifiActive)) {
                for (Network net : cm.getAllNetworks()) {
                    NetworkCapabilities nc = cm.getNetworkCapabilities(net);
                    if (nc == null) continue;
                    if (!wifiActive && active == null
                            && nc.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
                            && nc.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                            && nc.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED)) {
                        wifiActive = true;
                    }
                    if (!cellActive && nc.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) {
                        cellActive = true;
                        if (cellNetwork == null) cellNetwork = net;
                    }
                }
            }
        }
        byte[] cellIp4 = new byte[4];
        byte[] cellMask4 = new byte[4];
        byte[] cellGw4 = new byte[4];
        if (cellActive && cm != null && cellNetwork != null) {
            LinkProperties lp = null;
            try {
                lp = cm.getLinkProperties(cellNetwork);
            } catch (RuntimeException ignored) {}
            if (lp != null) {
                for (LinkAddress la : lp.getLinkAddresses()) {
                    InetAddress addr = la.getAddress();
                    if (addr instanceof Inet4Address && !addr.isLoopbackAddress()) {
                        cellIp4 = addr.getAddress();
                        int prefix = Math.max(0, Math.min(32, la.getPrefixLength()));
                        int m = prefix == 0 ? 0 : (int) (0xffffffffL << (32 - prefix));
                        cellMask4[0] = (byte) ((m >>> 24) & 0xff);
                        cellMask4[1] = (byte) ((m >>> 16) & 0xff);
                        cellMask4[2] = (byte) ((m >>> 8) & 0xff);
                        cellMask4[3] = (byte) (m & 0xff);
                        break;
                    }
                }
                for (RouteInfo ri : lp.getRoutes()) {
                    InetAddress gw = ri.getGateway();
                    if (ri.isDefaultRoute() && gw instanceof Inet4Address) {
                        cellGw4 = gw.getAddress();
                        break;
                    }
                }
            }
        }
        if (cellActive && cellIp4[0] == 0 && cellIp4[1] == 0 && cellIp4[2] == 0 && cellIp4[3] == 0) {
            // IPv6-only / CLAT464 cellular networks still route IPv4 sockets through Android's host stack.
            cellIp4 = new byte[] { 10, 64, 0, 2 };
            cellMask4 = new byte[] { (byte) 255, (byte) 255, (byte) 255, 0 };
            cellGw4 = new byte[] { 10, 64, 0, 1 };
        } else if (cellActive && cellGw4[0] == 0 && cellGw4[1] == 0 && cellGw4[2] == 0 && cellGw4[3] == 0) {
            cellGw4 = new byte[] {
                (byte) (cellIp4[0] & cellMask4[0]),
                (byte) (cellIp4[1] & cellMask4[1]),
                (byte) (cellIp4[2] & cellMask4[2]),
                (byte) ((cellIp4[3] & cellMask4[3]) | 1)
            };
        }
        if (wifiActive) {
            WifiManager wm = app.getSystemService(WifiManager.class);
            WifiInfo info = wm != null ? wm.getConnectionInfo() : null;
            int rssi = info != null ? info.getRssi() : -55;
            if (rssi >= -55) wifiBars = 3;
            else if (rssi >= -70) wifiBars = 2;
            else wifiBars = 1;
        }

        boolean simPresent = false;
        int cellBars = 0;
        int dataNetType = 0;
        String carrier = "";
        TelephonyManager tm = app.getSystemService(TelephonyManager.class);
        if (tm != null) {
            int subId = SubscriptionManager.INVALID_SUBSCRIPTION_ID;
            if (Build.VERSION.SDK_INT >= 24) {
                subId = SubscriptionManager.getDefaultDataSubscriptionId();
                if (subId != SubscriptionManager.INVALID_SUBSCRIPTION_ID) {
                    tm = tm.createForSubscriptionId(subId);
                }
            }
            int simState = tm.getSimState();
            simPresent = simState == TelephonyManager.SIM_STATE_READY;
            carrier = usableCarrier(tm.getNetworkOperatorName());
            SubscriptionManager sm = Build.VERSION.SDK_INT >= 22
                    ? app.getSystemService(SubscriptionManager.class) : null;
            if (carrier.isEmpty() && sm != null && Build.VERSION.SDK_INT >= 22
                    && subId != SubscriptionManager.INVALID_SUBSCRIPTION_ID) {
                try {
                    android.telephony.SubscriptionInfo info = sm.getActiveSubscriptionInfo(subId);
                    if (info != null) {
                        carrier = usableCarrier(info.getCarrierName());
                        if (carrier.isEmpty()) carrier = usableCarrier(info.getDisplayName());
                    }
                } catch (SecurityException ignored) {}
            }
            if (carrier.isEmpty()) {
                carrier = usableCarrier(tm.getSimOperatorName());
            }
            if (carrier.isEmpty() && sm != null && Build.VERSION.SDK_INT >= 22) {
                try {
                    java.util.List<android.telephony.SubscriptionInfo> list = sm.getActiveSubscriptionInfoList();
                    if (list != null) {
                        for (android.telephony.SubscriptionInfo info : list) {
                            if (info == null) continue;
                            carrier = usableCarrier(info.getCarrierName());
                            if (carrier.isEmpty()) carrier = usableCarrier(info.getDisplayName());
                            if (!carrier.isEmpty()) break;
                        }
                    }
                } catch (SecurityException ignored) {}
            }
            if (simPresent || !carrier.isEmpty()) simPresent = true;
            if (Build.VERSION.SDK_INT >= 28) {
                SignalStrength ss = tm.getSignalStrength();
                if (ss != null) {
                    int lvl = ss.getLevel();
                    cellBars = Math.max(0, Math.min(4, lvl));
                }
            }
            if (overrideDisplayNetType > 0) {
                dataNetType = overrideDisplayNetType;
            } else if (app.checkSelfPermission(Manifest.permission.READ_PHONE_STATE) == PackageManager.PERMISSION_GRANTED) {
                try {
                    dataNetType = mapRadioType(tm.getDataNetworkType(), 0);
                    if (dataNetType == 0) {
                        dataNetType = mapRadioType(tm.getVoiceNetworkType(), 0);
                    }
                } catch (SecurityException ignored) {}
            }
            if (dataNetType == 0 && cellActive) {
                dataNetType = 5;  // LTE fallback if active cellular transport lacks READ_PHONE_STATE
            }
            if (cellBars == 0 && (cellActive || !carrier.isEmpty())) {
                cellBars = 3;
            }
        }

        byte[] opBytes = carrier.getBytes(StandardCharsets.UTF_8);
        int opLen = Math.min(63, opBytes.length);
        ByteBuffer b = ByteBuffer.allocate(88).order(ByteOrder.LITTLE_ENDIAN);
        b.putInt(MAGIC);
        b.put((byte) (simPresent ? 1 : 0));
        b.put((byte) (cellActive ? 1 : 0));
        b.put((byte) cellBars);
        b.put((byte) dataNetType);
        b.put((byte) (wifiActive ? 1 : 0));
        b.put((byte) wifiBars);
        b.put((byte) opLen);
        b.put((byte) 0);
        b.put(opBytes, 0, opLen);
        if (opLen < 64) b.put(new byte[64 - opLen]);
        b.put(cellIp4);
        b.put(cellMask4);
        b.put(cellGw4);
        return b.array();
    }

    private static String usableCarrier(CharSequence cs) {
        if (cs == null) return "";
        String s = cs.toString().trim();
        if (s.isEmpty()) return "";
        String norm = s.toLowerCase(java.util.Locale.US);
        while (norm.endsWith(".")) norm = norm.substring(0, norm.length() - 1).trim();
        if (norm.equals("searching") || norm.equals("no service")
                || norm.equals("emergency calls only") || norm.equals("emergency")
                || norm.equals("limited service") || norm.equals("sos only")) {
            return "";
        }
        return s;
    }

    private static int mapRadioType(int networkType, int overrideType) {
        if (Build.VERSION.SDK_INT >= 30) {
            if (overrideType == TelephonyDisplayInfo.OVERRIDE_NETWORK_TYPE_NR_NSA_MMWAVE
                    || overrideType == TelephonyDisplayInfo.OVERRIDE_NETWORK_TYPE_NR_ADVANCED) {
                return 7;  // 5G+
            }
            if (overrideType == TelephonyDisplayInfo.OVERRIDE_NETWORK_TYPE_NR_NSA) {
                return 6;  // 5G
            }
            if (overrideType == TelephonyDisplayInfo.OVERRIDE_NETWORK_TYPE_LTE_CA
                    || overrideType == TelephonyDisplayInfo.OVERRIDE_NETWORK_TYPE_LTE_ADVANCED_PRO) {
                return 5;  // LTE
            }
        }
        switch (networkType) {
            case TelephonyManager.NETWORK_TYPE_NR:
                return 6;  // 5G
            case TelephonyManager.NETWORK_TYPE_LTE:
            case TelephonyManager.NETWORK_TYPE_IWLAN:
                return 5;  // LTE
            case TelephonyManager.NETWORK_TYPE_HSPAP:
            case TelephonyManager.NETWORK_TYPE_HSPA:
            case TelephonyManager.NETWORK_TYPE_HSDPA:
            case TelephonyManager.NETWORK_TYPE_HSUPA:
                return 4;  // 4G
            case TelephonyManager.NETWORK_TYPE_UMTS:
            case TelephonyManager.NETWORK_TYPE_EVDO_0:
            case TelephonyManager.NETWORK_TYPE_EVDO_A:
            case TelephonyManager.NETWORK_TYPE_EVDO_B:
            case TelephonyManager.NETWORK_TYPE_TD_SCDMA:
                return 3;  // 3G
            case TelephonyManager.NETWORK_TYPE_EDGE:
                return 2;  // E
            case TelephonyManager.NETWORK_TYPE_GPRS:
            case TelephonyManager.NETWORK_TYPE_CDMA:
            case TelephonyManager.NETWORK_TYPE_1xRTT:
                return 1;  // GPRS / 1x
            default:
                return 0;
        }
    }

    private void run() {
        String path = socketPath(app).getPath();
        while (true) {
            try { Thread.sleep(200); }
            catch (InterruptedException e) { return; }
            try (LocalSocket s = new LocalSocket()) {
                s.connect(new LocalSocketAddress(path, LocalSocketAddress.Namespace.FILESYSTEM));
                OutputStream out = s.getOutputStream();
                synchronized (lock) { socket = s; }
                byte[] pending = buildPacket();
                synchronized (lock) { last = pending; fresh = false; }
                out.write(pending);
                out.flush();
                while (true) {
                    synchronized (lock) {
                        while (!fresh) lock.wait();
                        pending = last;
                        fresh = false;
                    }
                    out.write(pending);
                    out.flush();
                }
            } catch (IOException e) {
                synchronized (lock) { socket = null; }
            } catch (InterruptedException e) {
                return;
            }
        }
    }
}
