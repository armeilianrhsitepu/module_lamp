// ====== ESP8266 + TSL2561 + PIR + X9C103S + LED (2N222) ======
// Library yang diperlukan:
//  - Adafruit Unified Sensor
//  - Adafruit TSL2561 Unified
// Board: "NodeMCU 1.0 (ESP-12E Module)"

#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_TSL2561_U.h>

// ----------- Konfigurasi PIN -----------
#define PIN_PIR   D5      // GPIO14
#define PIN_LEDEN D0      // GPIO16 -> basis 2N222 via R basis (1k-4k7)

// X9C103S (digipot 10k)
#define X9C_INC   D6      // GPIO12
#define X9C_UD    D7      // GPIO13
#define X9C_CS    D8      // GPIO15

// ----------- Sensor Cahaya -------------
Adafruit_TSL2561_Unified tsl = Adafruit_TSL2561_Unified(TSL2561_ADDR_FLOAT, 12345);

// ----------- Parameter Kontrol ---------
const uint16_t LUX_BRIGHT   = 300;   // >300 lux = ruangan terang
const uint16_t LUX_DIM      = 20;    // <20 lux = ruangan gelap

// Target "step" X9C (0..99). Makin besar -> makin terang (jika dipasang seri LED).
const uint8_t STEP_DARK   = 90;   // gelap -> terang tinggi
const uint8_t STEP_NORMAL = 60;   // sedang
const uint8_t STEP_BRIGHT = 25;   // terang -> redup

// Estimasi daya LED (sesuaikan jika pakai LED lebih besar)
const float LED_POWER_W = 0.06f;         // 60 mW (LED indikator)
const float CO2_FACTOR  = 0.82f;         // kg CO2 / kWh (asumsi grid)

// ----------- Status -----------
bool authorized = false;      // hasil "scan badge" (disimulasikan via Serial)
bool lampOn     = false;
uint8_t x9cPos  = 50;         // posisi sekarang (0..99), kita track sendiri

// Energi/CO2
unsigned long onStartMs   = 0;
double energy_Wh_accum    = 0.0;

// ======== UTIL: X9C ==========
// Catatan: X9C butuh pulse INC saat CS LOW; arah diatur oleh U/D (HIGH=UP, LOW=DOWN).
void x9cPulseInc() {
  // datasheet tipikal: CS low, toggle INC (HIGH->LOW) untuk commit langkah
  digitalWrite(X9C_INC, HIGH);
  delayMicroseconds(2);
  digitalWrite(X9C_INC, LOW);
  delayMicroseconds(2);
}

void x9cBeginMove(bool up) {
  digitalWrite(X9C_CS, LOW);
  digitalWrite(X9C_UD, up ? HIGH : LOW);
}

void x9cEndMove() {
  digitalWrite(X9C_CS, HIGH);
}

void x9cStepTo(uint8_t target) {
  target = (target > 99) ? 99 : target;
  if (target == x9cPos) return;

  bool up = (target > x9cPos);
  uint8_t steps = up ? (target - x9cPos) : (x9cPos - target);

  x9cBeginMove(up);
  for (uint8_t i = 0; i < steps; i++) {
    x9cPulseInc();
    delayMicroseconds(2);
  }
  x9cEndMove();
  x9cPos = target;
}

// Reset ke posisi tengah saat boot (tanpa memori non-volatile)
void x9cInitMid() {
  // Turunkan ke 0 dulu (100 langkah down), lalu naik ke 50
  x9cBeginMove(false);
  for (int i = 0; i < 100; i++) x9cPulseInc();
  x9cEndMove();
  x9cPos = 0;

  x9cStepTo(50);
}

// ======== UTIL: TSL2561 ======
bool readLux(float &lux) {
  sensors_event_t event;
  tsl.getEvent(&event);
  if (event.light) {
    lux = event.light;
    return true;
  }
  return false;
}

// ======== SETUP =========
void setup() {
  Serial.begin(115200);
  delay(200);

  pinMode(PIN_PIR, INPUT);
  pinMode(PIN_LEDEN, OUTPUT);
  digitalWrite(PIN_LEDEN, LOW); // lampu mati

  pinMode(X9C_INC, OUTPUT);
  pinMode(X9C_UD,  OUTPUT);
  pinMode(X9C_CS,  OUTPUT);
  digitalWrite(X9C_CS, HIGH);
  digitalWrite(X9C_INC, LOW);
  digitalWrite(X9C_UD, LOW);

  // I2C
  Wire.begin(); // D2=GPIO4 (SDA), D1=GPIO5 (SCL)

  if (!tsl.begin()) {
    Serial.println(F("[TSL2561] tidak terdeteksi. Cek wiring!"));
  } else {
    // Set gain & integration agar rentang nyantai
    tsl.enableAutoRange(true);
    tsl.setIntegrationTime(TSL2561_INTEGRATIONTIME_101MS);
    Serial.println(F("[TSL2561] OK"));
  }

  // Inisialisasi posisi X9C ke tengah
  x9cInitMid();

  Serial.println(F("Ketik 'SCAN' di Serial Monitor untuk mensimulasikan 'Scan badge' (otorisasi)."));
}

// ======== LOOP =========
void loop() {
  // --- 1) Simulasi Scan Badge via Serial ---
  if (!authorized && Serial.available()) {
    String s = Serial.readStringUntil('\n');
    s.trim();
    s.toUpperCase();
    if (s == "SCAN") {
      authorized = true;
      Serial.println(F("[Auth] Badge OK. Sistem aktif."));
    }
  }
  if (!authorized) {
    delay(50);
    return; // menunggu SCAN
  }

  // --- 2) Baca Lux & set target brightness ---
  float lux = 0;
  uint8_t tgtStep = x9cPos; // default: tetap
  if (readLux(lux)) {
    if (lux < LUX_DIM)        tgtStep = STEP_DARK;
    else if (lux > LUX_BRIGHT) tgtStep = STEP_BRIGHT;
    else                       tgtStep = STEP_NORMAL;
  } else {
    // jika gagal baca, pakai sedang
    tgtStep = STEP_NORMAL;
  }
  x9cStepTo(tgtStep);

  // --- 3) Cek gerakan PIR ---
  bool motion = digitalRead(PIN_PIR) == HIGH;

  // Nyalakan/matikan lampu sesuai gerakan
  if (motion && !lampOn) {
    lampOn = true;
    digitalWrite(PIN_LEDEN, HIGH);
    onStartMs = millis();
    Serial.println(F("[PIR] Gerakan terdeteksi → Lamp ON"));
  } else if (!motion && lampOn) {
    lampOn = false;
    digitalWrite(PIN_LEDEN, LOW);
    // Akumulasi energi selama ON
    unsigned long onMs = millis() - onStartMs;
    double hours = onMs / 3600000.0;
    energy_Wh_accum += LED_POWER_W * hours * 1000.0 / 1000.0; // (W * h) = Wh
    Serial.println(F("[PIR] Tidak ada gerakan → Lamp OFF"));
  }

  // --- 4) Tampilkan status & estimasi energi / CO₂ ---
  static unsigned long lastPrint = 0;
  if (millis() - lastPrint > 1000) {
    lastPrint = millis();
    double energy_Wh_live = energy_Wh_accum;
    if (lampOn) {
      double hours = (millis() - onStartMs) / 3600000.0;
      energy_Wh_live += LED_POWER_W * hours * 1000.0 / 1000.0;
    }
    double energy_kWh = energy_Wh_live / 1000.0;
    double co2_kg     = energy_kWh * CO2_FACTOR;

    Serial.print("[Lux]="); Serial.print(lux, 1);
    Serial.print(" | X9C step="); Serial.print(x9cPos);
    Serial.print(" | PIR="); Serial.print(motion ? "MOTION" : "NO");
    Serial.print(" | Lamp="); Serial.print(lampOn ? "ON" : "OFF");
    Serial.print(" | Energy="); Serial.print(energy_kWh, 6); Serial.print(" kWh");
    Serial.print(" | CO2="); Serial.print(co2_kg, 6); Serial.println(" kg");
  }

  delay(20);
}
