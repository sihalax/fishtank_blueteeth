package com.fishtank.controller;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.AlertDialog;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothSocket;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.webkit.JavascriptInterface;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.ArrayAdapter;

import org.json.JSONObject;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * 智能鱼缸 Android 蓝牙终端：
 * 内嵌 tools/console/ 网页界面，支持实时扫描附近经典蓝牙（无需先在系统设置里配对）
 * 并使用三层 SPP 回退策略稳定连接 HC-05。
 */
public class MainActivity extends Activity {

    private static final UUID SPP_UUID =
            UUID.fromString("00001101-0000-1000-8000-00805F9B34FB");
    private static final int REQ_BT_PERMISSIONS = 1001;
    private static final int REQ_ENABLE_BT = 1002;

    private WebView webView;
    private BluetoothAdapter btAdapter;

    private volatile BluetoothSocket btSocket;
    private volatile OutputStream btOut;
    private volatile boolean connected = false;
    private volatile String connectedName = "";

    private final ExecutorService ioExecutor = Executors.newSingleThreadExecutor();
    private final ExecutorService txExecutor = Executors.newSingleThreadExecutor();

    /* 实时蓝牙扫描弹窗状态 */
    private final Map<String, BluetoothDevice> discoveredMap = new LinkedHashMap<>();
    private final List<BluetoothDevice> dialogDevices = new ArrayList<>();
    private final List<String> dialogLabels = new ArrayList<>();
    private ArrayAdapter<String> dialogAdapter;
    private AlertDialog scanDialog;
    private boolean receiverRegistered = false;

    private final BroadcastReceiver discoveryReceiver = new BroadcastReceiver() {
        @SuppressLint("MissingPermission")
        @Override
        public void onReceive(Context context, Intent intent) {
            String action = intent.getAction();
            if (BluetoothDevice.ACTION_FOUND.equals(action)) {
                BluetoothDevice dev;
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                    dev = intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice.class);
                } else {
                    dev = intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE);
                }
                if (dev != null && dev.getAddress() != null) {
                    if (!discoveredMap.containsKey(dev.getAddress())) {
                        discoveredMap.put(dev.getAddress(), dev);
                        refreshScanDialogList();
                    }
                }
            } else if (BluetoothAdapter.ACTION_DISCOVERY_FINISHED.equals(action)) {
                if (scanDialog != null && scanDialog.isShowing()) {
                    scanDialog.setTitle("选择鱼缸蓝牙（扫描完成）");
                }
            }
        }
    };

    @SuppressLint("SetJavaScriptEnabled")
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        BluetoothManager mgr = (BluetoothManager) getSystemService(BLUETOOTH_SERVICE);
        btAdapter = (mgr != null) ? mgr.getAdapter() : BluetoothAdapter.getDefaultAdapter();

        webView = new WebView(this);
        webView.setBackgroundColor(Color.parseColor("#06131F"));

        WebSettings ws = webView.getSettings();
        ws.setJavaScriptEnabled(true);
        ws.setDomStorageEnabled(true);
        ws.setAllowFileAccess(true);
        ws.setUseWideViewPort(true);
        ws.setLoadWithOverviewMode(true);

        webView.setWebViewClient(new WebViewClient());
        webView.addJavascriptInterface(new BtJsBridge(), "AndroidBT");
        setContentView(webView);

        webView.loadUrl("file:///android_asset/console/index.html");
    }

    @Override
    public void onBackPressed() {
        if (webView != null && webView.canGoBack()) {
            webView.goBack();
        } else {
            super.onBackPressed();
        }
    }

    @Override
    protected void onDestroy() {
        stopDiscoveryQuietly();
        unregisterDiscoveryReceiver();
        disconnectInternal(false);
        ioExecutor.shutdownNow();
        txExecutor.shutdownNow();
        if (webView != null) {
            webView.destroy();
        }
        super.onDestroy();
    }

    private boolean hasBtPermissions() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            return checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED
                    && checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) == PackageManager.PERMISSION_GRANTED;
        }
        return checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED;
    }

    private void requestBtPermissions() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            requestPermissions(
                    new String[]{
                            Manifest.permission.BLUETOOTH_CONNECT,
                            Manifest.permission.BLUETOOTH_SCAN
                    },
                    REQ_BT_PERMISSIONS
            );
        } else {
            requestPermissions(
                    new String[]{Manifest.permission.ACCESS_FINE_LOCATION},
                    REQ_BT_PERMISSIONS
            );
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_BT_PERMISSIONS) {
            if (hasBtPermissions()) {
                showScanAndPickDialog();
            } else {
                notifyToast("未授予蓝牙/扫描权限，请在系统设置中开启");
            }
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_ENABLE_BT && resultCode == RESULT_OK) {
            showScanAndPickDialog();
        }
    }

    private void registerDiscoveryReceiver() {
        if (receiverRegistered) return;
        IntentFilter filter = new IntentFilter();
        filter.addAction(BluetoothDevice.ACTION_FOUND);
        filter.addAction(BluetoothAdapter.ACTION_DISCOVERY_FINISHED);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            registerReceiver(discoveryReceiver, filter, Context.RECEIVER_EXPORTED);
        } else {
            registerReceiver(discoveryReceiver, filter);
        }
        receiverRegistered = true;
    }

    private void unregisterDiscoveryReceiver() {
        if (!receiverRegistered) return;
        try {
            unregisterReceiver(discoveryReceiver);
        } catch (Exception ignored) {
        }
        receiverRegistered = false;
    }

    @SuppressLint("MissingPermission")
    private void stopDiscoveryQuietly() {
        try {
            if (btAdapter != null && btAdapter.isDiscovering()) {
                btAdapter.cancelDiscovery();
            }
        } catch (Exception ignored) {
        }
    }

    @SuppressLint("MissingPermission")
    private void showScanAndPickDialog() {
        if (btAdapter == null) {
            notifyToast("当前设备不支持蓝牙");
            return;
        }
        if (!hasBtPermissions()) {
            requestBtPermissions();
            return;
        }
        if (!btAdapter.isEnabled()) {
            startActivityForResult(new Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE), REQ_ENABLE_BT);
            return;
        }

        registerDiscoveryReceiver();
        discoveredMap.clear();

        /* 先填入已配对设备，立刻可见 */
        Set<BluetoothDevice> bonded = btAdapter.getBondedDevices();
        if (bonded != null) {
            for (BluetoothDevice d : bonded) {
                if (d.getAddress() != null) {
                    discoveredMap.put(d.getAddress(), d);
                }
            }
        }

        dialogAdapter = new ArrayAdapter<>(this, android.R.layout.simple_list_item_1, dialogLabels);
        refreshScanDialogList();

        AlertDialog.Builder builder = new AlertDialog.Builder(this)
                .setTitle("正在扫描附近蓝牙…")
                .setAdapter(dialogAdapter, (dialog, which) -> {
                    stopDiscoveryQuietly();
                    if (which >= 0 && which < dialogDevices.size()) {
                        connectToDevice(dialogDevices.get(which));
                    }
                })
                .setNeutralButton("重新扫描", null)
                .setNegativeButton("取消", (d, w) -> stopDiscoveryQuietly());

        scanDialog = builder.create();
        scanDialog.setOnDismissListener(d -> stopDiscoveryQuietly());
        scanDialog.show();

        /* 拦截“重新扫描”按钮，避免点击后弹窗直接关闭 */
        if (scanDialog.getButton(AlertDialog.BUTTON_NEUTRAL) != null) {
            scanDialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(v -> startLiveScan());
        }

        startLiveScan();
    }

    @SuppressLint("MissingPermission")
    private void startLiveScan() {
        stopDiscoveryQuietly();
        if (scanDialog != null && scanDialog.isShowing()) {
            scanDialog.setTitle("正在扫描附近蓝牙…");
        }
        if (btAdapter != null) {
            btAdapter.startDiscovery();
        }
    }

    @SuppressLint("MissingPermission")
    private void refreshScanDialogList() {
        runOnUiThread(() -> {
            List<BluetoothDevice> list = new ArrayList<>(discoveredMap.values());
            Collections.sort(list, (a, b) -> {
                int sa = scoreDevice(a);
                int sb = scoreDevice(b);
                if (sa != sb) return Integer.compare(sb, sa);
                String na = a.getName() != null ? a.getName() : "";
                String nb = b.getName() != null ? b.getName() : "";
                return na.compareToIgnoreCase(nb);
            });

            dialogDevices.clear();
            dialogLabels.clear();
            for (BluetoothDevice d : list) {
                dialogDevices.add(d);
                String name = d.getName();
                if (name == null || name.trim().isEmpty()) {
                    name = "未命名蓝牙设备";
                }
                String tag = (d.getBondState() == BluetoothDevice.BOND_BONDED) ? "[已配对] " : "[附近] ";
                dialogLabels.add(tag + name + "\n" + d.getAddress());
            }
            if (dialogAdapter != null) {
                dialogAdapter.notifyDataSetChanged();
            }
        });
    }

    @SuppressLint("MissingPermission")
    private static int scoreDevice(BluetoothDevice d) {
        String name = d.getName();
        int score = (d.getBondState() == BluetoothDevice.BOND_BONDED) ? 1 : 0;
        if (name == null) return score;
        String u = name.toUpperCase();
        if (u.contains("FISHTANK")) return 10 + score;
        if (u.contains("HC-05") || u.contains("HC05") || u.contains("HC-06")) return 8 + score;
        if (u.contains("BT") || u.contains("SPP") || u.contains("SPP-CA")) return 4 + score;
        return score;
    }

    @SuppressLint("MissingPermission")
    private BluetoothSocket openSppSocketWithFallback(BluetoothDevice device) throws Exception {
        Exception lastErr;

        /* 策略 1：非加密 SPP（HC-05 最兼容，蓝牙调试助手默认方式） */
        BluetoothSocket sock = null;
        try {
            sock = device.createInsecureRfcommSocketToServiceRecord(SPP_UUID);
            sock.connect();
            return sock;
        } catch (Exception e) {
            lastErr = e;
            closeQuietly(sock);
        }

        /* 策略 2：标准加密 SPP */
        sock = null;
        try {
            sock = device.createRfcommSocketToServiceRecord(SPP_UUID);
            sock.connect();
            return sock;
        } catch (Exception e) {
            lastErr = e;
            closeQuietly(sock);
        }

        /* 策略 3：反射直连 RFCOMM 通道 1（兼容部分国产 ROM） */
        sock = null;
        try {
            Method m = device.getClass().getMethod("createInsecureRfcommSocket", int.class);
            sock = (BluetoothSocket) m.invoke(device, 1);
            if (sock != null) {
                sock.connect();
                return sock;
            }
        } catch (Exception e) {
            lastErr = e;
            closeQuietly(sock);
        }

        sock = null;
        try {
            Method m = device.getClass().getMethod("createRfcommSocket", int.class);
            sock = (BluetoothSocket) m.invoke(device, 1);
            if (sock != null) {
                sock.connect();
                return sock;
            }
        } catch (Exception e) {
            lastErr = e;
            closeQuietly(sock);
        }

        throw lastErr;
    }

    @SuppressLint("MissingPermission")
    private void connectToDevice(BluetoothDevice device) {
        disconnectInternal(false);
        String name = (device.getName() != null && !device.getName().isEmpty())
                ? device.getName()
                : device.getAddress();
        notifyToast("正在连接 " + name + " ...");

        ioExecutor.execute(() -> {
            BluetoothSocket sock = null;
            try {
                stopDiscoveryQuietly();
                sock = openSppSocketWithFallback(device);

                btSocket = sock;
                btOut = sock.getOutputStream();
                connected = true;
                connectedName = name;
                notifyState(true, name);

                readLoop(sock.getInputStream());
            } catch (Exception e) {
                notifyToast("连接失败: " + (e.getMessage() != null ? e.getMessage() : "请确认 HC-05 已上电且未被其他App占用"));
                closeQuietly(sock);
            } finally {
                boolean wasConnected = connected;
                connected = false;
                connectedName = "";
                btOut = null;
                closeQuietly(btSocket);
                btSocket = null;
                if (wasConnected) {
                    notifyState(false, "");
                }
            }
        });
    }

    private void readLoop(InputStream in) throws IOException {
        byte[] buf = new byte[512];
        StringBuilder lineBuf = new StringBuilder();
        while (connected) {
            int n = in.read(buf);
            if (n <= 0) break;
            String chunk = new String(buf, 0, n, StandardCharsets.UTF_8);
            for (int i = 0; i < chunk.length(); i++) {
                char c = chunk.charAt(i);
                if (c == '\r' || c == '\n') {
                    if (lineBuf.length() > 0) {
                        String line = lineBuf.toString();
                        lineBuf.setLength(0);
                        notifyRxLine(line, line.getBytes(StandardCharsets.UTF_8).length + 2);
                    }
                } else {
                    lineBuf.append(c);
                    if (lineBuf.length() > 512) {
                        lineBuf.setLength(0);
                    }
                }
            }
        }
    }

    private void disconnectInternal(boolean notify) {
        boolean was = connected;
        connected = false;
        btOut = null;
        closeQuietly(btSocket);
        btSocket = null;
        if (notify && was) {
            notifyState(false, "");
        }
    }

    private static void closeQuietly(BluetoothSocket s) {
        if (s != null) {
            try {
                s.close();
            } catch (IOException ignored) {
            }
        }
    }

    private void evalJs(String script) {
        runOnUiThread(() -> {
            if (webView != null) {
                webView.evaluateJavascript(script, null);
            }
        });
    }

    private void notifyState(boolean isConn, String name) {
        String js = "window.__fishTankNative && window.__fishTankNative.onState("
                + isConn + "," + JSONObject.quote(name != null ? name : "") + ");";
        evalJs(js);
    }

    private void notifyRxLine(String line, int byteLen) {
        String js = "window.__fishTankNative && window.__fishTankNative.onLine("
                + JSONObject.quote(line) + "," + byteLen + ");";
        evalJs(js);
    }

    private void notifyToast(String msg) {
        String js = "window.__fishTankNative && window.__fishTankNative.onToast("
                + JSONObject.quote(msg) + ");";
        evalJs(js);
    }

    private final class BtJsBridge {
        @JavascriptInterface
        public void pickAndConnect() {
            runOnUiThread(MainActivity.this::showScanAndPickDialog);
        }

        @JavascriptInterface
        public void disconnect() {
            disconnectInternal(true);
        }

        @JavascriptInterface
        public boolean isConnected() {
            return connected;
        }

        @JavascriptInterface
        public void send(String text) {
            if (!connected || text == null) return;
            final byte[] data = text.getBytes(StandardCharsets.UTF_8);
            txExecutor.execute(() -> {
                OutputStream out = btOut;
                if (out == null) return;
                try {
                    out.write(data);
                    out.flush();
                } catch (IOException e) {
                    notifyToast("蓝牙发送失败: " + e.getMessage());
                    disconnectInternal(true);
                }
            });
        }
    }
}
