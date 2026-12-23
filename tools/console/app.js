(() => {
  "use strict";

  const MAX_RX_LINES = 500;
  const MAX_TX_HISTORY = 120;
  const MAX_TREND_POINTS = 40;

  const state = {
    f407Port: null,
    f407Reader: null,
    f407Writer: null,
    f407WriteQueue: Promise.resolve(),
    f407ReadLoopDone: null,

    nativeBtConnected: false,
    nativeBtName: "",

    statusPollTimer: null,
    silentStatusPending: 0,
    manualStatusWanted: 0,
    lastStatusSignature: "",

    soundEnabled: true,

    demoMode: false,
    demoTimer: null,
    demoWaveMode: "CONST",
    demoWaveBase: 0.70,
    demoWaveAmp: 0.20,
    demoSysState: "IDLE",
    demoManualPump: "OFF",
    demoTdsThresh: 400,
    demoTempLow: 24.0,
    demoTempTgt: 26.0,
    demoLvlFull: 8.0,
    demoLvlTgt: 14.0,
    demoLvlEmpty: 25.0,
    demoFlowDef: 0.70,
    demoSched: [
      { enabled: true, time: "08:00", ml: 10 },
      { enabled: false, time: "12:00", ml: 10 },
      { enabled: false, time: "18:00", ml: 10 }
    ],
    demoRtcTime: "07:59:30",
    demoDoseTimer: null,

    txCount: 0,
    txBytes: 0,
    rxCount: 0,
    rxBytes: 0,
    rxPaused: false,
    rxFilter: "all",
    rxKeyword: "",
    rxEntries: [],
    txHistory: [],
    txRecallIdx: -1,

    trend: {
      temp: [],
      level: [],
      tds: []
    },
    tdsThresh: 400
  };

  const $ = (id) => document.getElementById(id);

  const el = {
    compatBanner: $("compatBanner"),
    f407Dot: $("f407Dot"),
    f407StatusText: $("f407StatusText"),
    f407Baud: $("f407Baud"),
    btnConnectF407: $("btnConnectF407"),
    btnQuickStatus: $("btnQuickStatus"),
    btnQuickParam: $("btnQuickParam"),
    btnSoundToggle: $("btnSoundToggle"),
    btnDemoMode: $("btnDemoMode"),

    kpiState: $("kpiState"),
    kpiSubState: $("kpiSubState"),
    kpiTemp: $("kpiTemp"),
    badgeTempValid: $("badgeTempValid"),
    kpiLevel: $("kpiLevel"),
    badgeLevelValid: $("badgeLevelValid"),
    kpiTds: $("kpiTds"),
    badgeTdsValid: $("badgeTdsValid"),
    kpiTdsThresh: $("kpiTdsThresh"),
    badgeDoser: $("badgeDoser"),
    feedDoserBadge: $("feedDoserBadge"),
    actFill: $("actFill"),
    actDrain: $("actDrain"),
    actHeat: $("actHeat"),
    kpiAlarms: $("kpiAlarms"),
    badgeDry: $("badgeDry"),
    kpiHeap: $("kpiHeap"),
    trendCanvas: $("trendCanvas"),

    constSlider: $("constSlider"),
    constSliderVal: $("constSliderVal"),
    btnSendConst: $("btnSendConst"),

    waveBase: $("waveBase"),
    waveAmp: $("waveAmp"),
    wavePeriod: $("wavePeriod"),
    waveValidation: $("waveValidation"),
    wavePreviewCanvas: $("wavePreviewCanvas"),
    btnSendWave: $("btnSendWave"),

    feedMl: $("feedMl"),
    btnSendFeed: $("btnSendFeed"),
    doseText: $("doseText"),
    doseProgressBar: $("doseProgressBar"),

    rtcTimeBadge: $("rtcTimeBadge"),
    rtcTimeInput: $("rtcTimeInput"),
    btnSyncPcTime: $("btnSyncPcTime"),
    btnSetRtcTime: $("btnSetRtcTime"),
    schedSlots: [
      { badge: $("schedBadge1"), time: $("schedTime1"), ml: $("schedMl1") },
      { badge: $("schedBadge2"), time: $("schedTime2"), ml: $("schedMl2") },
      { badge: $("schedBadge3"), time: $("schedTime3"), ml: $("schedMl3") }
    ],

    paramTempLow: $("paramTempLow"),
    paramTempTarget: $("paramTempTarget"),
    paramLvlFull: $("paramLvlFull"),
    paramLvlTgt: $("paramLvlTgt"),
    paramLvlEmpty: $("paramLvlEmpty"),
    paramTds: $("paramTds"),
    paramFlow: $("paramFlow"),

    calibVol: $("calibVol"),
    calibResult: $("calibResult"),

    txCount: $("txCount"),
    txBytes: $("txBytes"),
    txHistoryList: $("txHistoryList"),
    txForm: $("txForm"),
    txInput: $("txInput"),
    txEol: $("txEol"),
    btnClearTx: $("btnClearTx"),

    rxCount: $("rxCount"),
    rxBytes: $("rxBytes"),
    rxFilters: $("rxFilters"),
    rxSearch: $("rxSearch"),
    chkAutoScroll: $("chkAutoScroll"),
    btnPauseRx: $("btnPauseRx"),
    btnExportRx: $("btnExportRx"),
    btnClearRx: $("btnClearRx"),
    rxLogList: $("rxLogList"),

    toast: $("toast")
  };

  let toastTimer = null;
  function showToast(msg) {
    el.toast.textContent = msg;
    el.toast.classList.add("show");
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => el.toast.classList.remove("show"), 2400);
  }

  /* ==================== Web Audio 离线合成点击与提示音效 ==================== */

  const soundEngine = {
    ctx: null,
    ensureCtx() {
      if (!state.soundEnabled) return null;
      const Ctx = window.AudioContext || window.webkitAudioContext;
      if (!Ctx) return null;
      if (!this.ctx) {
        this.ctx = new Ctx();
      }
      if (this.ctx.state === "suspended") {
        this.ctx.resume().catch(() => {});
      }
      return this.ctx;
    },
    tone(freqStart, freqEnd, durationSec, type, gainPeak, delaySec = 0) {
      const ctx = this.ensureCtx();
      if (!ctx) return;
      const now = ctx.currentTime + delaySec;
      const osc = ctx.createOscillator();
      const gain = ctx.createGain();
      osc.type = type;
      osc.frequency.setValueAtTime(freqStart, now);
      if (freqEnd !== freqStart) {
        osc.frequency.exponentialRampToValueAtTime(Math.max(40, freqEnd), now + durationSec);
      }
      gain.gain.setValueAtTime(0.0001, now);
      gain.gain.linearRampToValueAtTime(gainPeak, now + 0.006);
      gain.gain.exponentialRampToValueAtTime(0.0001, now + durationSec);
      osc.connect(gain);
      gain.connect(ctx.destination);
      osc.start(now);
      osc.stop(now + durationSec + 0.01);
    },
    play(kind) {
      if (!state.soundEnabled) return;
      if (kind === "tap") {
        this.tone(780, 520, 0.04, "sine", 0.045);
      } else if (kind === "send") {
        this.tone(620, 740, 0.045, "triangle", 0.055, 0);
        this.tone(860, 980, 0.055, "sine", 0.045, 0.035);
      } else if (kind === "warn") {
        this.tone(360, 230, 0.085, "triangle", 0.06);
      } else if (kind === "connect") {
        this.tone(523.25, 523.25, 0.07, "sine", 0.05, 0);
        this.tone(659.25, 659.25, 0.07, "sine", 0.05, 0.055);
        this.tone(783.99, 783.99, 0.11, "sine", 0.055, 0.11);
      }
    }
  };

  function setupGlobalClickSounds() {
    document.addEventListener("click", (e) => {
      const target = e.target.closest("button, .tx-item");
      if (!target) return;
      if (target.id === "btnSoundToggle") {
        if (state.soundEnabled) soundEngine.play("tap");
        return;
      }
      if (target.classList.contains("btn-danger-soft") || target.classList.contains("btn-warn")) {
        soundEngine.play("warn");
      } else if (
        target.classList.contains("btn-primary") ||
        target.classList.contains("btn-cyan") ||
        target.classList.contains("tx-item")
      ) {
        soundEngine.play("send");
      } else {
        soundEngine.play("tap");
      }
    });
  }

  function nowTimeStr() {
    const d = new Date();
    const pad = (n) => String(n).padStart(2, "0");
    return `${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}`;
  }

  function isNativeBtApp() {
    return Boolean(window.AndroidBT);
  }

  function isTransportConnected() {
    return isNativeBtApp() ? state.nativeBtConnected : Boolean(state.f407Port);
  }

  function checkSerialSupport() {
    if (isNativeBtApp()) {
      el.compatBanner.classList.add("hidden");
      if (el.f407Baud) el.f407Baud.classList.add("hidden");
      return true;
    }
    if (!window.isSecureContext) {
      el.compatBanner.textContent =
        "当前页面未运行在安全本地地址下，请通过工具目录的「启动智能鱼缸控制台.bat」打开（http://127.0.0.1:18080）以启用串口直连，或先点击右侧「演示模式」。";
      el.compatBanner.classList.remove("hidden");
      return false;
    }
    if (!("serial" in navigator)) {
      el.compatBanner.textContent =
        "当前浏览器不支持 Web Serial API，请改用新版 Edge 或 Chrome 打开本控制台（您仍可使用「演示模式」查看效果）。";
      el.compatBanner.classList.remove("hidden");
      return false;
    }
    el.compatBanner.classList.add("hidden");
    return true;
  }

  /* ==================== F407 串口 / Android 经典蓝牙连接 ==================== */

  function updateConnectionUI() {
    const connected = isTransportConnected();
    const nativeMode = isNativeBtApp();
    el.f407Dot.className = "conn-dot" + (connected ? " online" : state.demoMode ? " demo" : "");
    el.f407StatusText.textContent = connected
      ? nativeMode
        ? `蓝牙已连: ${state.nativeBtName || "HC-05"}`
        : "F407 已连接"
      : state.demoMode
      ? "演示模拟中"
      : nativeMode
      ? "蓝牙未连接"
      : "F407 未连接";
    el.btnConnectF407.textContent = connected
      ? nativeMode
        ? "断开蓝牙"
        : "断开 F407"
      : nativeMode
      ? "连接蓝牙 (HC-05)"
      : "连接 F407 串口";
    el.btnConnectF407.className = connected ? "btn btn-danger-soft" : "btn btn-primary";
  }

  async function releaseDtrRts(port) {
    try {
      await port.setSignals({ dataTerminalReady: false, requestToSend: false });
    } catch (_) {}
  }

  async function startLineReadLoop(port, onLine, onErrorClose) {
    const decoder = new TextDecoder("utf-8", { fatal: false });
    let buffer = "";
    const reader = port.readable.getReader();
    state.f407Reader = reader;

    try {
      while (true) {
        const { value, done } = await reader.read();
        if (done) break;
        if (value) {
          state.rxBytes += value.byteLength;
          el.rxBytes.textContent = String(state.rxBytes);
          buffer += decoder.decode(value, { stream: true });
          const parts = buffer.split(/\r\n|\n|\r/);
          buffer = parts.pop() || "";
          for (const line of parts) {
            if (line.length > 0) {
              onLine(line);
            }
          }
        }
      }
    } catch (err) {
      if (!String(err).includes("aborted")) {
        showToast(`F407 读取中断: ${err.message || err}`);
      }
    } finally {
      try {
        reader.releaseLock();
      } catch (_) {}
      state.f407Reader = null;
      if (onErrorClose) onErrorClose();
    }
  }

  async function connectF407() {
    if (isNativeBtApp()) {
      if (state.nativeBtConnected) {
        window.AndroidBT.disconnect();
      } else {
        if (state.demoMode) toggleDemoMode(false);
        window.AndroidBT.pickAndConnect();
      }
      return;
    }
    if (state.f407Port) {
      await disconnectF407();
      return;
    }
    if (!checkSerialSupport()) return;
    if (state.demoMode) toggleDemoMode(false);

    try {
      const port = await navigator.serial.requestPort();
      const baudRate = Number(el.f407Baud.value) || 115200;
      await port.open({ baudRate });
      await releaseDtrRts(port);

      state.f407Port = port;
      state.f407Writer = port.writable.getWriter();
      state.f407WriteQueue = Promise.resolve();
      state.silentStatusPending = 0;
      state.manualStatusWanted = 0;
      state.lastStatusSignature = "";
      updateConnectionUI();
      soundEngine.play("connect");
      showToast(`F407 USART1 已连接 (${baudRate} bps，已释放 DTR/RTS)`);

      setTimeout(() => sendSilentF407Query("status"), 300);
      setTimeout(() => sendSilentF407Query("set show"), 650);
      clearInterval(state.statusPollTimer);
      state.statusPollTimer = setInterval(() => {
        if (state.f407Port && state.silentStatusPending < 2) {
          sendSilentF407Query("status");
        }
      }, 2500);

      state.f407ReadLoopDone = startLineReadLoop(
        port,
        (line) => handleF407RxLine(line),
        () => {
          if (state.f407Port === port) {
            cleanupF407Handles();
          }
        }
      );
    } catch (err) {
      if (err && err.name !== "NotFoundError") {
        showToast(`连接 F407 失败: ${err.message || err}`);
      }
    }
  }

  async function cleanupF407Handles() {
    clearInterval(state.statusPollTimer);
    state.statusPollTimer = null;
    state.silentStatusPending = 0;
    state.manualStatusWanted = 0;
    const port = state.f407Port;
    state.f407Port = null;
    if (state.f407Writer) {
      try {
        state.f407Writer.releaseLock();
      } catch (_) {}
      state.f407Writer = null;
    }
    if (port) {
      try {
        await port.close();
      } catch (_) {}
    }
    updateConnectionUI();
  }

  async function disconnectF407() {
    if (state.f407Reader) {
      try {
        await state.f407Reader.cancel();
      } catch (_) {}
    }
    if (state.f407ReadLoopDone) {
      try {
        await state.f407ReadLoopDone;
      } catch (_) {}
    }
    await cleanupF407Handles();
    showToast("已断开 F407 串口");
  }

  /* ==================== TX 指令发送核心 ==================== */

  function eolBytes(eolType) {
    if (eolType === "crlf") return "\r\n";
    if (eolType === "lf") return "\n";
    return "";
  }

  function eolLabel(eolType) {
    if (eolType === "crlf") return "\\r\\n";
    if (eolType === "lf") return "\\n";
    return "RAW";
  }

  function recordTxHistory(targetTag, cmd, eolType, byteLen) {
    state.txCount += 1;
    state.txBytes += byteLen;
    el.txCount.textContent = String(state.txCount);
    el.txBytes.textContent = String(state.txBytes);

    state.txHistory.unshift({
      time: nowTimeStr(),
      target: targetTag,
      cmd,
      eolType,
      bytes: byteLen
    });
    if (state.txHistory.length > MAX_TX_HISTORY) {
      state.txHistory.pop();
    }
    renderTxHistory();
  }

  function renderTxHistory() {
    if (state.txHistory.length === 0) {
      el.txHistoryList.innerHTML = '<div class="log-empty">尚未发送任何指令…</div>';
      return;
    }
    const frag = document.createDocumentFragment();
    for (const item of state.txHistory) {
      const row = document.createElement("div");
      row.className = "tx-item";
      row.title = "点击再次发送此指令";
      const left = document.createElement("div");
      left.className = "tx-item-left";
      const ts = document.createElement("span");
      ts.className = "tx-time";
      ts.textContent = item.time;
      const cmdSpan = document.createElement("span");
      cmdSpan.className = "tx-cmd";
      cmdSpan.textContent = `[${item.target}] ${item.cmd}`;
      left.append(ts, cmdSpan);

      const meta = document.createElement("span");
      meta.className = "tx-meta";
      meta.textContent = `${eolLabel(item.eolType)} · ${item.bytes}B`;
      row.append(left, meta);
      row.addEventListener("click", () => sendF407Command(item.cmd, item.eolType));
      frag.appendChild(row);
    }
    el.txHistoryList.replaceChildren(frag);
  }

  function writeF407Bytes(encoded) {
    state.f407WriteQueue = state.f407WriteQueue
      .catch(() => {})
      .then(async () => {
        if (state.f407Writer) {
          await state.f407Writer.write(encoded);
        }
      });
    return state.f407WriteQueue;
  }

  function sendSilentF407Query(cmd) {
    if (!isTransportConnected()) return;
    if (cmd === "status") {
      state.silentStatusPending += 1;
    }
    if (isNativeBtApp()) {
      try {
        window.AndroidBT.send(cmd + "\r\n");
      } catch (_) {}
      return;
    }
    if (!state.f407Writer) return;
    const encoded = new TextEncoder().encode(cmd + "\r\n");
    writeF407Bytes(encoded).catch(() => {});
  }

  async function sendF407Command(rawCmd, forceEolType) {
    const cmd = rawCmd.trim();
    if (!cmd) return;
    const eolType = forceEolType || el.txEol.value || "crlf";
    const fullStr = cmd + eolBytes(eolType);
    const encoded = new TextEncoder().encode(fullStr);

    if (cmd === "status") {
      state.manualStatusWanted += 1;
    }

    if (state.demoMode) {
      recordTxHistory("DEMO", cmd, eolType, encoded.byteLength);
      simulateF407Command(cmd);
      return;
    }

    if (!isTransportConnected() || (!isNativeBtApp() && !state.f407Writer)) {
      showToast(
        isNativeBtApp()
          ? "请先点击顶部「连接蓝牙 (HC-05)」或「演示模式」"
          : "请先连接 F407 串口，或点击右上角「演示模式」体验"
      );
      return;
    }

    try {
      if (isNativeBtApp()) {
        window.AndroidBT.send(fullStr);
        recordTxHistory("BT", cmd, eolType, encoded.byteLength);
      } else {
        await writeF407Bytes(encoded);
        recordTxHistory("F407", cmd, eolType, encoded.byteLength);
      }

      if (
        cmd.startsWith("mode ") ||
        cmd.startsWith("pump ") ||
        cmd.startsWith("feed ") ||
        cmd.startsWith("dose ") ||
        cmd === "ack" ||
        cmd.startsWith("wave ")
      ) {
        setTimeout(() => sendSilentF407Query("status"), 220);
      }
    } catch (err) {
      showToast(`发送失败: ${err.message || err}`);
    }
  }

  /* ==================== RX 接收解析与分类渲染 ==================== */

  function classifyRxLine(line) {
    if (line.includes("[SENSOR]")) return { cat: "sensor", tag: "SENSOR" };
    if (line.includes("[DOSER]")) return { cat: "doser", tag: "DOSER" };
    if (line.includes("[DIAG]") || line.includes("[LED]")) return { cat: "diag", tag: "DIAG" };
    if (
      line.includes("ERROR") ||
      line.includes("错误") ||
      line.includes("警告") ||
      line.includes("FATAL") ||
      line.includes("干转") ||
      line.includes("rejected") ||
      line.includes("failed")
    ) {
      return { cat: "warn", tag: "WARN" };
    }
    if (
      line.includes("[CLI]") ||
      line.includes("[STATUS]") ||
      line.includes("[PARAM]") ||
      line.includes("[RTC]") ||
      line.includes("[SCHED]") ||
      line.includes("[循环泵")
    ) {
      return { cat: "cli", tag: "CLI" };
    }
    return { cat: "cli", tag: "INFO" };
  }

  const STATE_DESC_CN = {
    IDLE: "待机运行中 · 传感与保护正常",
    FILLING: "正在自动补水 (PA4 进水泵开启)",
    DRAINING: "正在自动排水 (PA6 排水泵开启)",
    HEATING: "正在恒温加热 (PE4 继电器吸合)",
    WATER_CHANGE: "TDS 超标自动换水 (先排后补)",
    FEEDING: "PE5 蠕动泵定量投加中",
    MANUAL: "手动控制模式 (单泵最长 5min，受独立水位边界保护)",
    MAINTENANCE: "维护暂停模式 (所有输出已关闭)",
    ERROR: "安全保护锁定 (检查传感器/漏水/干转)"
  };

  function applyStateClass(text) {
    el.kpiState.textContent = text;
    el.kpiState.className = "kpi-val";
    if (text === "IDLE") el.kpiState.classList.add("state-idle");
    else if (text === "ERROR") el.kpiState.classList.add("state-error");
    else if (text === "MANUAL" || text === "MAINTENANCE") el.kpiState.classList.add("state-warn");
    else if (text === "--") el.kpiState.classList.add("state-unknown");
    else el.kpiState.classList.add("state-active");

    if (STATE_DESC_CN[text]) {
      el.kpiSubState.textContent = `${STATE_DESC_CN[text]} · ${nowTimeStr()}`;
    }
  }

  function setActChip(chip, label, on) {
    chip.textContent = `${label} ${on ? "ON" : "OFF"}`;
    chip.classList.toggle("on", on);
  }

  function setDoserBadge(text, clsSuffix) {
    const cls = `mini-badge badge-${clsSuffix}`;
    el.badgeDoser.textContent = text;
    el.badgeDoser.className = cls;
  }

  function updateSchedSlotUI(slotIdx, enabled, hhmm, ml) {
    const ui = el.schedSlots[slotIdx];
    if (!ui) return;
    ui.badge.textContent = `定时${slotIdx + 1} ${enabled ? "ON" : "OFF"}`;
    ui.badge.className = `mini-badge ${enabled ? "badge-ok" : "badge-offline"}`;
    ui.time.value = hhmm;
    ui.ml.value = String(ml);
  }

  function parseSchedSlotsFromLine(line) {
    const re = /([1-3]):(ON|OFF)\((\d{2}:\d{2}),(\d+)mL\)/g;
    let m;
    let matched = false;
    while ((m = re.exec(line)) !== null) {
      updateSchedSlotUI(parseInt(m[1], 10) - 1, m[2] === "ON", m[3], parseInt(m[4], 10));
      matched = true;
    }
    return matched;
  }

  function pushTrend(temp, level, tds) {
    const pushLimit = (arr, v) => {
      if (!Number.isFinite(v)) return;
      arr.push(v);
      if (arr.length > MAX_TREND_POINTS) arr.shift();
    };
    pushLimit(state.trend.temp, temp);
    pushLimit(state.trend.level, level);
    pushLimit(state.trend.tds, tds);
    drawTrendChart();
  }

  function parseF407Telemetry(line) {
    const sensorM = line.match(
      /\[SENSOR\]\s+T=([-\d.]+)C\((\d)\)\s+L=([-\d.]+)cm\((\d)\)\s+TDS=([-\d.]+)ppm\((\d)\)\s+leak=(\d)\s+low=(\d)/
    );
    if (sensorM) {
      const t = parseFloat(sensorM[1]);
      const tOk = sensorM[2] === "1";
      const l = parseFloat(sensorM[3]);
      const lOk = sensorM[4] === "1";
      const tds = parseFloat(sensorM[5]);
      const tdsOk = sensorM[6] === "1";
      const leak = sensorM[7] === "1";
      const low = sensorM[8] === "1";

      el.kpiTemp.innerHTML = `${t.toFixed(1)} <small>°C</small>`;
      el.badgeTempValid.textContent = tOk ? "有效" : "故障";
      el.badgeTempValid.className = "mini-badge " + (tOk ? "badge-ok" : "badge-offline");

      el.kpiLevel.innerHTML = `${l.toFixed(1)} <small>cm</small>`;
      el.badgeLevelValid.textContent = lOk ? "有效" : "故障";
      el.badgeLevelValid.className = "mini-badge " + (lOk ? "badge-ok" : "badge-offline");

      el.kpiTds.innerHTML = `${Math.round(tds)} <small>ppm</small>`;
      const tdsWarn = tds > state.tdsThresh;
      el.badgeTdsValid.textContent = !tdsOk ? "异常" : tdsWarn ? "超阈值" : "正常";
      el.badgeTdsValid.className =
        "mini-badge " + (!tdsOk ? "badge-offline" : tdsWarn ? "badge-warn" : "badge-ok");

      el.kpiAlarms.textContent = `告警: LEAK=${leak ? 1 : 0} LOW=${low ? 1 : 0}`;
      pushTrend(tOk ? t : NaN, lOk ? l : NaN, tdsOk ? tds : NaN);
      return;
    }

    const statusM = line.match(
      /\[STATUS\]\s+state=(\w+)\s+T=([-\d.]+)C\s+L=([-\d.]+)cm\s+TDS=([-\d.]+)ppm\s+leak=(\d)\s+low=(\d)\s+fill=(\d)\s+drain=(\d)\s+heat=(\d)\s+dry=(\d)(?:.*?\btout=(\d)\s+lkl=(\d))?/
    );
    if (statusM) {
      applyStateClass(statusM[1]);
      el.kpiTemp.innerHTML = `${parseFloat(statusM[2]).toFixed(1)} <small>°C</small>`;
      el.kpiLevel.innerHTML = `${parseFloat(statusM[3]).toFixed(1)} <small>cm</small>`;
      el.kpiTds.innerHTML = `${Math.round(parseFloat(statusM[4]))} <small>ppm</small>`;
      setActChip(el.actFill, "进水", statusM[7] === "1");
      setActChip(el.actDrain, "排水", statusM[8] === "1");
      setActChip(el.actHeat, "加热", statusM[9] === "1");
      const dry = statusM[10] === "1";
      el.badgeDry.classList.toggle("hidden", !dry);
      let alarmStr = `告警: LEAK=${statusM[5]} LOW=${statusM[6]} DRY=${dry ? 1 : 0}`;
      if (statusM[11] === "1") alarmStr += " TOUT=1";
      if (statusM[12] === "1") alarmStr += " LATCH=1";
      el.kpiAlarms.textContent = alarmStr;
      if (statusM[1] === "FEEDING") {
        setDoserBadge("DOSING", "warn");
      } else {
        setDoserBadge("READY", "ok");
      }
      return;
    }

    const paramM = line.match(
      /\[(?:PARAM|CLI)\].*T=([\d.]+)\/([\d.]+)C\s+L=([\d.]+)\/([\d.]+)\/([\d.]+)cm\s+TDS=([\d.]+)(?:ppm)?\s+flow=([\d.]+)/
    );
    if (paramM) {
      el.paramTempLow.value = paramM[1];
      el.paramTempTarget.value = paramM[2];
      el.paramLvlFull.value = paramM[3];
      el.paramLvlTgt.value = paramM[4];
      el.paramLvlEmpty.value = paramM[5];
      el.paramTds.value = Math.round(parseFloat(paramM[6]));
      el.paramFlow.value = parseFloat(paramM[7]).toFixed(2);
      state.tdsThresh = parseFloat(paramM[6]);
      el.kpiTdsThresh.textContent = `换水阈值 ${Math.round(state.tdsThresh)} ppm`;
      parseSchedSlotsFromLine(line);
      return;
    }

    const rtcM = line.match(/\[RTC\]\s+(?:set\s+)?(\d{2}:\d{2}:\d{2})/);
    if (rtcM) {
      el.rtcTimeBadge.textContent = `RTC ${rtcM[1]}`;
      el.rtcTimeBadge.className = "mini-badge badge-ok";
      el.rtcTimeInput.value = rtcM[1];
      return;
    }

    if (line.includes("[SCHED]") && parseSchedSlotsFromLine(line)) {
      return;
    }

    const diagM = line.match(/heap=(\d+)B/);
    if (diagM) {
      el.kpiHeap.textContent = `Heap ${diagM[1]}B`;
      return;
    }

    const doseProgM = line.match(/进度=(\d+)%\s*\|\s*已投=([\d.]+)\s*mL/);
    const timedProgM = line.match(/定时运行:\s*进度=(\d+)%/);
    if (doseProgM) {
      const pct = Number(doseProgM[1]);
      el.doseProgressBar.style.width = `${pct}%`;
      el.doseText.textContent = `投加中 · ${pct}% (${doseProgM[2]} mL)`;
      setDoserBadge(`${pct}%`, "warn");
    } else if (timedProgM) {
      const pct = Number(timedProgM[1]);
      el.doseProgressBar.style.width = `${pct}%`;
      el.doseText.textContent = `排空/标定中 · ${pct}%`;
      setDoserBadge(`${pct}%`, "warn");
    } else if (line.includes("定量投加完成")) {
      el.doseProgressBar.style.width = "100%";
      el.doseText.textContent = "投加完成 · 100%";
      setDoserBadge("READY", "ok");
    } else if (line.includes("定时运行完成")) {
      el.doseProgressBar.style.width = "100%";
      el.doseText.textContent = "定时运行完成 · 100%";
      setDoserBadge("READY", "ok");
    } else if (line.includes("投加指令已受理")) {
      el.doseProgressBar.style.width = "5%";
      el.doseText.textContent = "PE5 启动中…";
      setDoserBadge("DOSING", "warn");
    } else if (line.includes("已停止 PE5") || line.includes("[DOSER] stopped")) {
      el.doseProgressBar.style.width = "0%";
      el.doseText.textContent = "已手动停止 · 0%";
      setDoserBadge("READY", "ok");
    } else if (line.includes("故障停机")) {
      el.doseText.textContent = "超时/故障停机";
      setDoserBadge("FAULT", "offline");
    }

    if (line.includes("触发干转保护")) {
      applyStateClass("ERROR");
      el.badgeDry.classList.remove("hidden");
    }
  }

  function handleF407RxLine(line) {
    parseF407Telemetry(line);

    if (line.startsWith("[STATUS]")) {
      if (state.manualStatusWanted > 0) {
        state.manualStatusWanted -= 1;
        state.lastStatusSignature = line;
      } else if (state.silentStatusPending > 0) {
        state.silentStatusPending -= 1;
        if (line === state.lastStatusSignature) {
          return;
        }
        state.lastStatusSignature = line;
      } else {
        state.lastStatusSignature = line;
      }
    }

    state.rxCount += 1;
    el.rxCount.textContent = String(state.rxCount);

    const { cat, tag } = classifyRxLine(line);
    state.rxEntries.push({
      time: nowTimeStr(),
      cat,
      tag,
      text: line
    });
    if (state.rxEntries.length > MAX_RX_LINES) {
      state.rxEntries.shift();
    }
    if (!state.rxPaused) {
      renderRxLog();
    }
  }

  function renderRxLog() {
    const kw = state.rxKeyword.trim().toLowerCase();
    const filtered = state.rxEntries.filter((entry) => {
      if (state.rxFilter !== "all" && entry.cat !== state.rxFilter) return false;
      if (kw && !entry.text.toLowerCase().includes(kw)) return false;
      return true;
    });

    if (filtered.length === 0) {
      el.rxLogList.innerHTML =
        '<div class="log-empty">当前筛选条件下暂无接收日志…</div>';
      return;
    }

    const frag = document.createDocumentFragment();
    for (const item of filtered) {
      const row = document.createElement("div");
      row.className = `rx-line cat-${item.cat}`;
      const ts = document.createElement("span");
      ts.className = "rx-ts";
      ts.textContent = item.time;
      const tag = document.createElement("span");
      tag.className = "rx-tag";
      tag.textContent = item.tag;
      const txt = document.createElement("span");
      txt.textContent = item.text;
      row.append(ts, tag, txt);
      frag.appendChild(row);
    }
    el.rxLogList.replaceChildren(frag);
    if (el.chkAutoScroll.checked) {
      el.rxLogList.scrollTop = el.rxLogList.scrollHeight;
    }
  }

  /* ==================== Canvas 图表与造浪预览 ==================== */

  function drawTrendChart() {
    const canvas = el.trendCanvas;
    const ctx = canvas.getContext("2d");
    const w = canvas.width;
    const h = canvas.height;
    ctx.clearRect(0, 0, w, h);

    const drawSeries = (arr, color, minV, maxV) => {
      if (arr.length < 2) return;
      ctx.beginPath();
      ctx.strokeStyle = color;
      ctx.lineWidth = 1.6;
      const span = Math.max(0.001, maxV - minV);
      arr.forEach((v, i) => {
        const x = (i / (MAX_TREND_POINTS - 1)) * (w - 8) + 4;
        const norm = Math.max(0, Math.min(1, (v - minV) / span));
        const y = h - 6 - norm * (h - 12);
        if (i === 0) ctx.moveTo(x, y);
        else ctx.lineTo(x, y);
      });
      ctx.stroke();
    };

    drawSeries(state.trend.temp, "#fbbf24", 10, 35);
    drawSeries(state.trend.level, "#38bdf8", 0, 60);
    drawSeries(state.trend.tds, "#34d399", 0, 600);
  }

  function updateWavePreview() {
    const base = parseFloat(el.waveBase.value);
    const amp = parseFloat(el.waveAmp.value);
    const period = Number(el.wavePeriod.value);

    const minFlow = base - amp;
    const maxFlow = base + amp;
    const ok =
      Number.isFinite(base) &&
      Number.isFinite(amp) &&
      Number.isFinite(period) &&
      amp > 0 &&
      minFlow >= 0.399 &&
      maxFlow <= 1.001 &&
      period >= 1000 &&
      period <= 60000;

    if (ok) {
      el.waveValidation.textContent = `合法 ${minFlow.toFixed(2)} ~ ${maxFlow.toFixed(2)} L/m`;
      el.waveValidation.className = "valid-pill ok";
    } else {
      el.waveValidation.textContent = "超限：须满足波谷≥0.4、波峰≤1.0、周期 1000~60000";
      el.waveValidation.className = "valid-pill bad";
    }
    el.btnSendWave.disabled = !ok;

    const canvas = el.wavePreviewCanvas;
    const ctx = canvas.getContext("2d");
    const w = canvas.width;
    const h = canvas.height;
    ctx.clearRect(0, 0, w, h);

    const yDry = h - 8 - ((0.3 - 0.1) / 1.0) * (h - 16);
    ctx.strokeStyle = "rgba(244, 63, 94, 0.45)";
    ctx.setLineDash([4, 4]);
    ctx.beginPath();
    ctx.moveTo(0, yDry);
    ctx.lineTo(w, yDry);
    ctx.stroke();
    ctx.setLineDash([]);

    ctx.fillStyle = "rgba(253, 164, 175, 0.7)";
    ctx.font = "10px monospace";
    ctx.fillText("干转线 0.30 L/m", 6, yDry - 3);

    if (!Number.isFinite(base) || !Number.isFinite(amp)) return;
    ctx.beginPath();
    ctx.strokeStyle = ok ? "#22d3ee" : "#fb7185";
    ctx.lineWidth = 2.2;
    for (let x = 0; x <= w; x += 4) {
      const phase = (x / w) * Math.PI * 4;
      const val = Math.max(0.1, Math.min(1.1, base + amp * Math.sin(phase)));
      const y = h - 8 - ((val - 0.1) / 1.0) * (h - 16);
      if (x === 0) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
    }
    ctx.stroke();
  }

  /* ==================== 演示模拟器（无硬件离线体验） ==================== */

  function toggleDemoMode(enable) {
    state.demoMode = typeof enable === "boolean" ? enable : !state.demoMode;
    el.btnDemoMode.classList.toggle("active", state.demoMode);
    el.btnDemoMode.textContent = state.demoMode ? "退出演示" : "演示模式";
    clearInterval(state.demoTimer);
    clearInterval(state.demoDoseTimer);

    if (state.demoMode) {
      setDoserBadge("READY", "ok");
      handleF407RxLine("智能鱼缸单板系统启动，系统主频=168000000 Hz (USART1 USB串口通信 + PE5 本地蠕动泵)");
      const demoSchedStr = () =>
        state.demoSched
          .map((s, idx) => `${idx + 1}:${s.enabled ? "ON" : "OFF"}(${s.time},${s.ml}mL)`)
          .join(" ");
      handleF407RxLine(
        `[PARAM] boot: T=${state.demoTempLow.toFixed(1)}/${state.demoTempTgt.toFixed(1)}C L=${state.demoLvlFull.toFixed(1)}/${state.demoLvlTgt.toFixed(1)}/${state.demoLvlEmpty.toFixed(1)}cm TDS=${state.demoTdsThresh} flow=${state.demoFlowDef.toFixed(2)} sched=${demoSchedStr()}`
      );
      handleF407RxLine(`[RTC] ${state.demoRtcTime}`);
      handleF407RxLine("[DOSER] 成功: 本地 PE5 (TIM9_CH1, 1 kHz PWM) 蠕动泵就绪");
      emitDemoStatus();

      let tick = 0;
      state.demoTimer = setInterval(() => {
        tick += 1;
        const t = 25.1 + Math.sin(tick * 0.2) * 0.2;
        const l = 14.0 + Math.cos(tick * 0.15) * 0.3;
        const tds = 118 + Math.round(Math.sin(tick * 0.1) * 4);
        handleF407RxLine(
          `[SENSOR] T=${t.toFixed(1)}C(1) L=${l.toFixed(1)}cm(1) TDS=${tds}ppm(1) leak=0 low=0 drop=0`
        );
        if (tick % 10 === 0) {
          handleF407RxLine("[DIAG] stack_free(words): ctrl=383 sens=86 cli=111 diag=175 lcd=108 | heap=19240B");
        }
      }, 1000);
      showToast("已开启演示模式，可点击左侧所有按钮体验单板控制台");
    } else {
      showToast("已关闭演示模式");
    }
    updateConnectionUI();
  }

  function emitDemoStatus() {
    handleF407RxLine(
      `[STATUS] state=${state.demoSysState} T=25.1C L=14.0cm TDS=118ppm leak=0 low=0 fill=${
        state.demoManualPump === "FILL" ? 1 : 0
      } drain=${state.demoManualPump === "DRAIN" ? 1 : 0} heat=0 dry=0 offline=0 feed=0`
    );
  }

  function simulateF407Command(cmd) {
    const formatDemoSched = () =>
      state.demoSched
        .map((s, idx) => `${idx + 1}:${s.enabled ? "ON" : "OFF"}(${s.time},${s.ml}mL)`)
        .join(" ");

    if (cmd === "status") {
      emitDemoStatus();
    } else if (cmd === "set show") {
      handleF407RxLine(
        `[PARAM] T=${state.demoTempLow.toFixed(1)}/${state.demoTempTgt.toFixed(1)}C L=${state.demoLvlFull.toFixed(1)}/${state.demoLvlTgt.toFixed(1)}/${state.demoLvlEmpty.toFixed(1)}cm TDS=${state.demoTdsThresh}ppm flow=${state.demoFlowDef.toFixed(2)}L/m sched=${formatDemoSched()}`
      );
    } else if (cmd === "time") {
      handleF407RxLine(`[RTC] ${state.demoRtcTime}`);
    } else if (cmd.startsWith("time set ")) {
      const tm = cmd.slice(9).trim();
      if (/^\d{2}:\d{2}:\d{2}$/.test(tm)) {
        state.demoRtcTime = tm;
        handleF407RxLine(`[RTC] set ${tm}`);
      } else {
        handleF407RxLine("[CLI] usage: time | time set HH:MM:SS");
      }
    } else if (cmd === "sched on") {
      state.demoSched.forEach((s) => (s.enabled = true));
      handleF407RxLine(`[SCHED] ${formatDemoSched()}`);
    } else if (cmd === "sched off") {
      state.demoSched.forEach((s) => (s.enabled = false));
      handleF407RxLine(`[SCHED] ${formatDemoSched()}`);
    } else if (/^sched\s+(on|off)\s+[1-3]$/.test(cmd)) {
      const m = cmd.match(/^sched\s+(on|off)\s+([1-3])$/);
      state.demoSched[parseInt(m[2], 10) - 1].enabled = m[1] === "on";
      handleF407RxLine(`[SCHED] ${formatDemoSched()}`);
    } else if (cmd.startsWith("sched set ")) {
      const m4 = cmd.match(/^sched\s+set\s+([1-3])\s+(\d{1,2}):(\d{1,2})\s+(\d+)$/);
      const m3 = cmd.match(/^sched\s+set\s+(\d{1,2}):(\d{1,2})\s+(\d+)$/);
      if (m4 || m3) {
        const idx = m4 ? parseInt(m4[1], 10) - 1 : 0;
        const hh = String(Math.min(23, parseInt(m4 ? m4[2] : m3[1], 10))).padStart(2, "0");
        const mm = String(Math.min(59, parseInt(m4 ? m4[3] : m3[2], 10))).padStart(2, "0");
        const ml = Math.max(1, Math.min(200, parseInt(m4 ? m4[4] : m3[3], 10)));
        state.demoSched[idx] = { enabled: true, time: `${hh}:${mm}`, ml };
        handleF407RxLine(`[SCHED] ${formatDemoSched()}`);
      } else {
        handleF407RxLine("[CLI] usage: sched on [1~3] | sched off [1~3] | sched set [1~3] HH:MM <1~200>");
      }
    } else if (cmd === "wave on") {
      state.demoWaveMode = "WAVE";
      handleF407RxLine("[CLI] wave: ON base=0.70 amp=0.30 period=8000ms");
    } else if (cmd === "wave off" || cmd === "wave 0") {
      state.demoWaveMode = "OFF";
      handleF407RxLine("[CLI] circ pump: OFF");
    } else if (cmd.startsWith("wave const ")) {
      const v = parseFloat(cmd.slice(11));
      handleF407RxLine(`[CLI] circ pump: CONST ${v.toFixed(2)} L/min`);
    } else if (cmd.startsWith("wave ")) {
      const m = cmd.match(/^wave\s+([\d.]+)\s+([\d.]+)\s+(\d+)/);
      if (m) {
        handleF407RxLine(
          `[CLI] wave: base=${parseFloat(m[1]).toFixed(2)} amp=${parseFloat(m[2]).toFixed(2)} period=${m[3]}ms`
        );
      } else {
        handleF407RxLine("[CLI] usage: wave off | wave on | wave const <0.4~1.0> | wave <base> <amp> <ms>");
      }
    } else if (cmd === "mode manual") {
      state.demoSysState = "MANUAL";
      emitDemoStatus();
    } else if (cmd === "mode maint") {
      state.demoSysState = "MAINTENANCE";
      state.demoManualPump = "OFF";
      emitDemoStatus();
    } else if (cmd === "mode auto" || cmd === "ack") {
      state.demoSysState = "IDLE";
      state.demoManualPump = "OFF";
      emitDemoStatus();
    } else if (cmd.startsWith("pump ")) {
      if (state.demoSysState !== "MANUAL") {
        handleF407RxLine("[CLI] pump ignored: 请先进入 mode manual");
      } else {
        if (cmd === "pump fill on") state.demoManualPump = "FILL";
        else if (cmd === "pump drain on") state.demoManualPump = "DRAIN";
        else state.demoManualPump = "OFF";
        emitDemoStatus();
      }
    } else if (cmd.startsWith("feed ")) {
      const ml = parseInt(cmd.slice(5), 10) || 10;
      state.demoSysState = "FEEDING";
      emitDemoStatus();
      handleF407RxLine(`[DOSER] 投加指令已受理！目标=${ml.toFixed(1)} mL (预计 ${(ml / 0.833).toFixed(1)} s, PE5 TIM9_CH1)`);
      let pct = 0;
      clearInterval(state.demoDoseTimer);
      state.demoDoseTimer = setInterval(() => {
        pct += 20;
        const dosed = ((ml * pct) / 100).toFixed(1);
        handleF407RxLine(`[DOSER] 蠕动泵投加中: 进度=${pct}% | 已投=${dosed} mL`);
        if (pct >= 100) {
          clearInterval(state.demoDoseTimer);
          handleF407RxLine(`[DOSER] 本地 PE5 定量投加完成！累计已投=${ml.toFixed(1)} mL`);
          state.demoSysState = "IDLE";
          emitDemoStatus();
        }
      }, 450);
    } else if (cmd === "dose prime" || cmd === "dose cal") {
      const total = cmd === "dose prime" ? 5000 : 15000;
      handleF407RxLine(`[DOSER] 启动定时运行: ${(total / 1000).toFixed(1)} s (PE5 TIM9_CH1)`);
      let pct = 0;
      clearInterval(state.demoDoseTimer);
      state.demoDoseTimer = setInterval(() => {
        pct += 25;
        handleF407RxLine(`[DOSER] 蠕动泵定时运行: 进度=${pct}% (${Math.round((total * pct) / 100)}/${total} ms)`);
        if (pct >= 100) {
          clearInterval(state.demoDoseTimer);
          handleF407RxLine(`[DOSER] 本地 PE5 定时运行完成 (${total} ms)`);
        }
      }, 400);
    } else if (cmd === "dose stop") {
      clearInterval(state.demoDoseTimer);
      handleF407RxLine("[DOSER] stopped");
    } else if (cmd === "dose status") {
      handleF407RxLine("[DOSER] state=0 pct=0% dosed=0.0/0.0 mL pwm=0% fault=0");
    } else if (cmd.startsWith("set ")) {
      if (cmd.startsWith("set tds ")) state.demoTdsThresh = parseFloat(cmd.slice(8)) || 400;
      if (cmd.startsWith("set flow ")) state.demoFlowDef = parseFloat(cmd.slice(9)) || 0.7;
      if (cmd.startsWith("set temp ")) {
        const p = cmd.slice(9).trim().split(/\s+/);
        if (p.length >= 2) {
          state.demoTempLow = parseFloat(p[0]);
          state.demoTempTgt = parseFloat(p[1]);
        }
      }
      if (cmd.startsWith("set level ")) {
        const p = cmd.slice(10).trim().split(/\s+/);
        if (p.length >= 3) {
          state.demoLvlFull = parseFloat(p[0]);
          state.demoLvlTgt = parseFloat(p[1]);
          state.demoLvlEmpty = parseFloat(p[2]);
        }
      }
      handleF407RxLine(
        `[CLI] saved: T=${state.demoTempLow.toFixed(1)}/${state.demoTempTgt.toFixed(1)}C L=${state.demoLvlFull.toFixed(1)}/${state.demoLvlTgt.toFixed(1)}/${state.demoLvlEmpty.toFixed(1)}cm TDS=${state.demoTdsThresh} flow=${state.demoFlowDef.toFixed(2)} sched=${formatDemoSched()}`
      );
    } else {
      handleF407RxLine(`[CLI] unknown: ${cmd}`);
    }
  }

  /* ==================== 事件绑定 ==================== */

  function bindEvents() {
    el.btnConnectF407.addEventListener("click", connectF407);
    el.btnDemoMode.addEventListener("click", () => toggleDemoMode());
    el.btnSoundToggle.addEventListener("click", () => {
      state.soundEnabled = !state.soundEnabled;
      el.btnSoundToggle.textContent = state.soundEnabled ? "音效 开" : "音效 关";
      el.btnSoundToggle.classList.toggle("muted", !state.soundEnabled);
      if (state.soundEnabled) {
        soundEngine.play("connect");
        showToast("已开启界面操作音效");
      } else {
        showToast("已静音界面音效");
      }
    });

    el.btnQuickStatus.addEventListener("click", () => sendF407Command("status", "crlf"));
    el.btnQuickParam.addEventListener("click", () => sendF407Command("set show", "crlf"));

    document.querySelectorAll(".tab").forEach((tab) => {
      tab.addEventListener("click", () => {
        document.querySelectorAll(".tab").forEach((t) => t.classList.remove("active"));
        document.querySelectorAll(".tab-panel").forEach((p) => p.classList.remove("active"));
        tab.classList.add("active");
        const panel = $("tab-" + tab.dataset.tab);
        if (panel) panel.classList.add("active");
      });
    });

    document.querySelectorAll("[data-cmd]").forEach((btn) => {
      btn.addEventListener("click", () => sendF407Command(btn.dataset.cmd, "crlf"));
    });

    el.constSlider.addEventListener("input", () => {
      el.constSliderVal.textContent = `${Number(el.constSlider.value).toFixed(2)} L/min`;
    });
    el.btnSendConst.addEventListener("click", () => {
      sendF407Command(`wave const ${Number(el.constSlider.value).toFixed(2)}`, "crlf");
    });
    document.querySelectorAll("[data-const]").forEach((chip) => {
      chip.addEventListener("click", () => {
        el.constSlider.value = chip.dataset.const;
        el.constSliderVal.textContent = `${Number(chip.dataset.const).toFixed(2)} L/min`;
        sendF407Command(`wave const ${Number(chip.dataset.const).toFixed(2)}`, "crlf");
      });
    });

    [el.waveBase, el.waveAmp, el.wavePeriod].forEach((input) =>
      input.addEventListener("input", updateWavePreview)
    );
    document.querySelectorAll(".wave-preset").forEach((chip) => {
      chip.addEventListener("click", () => {
        el.waveBase.value = chip.dataset.base;
        el.waveAmp.value = chip.dataset.amp;
        el.wavePeriod.value = chip.dataset.period;
        updateWavePreview();
        sendF407Command(`wave ${chip.dataset.base} ${chip.dataset.amp} ${chip.dataset.period}`, "crlf");
      });
    });
    el.btnSendWave.addEventListener("click", () => {
      sendF407Command(
        `wave ${Number(el.waveBase.value).toFixed(2)} ${Number(el.waveAmp.value).toFixed(2)} ${Number(
          el.wavePeriod.value
        )}`,
        "crlf"
      );
    });

    el.btnSendFeed.addEventListener("click", () => {
      const ml = Math.max(1, Math.min(200, parseInt(el.feedMl.value, 10) || 10));
      el.feedMl.value = String(ml);
      sendF407Command(`feed ${ml}`, "crlf");
    });

    el.btnSyncPcTime.addEventListener("click", () => {
      const now = new Date();
      const hh = String(now.getHours()).padStart(2, "0");
      const mm = String(now.getMinutes()).padStart(2, "0");
      const ss = String(now.getSeconds()).padStart(2, "0");
      const t = `${hh}:${mm}:${ss}`;
      el.rtcTimeInput.value = t;
      sendF407Command(`time set ${t}`, "crlf");
    });

    el.btnSetRtcTime.addEventListener("click", () => {
      const raw = el.rtcTimeInput.value.trim();
      const m = raw.match(/^(\d{1,2}):(\d{1,2}):(\d{1,2})$/);
      if (!m) {
        showToast("时间格式应为 HH:MM:SS（例如 07:59:50）");
        return;
      }
      const hh = parseInt(m[1], 10);
      const mm = parseInt(m[2], 10);
      const ss = parseInt(m[3], 10);
      if (hh > 23 || mm > 59 || ss > 59) {
        showToast("时间超出范围（00:00:00 ~ 23:59:59）");
        return;
      }
      const t = `${String(hh).padStart(2, "0")}:${String(mm).padStart(2, "0")}:${String(ss).padStart(2, "0")}`;
      el.rtcTimeInput.value = t;
      sendF407Command(`time set ${t}`, "crlf");
    });

    document.querySelectorAll(".btn-sched-save").forEach((btn) => {
      btn.addEventListener("click", () => {
        const slot = parseInt(btn.dataset.slot, 10);
        const ui = el.schedSlots[slot - 1];
        if (!ui) return;
        const t = (ui.time.value || "08:00").slice(0, 5);
        const ml = Math.max(1, Math.min(200, parseInt(ui.ml.value, 10) || 10));
        ui.ml.value = String(ml);
        sendF407Command(`sched set ${slot} ${t} ${ml}`, "crlf");
      });
    });

    $("btnSetTemp").addEventListener("click", () =>
      sendF407Command(`set temp ${el.paramTempLow.value} ${el.paramTempTarget.value}`, "crlf")
    );
    $("btnSetLevel").addEventListener("click", () =>
      sendF407Command(
        `set level ${el.paramLvlFull.value} ${el.paramLvlTgt.value} ${el.paramLvlEmpty.value}`,
        "crlf"
      )
    );
    $("btnSetTds").addEventListener("click", () =>
      sendF407Command(`set tds ${el.paramTds.value}`, "crlf")
    );
    $("btnSetFlow").addEventListener("click", () =>
      sendF407Command(`set flow ${Number(el.paramFlow.value).toFixed(2)}`, "crlf")
    );

    el.calibVol.addEventListener("input", () => {
      const v = parseFloat(el.calibVol.value);
      el.calibResult.textContent = Number.isFinite(v) ? `${Math.round(v * 40)}U` : "--";
    });

    el.txForm.addEventListener("submit", (e) => {
      e.preventDefault();
      const val = el.txInput.value.trim();
      if (!val) return;
      sendF407Command(val, el.txEol.value);
      el.txInput.value = "";
      state.txRecallIdx = -1;
    });
    el.txInput.addEventListener("keydown", (e) => {
      if (e.key === "ArrowUp") {
        e.preventDefault();
        if (state.txHistory.length === 0) return;
        state.txRecallIdx = Math.min(state.txHistory.length - 1, state.txRecallIdx + 1);
        el.txInput.value = state.txHistory[state.txRecallIdx].cmd;
      } else if (e.key === "ArrowDown") {
        e.preventDefault();
        state.txRecallIdx -= 1;
        el.txInput.value = state.txRecallIdx >= 0 ? state.txHistory[state.txRecallIdx].cmd : "";
      }
    });

    el.btnClearTx.addEventListener("click", () => {
      state.txHistory = [];
      state.txCount = 0;
      state.txBytes = 0;
      el.txCount.textContent = "0";
      el.txBytes.textContent = "0";
      renderTxHistory();
    });

    el.rxFilters.addEventListener("click", (e) => {
      const btn = e.target.closest(".filter-pill");
      if (!btn) return;
      document.querySelectorAll(".filter-pill").forEach((b) => b.classList.remove("active"));
      btn.classList.add("active");
      state.rxFilter = btn.dataset.filter;
      renderRxLog();
    });
    el.rxSearch.addEventListener("input", () => {
      state.rxKeyword = el.rxSearch.value;
      renderRxLog();
    });
    el.btnPauseRx.addEventListener("click", () => {
      state.rxPaused = !state.rxPaused;
      el.btnPauseRx.textContent = state.rxPaused ? "恢复滚屏" : "暂停显示";
      el.btnPauseRx.classList.toggle("btn-warn", state.rxPaused);
      if (!state.rxPaused) renderRxLog();
    });
    el.btnClearRx.addEventListener("click", () => {
      state.rxEntries = [];
      state.rxCount = 0;
      state.rxBytes = 0;
      el.rxCount.textContent = "0";
      el.rxBytes.textContent = "0";
      renderRxLog();
    });
    el.btnExportRx.addEventListener("click", () => {
      if (state.rxEntries.length === 0) {
        showToast("接收区暂无日志可导出");
        return;
      }
      const txt = state.rxEntries.map((r) => `[${r.time}] [${r.tag}] ${r.text}`).join("\n");
      const blob = new Blob([txt], { type: "text/plain;charset=utf-8" });
      const url = URL.createObjectURL(blob);
      const a = document.createElement("a");
      a.href = url;
      a.download = `fishtank-rx-${nowTimeStr().replace(/:/g, "")}.txt`;
      a.click();
      URL.revokeObjectURL(url);
      showToast("已导出接收区日志 (.txt)");
    });
  }

  /* ==================== Android WebView 经典蓝牙桥接回调 ==================== */

  window.__fishTankNative = {
    onState(connected, deviceName) {
      state.nativeBtConnected = Boolean(connected);
      state.nativeBtName = deviceName || "";
      clearInterval(state.statusPollTimer);
      state.statusPollTimer = null;
      state.silentStatusPending = 0;
      state.manualStatusWanted = 0;
      state.lastStatusSignature = "";
      updateConnectionUI();

      if (state.nativeBtConnected) {
        soundEngine.play("connect");
        showToast(`蓝牙已连接: ${state.nativeBtName || "HC-05"}`);
        setTimeout(() => sendSilentF407Query("status"), 300);
        setTimeout(() => sendSilentF407Query("set show"), 650);
        setTimeout(() => sendSilentF407Query("time"), 950);
        state.statusPollTimer = setInterval(() => {
          if (state.nativeBtConnected && state.silentStatusPending < 2) {
            sendSilentF407Query("status");
          }
        }, 2500);
      } else {
        showToast("蓝牙已断开");
      }
    },
    onLine(line, byteLen) {
      state.rxBytes += Number(byteLen) || String(line || "").length;
      el.rxBytes.textContent = String(state.rxBytes);
      if (line && line.length > 0) {
        handleF407RxLine(line);
      }
    },
    onToast(msg) {
      if (msg) showToast(String(msg));
    }
  };

  checkSerialSupport();
  setupGlobalClickSounds();
  bindEvents();
  updateWavePreview();
  updateConnectionUI();
})();
