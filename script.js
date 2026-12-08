import { initializeApp } from "https://www.gstatic.com/firebasejs/10.12.2/firebase-app.js";
import {
  getAuth,
  signInAnonymously,
  onAuthStateChanged
} from "https://www.gstatic.com/firebasejs/10.12.2/firebase-auth.js";
import {
  getDatabase,
  ref,
  onValue,
  update
} from "https://www.gstatic.com/firebasejs/10.12.2/firebase-database.js";

// =====================================================
// 1. KONFIGURASI FIREBASE (SESUAI KODE ESP32)
// =====================================================
const firebaseConfig = {
  apiKey: "AIzaSyDGTKh7LQtIaQ4WvXUqj6g0xwXDESMlWcw",
  authDomain: "coba-98ece.firebaseapp.com",
  databaseURL: "https://coba-98ece-default-rtdb.firebaseio.com",
  projectId: "coba-98ece"
};

const app = initializeApp(firebaseConfig);
const auth = getAuth(app);
const db = getDatabase(app);

const monitoringRef = ref(db, "/conveyor/monitoring");
const kontrolRef = ref(db, "/conveyor/kontrol");
const connectedRef = ref(db, ".info/connected");

// =====================================================
// 2. STATE PELACAKAN DATA ESP32 & TOMBOL
// =====================================================
const STALE_THRESHOLD_SEC = 10;

let lastEspMillis = null;
let lastDataChangedAt = null;
let lastPressedBtnId = null;

let latestMonitoring = {
  suhuMotor: null,
  statusMotor: false,
  statusGetaran: "NORMAL",
  statusProteksi: false,
  statusEmergency: false,
  statusSensor: "NORMAL",
  kecepatanPWM: 0,
  statusRelay: false,
  waktuUpdate: 0
};

// =====================================================
// 3. HELPER UPDATE TAMPILAN DOT & TEKS
// =====================================================
function setIndicator(dotId, textId, color, label) {
  const dot = document.getElementById(dotId);
  const text = document.getElementById(textId);

  if (dot) {
    dot.className = `dot dot-${color}`;
  }
  if (text) {
    text.textContent = label;
  }
}

// =====================================================
// 4. STATUS KONEKSI FIREBASE & ANONYMOUS AUTH
// =====================================================
onValue(connectedRef, (snapshot) => {
  const isConnected = snapshot.val() === true;

  if (isConnected) {
    setIndicator("nav-firebase-dot", "nav-firebase-text", "green", "CONNECTED");
    setIndicator("sys-firebase-dot", "sys-firebase-text", "green", "CONNECTED");
  } else {
    setIndicator("nav-firebase-dot", "nav-firebase-text", "red", "DISCONNECTED");
    setIndicator("sys-firebase-dot", "sys-firebase-text", "red", "DISCONNECTED");
  }
});

onAuthStateChanged(auth, (user) => {
  const authEl = document.getElementById("auth-status");
  if (user) {
    authEl.textContent = "AUTH: ANONYMOUS, SIGNED IN";
  } else {
    authEl.textContent = "AUTH: ANONYMOUS, SIGNING IN...";
  }
});

signInAnonymously(auth).catch((error) => {
  console.error("[Firebase Auth] Gagal login anonymous:", error);
  document.getElementById("auth-status").textContent = "AUTH: FAILED";
});

// =====================================================
// 5. RENDER DATA MONITORING DARI ESP32
// =====================================================
function renderMonitoring(data) {
  latestMonitoring = { ...latestMonitoring, ...data };

  const sensorError =
    data.statusSensor === "ERROR" || Number(data.suhuMotor) <= -900;

  // Suhu motor
  const tempEl = document.getElementById("temp-value");
  if (sensorError || data.suhuMotor === undefined || data.suhuMotor === null) {
    tempEl.textContent = "ERR";
  } else {
    tempEl.textContent = Number(data.suhuMotor).toFixed(1);
  }

  // Motor
  const motorOn = Boolean(data.statusMotor);
  setIndicator(
    "mon-motor-dot",
    "mon-motor-text",
    motorOn ? "green" : "muted",
    motorOn ? "ON" : "OFF"
  );
  setIndicator(
    "ctrl-actual-dot",
    "ctrl-actual-text",
    motorOn ? "green" : "muted",
    motorOn ? "ON" : "OFF"
  );
  setIndicator(
    "sys-motor-dot",
    "sys-motor-text",
    motorOn ? "green" : "muted",
    motorOn ? "ON" : "OFF"
  );

  // Getaran
  const vibAbnormal = String(data.statusGetaran).toUpperCase() === "ABNORMAL";
  setIndicator(
    "mon-vib-dot",
    "mon-vib-text",
    vibAbnormal ? "red" : "green",
    vibAbnormal ? "ABNORMAL" : "NORMAL"
  );

  // Proteksi
  const protActive = Boolean(data.statusProteksi);
  setIndicator(
    "mon-prot-dot",
    "mon-prot-text",
    protActive ? "amber" : "muted",
    protActive ? "ACTIVE" : "INACTIVE"
  );
  setIndicator(
    "sys-prot-dot",
    "sys-prot-text",
    protActive ? "amber" : "muted",
    protActive ? "ACTIVE" : "INACTIVE"
  );

  // Emergency
  const emergActive = Boolean(data.statusEmergency);
  setIndicator(
    "mon-emerg-dot",
    "mon-emerg-text",
    emergActive ? "red" : "muted",
    emergActive ? "ACTIVE" : "INACTIVE"
  );

  // Sensor suhu
  setIndicator(
    "mon-sensor-dot",
    "mon-sensor-text",
    sensorError ? "red" : "green",
    sensorError ? "ERROR" : "CONNECTED"
  );
  setIndicator(
    "sys-sensor-dot",
    "sys-sensor-text",
    sensorError ? "red" : "green",
    sensorError ? "ERROR" : "CONNECTED"
  );

  // PWM
  const pwmVal = Number(data.kecepatanPWM ?? 0);
  setIndicator(
    "mon-pwm-dot",
    "mon-pwm-text",
    pwmVal > 0 ? "green" : "muted",
    String(pwmVal)
  );

  // Relay
  const relayOn = Boolean(data.statusRelay);
  setIndicator(
    "mon-relay-dot",
    "mon-relay-text",
    relayOn ? "green" : "muted",
    relayOn ? "ON" : "OFF"
  );

  // Sinkronisasi visual kartu tombol kontrol
  updateControlButtonsVisual(motorOn, emergActive, protActive);

  // Pelacakan timestamp waktuUpdate dari ESP32
  if (data.waktuUpdate !== undefined) {
    if (lastEspMillis === null || data.waktuUpdate !== lastEspMillis) {
      lastEspMillis = data.waktuUpdate;
      lastDataChangedAt = Date.now();
    }
    refreshStaleState();
  }
}

function updateControlButtonsVisual(motorOn, emergActive, protActive) {
  const btnOn = document.getElementById("btn-motor-on");
  const btnOff = document.getElementById("btn-motor-off");
  const btnEmerg = document.getElementById("btn-emergency");
  const btnReset = document.getElementById("btn-reset");

  // Reset semua warna tombol terlebih dahulu
  [btnOn, btnOff, btnEmerg, btnReset].forEach((btn) => {
    btn.classList.remove(
      "is-active-green",
      "is-active-light",
      "is-active-danger",
      "is-active-amber",
      "is-selected"
    );
  });

  // 1. Warna berdasarkan status aktual dari ESP32
  if (motorOn) {
    btnOn.classList.add("is-active-green");
    setIndicator("sub-motor-on-dot", "sub-motor-on-text", "green", "RUNNING");
    setIndicator("sub-motor-off-dot", "sub-motor-off-text", "muted", "STANDBY");
  } else {
    btnOff.classList.add("is-active-light");
    setIndicator("sub-motor-on-dot", "sub-motor-on-text", "muted", "STANDBY");
    setIndicator("sub-motor-off-dot", "sub-motor-off-text", "muted", "STOPPED");
  }

  if (emergActive) {
    btnEmerg.classList.add("is-active-danger");
    setIndicator("sub-emergency-dot", "sub-emergency-text", "red", "TRIGGERED");
  } else {
    setIndicator("sub-emergency-dot", "sub-emergency-text", "muted", "READY");
  }

  if (emergActive || protActive) {
    setIndicator("sub-reset-dot", "sub-reset-text", "amber", "UNLOCK REQUIRED");
  } else {
    setIndicator("sub-reset-dot", "sub-reset-text", "muted", "READY");
  }

  // 2. Pertahankan penanda visual pada tombol terakhir yang baru ditekan user
  if (lastPressedBtnId) {
    const selectedBtn = document.getElementById(lastPressedBtnId);
    if (selectedBtn) {
      selectedBtn.classList.add("is-selected");
    }

    if (lastPressedBtnId === "btn-motor-on" && !motorOn) {
      btnOff.classList.remove("is-active-light");
      btnOn.classList.add("is-active-green");
      setIndicator("sub-motor-on-dot", "sub-motor-on-text", "green", "COMMAND SENT");
    } else if (lastPressedBtnId === "btn-motor-off" && motorOn) {
      btnOn.classList.remove("is-active-green");
      btnOff.classList.add("is-active-light");
      setIndicator("sub-motor-off-dot", "sub-motor-off-text", "muted", "COMMAND SENT");
    } else if (lastPressedBtnId === "btn-emergency" && !emergActive) {
      btnEmerg.classList.add("is-active-danger");
      setIndicator("sub-emergency-dot", "sub-emergency-text", "red", "COMMAND SENT");
    } else if (lastPressedBtnId === "btn-reset") {
      btnReset.classList.add("is-active-amber");
      setIndicator("sub-reset-dot", "sub-reset-text", "amber", "RESET SENT");
    }
  }
}

// =====================================================
// 6. DETEKSI DATA STALE (ESP32 ONLINE / OFFLINE)
// =====================================================
function refreshStaleState() {
  const updatedEl = document.getElementById("monitoring-updated");
  const bannerEl = document.getElementById("stale-banner");

  if (lastEspMillis === null || lastDataChangedAt === null) {
    return;
  }

  const elapsedSec = Math.floor((Date.now() - lastDataChangedAt) / 1000);
  updatedEl.textContent = `UPDATED: ${lastEspMillis} (DATA CHANGED ${elapsedSec}S AGO)`;

  const isStale = elapsedSec > STALE_THRESHOLD_SEC;

  if (isStale) {
    bannerEl.classList.remove("hidden");
    setIndicator("nav-esp-dot", "nav-esp-text", "amber", "STALE");
    setIndicator("sys-overall-dot", "sys-overall-text", "amber", "ESP32 DATA STALE");
    setIndicator("sys-wifi-dot", "sys-wifi-text", "amber", "NO RECENT DATA");
  } else {
    bannerEl.classList.add("hidden");
    setIndicator("nav-esp-dot", "nav-esp-text", "green", "LIVE");
    setIndicator("sys-wifi-dot", "sys-wifi-text", "green", "CONNECTED");

    if (latestMonitoring.statusEmergency) {
      setIndicator("sys-overall-dot", "sys-overall-text", "red", "EMERGENCY STOP");
    } else if (latestMonitoring.statusProteksi) {
      setIndicator("sys-overall-dot", "sys-overall-text", "amber", "PROTECTION ACTIVE");
    } else {
      setIndicator("sys-overall-dot", "sys-overall-text", "green", "SYSTEM NORMAL");
    }
  }
}

setInterval(refreshStaleState, 1000);

// Listener Realtime Database: /conveyor/monitoring
onValue(monitoringRef, (snapshot) => {
  const data = snapshot.val();
  if (data) {
    renderMonitoring(data);
  }
});

// Listener Realtime Database: /conveyor/kontrol
onValue(kontrolRef, (snapshot) => {
  const data = snapshot.val();
  if (!data) return;

  const motorCmd = String(data.perintahMotor ?? "OFF").toUpperCase();
  const emergCmd = String(Boolean(data.perintahEmergency)).toUpperCase();
  const resetCmd = String(Boolean(data.perintahReset)).toUpperCase();

  document.getElementById("ctrl-db-written").textContent =
    `MOTOR=${motorCmd} / EMERGENCY=${emergCmd} / RESET=${resetCmd}`;
});

// =====================================================
// 7. EVENT TOMBOL KONTROL KE FIREBASE
// =====================================================
function highlightPressedButton(buttonId, activeClass, dotId, textId, dotColor, statusLabel) {
  lastPressedBtnId = buttonId;

  const allButtons = ["btn-motor-on", "btn-motor-off", "btn-emergency", "btn-reset"];
  allButtons.forEach((id) => {
    const el = document.getElementById(id);
    el.classList.remove(
      "is-active-green",
      "is-active-light",
      "is-active-danger",
      "is-active-amber",
      "is-selected"
    );
  });

  const activeBtn = document.getElementById(buttonId);
  activeBtn.classList.add(activeClass, "is-selected");
  setIndicator(dotId, textId, dotColor, statusLabel);
}

async function sendControlCommand(payload, label) {
  document.getElementById("ctrl-last-cmd").textContent = `${label} (SENDING...)`;

  try {
    await update(kontrolRef, payload);
    document.getElementById("ctrl-last-cmd").textContent = label;
  } catch (error) {
    console.error("[Firebase Write] Gagal mengirim perintah:", error);
    document.getElementById("ctrl-last-cmd").textContent = `FAILED (${label})`;
  }
}

document.getElementById("btn-motor-on").addEventListener("click", () => {
  highlightPressedButton(
    "btn-motor-on",
    "is-active-green",
    "sub-motor-on-dot",
    "sub-motor-on-text",
    "green",
    "COMMAND SENT"
  );
  sendControlCommand({ perintahMotor: "ON" }, "MOTOR ON");
});

document.getElementById("btn-motor-off").addEventListener("click", () => {
  highlightPressedButton(
    "btn-motor-off",
    "is-active-light",
    "sub-motor-off-dot",
    "sub-motor-off-text",
    "muted",
    "COMMAND SENT"
  );
  sendControlCommand({ perintahMotor: "OFF" }, "MOTOR OFF");
});

document.getElementById("btn-emergency").addEventListener("click", () => {
  highlightPressedButton(
    "btn-emergency",
    "is-active-danger",
    "sub-emergency-dot",
    "sub-emergency-text",
    "red",
    "TRIGGERED"
  );
  sendControlCommand(
    {
      perintahEmergency: true,
      perintahMotor: "OFF"
    },
    "EMERGENCY STOP"
  );
});

document.getElementById("btn-reset").addEventListener("click", () => {
  highlightPressedButton(
    "btn-reset",
    "is-active-amber",
    "sub-reset-dot",
    "sub-reset-text",
    "amber",
    "RESET SENT"
  );
  sendControlCommand(
    {
      perintahReset: true,
      perintahMotor: "OFF"
    },
    "RESET SYSTEM"
  );
});