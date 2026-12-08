#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <OneWire.h>
#include <DallasTemperature.h>

// =====================================================
// 1. KONFIGURASI WIFI DAN FIREBASE
// =====================================================

#define WIFI_SSID       "slebeww"
#define WIFI_PASSWORD   "123456789"

#define FIREBASE_API_KEY "AIzaSyDGTKh7LQtIaQ4WvXUqj6g0xwXDESMlWcw"
#define DATABASE_URL     "https://coba-98ece-default-rtdb.firebaseio.com"

#define INTERVAL_KIRIM_DATA       2000UL
#define INTERVAL_BACA_KONTROL     1000UL
#define INTERVAL_WIFI_CEK         5000UL

// =====================================================
// 2. KONFIGURASI PIN ESP32
// =====================================================

// Sensor
#define PIN_DS18B20       4
#define PIN_SW420         27

// Driver motor L298N
#define PIN_IN1           25
#define PIN_IN2           26
#define PIN_ENA           33

// Relay aktif LOW (jalur suplai daya motor)
#define PIN_RELAY         22
#define RELAY_ON          LOW
#define RELAY_OFF         HIGH

// Indikator
#define PIN_LED_HIJAU     18
#define PIN_LED_MERAH     19
#define PIN_BUZZER        23

// =====================================================
// 3. KONFIGURASI SISTEM & AMBANG BATAS
// =====================================================

// <= 30.0 : Normal (PWM 255)
// > 30.0  : Kecepatan turun (PWM 230)
// >= 34.0 : Tidak normal -> Proteksi aktif, motor mati, buzzer menyala
#define BATAS_SUHU_TURUN       30.0
#define BATAS_SUHU_PROTEKSI    34.0

#define GETARAN_AKTIF          HIGH

#define PWM_NORMAL             255
#define PWM_TURUN              230

// Ubah ke true jika nanti sensor DS18B20 sudah normal dan ingin mewajibkan sensor aktif
#define WAJIB_SENSOR_SUHU      false

#define INTERVAL_SUHU          1000UL

// =====================================================
// 4. OBJEK SENSOR
// =====================================================

OneWire oneWire(PIN_DS18B20);
DallasTemperature sensorSuhu(&oneWire);

// =====================================================
// 5. VARIABEL SISTEM
// =====================================================

float suhuMotor = 0.0;

bool motorAktif = false;
bool proteksiAktif = false;
bool emergencyAktif = false;
bool sensorSuhuValid = false;
bool modeTesLambat = false;

int pwmSekarang = 0;

unsigned long waktuPembacaan = 0;
unsigned long waktuKirimFirebase = 0;
unsigned long waktuBacaKontrol = 0;

bool wifiSedangMenghubung = false;
unsigned long waktuMulaiKoneksiWiFi = 0;
unsigned long waktuPercobaanWiFiTerakhir = 0;
#define BATAS_WAKTU_KONEKSI_WIFI 20000UL
#define JEDA_ULANG_WIFI          5000UL

String perintahMotorTerakhir = "";

// =====================================================
// 6. VARIABEL FIREBASE AUTHENTICATION ANONYMOUS
// =====================================================

String firebaseIdToken = "";
String firebaseRefreshToken = "";

bool firebaseSiap = false;
unsigned long waktuTokenDibuat = 0;
unsigned long waktuPercobaanAuth = 0;
bool pernahCobaAuth = false;
#define JEDA_ULANG_AUTH 10000UL

// =====================================================
// 7. FUNGSI HTTP FIREBASE
// =====================================================

WiFiClientSecure client;

int kirimHTTP(
  const String &url,
  const String &method,
  const String &payload,
  const String &contentType,
  String &response
) {
  client.setInsecure();
  client.setHandshakeTimeout(10);

  HTTPClient https;
  https.setReuse(true);
  https.setTimeout(8000);

  if (!https.begin(client, url)) {
    Serial.println("[Firebase] Gagal membuka koneksi HTTPS.");
    return -1;
  }

  https.addHeader("Content-Type", contentType);

  int httpCode = -1;

  if (method == "POST") {
    httpCode = https.POST(payload);
  } 
  else if (method == "PUT") {
    httpCode = https.PUT(payload);
  } 
  else if (method == "PATCH") {
    httpCode = https.sendRequest("PATCH", payload);
  } 
  else if (method == "GET") {
    httpCode = https.GET();
  }

  if (httpCode > 0) {
    response = https.getString();
  } else {
    response = "";
    Serial.print("[Firebase] HTTP gagal: ");
    Serial.println(https.errorToString(httpCode));
  }

  https.end();
  return httpCode;
}

// =====================================================
// 8. LOGIN ANONYMOUS FIREBASE
// =====================================================

bool loginAnonymousFirebase() {
  if (WiFi.status() != WL_CONNECTED) {
    return false;
  }

  String url =
    "https://identitytoolkit.googleapis.com/v1/accounts:signUp?key="
    FIREBASE_API_KEY;

  String payload = "{\"returnSecureToken\":true}";
  String response;

  Serial.println("[Firebase] Login Anonymous...");

  int code = kirimHTTP(url, "POST", payload, "application/json", response);

  if (code != 200) {
    Serial.print("[Firebase] Login gagal. HTTP: ");
    Serial.println(code);
    firebaseSiap = false;
    return false;
  }

  JsonDocument doc;
  if (deserializeJson(doc, response)) {
    Serial.println("[Firebase] Gagal membaca respons login.");
    firebaseSiap = false;
    return false;
  }

  firebaseIdToken = doc["idToken"].as<String>();
  firebaseRefreshToken = doc["refreshToken"].as<String>();

  if (firebaseIdToken.length() == 0 || firebaseRefreshToken.length() == 0) {
    firebaseSiap = false;
    return false;
  }

  firebaseSiap = true;
  waktuTokenDibuat = millis();
  Serial.println("[Firebase] Login Anonymous berhasil.");
  return true;
}

// =====================================================
// 9. URL ENCODING & REFRESH TOKEN FIREBASE
// =====================================================

String urlEncode(const String &value) {
  String encoded = "";
  const char hex[] = "0123456789ABCDEF";

  for (size_t i = 0; i < value.length(); i++) {
    uint8_t c = (uint8_t)value[i];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
      encoded += (char)c;
    } else {
      encoded += '%';
      encoded += hex[c >> 4];
      encoded += hex[c & 0x0F];
    }
  }
  return encoded;
}

bool refreshFirebaseToken() {
  if (WiFi.status() != WL_CONNECTED || firebaseRefreshToken.length() == 0) {
    return false;
  }

  String url = "https://securetoken.googleapis.com/v1/token?key=" FIREBASE_API_KEY;
  String payload = "grant_type=refresh_token&refresh_token=" + urlEncode(firebaseRefreshToken);
  String response;

  int code = kirimHTTP(url, "POST", payload, "application/x-www-form-urlencoded", response);

  if (code != 200) {
    firebaseSiap = false;
    return false;
  }

  JsonDocument doc;
  if (deserializeJson(doc, response)) {
    firebaseSiap = false;
    return false;
  }

  firebaseIdToken = doc["id_token"].as<String>();
  firebaseRefreshToken = doc["refresh_token"].as<String>();

  if (firebaseIdToken.length() == 0) {
    firebaseSiap = false;
    return false;
  }

  firebaseSiap = true;
  waktuTokenDibuat = millis();
  return true;
}

void cekFirebaseAuth() {
  if (WiFi.status() != WL_CONNECTED) {
    firebaseSiap = false;
    return;
  }

  if (!firebaseSiap) {
    if (pernahCobaAuth && millis() - waktuPercobaanAuth < JEDA_ULANG_AUTH) {
      return;
    }
    pernahCobaAuth = true;
    waktuPercobaanAuth = millis();

    if (firebaseRefreshToken.length() > 0) {
      if (!refreshFirebaseToken()) {
        loginAnonymousFirebase();
      }
    } else {
      loginAnonymousFirebase();
    }
    return;
  }

  if (millis() - waktuTokenDibuat >= 50UL * 60UL * 1000UL) {
    refreshFirebaseToken();
  }
}

// =====================================================
// 10. REQUEST KE REALTIME DATABASE
// =====================================================

bool aksesRealtimeDatabase(
  const String &path,
  const String &method,
  const String &payload,
  String &response
) {
  if (!firebaseSiap || WiFi.status() != WL_CONNECTED) {
    return false;
  }

  String url = String(DATABASE_URL) + path + ".json?auth=" + firebaseIdToken;
  int code = kirimHTTP(url, method, payload, "application/json", response);

  if (code == 200 || code == 204) {
    return true;
  }

  if (code == 401 || code == 403) {
    Serial.println("[Firebase] Token ditolak. Akan login ulang.");
    firebaseSiap = false;
  }
  return false;
}

// =====================================================
// 11. FUNGSI PENGGERAK MOTOR (SESUAI KODE TES MOTOR)
// =====================================================

void motorJalan(int kecepatan) {
  digitalWrite(PIN_RELAY, RELAY_ON);
  digitalWrite(PIN_IN1, HIGH);
  digitalWrite(PIN_IN2, LOW);
  analogWrite(PIN_ENA, kecepatan);

  motorAktif = true;
  pwmSekarang = kecepatan;

  Serial.print("Motor JALAN | Relay: ON | PWM: ");
  Serial.println(kecepatan);
}

void motorBerhenti() {
  analogWrite(PIN_ENA, 0);
  digitalWrite(PIN_IN1, LOW);
  digitalWrite(PIN_IN2, LOW);
  digitalWrite(PIN_RELAY, RELAY_OFF);

  motorAktif = false;
  modeTesLambat = false;
  pwmSekarang = 0;

  Serial.println("Motor BERHENTI | Relay: OFF | PWM: 0");
}

// =====================================================
// 12. FUNGSI EMERGENCY STOP & PROTEKSI OTOMATIS
// =====================================================

void emergencyStop() {
  emergencyAktif = true;
  proteksiAktif = true;

  motorBerhenti();

  digitalWrite(PIN_LED_HIJAU, LOW);
  digitalWrite(PIN_LED_MERAH, LOW);
  digitalWrite(PIN_BUZZER, LOW);

  Serial.println("================================");
  Serial.println("       EMERGENCY STOP!");
  Serial.println("Kirim C untuk reset sistem.");
  Serial.println("================================");
}

void aktifkanProteksi(String alasan) {
  if (proteksiAktif || emergencyAktif) {
    return;
  }

  proteksiAktif = true;
  motorBerhenti();

  digitalWrite(PIN_LED_HIJAU, LOW);
  digitalWrite(PIN_LED_MERAH, HIGH);
  digitalWrite(PIN_BUZZER, HIGH);

  Serial.println("================================");
  Serial.println("       PROTEKSI AKTIF!");
  Serial.print("PENYEBAB: ");
  Serial.println(alasan);
  Serial.println("Motor berhenti & Buzzer menyala.");
  Serial.println("Kirim C untuk reset sistem.");
  Serial.println("================================");
}

// =====================================================
// 13. PENGATURAN KECEPATAN & PEMERIKSAAN MOTOR ON
// =====================================================

void aturKecepatanMotor() {
  if (!motorAktif || proteksiAktif || emergencyAktif) {
    return;
  }

  if (modeTesLambat) {
    motorJalan(PWM_TURUN);
    return;
  }

  // Suhu <= 30.0 normal (PWM 255); > 30.0 turun menjadi 230
  if (sensorSuhuValid && suhuMotor > BATAS_SUHU_TURUN) {
    Serial.println("PERINGATAN: Suhu > 30 °C, PWM diturunkan ke 230.");
    motorJalan(PWM_TURUN);
  } else {
    motorJalan(PWM_NORMAL);
  }
}

void motorON() {
  if (emergencyAktif) {
    Serial.println("GAGAL ON: Emergency masih aktif (tekan Reset / kirim C).");
    return;
  }

  if (proteksiAktif) {
    Serial.println("GAGAL ON: Proteksi masih aktif (tekan Reset / kirim C).");
    return;
  }

  if (WAJIB_SENSOR_SUHU && !sensorSuhuValid) {
    Serial.println("GAGAL ON: Sensor suhu DS18B20 tidak terbaca.");
    return;
  }

  if (sensorSuhuValid && suhuMotor >= BATAS_SUHU_PROTEKSI) {
    Serial.println("GAGAL ON: Suhu motor masih >= 34 °C.");
    return;
  }

  if (digitalRead(PIN_SW420) == GETARAN_AKTIF) {
    Serial.println("GAGAL ON: Pin SW-420 (GPIO 27) membaca HIGH! Cek potensiometer sensor getaran.");
    return;
  }

  if (!sensorSuhuValid) {
    Serial.println("[Info] Sensor DS18B20 belum terdeteksi, motor tetap dijalankan.");
  }

  motorAktif = true;
  aturKecepatanMotor();
}

// =====================================================
// 14. PEMBACAAN SUHU DS18B20 & GETARAN SW-420
// =====================================================

void bacaSuhu() {
  float hasil = DEVICE_DISCONNECTED_C;

  for (int i = 0; i < 3; i++) {
    sensorSuhu.requestTemperatures();
    hasil = sensorSuhu.getTempCByIndex(0);
    if (hasil != DEVICE_DISCONNECTED_C && hasil >= -55.0 && hasil <= 125.0) {
      break;
    }
    delay(20);
  }

  if (hasil == DEVICE_DISCONNECTED_C || hasil < -55.0 || hasil > 125.0) {
    sensorSuhuValid = false;
    Serial.println("Suhu Motor: ERROR (DS18B20 tidak terbaca)");

    if (WAJIB_SENSOR_SUHU && motorAktif) {
      aktifkanProteksi("Sensor suhu gagal terbaca");
    }
    return;
  }

  suhuMotor = hasil;
  sensorSuhuValid = true;

  Serial.print("Suhu Motor: ");
  Serial.print(suhuMotor);
  Serial.println(" °C");

  // Suhu >= 34.0 tidak normal -> proteksi aktif + buzzer menyala
  if (suhuMotor >= BATAS_SUHU_PROTEKSI) {
    aktifkanProteksi("Suhu motor tidak normal (>= 34 °C)");
    return;
  }

  aturKecepatanMotor();
}

void bacaGetaran() {
  if (emergencyAktif || proteksiAktif) {
    return;
  }

  if (digitalRead(PIN_SW420) == GETARAN_AKTIF) {
    aktifkanProteksi("Getaran HIGH terdeteksi pada SW-420");
  }
}

// =====================================================
// 15. INDIKATOR & RESET SISTEM
// =====================================================

void updateIndikator() {
  if (emergencyAktif) {
    digitalWrite(PIN_LED_HIJAU, LOW);
    digitalWrite(PIN_LED_MERAH, LOW);
    digitalWrite(PIN_BUZZER, LOW);
  }
  else if (proteksiAktif) {
    digitalWrite(PIN_LED_HIJAU, LOW);
    digitalWrite(PIN_LED_MERAH, HIGH);
    digitalWrite(PIN_BUZZER, HIGH);
  }
  else {
    digitalWrite(PIN_LED_MERAH, LOW);
    digitalWrite(PIN_BUZZER, LOW);
    digitalWrite(PIN_LED_HIJAU, motorAktif ? HIGH : LOW);
  }
}

void resetSistem() {
  motorBerhenti();
  bacaSuhu();

  if (WAJIB_SENSOR_SUHU && !sensorSuhuValid) {
    Serial.println("RESET DITOLAK: Periksa sensor suhu.");
    return;
  }

  if (sensorSuhuValid && suhuMotor >= BATAS_SUHU_PROTEKSI) {
    Serial.println("RESET DITOLAK: Suhu motor masih >= 34 °C.");
    return;
  }

  if (digitalRead(PIN_SW420) == GETARAN_AKTIF) {
    Serial.println("RESET DITOLAK: Getaran SW-420 masih HIGH.");
    return;
  }

  emergencyAktif = false;
  proteksiAktif = false;
  modeTesLambat = false;

  digitalWrite(PIN_LED_HIJAU, LOW);
  digitalWrite(PIN_LED_MERAH, LOW);
  digitalWrite(PIN_BUZZER, LOW);

  Serial.println("SISTEM BERHASIL DI-RESET. Kirim S atau tekan ON di web.");
}

// =====================================================
// 16. SINKRONISASI DATA MONITORING & KONTROL FIREBASE
// =====================================================

void kirimMonitoringFirebase() {
  if (!firebaseSiap) {
    return;
  }

  JsonDocument doc;
  doc["suhuMotor"] = sensorSuhuValid ? suhuMotor : -999;
  doc["statusMotor"] = motorAktif;
  doc["statusGetaran"] = (digitalRead(PIN_SW420) == GETARAN_AKTIF) ? "ABNORMAL" : "NORMAL";
  doc["statusProteksi"] = proteksiAktif;
  doc["statusEmergency"] = emergencyAktif;
  doc["statusSensor"] = sensorSuhuValid ? "NORMAL" : "ERROR";
  doc["kecepatanPWM"] = pwmSekarang;
  doc["statusRelay"] = motorAktif;
  doc["waktuUpdate"] = millis();

  String payload;
  serializeJson(doc, payload);

  String response;
  if (aksesRealtimeDatabase("/conveyor/monitoring", "PUT", payload, response)) {
    Serial.println("[Firebase] Data monitoring terkirim.");
  }
}

void acknowledgeKontrol(const char *field) {
  JsonDocument doc;
  doc[field] = false;

  String payload;
  serializeJson(doc, payload);

  String response;
  aksesRealtimeDatabase("/conveyor/kontrol", "PATCH", payload, response);
}

void bacaKontrolFirebase() {
  if (!firebaseSiap) {
    return;
  }

  String response;
  if (!aksesRealtimeDatabase("/conveyor/kontrol", "GET", "", response)) {
    return;
  }

  if (response.length() == 0 || response == "null") {
    return;
  }

  JsonDocument doc;
  if (deserializeJson(doc, response)) {
    return;
  }

  String perintahMotor = doc["perintahMotor"] | "OFF";
  perintahMotor.toUpperCase();

  if (perintahMotor != perintahMotorTerakhir) {
    perintahMotorTerakhir = perintahMotor;

    if (perintahMotor == "ON") {
      Serial.println("[Website] Perintah MOTOR ON diterima.");
      modeTesLambat = false;
      motorON();
    }
    else if (perintahMotor == "OFF") {
      Serial.println("[Website] Perintah MOTOR OFF diterima.");
      motorBerhenti();
    }
  }

  if (doc["perintahEmergency"] | false) {
    Serial.println("[Website] EMERGENCY diterima.");
    if (!emergencyAktif) {
      emergencyStop();
    }
    acknowledgeKontrol("perintahEmergency");
  }

  if (doc["perintahReset"] | false) {
    Serial.println("[Website] RESET diterima.");
    resetSistem();
    acknowledgeKontrol("perintahReset");
  }
}

// =====================================================
// 17. KONEKSI WIFI
// =====================================================

void mulaiWiFi() {
  if (WiFi.status() == WL_CONNECTED || wifiSedangMenghubung) {
    return;
  }

  if (waktuPercobaanWiFiTerakhir != 0 &&
      millis() - waktuPercobaanWiFiTerakhir < JEDA_ULANG_WIFI) {
    return;
  }

  Serial.println("[WiFi] Menghubungkan ke WiFi...");
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(false);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  wifiSedangMenghubung = true;
  waktuMulaiKoneksiWiFi = millis();
  waktuPercobaanWiFiTerakhir = millis();
}

// =====================================================
// 18. SETUP
// =====================================================

void setup() {
  Serial.begin(115200);

  pinMode(PIN_RELAY, OUTPUT);
  pinMode(PIN_ENA, OUTPUT);
  pinMode(PIN_IN1, OUTPUT);
  pinMode(PIN_IN2, OUTPUT);

  pinMode(PIN_LED_HIJAU, OUTPUT);
  pinMode(PIN_LED_MERAH, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);

  pinMode(PIN_SW420, INPUT);

  // Kondisi awal berhenti (sama seperti kode tes motor)
  motorBerhenti();

  digitalWrite(PIN_LED_HIJAU, LOW);
  digitalWrite(PIN_LED_MERAH, LOW);
  digitalWrite(PIN_BUZZER, LOW);

  delay(300);

  sensorSuhu.begin();
  sensorSuhu.setResolution(9);

  Serial.println("\n=== SISTEM MONITORING & KONTROL CONVEYOR ===");
  Serial.print("Jumlah DS18B20 terdeteksi: ");
  Serial.println(sensorSuhu.getDeviceCount());
  Serial.println("Perintah Serial Monitor:");
  Serial.println("S = Motor ON Normal (PWM 255)");
  Serial.println("L = Motor ON Turun  (PWM 230)");
  Serial.println("X = Motor OFF");
  Serial.println("R = Emergency Stop");
  Serial.println("C = Reset Sistem");
  Serial.println("============================================");

  bacaSuhu();
  mulaiWiFi();
}

// =====================================================
// 19. LOOP UTAMA
// =====================================================

void loop() {
  // A. Perintah Serial Monitor
  while (Serial.available()) {
    char cmd = Serial.read();

    if (cmd == 'S' || cmd == 's') {
      modeTesLambat = false;
      motorON();
    }
    else if (cmd == 'L' || cmd == 'l') {
      modeTesLambat = true;
      motorON();
    }
    else if (cmd == 'X' || cmd == 'x') {
      motorBerhenti();
    }
    else if (cmd == 'R' || cmd == 'r') {
      emergencyStop();
    }
    else if (cmd == 'C' || cmd == 'c') {
      resetSistem();
    }
  }

  // B. Cek koneksi WiFi
  if (WiFi.status() == WL_CONNECTED) {
    if (wifiSedangMenghubung) {
      Serial.print("[WiFi] Terhubung! IP: ");
      Serial.println(WiFi.localIP());
    }
    wifiSedangMenghubung = false;
  } else {
    firebaseSiap = false;
    if (wifiSedangMenghubung &&
        millis() - waktuMulaiKoneksiWiFi >= BATAS_WAKTU_KONEKSI_WIFI) {
      wifiSedangMenghubung = false;
      WiFi.disconnect(false, false);
      waktuPercobaanWiFiTerakhir = millis();
    }
    if (!wifiSedangMenghubung &&
        (waktuPercobaanWiFiTerakhir == 0 ||
         millis() - waktuPercobaanWiFiTerakhir >= JEDA_ULANG_WIFI)) {
      mulaiWiFi();
    }
  }

  // C. Autentikasi & baca perintah dari Web Dashboard
  if (WiFi.status() == WL_CONNECTED) {
    cekFirebaseAuth();
  }

  if (firebaseSiap && millis() - waktuBacaKontrol >= INTERVAL_BACA_KONTROL) {
    waktuBacaKontrol = millis();
    bacaKontrolFirebase();
  }

  // D. Pemantauan getaran SW-420
  bacaGetaran();

  // E. Pembacaan suhu tiap 1 detik
  if (millis() - waktuPembacaan >= INTERVAL_SUHU) {
    waktuPembacaan = millis();
    bacaSuhu();
  }

  // F. Update indikator LED & Buzzer
  updateIndikator();

  // G. Kirim data ke Firebase
  if (firebaseSiap && millis() - waktuKirimFirebase >= INTERVAL_KIRIM_DATA) {
    waktuKirimFirebase = millis();
    kirimMonitoringFirebase();
  }

  delay(2);
}