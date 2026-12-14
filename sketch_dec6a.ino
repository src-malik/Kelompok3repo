#include <SPI.h>
#include <LoRa.h>

// ==========================================
// 1. KONFIGURASI PIN WIRING END NODE
// ==========================================
// LoRa Ra-02 langsung ke Arduino Uno (Daya 3.3V & GND Uno)
// SPI Hardware Uno: MOSI = 11, MISO = 12, SCK = 13
#define LORA_SS    10     // NSS  -> Pin 10
#define LORA_RST   8      // RST  -> Pin 8
#define LORA_DIO0  9      // DIO0 -> Pin 9
#define LORA_FREQ  433E6  // Frekuensi 433 MHz

// Sensor Ultrasonik HC-SR04 (Daya 5V & GND Uno)
#define TRIG_PIN   3      // Trig -> Pin 3
#define ECHO_PIN   4      // Echo -> Pin 4

// ==========================================
// 2. KALIBRASI TINGGI SENSOR & AMBANG BATAS (METER)
// ==========================================
const float TINGGI_SENSOR_DARI_DASAR_M = 2.000; // Tinggi pasang sensor dari dasar (m)
const float BATAS_WASPADA_M = 1.000;            // >= 1.000 m masuk WASPADA
const float BATAS_BAHAYA_M  = 1.500;            // >= 1.500 m masuk BAHAYA

const unsigned long INTERVAL_KIRIM_MS = 5000;   // Kirim data setiap 5 detik
unsigned long lastSendTime = 0;

void setup() {
  Serial.begin(9600);
  delay(200);

  Serial.println(F("=== INISIALISASI END NODE EWS BANJIR (HC-SR04 + LORA) ==="));

  // Inisialisasi pin sensor HC-SR04
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  digitalWrite(TRIG_PIN, LOW);

  // Inisialisasi modul LoRa Ra-02
  LoRa.setPins(LORA_SS, LORA_RST, LORA_DIO0);
  LoRa.setSPIFrequency(1E6); // SPI 1 MHz agar stabil di kabel jumper

  if (!LoRa.begin(LORA_FREQ)) {
    Serial.println(F("[ERROR] Gagal memulai LoRa Ra-02! Cek kabel SPI (8-13) & pin 3.3V."));
    while (true) {
      delay(1000);
    }
  }

  // Samakan parameter radio & CRC dengan ESP32 Gateway
  LoRa.setSpreadingFactor(7);
  LoRa.setSignalBandwidth(125E3);
  LoRa.setCodingRate4(5);
  LoRa.setSyncWord(0x12);
  LoRa.enableCrc();
  LoRa.setTxPower(14);

  Serial.println(F("[OK] End Node (HC-SR04 + LoRa) Siap! Mengirim data tiap 5 detik..."));
}

void loop() {
  unsigned long currentMillis = millis();

  if (currentMillis - lastSendTime >= INTERVAL_KIRIM_MS) {
    lastSendTime = currentMillis;

    float jarak_m = bacaJarakMeterStabil();

    if (jarak_m <= 0.0) {
      Serial.println(F("[WARN] Sensor HC-SR04 tidak merespons / di luar jangkauan (0.02m - 4.00m)!"));
      return;
    }

    // Hitung Tinggi Muka Air (TMA) dalam meter
    float tinggi_m = TINGGI_SENSOR_DARI_DASAR_M - jarak_m;
    if (tinggi_m < 0.0) {
      tinggi_m = 0.0;
    }

    // Tentukan status peringatan untuk Gateway & Web
    String status = "AMAN";
    if (tinggi_m >= BATAS_BAHAYA_M) {
      status = "BAHAYA";
    } else if (tinggi_m >= BATAS_WASPADA_M) {
      status = "WASPADA";
    }

    // Format payload: jarak_m,tinggi_m,status
    String payload = String(jarak_m, 3) + "," + String(tinggi_m, 3) + "," + status;

    Serial.print(F("[KIRIM LORA] "));
    Serial.println(payload);

    LoRa.beginPacket();
    LoRa.print(payload);
    if (LoRa.endPacket()) {
      Serial.println(F("[OK] Paket LoRa terkirim"));
    } else {
      Serial.println(F("[ERROR] Transmisi LoRa gagal"));
    }
  }
}

float bacaSatuSampelMeter() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  long duration = pulseIn(ECHO_PIN, HIGH, 30000);
  if (duration == 0) {
    return -1.0;
  }

  float distance_cm = (duration * 0.0343) / 2.0;
  return distance_cm / 100.0;
}

float bacaJarakMeterStabil() {
  const int JUMLAH_SAMPEL = 5;
  float sampel[JUMLAH_SAMPEL];
  int validCount = 0;

  for (int i = 0; i < JUMLAH_SAMPEL; i++) {
    float val = bacaSatuSampelMeter();
    // Rentang akurat HC-SR04: 2 cm (0.02 m) s.d. 400 cm (4.00 m)
    if (val >= 0.02 && val <= 4.00) {
      sampel[validCount] = val;
      validCount++;
    }
    delay(50);
  }

  if (validCount == 0) {
    return -1.0;
  }

  // Ambil nilai median (tengah) dari 5 sampel agar pembacaan stabil
  for (int i = 0; i < validCount - 1; i++) {
    for (int j = 0; j < validCount - i - 1; j++) {
      if (sampel[j] > sampel[j + 1]) {
        float temp = sampel[j];
        sampel[j] = sampel[j + 1];
        sampel[j + 1] = temp;
      }
    }
  }

  return sampel[validCount / 2];
}
