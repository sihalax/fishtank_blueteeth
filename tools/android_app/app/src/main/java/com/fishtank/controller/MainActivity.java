package com.fishtank.controller;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.AlertDialog;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothSocket;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.webkit.JavascriptInterface;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import org.json.JSONObject;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * 智能鱼缸 Android 蓝牙终端：
 * 内嵌 tools/console/ 网页界面，通过经典蓝牙 SPP (HC-05) 与 STM32F407 USART3 无线通信。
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
        disconnectInternal(false);
        ioExecutor.shutdownNow();
        txExecutor.shutdownNow();
        if (webView != null) {
            webView.destroy();
        }
        super.onDestroy();
    }

    private boolean hasBtPermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            return checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT)
                    == PackageManager.PERMISSION_GRANTED;
        }
        return true;
    }

    private void requestBtPermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            requestPermissions(
                    new String[]{
                            Manifest.permission.BLUETOOTH_CONNECT,
                            Manifest.permission.BLUETOOTH_SCAN
                    },
                    REQ_BT_PERMISSIONS
            );
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_BT_PERMISSIONS) {
            if (hasBtPermission()) {
                showPairedDevicesDialog();
            } else {
                notifyToast("未授予蓝牙连接权限，请在系统设置中开启");
            }
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_ENABLE_BT && resultCode == RESULT_OK) {
            showPairedDevicesDialog();
        }
    }

    @SuppressLint("MissingPermission")
    private void showPairedDevicesDialog() {
        if (btAdapter == null) {
            notifyToast("当前设备不支持蓝牙");
            return;
        }
        if (!hasBtPermission()) {
            requestBtPermission();
            return;
        }
        if (!btAdapter.isEnabled()) {
            startActivityForResult(new Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE), REQ_ENABLE_BT);
            return;
        }

        Set<BluetoothDevice> bonded = btAdapter.getBondedDevices();
        if (bonded == null || bonded.isEmpty()) {
            notifyToast("请先在手机系统蓝牙设置中配对 HC-05 / FishTank（密码 1234）");
            return;
        }

        List<BluetoothDevice> devices = new ArrayList<>(bonded);
        Collections.sort(devices, (a, b) -> {
            int sa = scoreDeviceName(a.getName());
            int sb = scoreDeviceName(b.getName());
            if (sa != sb) return Integer.compare(sb, sa);
            String na = a.getName() != null ? a.getName() : "";
            String nb = b.getName() != null ? b.getName() : "";
            return na.compareToIgnoreCase(nb);
        });

        String[] labels = new String[devices.size()];
        for (int i = 0; i < devices.size(); i++) {
            String name = devices.get(i).getName();
            if (name == null || name.isEmpty()) name = "未知蓝牙设备";
            labels[i] = name + "\n" + devices.get(i).getAddress();
        }

        new AlertDialog.Builder(this)
                .setTitle("选择已配对的鱼缸蓝牙 (HC-05)")
                .setItems(labels, (dialog, which) -> connectToDevice(devices.get(which)))
                .setNegativeButton("取消", null)
                .show();
    }

    private static int scoreDeviceName(String name) {
        if (name == null) return 0;
        String u = name.toUpperCase();
        if (u.contains("FISHTANK")) return 3;
        if (u.contains("HC-05") || u.contains("HC05")) return 2;
        if (u.contains("BT") || u.contains("SPP")) return 1;
        return 0;
    }

    @SuppressLint("MissingPermission")
    private void connectToDevice(BluetoothDevice device) {
        disconnectInternal(false);
        String name = device.getName() != null ? device.getName() : device.getAddress();
        notifyToast("正在连接 " + name + " ...");

        ioExecutor.execute(() -> {
            BluetoothSocket sock = null;
            try {
                if (btAdapter != null) {
                    btAdapter.cancelDiscovery();
                }
                try {
                    sock = device.createRfcommSocketToServiceRecord(SPP_UUID);
                    sock.connect();
                } catch (IOException primaryErr) {
                    /* 部分国产机型标准 UUID 建连失败时，回退 RFCOMM 通道 1 */
                    closeQuietly(sock);
                    Method m = device.getClass().getMethod("createRfcommSocket", int.class);
                    sock = (BluetoothSocket) m.invoke(device, 1);
                    if (sock == null) throw primaryErr;
                    sock.connect();
                }

                btSocket = sock;
                btOut = sock.getOutputStream();
                connected = true;
                connectedName = name;
                notifyState(true, name);

                readLoop(sock.getInputStream());
            } catch (Exception e) {
                notifyToast("蓝牙连接失败: " + (e.getMessage() != null ? e.getMessage() : "请确认 HC-05 已上电"));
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
            runOnUiThread(MainActivity.this::showPairedDevicesDialog);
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
