#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <LoRa.h>
#include <SPI.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

// ==========================================
// 1. KONFIGURASI WI-FI & SERVER LOKAL
// ==========================================
const char *WIFI_SSID = "dp";
const char *WIFI_PASSWORD = "12345678";

WebServer server(80);
WebServer serverAlt(8080);

// Opsional Firebase (biarkan default jika memakai koneksi lokal Wi-Fi)
const String FIREBASE_HOST = "https://PROJECT_ID_ANDA.firebaseio.com";
const String FIREBASE_AUTH = "";

// ==========================================
// 2. KONFIGURASI PIN SPI LORA RA-02 & INDIKATOR (ESP32)
// ==========================================
#define LORA_SCK 18
#define LORA_MISO 19
#define LORA_MOSI 22
#define LORA_SS 5
#define LORA_RST 14
#define LORA_DIO0 26
// Parameter Radio LoRa (disamakan persis dengan End Node sketch_dec6a.ino)
#define LORA_FREQ 433E6       // Frekuensi 433 MHz
#define LORA_SF 7             // Spreading Factor 7
#define LORA_BW 125E3         // Signal Bandwidth 125 kHz
#define LORA_CR 5             // Coding Rate 4/5
#define LORA_SYNC_WORD 0x12   // SyncWord privat 0x12
#define LORA_PREAMBLE_LEN 8   // Preamble 8 simbol

// Ambang batas status (disamakan dengan End Node: meter)
const float BATAS_WASPADA_M = 1.000f;
const float BATAS_BAHAYA_M = 1.500f;

// Pin Indikator LED & Buzzer (Active-HIGH)
#define LED_PIN 15 // Kaki (+) ke G15 (via resistor), kaki (-) ke GND
#define BUZZER_PIN                                                             \
  25 // Ke I/O modul buzzer (VCC di VIN 5V) atau Base transistor (via 1k)

// Konfigurasi NTP untuk Timestamp Epoch (WIB = GMT+7)
const char *ntpServer = "pool.ntp.org";
const long gmtOffset_sec = 7 * 3600;
const int daylightOffset_sec = 0;

// ==========================================
// 3. PENYIMPANAN DATA TERBARU & RIWAYAT (RAM)
// ==========================================
struct Reading {
  unsigned long seq;
  float jarak_m;
  float tinggi_m;
  float jarak_cm;
  float tinggi_cm;
  String status;
  int rssi;
  float snr;
  long timestamp;
  unsigned long receivedAtMs;
};

const int HISTORY_CAPACITY = 20;
Reading historyBuffer[HISTORY_CAPACITY];
int historyCount = 0;
int historyHead = 0;
unsigned long packetSeq = 0;
unsigned long lastWiFiRetryMs = 0;
bool wifiWasConnected = false;

// State non-blocking untuk pola bunyi buzzer
int buzzerPulsesLeft = 0;
bool buzzerIsHigh = false;
unsigned long buzzerLastToggleMs = 0;
unsigned int buzzerOnMs = 120;
unsigned int buzzerOffMs = 80;

void setup() {
  Serial.begin(115200);
  delay(200);

  Serial.println("\n=== INISIALISASI GATEWAY EWS BANJIR (ESP32 + LORA) ===");

  // Inisialisasi pin LED & Buzzer
  pinMode(LED_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);
  digitalWrite(BUZZER_PIN, LOW);

  // Tes singkat LED (G15) & Buzzer (G25) saat menyala
  digitalWrite(LED_PIN, HIGH);
  digitalWrite(BUZZER_PIN, HIGH);
  delay(200);
  digitalWrite(LED_PIN, LOW);
  digitalWrite(BUZZER_PIN, LOW);
  delay(300); // Biarkan tegangan 3.3V stabil sebelum kalibrasi TX Wi-Fi

  // 1. Hubungkan ke Wi-Fi
  connectWiFi();

  // 2. Sinkronisasi Waktu NTP
  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);

  // 3. Inisialisasi Modul LoRa Ra-02
  SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_SS);
  LoRa.setPins(LORA_SS, LORA_RST, LORA_DIO0);

  if (!LoRa.begin(LORA_FREQ)) {
    Serial.println(
        "[ERROR] Gagal memulai modul LoRa Ra-02! Cek kabel SPI & 3.3V.");
    while (true) {
      digitalWrite(LED_PIN, !digitalRead(LED_PIN));
      delay(200);
    }
  }

  // Samakan parameter radio, preamble & CRC persis dengan End Node
  LoRa.setSpreadingFactor(LORA_SF);
  LoRa.setSignalBandwidth(LORA_BW);
  LoRa.setCodingRate4(LORA_CR);
  LoRa.setSyncWord(LORA_SYNC_WORD);
  LoRa.setPreambleLength(LORA_PREAMBLE_LEN);
  LoRa.enableCrc();
  LoRa.receive(); // Aktifkan mode terima kontinyu

  // 4. Jalankan HTTP API Server Lokal di ESP32
  setupHttpServer();

  Serial.println(
      "[OK] LoRa Ra-02 433 MHz, LED (G15) & Buzzer (G25) Siap Beroperasi...");
}

void loop() {
  server.handleClient();
  serverAlt.handleClient();
  handleBuzzerLoop();

  bool connectedNow = (WiFi.status() == WL_CONNECTED);
  if (connectedNow && !wifiWasConnected) {
    wifiWasConnected = true;
    Serial.println("\n[OK] Wi-Fi Terhubung!");
    Serial.print("IP Address Gateway: ");
    Serial.println(WiFi.localIP());
    Serial.print("[OK] HTTP Server lokal aktif di http://");
    Serial.print(WiFi.localIP());
    Serial.println(" (port 80 & 8080)");
  } else if (!connectedNow) {
    wifiWasConnected = false;
    if (millis() - lastWiFiRetryMs >= 20000) {
      lastWiFiRetryMs = millis();
      Serial.printf(
          "[WARN] Wi-Fi belum terhubung (status=%d), mengulang koneksi...\n",
          (int)WiFi.status());
      WiFi.disconnect(false);
      delay(100);
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    }
  }

  int packetSize = LoRa.parsePacket();
  if (packetSize) {
    String incomingData = "";
    while (LoRa.available()) {
      incomingData += (char)LoRa.read();
    }
    incomingData.trim();

    // Abaikan paket kosong / noise lantai dasar (-164 dBm)
    if (incomingData.length() == 0) {
      return;
    }

    int rssi = LoRa.packetRssi();
    float snr = LoRa.packetSnr();

    Serial.println("\n----------------------------------------");
    Serial.print("[LORA MASUK] Payload Mentah: ");
    Serial.println(incomingData);
    Serial.printf("[SINYAL] RSSI: %d dBm | SNR: %.2f dB\n", rssi, snr);

    processIncomingPacket(incomingData, rssi, snr);
  }
}

void handleBuzzerLoop() {
  if (buzzerPulsesLeft <= 0) {
    if (buzzerIsHigh && millis() - buzzerLastToggleMs >= buzzerOnMs) {
      digitalWrite(BUZZER_PIN, LOW);
      buzzerIsHigh = false;
    }
    return;
  }

  unsigned long now = millis();
  if (buzzerIsHigh) {
    if (now - buzzerLastToggleMs >= buzzerOnMs) {
      digitalWrite(BUZZER_PIN, LOW);
      buzzerIsHigh = false;
      buzzerLastToggleMs = now;
      buzzerPulsesLeft--;
    }
  } else if (now - buzzerLastToggleMs >= buzzerOffMs) {
    digitalWrite(BUZZER_PIN, HIGH);
    buzzerIsHigh = true;
    buzzerLastToggleMs = now;
  }
}

void triggerBuzzerPattern(int pulses, unsigned int onMs, unsigned int offMs) {
  buzzerPulsesLeft = pulses;
  buzzerOnMs = onMs;
  buzzerOffMs = offMs;
  if (pulses > 0) {
    digitalWrite(BUZZER_PIN, HIGH);
    buzzerIsHigh = true;
    buzzerLastToggleMs = millis();
  } else {
    digitalWrite(BUZZER_PIN, LOW);
    buzzerIsHigh = false;
  }
}

void updateIndikatorGateway(String status) {
  if (status == "BAHAYA") {
    digitalWrite(LED_PIN, HIGH);
    triggerBuzzerPattern(3, 120, 80); // 3 bunyi cepat non-blocking
  } else if (status == "WASPADA") {
    digitalWrite(LED_PIN, HIGH);
    triggerBuzzerPattern(1, 150, 80); // 1 bunyi singkat non-blocking
  } else {
    digitalWrite(LED_PIN, LOW);
    triggerBuzzerPattern(0, 0, 0);
  }
}

void connectWiFi() {
  Serial.print("Menghubungkan ke Wi-Fi: ");
  Serial.println(WIFI_SSID);
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(
      false); // Hindari modem sleep agar HTTP server responsif di hotspot
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int retry = 0;
  while (WiFi.status() != WL_CONNECTED && retry < 30) {
    delay(500);
    Serial.print(".");
    retry++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    wifiWasConnected = true;
    Serial.println("\n[OK] Wi-Fi Terhubung!");
    Serial.print("IP Address Gateway: ");
    Serial.println(WiFi.localIP());
  } else {
    wifiWasConnected = false;
    Serial.printf("\n[WARN] Gagal terhubung ke Wi-Fi (status=%d).\n",
                  (int)WiFi.status());
    Serial.println("[INFO] Memindai Wi-Fi 2.4 GHz terdekat...");
    int n = WiFi.scanNetworks();
    bool found = false;
    for (int i = 0; i < n; i++) {
      if (WiFi.SSID(i) == WIFI_SSID) {
        found = true;
        Serial.printf("[INFO] SSID \"%s\" ditemukan (RSSI: %d dBm, Ch: %d). "
                      "Cek password / pembatasan router.\n",
                      WIFI_SSID, WiFi.RSSI(i), WiFi.channel(i));
      }
    }
    if (!found) {
      Serial.printf(
          "[INFO] SSID \"%s\" TIDAK ditemukan di 2.4 GHz! Cek penulisan SSID "
          "(case-sensitive) atau pastikan router bukan 5 GHz saja.\n",
          WIFI_SSID);
    }
    WiFi.scanDelete();
  }
}

void sendCorsHeaders(WebServer &srv) {
  srv.sendHeader("Access-Control-Allow-Origin", "*");
  srv.sendHeader("Access-Control-Allow-Methods", "GET, OPTIONS");
  srv.sendHeader("Access-Control-Allow-Headers", "Content-Type");
  srv.sendHeader("Access-Control-Allow-Private-Network", "true");
  srv.sendHeader("Cache-Control", "no-store");
  srv.sendHeader("Connection", "close");
}

void handleOptions(WebServer &srv) {
  sendCorsHeaders(srv);
  srv.send(204);
}

String readingToJson(const Reading &r, unsigned long nowMs) {
  StaticJsonDocument<384> doc;
  doc["seq"] = r.seq;
  doc["jarak_air_m"] = serialized(String(r.jarak_m, 3));
  doc["tinggi_air_m"] = serialized(String(r.tinggi_m, 3));
  doc["jarak_air_cm"] = serialized(String(r.jarak_cm, 1));
  doc["tinggi_air_cm"] = serialized(String(r.tinggi_cm, 1));
  doc["status"] = r.status;
  doc["rssi"] = r.rssi;
  doc["snr"] = serialized(String(r.snr, 2));
  doc["timestamp"] = r.timestamp;
  doc["age_ms"] = (unsigned long)(nowMs - r.receivedAtMs);

  String out;
  serializeJson(doc, out);
  return out;
}

void handleRoot(WebServer &srv) {
  sendCorsHeaders(srv);
  String json =
      "{\"status\":\"ok\",\"device\":\"EWS Banjir Gateway ESP32\",\"ip\":\"" +
      WiFi.localIP().toString() +
      "\",\"hasData\":" + (historyCount > 0 ? "true" : "false") +
      ",\"endpoints\":[\"/api/data\",\"/api/latest\"]}";
  srv.send(200, "application/json", json);
}

void handleLatest(WebServer &srv) {
  sendCorsHeaders(srv);
  if (historyCount == 0) {
    srv.send(200, "application/json",
             "{\"hasData\":false,\"ip\":\"" + WiFi.localIP().toString() + "\"}");
    return;
  }
  int latestIdx = (historyHead - 1 + HISTORY_CAPACITY) % HISTORY_CAPACITY;
  unsigned long nowMs = millis();
  String body = "{\"hasData\":true,\"ip\":\"" + WiFi.localIP().toString() +
                "\",\"latest\":" + readingToJson(historyBuffer[latestIdx], nowMs) +
                "}";
  srv.send(200, "application/json", body);
}

void handleData(WebServer &srv) {
  sendCorsHeaders(srv);
  unsigned long nowMs = millis();
  String json;
  json.reserve(4096);

  json += "{\"hasData\":";
  json += (historyCount > 0 ? "true" : "false");
  json += ",\"ip\":\"";
  json += WiFi.localIP().toString();
  json += "\",\"uptime_s\":";
  json += String(nowMs / 1000);

  if (historyCount > 0) {
    int latestIdx = (historyHead - 1 + HISTORY_CAPACITY) % HISTORY_CAPACITY;
    json += ",\"latest\":";
    json += readingToJson(historyBuffer[latestIdx], nowMs);
    json += ",\"history\":[";

    int startIdx =
        (historyHead - historyCount + HISTORY_CAPACITY) % HISTORY_CAPACITY;
    for (int i = 0; i < historyCount; i++) {
      if (i > 0)
        json += ",";
      int idx = (startIdx + i) % HISTORY_CAPACITY;
      json += readingToJson(historyBuffer[idx], nowMs);
    }
    json += "]";
  } else {
    json += ",\"latest\":null,\"history\":[]";
  }

  json += "}";
  srv.send(200, "application/json", json);
}

void registerRoutes(WebServer &srv) {
  srv.on("/", HTTP_GET, [&srv]() { handleRoot(srv); });
  srv.on("/", HTTP_OPTIONS, [&srv]() { handleOptions(srv); });
  srv.on("/api/latest", HTTP_GET, [&srv]() { handleLatest(srv); });
  srv.on("/api/latest", HTTP_OPTIONS, [&srv]() { handleOptions(srv); });
  srv.on("/api/data", HTTP_GET, [&srv]() { handleData(srv); });
  srv.on("/api/data", HTTP_OPTIONS, [&srv]() { handleOptions(srv); });

  srv.onNotFound([&srv]() {
    if (srv.method() == HTTP_OPTIONS) {
      handleOptions(srv);
    } else {
      sendCorsHeaders(srv);
      srv.send(404, "application/json", "{\"error\":\"Not found\"}");
    }
  });
}

void setupHttpServer() {
  registerRoutes(server);
  registerRoutes(serverAlt);
  server.begin();
  serverAlt.begin();
  Serial.print("[OK] HTTP Server lokal aktif di http://");
  Serial.print(WiFi.localIP());
  Serial.println(" (port 80 & 8080)");
}

void processIncomingPacket(String rawPayload, int rssi, float snr) {
  int firstComma = rawPayload.indexOf(',');
  int secondComma = rawPayload.indexOf(',', firstComma + 1);

  if (firstComma == -1 || secondComma == -1) {
    Serial.println("[WARN] Format payload LoRa tidak sesuai! Paket diabaikan.");
    return;
  }

  float jarak_m = rawPayload.substring(0, firstComma).toFloat();
  float tinggi_m = rawPayload.substring(firstComma + 1, secondComma).toFloat();
  float jarak_cm = jarak_m * 100.0f;
  float tinggi_cm = tinggi_m * 100.0f;

  String status = rawPayload.substring(secondComma + 1);
  status.trim();
  status.toUpperCase();
  if (status != "AMAN" && status != "WASPADA" && status != "BAHAYA") {
    status = (tinggi_m >= BATAS_BAHAYA_M)   ? "BAHAYA"
             : (tinggi_m >= BATAS_WASPADA_M) ? "WASPADA"
                                             : "AMAN";
  }

  // Aktifkan indikator LED (G15) dan Buzzer (G25) sesuai status
  updateIndikatorGateway(status);

  time_t now;
  time(&now);
  long validTimestamp = (now >= 1700000000) ? (long)now : 0;

  Reading r;
  r.seq = ++packetSeq;
  r.jarak_m = jarak_m;
  r.tinggi_m = tinggi_m;
  r.jarak_cm = jarak_cm;
  r.tinggi_cm = tinggi_cm;
  r.status = status;
  r.rssi = rssi;
  r.snr = snr;
  r.timestamp = validTimestamp;
  r.receivedAtMs = millis();

  historyBuffer[historyHead] = r;
  historyHead = (historyHead + 1) % HISTORY_CAPACITY;
  if (historyCount < HISTORY_CAPACITY) {
    historyCount++;
  }

  String jsonString = readingToJson(r, millis());
  Serial.print("[JSON] ");
  Serial.println(jsonString);

  if (FIREBASE_HOST.length() > 0 &&
      FIREBASE_HOST.indexOf("PROJECT_ID_ANDA") == -1) {
    String urlLatest = FIREBASE_HOST + "/ews_hilir/latest.json";
    if (FIREBASE_AUTH.length() > 0)
      urlLatest += "?auth=" + FIREBASE_AUTH;
    sendHttpRequest("PUT", urlLatest, jsonString);

    String urlHistory = FIREBASE_HOST + "/ews_hilir/history.json";
    if (FIREBASE_AUTH.length() > 0)
      urlHistory += "?auth=" + FIREBASE_AUTH;
    sendHttpRequest("POST", urlHistory, jsonString);
  }
}

void sendHttpRequest(String method, String url, String payload) {
  if (WiFi.status() != WL_CONNECTED)
    return;

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  if (http.begin(client, url)) {
    http.addHeader("Content-Type", "application/json");
    int httpCode = (method == "PUT") ? http.PUT(payload) : http.POST(payload);

    if (httpCode > 0) {
      Serial.printf("[FIREBASE %s] Berhasil (HTTP %d)\n", method.c_str(),
                    httpCode);
    } else {
      Serial.printf("[FIREBASE %s] Gagal: %s\n", method.c_str(),
                    http.errorToString(httpCode).c_str());
    }
    http.end();
  }
}