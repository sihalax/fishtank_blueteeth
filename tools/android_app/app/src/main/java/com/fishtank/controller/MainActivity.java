package com.fishtank.controller;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.AlertDialog;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.BluetoothSocket;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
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
import java.util.Arrays;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * 智能鱼缸 Android 蓝牙终端（BLE 4.0 + 经典蓝牙 SPP 双模）：
 *   - 优先支持 BLE 透传（Service FFE0 / Char FFE1，自动兼容 FFF0/FFF1 及通用透传特征）
 *   - 同时兼容传统经典蓝牙 SPP（00001101-...）
 *   - 内嵌 tools/console/ 网页控制台，零配对秒连 FishTank / HC-05。
 */
public class MainActivity extends Activity {

    private static final UUID SPP_UUID =
            UUID.fromString("00001101-0000-1000-8000-00805F9B34FB");
    private static final UUID BLE_SVC_FFE0 =
            UUID.fromString("0000ffe0-0000-1000-8000-00805f9b34fb");
    private static final UUID BLE_CHR_FFE1 =
            UUID.fromString("0000ffe1-0000-1000-8000-00805f9b34fb");
    private static final UUID BLE_SVC_FFF0 =
            UUID.fromString("0000fff0-0000-1000-8000-00805f9b34fb");
    private static final UUID BLE_CHR_FFF1 =
            UUID.fromString("0000fff1-0000-1000-8000-00805f9b34fb");
    private static final UUID BLE_CCCD_UUID =
            UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    private static final int REQ_BT_PERMISSIONS = 1001;
    private static final int REQ_ENABLE_BT = 1002;

    private static final class ScannedEntry {
        final BluetoothDevice device;
        String name;
        boolean isBle;
        boolean bonded;

        ScannedEntry(BluetoothDevice device, String name, boolean isBle, boolean bonded) {
            this.device = device;
            this.name = name;
            this.isBle = isBle;
            this.bonded = bonded;
        }
    }

    private WebView webView;
    private BluetoothAdapter btAdapter;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    /* 经典蓝牙 SPP 状态 */
    private volatile BluetoothSocket btSocket;
    private volatile OutputStream btOut;

    /* BLE GATT 状态 */
    private volatile BluetoothGatt bleGatt;
    private volatile BluetoothGattCharacteristic bleWriteChar;
    private volatile int bleChunkSize = 20;
    private final StringBuilder bleLineBuf = new StringBuilder();

    private volatile boolean connected = false;
    private volatile boolean isBleConnection = false;
    private volatile String connectedName = "";

    private final ExecutorService ioExecutor = Executors.newSingleThreadExecutor();
    private final ExecutorService txExecutor = Executors.newSingleThreadExecutor();

    /* 扫描弹窗状态 */
    private final Map<String, ScannedEntry> scannedMap = new LinkedHashMap<>();
    private final List<ScannedEntry> dialogEntries = new ArrayList<>();
    private final List<String> dialogLabels = new ArrayList<>();
    private ArrayAdapter<String> dialogAdapter;
    private AlertDialog scanDialog;
    private boolean receiverRegistered = false;
    private boolean bleScanning = false;

    private final Runnable stopScanRunnable = () -> {
        stopAllScansQuietly();
        if (scanDialog != null && scanDialog.isShowing()) {
            scanDialog.setTitle("选择鱼缸蓝牙（扫描完成）");
        }
    };

    private final ScanCallback bleScanCallback = new ScanCallback() {
        @SuppressLint("MissingPermission")
        @Override
        public void onScanResult(int callbackType, ScanResult result) {
            if (result == null || result.getDevice() == null) return;
            BluetoothDevice dev = result.getDevice();
            String addr = dev.getAddress();
            if (addr == null) return;

            String name = null;
            if (result.getScanRecord() != null) {
                name = result.getScanRecord().getDeviceName();
            }
            if (name == null || name.trim().isEmpty()) {
                name = dev.getName();
            }
            upsertScannedDevice(dev, name, true);
        }
    };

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
                    boolean isBle = (dev.getType() == BluetoothDevice.DEVICE_TYPE_LE);
                    upsertScannedDevice(dev, dev.getName(), isBle);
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
        stopAllScansQuietly();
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
                notifyToast("未授予蓝牙扫描/连接权限，请在系统设置中开启");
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
        IntentFilter filter = new IntentFilter(BluetoothDevice.ACTION_FOUND);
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
    private void stopAllScansQuietly() {
        mainHandler.removeCallbacks(stopScanRunnable);
        try {
            if (bleScanning && btAdapter != null) {
                BluetoothLeScanner scanner = btAdapter.getBluetoothLeScanner();
                if (scanner != null) {
                    scanner.stopScan(bleScanCallback);
                }
            }
        } catch (Exception ignored) {
        }
        bleScanning = false;

        try {
            if (btAdapter != null && btAdapter.isDiscovering()) {
                btAdapter.cancelDiscovery();
            }
        } catch (Exception ignored) {
        }
    }

    @SuppressLint("MissingPermission")
    private void upsertScannedDevice(BluetoothDevice dev, String name, boolean isBle) {
        String addr = dev.getAddress();
        if (addr == null) return;
        boolean bonded = (dev.getBondState() == BluetoothDevice.BOND_BONDED);
        String cleanName = (name != null && !name.trim().isEmpty()) ? name.trim() : null;

        ScannedEntry existing = scannedMap.get(addr);
        if (existing == null) {
            scannedMap.put(addr, new ScannedEntry(dev, cleanName, isBle, bonded));
            refreshScanDialogList();
        } else {
            boolean changed = false;
            if (cleanName != null && (existing.name == null || existing.name.isEmpty())) {
                existing.name = cleanName;
                changed = true;
            }
            if (isBle && !existing.isBle) {
                existing.isBle = true;
                changed = true;
            }
            if (changed) {
                refreshScanDialogList();
            }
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
        scannedMap.clear();

        Set<BluetoothDevice> bonded = btAdapter.getBondedDevices();
        if (bonded != null) {
            for (BluetoothDevice d : bonded) {
                boolean isBle = (d.getType() == BluetoothDevice.DEVICE_TYPE_LE);
                upsertScannedDevice(d, d.getName(), isBle);
            }
        }

        dialogAdapter = new ArrayAdapter<>(this, android.R.layout.simple_list_item_1, dialogLabels);
        refreshScanDialogList();

        AlertDialog.Builder builder = new AlertDialog.Builder(this)
                .setTitle("正在扫描附近蓝牙 (BLE/SPP)…")
                .setAdapter(dialogAdapter, (dialog, which) -> {
                    stopAllScansQuietly();
                    if (which >= 0 && which < dialogEntries.size()) {
                        connectEntry(dialogEntries.get(which));
                    }
                })
                .setNeutralButton("重新扫描", null)
                .setNegativeButton("取消", (d, w) -> stopAllScansQuietly());

        scanDialog = builder.create();
        scanDialog.setOnDismissListener(d -> stopAllScansQuietly());
        scanDialog.show();

        if (scanDialog.getButton(AlertDialog.BUTTON_NEUTRAL) != null) {
            scanDialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(v -> startDualScan());
        }

        startDualScan();
    }

    @SuppressLint("MissingPermission")
    private void startDualScan() {
        stopAllScansQuietly();
        if (scanDialog != null && scanDialog.isShowing()) {
            scanDialog.setTitle("正在扫描附近蓝牙 (BLE/SPP)…");
        }
        if (btAdapter == null) return;

        /* 1. 启动 BLE 低功耗蓝牙扫描（最快发现 FishTank / FFE0 模块） */
        try {
            BluetoothLeScanner scanner = btAdapter.getBluetoothLeScanner();
            if (scanner != null) {
                ScanSettings settings = new ScanSettings.Builder()
                        .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
                        .build();
                scanner.startScan(null, settings, bleScanCallback);
                bleScanning = true;
            }
        } catch (Exception ignored) {
        }

        /* 2. 同时启动经典蓝牙扫描 */
        try {
            btAdapter.startDiscovery();
        } catch (Exception ignored) {
        }

        /* 10 秒后自动停止扫描省电 */
        mainHandler.postDelayed(stopScanRunnable, 10000L);
    }

    private void refreshScanDialogList() {
        runOnUiThread(() -> {
            List<ScannedEntry> list = new ArrayList<>(scannedMap.values());
            Collections.sort(list, (a, b) -> {
                int sa = scoreEntry(a);
                int sb = scoreEntry(b);
                if (sa != sb) return Integer.compare(sb, sa);
                String na = a.name != null ? a.name : "zzz";
                String nb = b.name != null ? b.name : "zzz";
                return na.compareToIgnoreCase(nb);
            });

            dialogEntries.clear();
            dialogLabels.clear();
            for (ScannedEntry e : list) {
                dialogEntries.add(e);
                String name = (e.name != null && !e.name.isEmpty()) ? e.name : "未知设备";
                String tag = e.isBle ? "[BLE] " : (e.bonded ? "[SPP·已配对] " : "[SPP] ");
                dialogLabels.add(tag + name + "\n" + e.device.getAddress());
            }
            if (dialogAdapter != null) {
                dialogAdapter.notifyDataSetChanged();
            }
        });
    }

    private static int scoreEntry(ScannedEntry e) {
        int score = e.isBle ? 2 : 0;
        if (e.name != null && !e.name.isEmpty()) {
            score += 3;
            String u = e.name.toUpperCase();
            if (u.contains("FISHTANK")) score += 30;
            else if (u.contains("HC-05") || u.contains("HC05") || u.contains("HC-08") || u.contains("JDY")) score += 20;
            else if (u.contains("BT") || u.contains("BLE") || u.contains("SPP")) score += 10;
        }
        return score;
    }

    private void connectEntry(ScannedEntry entry) {
        String name = (entry.name != null && !entry.name.isEmpty())
                ? entry.name
                : entry.device.getAddress();
        if (entry.isBle) {
            connectBleDevice(entry.device, name);
        } else {
            connectSppDevice(entry.device, name);
        }
    }

    /* ==================== BLE (FFE0 / FFE1) 连接实现 ==================== */

    @SuppressLint("MissingPermission")
    private void connectBleDevice(BluetoothDevice device, String name) {
        disconnectInternal(false);
        bleLineBuf.setLength(0);
        bleChunkSize = 20;
        connectedName = name;
        notifyToast("正在连接 BLE: " + name + " ...");

        BluetoothGattCallback cb = new BluetoothGattCallback() {
            @Override
            public void onConnectionStateChange(BluetoothGatt gatt, int status, int newState) {
                if (newState == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                    bleGatt = gatt;
                    boolean mtuReq = gatt.requestMtu(247);
                    if (!mtuReq) {
                        gatt.discoverServices();
                    }
                } else {
                    boolean wasConn = connected;
                    connected = false;
                    isBleConnection = false;
                    bleWriteChar = null;
                    closeBleGattQuietly(gatt);
                    if (bleGatt == gatt) bleGatt = null;
                    if (wasConn) {
                        notifyState(false, "");
                    } else {
                        notifyToast("BLE 连接失败 (status=" + status + ")");
                    }
                }
            }

            @Override
            public void onMtuChanged(BluetoothGatt gatt, int mtu, int status) {
                if (status == BluetoothGatt.GATT_SUCCESS && mtu > 23) {
                    bleChunkSize = Math.min(mtu - 3, 180);
                }
                gatt.discoverServices();
            }

            @Override
            public void onServicesDiscovered(BluetoothGatt gatt, int status) {
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    notifyToast("BLE 发现服务失败 (status=" + status + ")");
                    disconnectInternal(true);
                    return;
                }

                BluetoothGattCharacteristic notifyChar = null;
                BluetoothGattCharacteristic writeChar = null;

                /* 1. 优先匹配标准 FFE0 / FFE1 */
                BluetoothGattService svc = gatt.getService(BLE_SVC_FFE0);
                if (svc != null) {
                    BluetoothGattCharacteristic c = svc.getCharacteristic(BLE_CHR_FFE1);
                    if (c != null) {
                        notifyChar = c;
                        writeChar = c;
                    }
                }

                /* 2. 次选 FFF0 / FFF1 */
                if (notifyChar == null) {
                    BluetoothGattService svc2 = gatt.getService(BLE_SVC_FFF0);
                    if (svc2 != null) {
                        BluetoothGattCharacteristic c = svc2.getCharacteristic(BLE_CHR_FFF1);
                        if (c != null) {
                            notifyChar = c;
                            writeChar = c;
                        }
                    }
                }

                /* 3. 兜底：遍历查找任意可通知 + 可写的透传特征 */
                if (notifyChar == null || writeChar == null) {
                    for (BluetoothGattService s : gatt.getServices()) {
                        for (BluetoothGattCharacteristic c : s.getCharacteristics()) {
                            int props = c.getProperties();
                            if (notifyChar == null &&
                                    ((props & BluetoothGattCharacteristic.PROPERTY_NOTIFY) != 0 ||
                                     (props & BluetoothGattCharacteristic.PROPERTY_INDICATE) != 0)) {
                                notifyChar = c;
                            }
                            if (writeChar == null &&
                                    ((props & BluetoothGattCharacteristic.PROPERTY_WRITE) != 0 ||
                                     (props & BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE) != 0)) {
                                writeChar = c;
                            }
                        }
                    }
                }

                if (notifyChar == null || writeChar == null) {
                    notifyToast("未找到 BLE 透传特征 (FFE0/FFE1)");
                    disconnectInternal(true);
                    return;
                }

                bleWriteChar = writeChar;
                gatt.setCharacteristicNotification(notifyChar, true);

                BluetoothGattDescriptor cccd = notifyChar.getDescriptor(BLE_CCCD_UUID);
                if (cccd != null) {
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                        gatt.writeDescriptor(cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
                    } else {
                        cccd.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
                        gatt.writeDescriptor(cccd);
                    }
                } else {
                    markBleReady(name);
                }
            }

            @Override
            public void onDescriptorWrite(BluetoothGatt gatt, BluetoothGattDescriptor descriptor, int status) {
                if (!connected) {
                    markBleReady(name);
                }
            }

            @Override
            public void onCharacteristicChanged(BluetoothGatt gatt,
                                                BluetoothGattCharacteristic characteristic,
                                                byte[] value) {
                handleBleIncomingBytes(value);
            }

            @SuppressWarnings("deprecation")
            @Override
            public void onCharacteristicChanged(BluetoothGatt gatt,
                                                BluetoothGattCharacteristic characteristic) {
                if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) {
                    handleBleIncomingBytes(characteristic.getValue());
                }
            }
        };

        bleGatt = device.connectGatt(this, false, cb, BluetoothDevice.TRANSPORT_LE);
    }

    private void markBleReady(String name) {
        connected = true;
        isBleConnection = true;
        connectedName = name;
        notifyState(true, name + " (BLE)");
    }

    private void handleBleIncomingBytes(byte[] value) {
        if (value == null || value.length == 0) return;
        String chunk = new String(value, StandardCharsets.UTF_8);
        synchronized (bleLineBuf) {
            for (int i = 0; i < chunk.length(); i++) {
                char c = chunk.charAt(i);
                if (c == '\r' || c == '\n') {
                    if (bleLineBuf.length() > 0) {
                        String line = bleLineBuf.toString();
                        bleLineBuf.setLength(0);
                        notifyRxLine(line, line.getBytes(StandardCharsets.UTF_8).length + 2);
                    }
                } else {
                    bleLineBuf.append(c);
                    if (bleLineBuf.length() > 512) {
                        bleLineBuf.setLength(0);
                    }
                }
            }
        }
    }

    @SuppressLint("MissingPermission")
    private void writeBleChunked(byte[] data) {
        BluetoothGatt gatt = bleGatt;
        BluetoothGattCharacteristic chr = bleWriteChar;
        if (gatt == null || chr == null) return;

        int props = chr.getProperties();
        int writeType = ((props & BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE) != 0)
                ? BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
                : BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT;

        int chunk = Math.max(20, bleChunkSize);
        for (int off = 0; off < data.length; off += chunk) {
            int end = Math.min(data.length, off + chunk);
            byte[] slice = Arrays.copyOfRange(data, off, end);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                gatt.writeCharacteristic(chr, slice, writeType);
            } else {
                chr.setWriteType(writeType);
                chr.setValue(slice);
                gatt.writeCharacteristic(chr);
            }
            if (end < data.length) {
                try {
                    Thread.sleep(25L);
                } catch (InterruptedException ignored) {
                    break;
                }
            }
        }
    }

    /* ==================== 经典蓝牙 SPP 连接实现 ==================== */

    @SuppressLint("MissingPermission")
    private BluetoothSocket openSppSocketWithFallback(BluetoothDevice device) throws Exception {
        Exception lastErr;

        BluetoothSocket sock = null;
        try {
            sock = device.createInsecureRfcommSocketToServiceRecord(SPP_UUID);
            sock.connect();
            return sock;
        } catch (Exception e) {
            lastErr = e;
            closeSocketQuietly(sock);
        }

        sock = null;
        try {
            sock = device.createRfcommSocketToServiceRecord(SPP_UUID);
            sock.connect();
            return sock;
        } catch (Exception e) {
            lastErr = e;
            closeSocketQuietly(sock);
        }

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
            closeSocketQuietly(sock);
        }

        throw lastErr;
    }

    @SuppressLint("MissingPermission")
    private void connectSppDevice(BluetoothDevice device, String name) {
        disconnectInternal(false);
        notifyToast("正在连接 SPP: " + name + " ...");

        ioExecutor.execute(() -> {
            BluetoothSocket sock = null;
            try {
                stopAllScansQuietly();
                sock = openSppSocketWithFallback(device);

                btSocket = sock;
                btOut = sock.getOutputStream();
                connected = true;
                isBleConnection = false;
                connectedName = name;
                notifyState(true, name + " (SPP)");

                readSppLoop(sock.getInputStream());
            } catch (Exception e) {
                closeSocketQuietly(sock);
                /* 若经典 SPP 失败，自动回退尝试 BLE FFE0/FFE1 */
                runOnUiThread(() -> connectBleDevice(device, name));
                return;
            } finally {
                if (!isBleConnection) {
                    boolean wasConnected = connected;
                    connected = false;
                    connectedName = "";
                    btOut = null;
                    closeSocketQuietly(btSocket);
                    btSocket = null;
                    if (wasConnected) {
                        notifyState(false, "");
                    }
                }
            }
        });
    }

    private void readSppLoop(InputStream in) throws IOException {
        byte[] buf = new byte[512];
        StringBuilder lineBuf = new StringBuilder();
        while (connected && !isBleConnection) {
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
        isBleConnection = false;
        btOut = null;
        bleWriteChar = null;
        closeSocketQuietly(btSocket);
        btSocket = null;
        closeBleGattQuietly(bleGatt);
        bleGatt = null;
        if (notify && was) {
            notifyState(false, "");
        }
    }

    private static void closeSocketQuietly(BluetoothSocket s) {
        if (s != null) {
            try {
                s.close();
            } catch (IOException ignored) {
            }
        }
    }

    @SuppressLint("MissingPermission")
    private static void closeBleGattQuietly(BluetoothGatt g) {
        if (g != null) {
            try {
                g.disconnect();
            } catch (Exception ignored) {
            }
            try {
                g.close();
            } catch (Exception ignored) {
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
                if (isBleConnection) {
                    writeBleChunked(data);
                    return;
                }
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
