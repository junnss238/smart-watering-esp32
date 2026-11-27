// Smart Watering Plant - ESP32 DevKit V1
// Fase 2: WiFi + telemetry ke VPS (junspace.cloud/watering/telemetry) + kontrol relay + sensor.
#include <Arduino.h>
#include <Wire.h>
#include <Preferences.h>
#include <time.h>
// ===================== MODE DEMO (presentasi) =====================
// DEMO_MODE 1 = build panggung. Semua timing dipercepat supaya siklus
//   kering -> siram -> jeda -> siram lagi kelihatan dalam ~10 detik,
//   state tidak ditulis ke NVS, dan jam virtual dipakai kalau NTP gagal
//   (venue tanpa internet tetap bisa nyiram).
// DEMO_MODE 0 = build produksi / pemakaian harian.
#define DEMO_MODE 1
#define DEMO_EPOCH_BASE 1795132800UL   // jam virtual 2026-11-20 00:00 UTC (dipakai hanya kalau NTP gagal)

// ===================== CONFIG =====================
// Satu-satunya file yang perlu diedit untuk tuning.

// ---- PIN MAP (DeviceKit V1 30-pin) ----
#define PIN_SOIL     34   // cap tanah -> A0 (LM393)  [ADC1, input-only]
#define PIN_DHT       4   // DHT11 data
#define PIN_TRIG      5   // HC-SR04 trig
#define PIN_ECHO     18   // HC-SR04 echo — LANGSUNG ke GPIO18 (tanpa divider, keputusan Juna 4 Nov; ECHO 5V ke 3.3V pin = di luar spec, berisiko)
#define PIN_FLOW     19   // YF-S201 pulse — TIDAK DIPAKAI (USE_FLOW_SENSOR=0)
#define PIN_RELAY    25   // modul relay IN — LOW-TRIGGER 5V: ON=OUTPUT LOW, OFF=lihat RELAY_OFF_DRIVE_HIGH
#define RELAY_OFF_DRIVE_HIGH 1   // 1 = OFF tarik OUTPUT HIGH 3.3V (WAJIB utk modul relay VCC 3V3; 0 = high-Z bikin relay nyala)
#if DEMO_MODE
#define RELAY_TEST_MS 10000UL  // demo: tes relay 10s
#else
#define RELAY_TEST_MS 30000UL    // durasi mode tes relay (klik 1 detik on/off)
#endif
#define PIN_BUZZER   26   // buzzer (+ ke pin, - ke GND)
// 1 = digerakkan tone() (~2.7 kHz). Bunyi di buzzer pasif (piezo) MAUPUN aktif.
//    Buzzer aktif yang diberi pulsa 2.7 kHz tetap berbunyi (sedikit lebih pelan).
// 0 = digitalWrite DC. Hanya bunyi kalau buzzer-nya tipe AKTIF.
// Kalau setelah flash buzzer tetap diam: cek buzzer pasif -> pastikan define ini 1.
#define BUZZER_DRIVE_TONE 1
#define BUZZER_TONE_HZ    2700
#define BUZZER_ACTIVE_LOW 0        // dipakai hanya saat BUZZER_DRIVE_TONE 0
#if DEMO_MODE
#define BUZZER_ALARM_LIMIT_MS 20000UL  // demo: bunyi 20s, lalu jeda 20s, bunyi lagi (selama masalah belum beres)
#define BUZZER_ALARM_REARM_MS 20000UL
#else
#define BUZZER_ALARM_LIMIT_MS 60000UL  // produksi: bunyi 60s, jeda 5 menit, bunyi lagi kalau masih bermasalah
#define BUZZER_ALARM_REARM_MS 300000UL
#endif
#define PIN_LCD_SDA  21  // I2C LCD (PCF8574 backpack) -> SDA
#define PIN_LCD_SCL  22  // SCL
#define LCD_CONTRAST_PIN -1  // I2C punya trimpot sendiri di modul. -1 = nonaktif
#define LCD_CONTRAST_VALUE 60  // cadangan kalau balik ke LCD parallel lagi

// ---- LOGIKA SIRAM (AUTO_SOIL / TIMER) ----
// USE_SOIL=1: siram otomatis kalau tanah < SOIL_DRY_THRESHOLD (perlu YL-38 + PIN_SOIL).
// USE_SOIL=0: YL mati/menyerah -> mode TIMER, siram tiap WATER_INTERVAL_MS.
#define USE_SOIL 1
#define WATER_INTERVAL_MS 21600000UL  // 6 jam (timer mode, USE_SOIL=0)
#define SOIL_DRY_THRESHOLD  38    // % -> siram kalau tanah di bawah nilai ini
#define SOIL_WET_THRESHOLD  65    // % -> berhenti siram kalau tanah di atas (safety)
#if DEMO_MODE
#define PUMP_DURATION_MS 4000UL  // demo: 4s, cukup kelihatan air mengalir
#else
#define PUMP_DURATION_MS 8000    // durasi siram sekali panggil (8 detik)
#endif
#if DEMO_MODE
#define PUMP_COOLDOWN_MS 6000UL  // demo: jeda 6s antar siraman
#else
#define PUMP_COOLDOWN_MS 1800000UL  // jeda antar siraman 30 menit (produksi)
#endif
#if DEMO_MODE
#define PUMP_MIN_OFF_MS 1500UL  // demo: relay wajib mati 1.5s dulu
#else
#define PUMP_MIN_OFF_MS 6000UL   // jeda minimum SETELAH pompa mati, apa pun isi config
#endif
#define PUMP_MAX_DURATION_MS 60000 // anti-ngenci absolut
#if DEMO_MODE
#define PUMP_MAX_PER_HOUR 999  // demo: praktis tanpa plafon
#else
#define PUMP_MAX_PER_HOUR 6     // plafon keras: maksimal N siraman per jam (anti-banjir)
#endif
#if DEMO_MODE
#define BOOT_COOLDOWN_MS 3000UL  // demo: tahan 3s setelah boot
#else
#define BOOT_COOLDOWN_MS 10000UL  // guard boot pertama (NVS kosong): tahan 10s biar tidak langsung nyiram
#endif

// ---- ANTI-NOISE / ANTI-FLOOD (5 Nov 2026) ----
#if DEMO_MODE
#define SOIL_DEBOUNCE_N 2  // demo: 2 baca kering berturut-turut
#else
#define SOIL_DEBOUNCE_N 3    // wajib N baca kering berturut-turut (baca tiap 2s) sebelum siram
#endif
#if DEMO_MODE
#define SENSOR_READ_MS      1000UL   // demo: baca sensor tiap 1s
#else
#define SENSOR_READ_MS      2000UL
#endif
#define TANK_MEDIAN_N        5    // median filter ultrasonik (anti angka loncat)
#define SOIL_RAW_RAIL       4085  // raw ~max ADC = pin floating/probe lepas (jangan siram)
#define SOIL_RAIL_N          5    // sampel untuk memastikan probe benar-benar lepas
#define SOIL_RAIL_SPAN       2    // probe lepas = nilai terkunci; media kering asli tetap berderak
#define SOIL_FAULT_AFTER     3    // setelah N siklus siram tanah TIDAK naik -> stop pompa + alarm sensor
#if DEMO_MODE
#define SOIL_CHECK_AFTER_MS 20000UL  // demo: tidak dipakai (cek respon dimatikan)
#else
#define SOIL_CHECK_AFTER_MS 1800000UL // cek respon tanah 30 menit setelah siram
#endif

// ---- TANGKI / PROTEKSI ----
// 0% = level TERDALAM saat pompa masih nyedot, diukur saat pompa JALAN (bukan setelah berhenti).
// 12 Nov 04:15 WIB: pompa berhenti di cm 11.9 (air 2.0 cm). Setelah pompa mati, air di selang
// turun balik ke tangki -> level naik ke cm 9.1 (backflow ~0.36 L / 2.8 cm). Jangan kalibrasi
// pakai angka setelah settle, itu bukan level pompa.
#define TANK_FULL_CM    3.9f   // jarak sensor->air saat PENUH (air 10 cm, batas aman sensor ultrasonik)
#define TANK_EMPTY_CM   11.9f  // jarak sensor->air saat pompa kehabisan isapan (saat pompa JALAN)
#define TANK_DRY_LEVEL  10.0f  // % alarm air rendah, dinilai hanya setelah pompa diam 60s (anti false alarm backflow)
#if DEMO_MODE
#define TANK_SETTLE_MS 3000UL  // demo: alarm tangki muncul 3s setelah pompa mati
#else
#define TANK_SETTLE_MS 60000UL // jeda setelah pompa mati sebelum level dianggap valid untuk alarm
#endif
#define TANK_INVALID_CM 22.0f  // jarak > ini = echo sampah / sensor lepas -> BUKAN "kosong 0%"
// Luas penampang tangki (cm2). Dipakai buat konversi jarak -> liter.
// Default 154 cm2 = (1.50 - 0.27 L) / (11.9 - 3.9 cm) -> 0.154 L per cm.
// Bisa diubah dari dashboard (panjang x lebar), tersimpan di NVS.
#define TANK_AREA_CM2   154.0f

// ---- JAM (NTP) ----
// Semua penjadwalan (cooldown, timestamp) pakai jam asli, bukan millis:
// millis() reset tiap reboot -> cooldown hilang & timestamp ngawur.
#define NTP_SERVER      "pool.ntp.org"
#define NTP_GMT_OFFSET  25200      // WIB = UTC+7
#define NTP_DST_OFFSET  0
#define NTP_MIN_VALID   1600000000UL  // di bawah ini = jam belum sinkron (tahun < 2020)

// ---- KALIBRASI SOIL (YL-38 LM393 + probe 2-pin) ----
// ARAH: KERING = raw TINGGI (probe di udara ~3300-4000), BASAH = raw RENDAH.
// Bukti 4 Nov: tanah lembab raw ~1900-2050 (di mapping ini = ~48-55%). 5 Nov: tanah kering raw >3500.
// Kalau ternyata terbalik di lapangan (basah = raw tinggi), TUKAR dua nilai ini lagi.
#define SOIL_ADC_DRY  3500
#define SOIL_ADC_WET  600

// ---- FEATURES ----
#define USE_LCD 1             // LCD 16x2 I2C backpack (PCF8574), SDA21/SCL22
#define USE_DHT 0             // DHT11: 0 = TIDAK DIPAKAI (Juna: ga guna, dicopot 4 Nov malam)
#define USE_FLOW_SENSOR 0     // YF-S201: 0 = TIDAK DIPAKAI (keputusan Juna 4 Nov, dibuang dari wiring)
#define USE_TANK_SENSOR 1     // HC-SR04 level tangki AKTIF (Juna: ultrasonik dipasang, tanpa resistor)
#define SELFTEST 0            // 0 = boot senyap (Juna: selftest dimatiin 4 Nov malam, pompa udah bener)
#define FLOW_PULSE_PER_L 450.0f  // YF-S201: 450 pulse/liter (tidak dipakai)

// ---- SERIAL ----
#define SERIAL_BAUD 115200

// ---- WIFI & TELEMETRY (Fase 2: kirim ke VPS via junspace.cloud) ----
#define USE_WIFI 1
#define WIFI_SSID "GANTI_SSID_WIFI"      // SSID hotspot 2.4 GHz (ESP32 tidak bisa 5 GHz)
#define WIFI_PASS "GANTI_PASSWORD_WIFI"
#define TELEMETRY_URL "https://junspace.cloud/watering/telemetry"  // Caddy -> receiver 8182 (HTTPS, hindari redirect 308)
#if DEMO_MODE
#define TELEMETRY_INTERVAL_MS 4000UL  // demo: kirim tiap 4 detik
#else
#define TELEMETRY_INTERVAL_MS 30000UL      // kirim tiap 30 detik
#endif

// ---- KONTROL MANUAL DARI DASHBOARD ----
#define CMD_URL        "https://junspace.cloud/watering/cmd"
#if DEMO_MODE
#define CMD_POLL_MS 3000UL  // demo: poll perintah tiap 3 detik
#else
#define CMD_POLL_MS 5000UL     // cek perintah tiap 5 detik
#endif
#if DEMO_MODE
#define MANUAL_MAX_MS 20000UL  // demo: manual ON 20s lalu balik AUTO
#else
#define MANUAL_MAX_MS 120000UL   // manual ON auto-balik ke AUTO setelah 2 menit (anti-banjir)
#endif
// ==== end config ====
#if USE_DHT
#include <DHT.h>
#endif
#if USE_WIFI
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <esp_wifi.h>

WiFiClientSecure teleClient;    // TLS untuk POST telemetry
WiFiClientSecure cmdClient;     // koneksi terpisah untuk polling perintah manual

String lastWifiReason = "";
bool wifiConnected = false;

// ESP32 core 3.x: WiFiClientSecure tidak lagi turunan WiFiClient, jadi
// HTTPClient tidak punya overload begin(WiFiClient&). Pakai begin(String) di core baru.
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  #define HTTP_BEGIN_STREAM(h, c, u) ((h).begin(String(u)))
#else
  #define HTTP_BEGIN_STREAM(h, c, u) ((h).begin((c), (u)))
#endif

void WiFiGotIP(WiFiEvent_t event, WiFiEventInfo_t info) {
  Serial.print("[wifi] GOT IP: ");
  Serial.println(WiFi.localIP());
}

void WiFiDisconnected(WiFiEvent_t event, WiFiEventInfo_t info) {
  wifiConnected = false;
  lastWifiReason = String(info.wifi_sta_disconnected.reason);
  Serial.print("[wifi] DISCONNECTED reason=");
  Serial.println(info.wifi_sta_disconnected.reason);
}

void printBssid() {
  uint8_t mac[6];
  esp_wifi_get_mac(WIFI_IF_STA, mac);
  Serial.print("[wifi] ESP32 MAC: ");
  for (int i = 0; i < 6; i++) {
    if (mac[i] < 0x10) Serial.print("0");
    Serial.print(mac[i], HEX);
    if (i < 5) Serial.print(":");
  }
  Serial.println();
}
#endif

// ---------- state ----------
#if USE_DHT
DHT dht(PIN_DHT, DHT11);
#endif

// ---------- I2C LCD (PCF8574 backpack) driver, 4-bit, tanpa library ----------
// Mapping PCF8574: P0=RS P1=RW P2=E P3=BL P4..P7=D7..D4
static byte lcdAddr = 0;
static bool lcdOk = false;

static void lcdPulse(byte v) {
  Wire.beginTransmission(lcdAddr);
  Wire.write(v | 0x04);        // E high
  Wire.endTransmission();
  Wire.beginTransmission(lcdAddr);
  Wire.write(v & ~0x04);       // E low -> latch
  Wire.endTransmission();
}

static void lcdNibble(byte nib, bool rs) {
  lcdPulse((nib << 4) | (rs ? 0x01 : 0) | 0x08);  // P3 = backlight ON
}

static void lcdCmd(byte b)  { lcdNibble(b >> 4, false); lcdNibble(b & 0x0F, false); delayMicroseconds(60); }
static void lcdData(byte b) { lcdNibble(b >> 4, true);  lcdNibble(b & 0x0F, true);  delayMicroseconds(60); }

// ---- karakter custom (CGRAM 1..4) ----
// deklarasi maju: lcdRow() dipakai sebelum definisi lcdSetCursor/lcdWrite
void lcdSetCursor(int col, int row);
void lcdWrite(const char* s);
// 1 droplet, 2 blok penuh, 3 setengah blok, 4 blok kosong
static const byte CH_DROP[8]  = {0x04,0x04,0x0E,0x0E,0x1F,0x1F,0x0E,0x00};
static const byte CH_FULL[8]  = {0x1F,0x1F,0x1F,0x1F,0x1F,0x1F,0x1F,0x1F};
static const byte CH_HALF[8]  = {0x00,0x00,0x00,0x00,0x1F,0x1F,0x1F,0x1F};
static const byte CH_EMPTY[8] = {0x1F,0x11,0x11,0x11,0x11,0x11,0x11,0x1F};

static void lcdCreateChar(byte loc, const byte *bmp) {
  lcdCmd(0x40 | (byte)(loc << 3));
  for (byte i = 0; i < 8; i++) lcdData(bmp[i]);
}

static void lcdDefineChars() {
  lcdCreateChar(1, CH_DROP);
  lcdCreateChar(2, CH_FULL);
  lcdCreateChar(3, CH_HALF);
  lcdCreateChar(4, CH_EMPTY);
}

// satu sel bar: 2 = penuh, 3 = setengah, 4 = kosong
static char lcdBarCell(int idx, int halves) {
  int h = halves - idx * 2;
  return (char)(h >= 2 ? 2 : (h == 1 ? 3 : 4));
}

// tulis satu baris 16 kolom, padding spasi, aman dari overrun
static void lcdRow(int row, const char *s) {
  char buf[17];
  int i = 0;
  for (; i < 16 && s[i]; i++) buf[i] = s[i];
  for (; i < 16; i++) buf[i] = ' ';
  buf[16] = 0;
  lcdSetCursor(0, row);
  lcdWrite(buf);
}

// bar horizontal pakai karakter custom, cells = jumlah sel (maks 12)
static void lcdBar(float pct, byte cells) {
  int halves = (int)((pct * cells * 2.0f + 50.0f) / 100.0f);
  if (halves < 0) halves = 0;
  if (halves > cells * 2) halves = cells * 2;
  for (byte i = 0; i < cells; i++) {
    lcdData((byte)lcdBarCell((int)i, halves));
  }
}

static byte lcdScanAddr() {
  for (byte base = 0x20; ; base = 0x38) {   // 0x20-0x27, lalu 0x38-0x3F
    for (byte a = base; a < base + 8; a++) {
      Wire.beginTransmission(a);
      if (Wire.endTransmission() == 0) return a;
    }
    if (base == 0x38) break;
  }
  return 0;
}

void lcdBegin() {
  static bool wireStarted = false;
  if (!wireStarted) {
    Wire.begin(PIN_LCD_SDA, PIN_LCD_SCL);
    Wire.setClock(100000);
    wireStarted = true;
    delay(50);
  }
  lcdAddr = lcdScanAddr();
  if (!lcdAddr) {
    lcdOk = false;
    Serial.println("[lcd] gak ketemu di I2C - cek VCC/GND/SDA21/SCL22");
    return;
  }
  lcdOk = true;
  Serial.print("[lcd] I2C addr=0x");
  Serial.println(lcdAddr, HEX);
  delay(50);
  // init HD44780 mode 4-bit
  lcdNibble(0x03, false); delay(5);
  lcdNibble(0x03, false); delay(5);
  lcdNibble(0x03, false); delayMicroseconds(150);
  lcdNibble(0x02, false); delayMicroseconds(150);
  lcdCmd(0x28);  // 2 baris, 5x8
  lcdCmd(0x08);  // display off
  lcdCmd(0x01);  // clear
  delay(2);
  lcdCmd(0x06);  // entry mode: increment
  lcdCmd(0x0C);  // display on, cursor off
  lcdDefineChars();  // droplet + blok bar (CGRAM) — harus setelah init, sebelum nulis teks
}

void lcdSetCursor(int col, int row) {
  if (!lcdOk) return;
  lcdCmd(0x80 | (row ? 0x40 : 0) | (col & 0x0F));
}

void lcdWrite(const char* s) {
  if (!lcdOk) return;
  while (*s) lcdData((byte)*s++);
}

volatile unsigned long flowPulses = 0;
float flowLitres = 0.0f;

unsigned long pumpUntil = 0;        // millis: kapan relay mati (durate = urusan millis)
unsigned long pumpStartedAt = 0;    // millis: kapan siram mulai (anti-ngenci)
unsigned long pumpOffAt = 0;        // millis: kapan pompa terakhir mati (jeda minimum)
unsigned long lastFlowRead = 0;
unsigned long lastLcdUpdate = 0;
unsigned long lastLcdRetry = 0;         // rescan I2C kalau LCD belum ketemu
unsigned long lastSensorRead = 0;
unsigned long lastSerial = 0;
unsigned long lastWifiRetry = 0;
unsigned long lastTelemetry = 0;

// --- jam asli (NTP). Semua penjadwalan lintas-reboot pakai ini, bukan millis ---
Preferences prefs;
Preferences calPrefs;

// ---- KALIBRASI RUNTIME ----
// Semua yang dulu konstanta #define sekarang bisa diubah dari dashboard dan
// disimpan di NVS namespace "swcal". Nilai default tetap dari blok CONFIG.
struct Cal {
  float tankFullCm;
  float tankEmptyCm;
  float tankAreaCm2;
  int   soilDryRaw;
  int   soilWetRaw;
  float potVolL;     // volume media pot (L), 0 = belum diisi
};
Cal cal = { TANK_FULL_CM, TANK_EMPTY_CM, TANK_AREA_CM2, SOIL_ADC_DRY, SOIL_ADC_WET, 0.0f };
int calSeq = 0;      // cseq terakhir yang diterapkan (anti dobel-apply)
unsigned long cooldownUntilEpoch = 0;   // epoch detik: boleh siram lagi setelah ini
unsigned long lastWaterEpoch = 0;       // epoch detik: terakhir siram (persist NVS)
unsigned long lastWaterAtMs = 0;        // timer mode saja (USE_SOIL=0)
int waterCountHour = 0;                 // jumlah siraman di jam berjalan (rate limit)
unsigned long hourStamp = 0;            // jam (epoch/3600) terakhir

// --- kontrol manual dari dashboard ---
bool manualMode = false;                // true = pompa dipaksa ON dari dashboard
bool manualOff = false;                 // true = tombol OFF manual: pompa ditahan mati sampai AUTO ditekan
int  cmdSeq = -1;                       // seq perintah terakhir yang dieksekusi
bool cmdSynced = false;                 // poll pertama cuma sinkron, tidak mengeksekusi
unsigned long lastCmdPoll = 0;
unsigned long manualStartedAt = 0;
bool stopRequested = false;             // perintah OFF: relay harus mati SEKARANG, bukan nunggu cap
// --- diagnosa relay ---
bool relayOffHigh = (RELAY_OFF_DRIVE_HIGH != 0);  // OFF: true = tarik HIGH, false = high-Z
bool relayTest = false;                 // mode tes: klik relay 1s on/1s off
unsigned long relayTestStart = 0;
unsigned long relayWiggleAt = 0;
bool wiggleState = false;
// --- buzzer ---
bool buzActiveLow = (BUZZER_ACTIVE_LOW != 0);
bool alarmLatched = false;
unsigned long alarmStartedAt = 0;
// tes buzzer dari dashboard (non-blocking). 0 = tidak ada tes berjalan.
unsigned long buzTestStartAt = 0;
unsigned long buzTestUntil = 0;
int buzTestSeq = 0;         // btest terakhir yang dijalankan

inline void buzzDrive(bool on) {
#if BUZZER_DRIVE_TONE
  // tone() bekerja untuk buzzer pasif maupun aktif -> tidak lagi tergantung
  // tebakan polaritas. noTone() memastikan pin benar-benar diam.
  if (on) tone(PIN_BUZZER, BUZZER_TONE_HZ);
  else    noTone(PIN_BUZZER);
#else
  digitalWrite(PIN_BUZZER, buzActiveLow ? (on ? LOW : HIGH) : (on ? HIGH : LOW));
#endif
}
#if USE_DHT
int dhtFailCount = 0;
#endif

float soilPct = 50;
int soilRaw = 0;
bool soilRail = false;      // probe menyentuh rail ADC = lepas/floating, BUKAN tanah kering
float tempC = 0, humPct = 0;
float tankPct = 100;
float tankPctStable = -1;   // level saat pompa diam; -1 = belum pernah terukur (fail-closed)
float tankCm = -1;          // jarak mentah ultrasonik (cm), -1 = tidak ada echo
bool  tankValid = false;    // ada echo yang masuk akal (< TANK_INVALID_CM)
float flowRateLpm = 0;

bool pumpActive = false;
bool tankAlarm = false;
bool sensorFault = false;        // probe tanah nggak respon / lepas
int soilFailStreak = 0;
float soilAtWater = 0;
unsigned long soilCheckAt = 0;

// forward decl (dipakai sendTelemetry yang didefinisikan lebih awal)
bool timeValid();
unsigned long nowEpoch();
void saveWaterState();
void loadWaterState();
float tankLiters();
float tankCapL();
bool calOk(const Cal &c);
void loadCal();
void saveCal();

#if USE_WIFI
void wifiInit() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);  // biar RSSI/ping stabil, konsumsi naik dikit
  WiFi.onEvent(WiFiGotIP, ARDUINO_EVENT_WIFI_STA_GOT_IP);
  WiFi.onEvent(WiFiDisconnected, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  printBssid();

  // scan dulu: verifikasi ESP32 beneran lihat SSID target
  Serial.println("[wifi] scanning...");
  int n = WiFi.scanNetworks();
  Serial.print("[wifi] found ");
  Serial.print(n);
  Serial.println(" networks:");
  bool sawTarget = false;
  for (int i = 0; i < n; i++) {
    String ssid = WiFi.SSID(i);
    int rssi = WiFi.RSSI(i);
    // tampilkan yang relevan: Sepuluh*/kost*
    if (ssid.indexOf("Sepuluh") >= 0 || ssid.indexOf("sepuluh") >= 0 || ssid.indexOf("kost") >= 0 || ssid.indexOf("Kost") >= 0 || i < 5) {
      Serial.print("  - ");
      Serial.print(ssid);
      Serial.print(" (");
      Serial.print(rssi);
      Serial.print(" dBm, ch");
      Serial.print(WiFi.channel(i));
      if (ssid == WIFI_SSID) sawTarget = true;
      Serial.println(")");
    }
  }
  WiFi.scanDelete();

  Serial.print("[wifi] connecting to ");
  Serial.print(WIFI_SSID);
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 60) {  // max 30 detik
    delay(500);
    tries++;
    Serial.print(".");
  }
  if (sawTarget == false && WiFi.status() != WL_CONNECTED) {
    Serial.println();
    Serial.println("[wifi] TARGET SSID TIDAK TERLIHAT di scan! cek SSID/posisi.");
  }
  wifiConnected = (WiFi.status() == WL_CONNECTED);
  if (wifiConnected) {
    Serial.print(" OK ip=");
    Serial.print(WiFi.localIP());
    Serial.print(" rssi=");
    Serial.println(WiFi.RSSI());
  } else {
    Serial.println(" FAIL");
    if (lastWifiReason.length() > 0) {
      Serial.print("[wifi] reason code: ");
      Serial.println(lastWifiReason);
      // reason penting: 15=pass salah (4-way handshake timeout), 2=auth expire,
      // 4=auth fail (pass salah), 201=no AP found, 203=assoc fail, 205 = auth failed
      if (lastWifiReason == "15" || lastWifiReason == "4" || lastWifiReason == "205")
        Serial.println("[wifi] >>> kemungkinan PASS SALAH (handshake/auth ditolak AP)");
      else if (lastWifiReason == "201")
        Serial.println("[wifi] >>> AP tidak ketemu saat connect");
    }
    Serial.println("[wifi] lanjut standalone, retry berkala tiap 30s");
  }
}

void wifiEnsure() {
  if (WiFi.status() == WL_CONNECTED) { wifiConnected = true; return; }
  wifiConnected = false;
  unsigned long now = millis();
  if (now - lastWifiRetry >= 30000) {          // retry tiap 30 detik
    lastWifiRetry = now;
    Serial.println("[wifi] reconnect...");
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASS);
  }
}

// ambil angka dari body JSON datar. default kalau key tidak ada / bukan angka.
float jNum(const String &b, const char *key, float dflt) {
  String k = String("\"") + key + "\":";
  int i = b.indexOf(k);
  if (i < 0) return dflt;
  String v = b.substring(i + k.length());
  int c = v.indexOf(',');
  if (c >= 0) v = v.substring(0, c);
  v.trim();
  if (v.length() == 0 || (!isDigit(v[0]) && v[0] != '-' && v[0] != '.')) return dflt;
  return v.toFloat();
}

void cmdPoll() {
  if (WiFi.status() != WL_CONNECTED) return;
  HTTPClient http;
  http.setTimeout(4000);
  cmdClient.setInsecure();
  if (!HTTP_BEGIN_STREAM(http, cmdClient, CMD_URL)) return;
  int code = http.GET();
  if (code == 200) {
    String body = http.getString();
    String mode = "";
    long seq = -1;
    int m = body.indexOf("\"mode\":\"");
    if (m >= 0) {
      int e = body.indexOf('"', m + 8);
      if (e > m) mode = body.substring(m + 8, e);
    }
    int s = body.indexOf("\"seq\":");
    if (s >= 0) seq = body.substring(s + 6).toInt();

    // opsi polaritas OFF bisa diubah dari server tanpa flash ulang
    int od = body.indexOf("\"off_drive\":\"");
    if (od >= 0) {
      int e2 = body.indexOf('"', od + 13);
      if (e2 > od) {
        bool wantHigh = (body.substring(od + 13, e2) == "high");
        if (wantHigh != relayOffHigh) {
          relayOffHigh = wantHigh;
          if (!pumpActive) {
            if (relayOffHigh) { pinMode(PIN_RELAY, OUTPUT); digitalWrite(PIN_RELAY, HIGH); }
            else { pinMode(PIN_RELAY, INPUT); }
          }
          Serial.print("[cmd] off_drive=");
          Serial.println(relayOffHigh ? "HIGH" : "FLOAT");
        }
      }
    }

    // tes buzzer dari dashboard: btest naik -> 3 bip 200ms (non-blocking)
    int bt = body.indexOf("\"btest\":");
    if (bt >= 0) {
      int want = body.substring(bt + 8).toInt();
      if (want > 0 && want != buzTestSeq) {
        buzTestSeq = want;
        buzTestStartAt = millis();
        buzTestUntil = buzTestStartAt + 1200UL;   // 3 x (200 on + 200 off)
        Serial.println("[cmd] tes buzzer 3x 200ms");
      }
    }
    // polaritas buzzer bisa dibalik tanpa flash ulang
    int bp = body.indexOf("\"buz_pol\":\"");
    if (bp >= 0) {
      int e3 = body.indexOf('"', bp + 11);
      if (e3 > bp) {
        bool lo = (body.substring(bp + 11, e3) == "low");
        if (lo != buzActiveLow) {
          buzActiveLow = lo;
          buzzDrive(false);
          Serial.print("[cmd] buz polaritas=");
          Serial.println(buzActiveLow ? "ACTIVE_LOW" : "ACTIVE_HIGH");
        }
      }
    }

    // ---- kalibrasi tangki & pot dari dashboard ----
    // cseq naik tiap kali user simpan kalibrasi. Terpisah dari seq mode supaya
    // menyimpan kalibrasi tidak memicu ulang aksi pompa/manual.
    int cs = body.indexOf("\"cseq\":");
    if (cs >= 0) {
      int want = body.substring(cs + 7).toInt();
      if (want > 0 && want != calSeq) {
        Cal n;
        n.tankFullCm  = jNum(body, "tfull",  cal.tankFullCm);
        n.tankEmptyCm = jNum(body, "tempty", cal.tankEmptyCm);
        n.tankAreaCm2 = jNum(body, "tarea",  cal.tankAreaCm2);
        n.soilDryRaw  = (int)jNum(body, "sdry", cal.soilDryRaw);
        n.soilWetRaw  = (int)jNum(body, "swet", cal.soilWetRaw);
        n.potVolL     = jNum(body, "potl", cal.potVolL);
        if (calOk(n)) {
          cal = n;
          calSeq = want;
          tankPctStable = -1;   // % lama dihitung dengan geometri lama -> ukur ulang dulu
          saveCal();
          Serial.printf("[cal] diterapkan: penuh %.1f kosong %.1f area %.0f kering %d basah %d pot %.2f\n",
                        cal.tankFullCm, cal.tankEmptyCm, cal.tankAreaCm2,
                        cal.soilDryRaw, cal.soilWetRaw, cal.potVolL);
        } else {
          // tetap majukan cseq: kalau tidak, nilai invalid dicoba ulang tiap poll (spam serial)
          calSeq = want;
          Serial.println("[cal] DITOLAK - nilai di luar batas / jarak terbalik");
        }
      }
    }

    if (seq >= 0) {
      if (!cmdSynced) {
        // poll pertama: sinkronkan saja. Jangan eksekusi, supaya reboot tidak
        // langsung menyalakan pompa karena perintah "on" lama masih tersimpan.
        cmdSynced = true;
        cmdSeq = (int)seq;
        manualMode = false;
        manualOff = (mode == "off");   // reboot tidak boleh melawan tombol OFF yang masih aktif
        Serial.print("[cmd] sync awal seq=");
        Serial.print(seq);
        Serial.print(" mode=");
        Serial.println(mode);
      } else if ((int)seq != cmdSeq) {
        cmdSeq = (int)seq;
        if (mode == "test") {
          manualMode = false;
          manualOff = false;
          relayTest = true;
          stopRequested = true;
          relayTestStart = millis();
          relayWiggleAt = 0;
          wiggleState = false;
          Serial.println("[test] relay wiggle 30s dimulai");
        } else if (mode == "on") {
          // BYPASS TOTAL: tombol manual menang atas semua guard (tangki, probe, jam, cooldown).
          // Kalau tangki kosong pompa akan jalan kering - itu risiko yang diterima Juna,
          // karena tombol yang tidak bereaksi saat dipakai lebih berbahaya di lapangan.
          manualMode = true;
          manualOff = false;
          relayTest = false;
          stopRequested = false;
          manualStartedAt = millis();     // mulai hitung batas manual dari sini
          Serial.print("[cmd] MANUAL ON (bypass guard) tank=");
          Serial.print(tankPctStable);
          Serial.print("% soilRail=");
          Serial.println(soilRail ? 1 : 0);
        } else if (mode == "off") {
          manualMode = false;
          manualOff = true;      // tahan mati: auto tidak boleh menyalakan lagi sampai AUTO ditekan
          relayTest = false;
          stopRequested = true;
          Serial.println("[cmd] MANUAL OFF (ditahan, auto nonaktif)");
        } else {
          manualMode = false;
          manualOff = false;     // AUTO: lepas tahanan manual
          relayTest = false;
          stopRequested = true;
          Serial.println("[cmd] AUTO");
        }
      }
    }
  }
  http.end();
}

void sendTelemetry() {
  if (!wifiConnected || WiFi.status() != WL_CONNECTED) return;
  HTTPClient http;
  http.setTimeout(5000);   // pendek: POST blocking nahan loop (pompa bisa kebablasan)
  teleClient.setInsecure();   // skip verifikasi cert root (LE cert valid; biar ringan)
  if (!HTTP_BEGIN_STREAM(http, teleClient, TELEMETRY_URL)) {
    Serial.println("[tel] begin() gagal (TLS)");
    return;
  }
  http.addHeader("Content-Type", "application/json");
  char body[896];
  unsigned long ep = nowEpoch();
  long cdLeft = timeValid() ? (long)(cooldownUntilEpoch - ep) : 0;
  if (cdLeft < 0) cdLeft = 0;
  long nextIn = 0;  // mode soil: siram tergantung tanah, bukan timer
  snprintf(body, sizeof(body),
    "{\"device\":\"swe-esp32\",\"ts\":%lu,\"epoch\":%lu,\"temp_c\":%.1f,\"hum_pct\":%.1f,"
    "\"tank_pct\":%.1f,\"tank_cm\":%.1f,\"tank_ok\":%d,\"flow_lpm\":%.2f,\"flow_total_l\":%.2f,"
    "\"pump\":%d,\"alarm\":%d,\"soil_pct\":%.0f,\"soil_raw\":%d,\"rssi\":%d,"
    "\"uptime_s\":%lu,\"heap_kb\":%d,\"next_s\":%ld,\"cd_s\":%ld,\"last_water\":%lu,"
    "\"lcd\":%d,\"lcd_addr\":%d,\"manual\":%d,\"rdrv\":%d,\"rtest\":%d,\"btest\":%d,\"bpol\":%d,"
    "\"fault\":%d,\"reason\":%d,\"tstable\":%.1f,\"srail\":%d,"
    "\"tank_l\":%.2f,\"tank_cap_l\":%.2f,"
    "\"tfull\":%.1f,\"tempty\":%.1f,\"tarea\":%.0f,\"sdry\":%d,\"swet\":%d,\"potl\":%.2f,\"cseq\":%d}",
    ep, ep,   // ts + epoch: dua-duanya jam asli (WIB), bukan millis
    tempC, humPct, tankPct, tankCm, tankValid ? 1 : 0, flowRateLpm, flowLitres,
    pumpActive ? 1 : 0,
    tankAlarm ? 1 : ((sensorFault || soilRail) ? 2 : (tankValid ? 0 : 3)),
    soilPct, soilRaw, WiFi.RSSI(),
    (unsigned long)(millis() / 1000), (int)(ESP.getFreeHeap() / 1024), nextIn, cdLeft, lastWaterEpoch,
    lcdOk ? 1 : 0, (int)lcdAddr, manualMode ? 1 : (manualOff ? 2 : 0),
    relayOffHigh ? 1 : 0, relayTest ? 1 : 0,
    buzTestSeq, buzActiveLow ? 1 : 0,
    sensorFault ? 1 : 0, (int)esp_reset_reason(), tankPctStable, soilRail ? 1 : 0,
    tankLiters(), tankCapL(),
    cal.tankFullCm, cal.tankEmptyCm, cal.tankAreaCm2,
    cal.soilDryRaw, cal.soilWetRaw, cal.potVolL, calSeq);
  int code = http.POST(body);
  if (code > 0) {
    Serial.print("[tel] POST -> ");
    Serial.println(code);
  } else {
    Serial.print("[tel] FAIL: ");
    Serial.println(http.errorToString(code).c_str());
  }
  http.end();
}
#endif

// ---------- helpers ----------
void IRAM_ATTR onFlowPulse() { flowPulses++; }

// ---------- jam asli (NTP) ----------
// millis() cuma dipakai buat ngukur DURASI (pompa nyala berapa lama).
// Untuk TIMESTAMP & COOLDOWN pakai epoch, supaya reboot tidak mengulang jam ke 0.
bool realTimeSynced() {
  return (unsigned long)time(nullptr) >= NTP_MIN_VALID;   // jam asli (NTP) benar-benar sinkron
}

bool timeValid() {
#if DEMO_MODE
  // demo: jam virtual supaya venue tanpa internet tetap bisa nyiram
  return (unsigned long)time(nullptr) >= NTP_MIN_VALID || true;
#else
  return (unsigned long)time(nullptr) >= NTP_MIN_VALID;
#endif
}

unsigned long nowEpoch() {
#if DEMO_MODE
  unsigned long t = (unsigned long)time(nullptr);
  if (t >= NTP_MIN_VALID) return t;              // NTP jalan -> pakai jam asli
  return DEMO_EPOCH_BASE + (millis() / 1000UL);  // fallback: jam virtual dari millis
#else
  return timeValid() ? (unsigned long)time(nullptr) : 0UL;
#endif
}

void clockInit() {
  configTime(NTP_GMT_OFFSET, NTP_DST_OFFSET, NTP_SERVER);
  Serial.print("[ntp] sync ");
  Serial.print(NTP_SERVER);
#if DEMO_MODE
  for (int i = 0; i < 6 && !realTimeSynced(); i++) {   // demo: tunggu maksimal ~3s saja
#else
  for (int i = 0; i < 20 && !timeValid(); i++) {   // max ~10s
#endif
    delay(500);
    Serial.print(".");
  }
#if DEMO_MODE
  if (!realTimeSynced()) {
    Serial.println(" GAGAL -> jam virtual aktif (cooldown & timestamp tetap jalan)");
    return;
  }
  Serial.println(" OK");
#else
  Serial.println(timeValid() ? " OK" : " GAGAL (pakai guard: pompa diblok sampai jam valid)");
#endif
  if (timeValid()) {
    struct tm lt;
    time_t t = time(nullptr);
    localtime_r(&t, &lt);
    char buf[24];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
             lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
             lt.tm_hour, lt.tm_min, lt.tm_sec);
    Serial.print("[ntp] waktu lokal: ");
    Serial.println(buf);
  }
}

void loadWaterState() {
#if DEMO_MODE
  // demo: tiap boot mulai bersih, tidak ada cooldown nyangkut dari sesi sebelumnya
  lastWaterEpoch = 0;
  cooldownUntilEpoch = 0;
  Serial.println("[nvs] demo: state tidak dimuat (mulai bersih)");
  return;
#endif
  prefs.begin("swater", false);
  lastWaterEpoch = prefs.getULong("lastW", 0);
  cooldownUntilEpoch = prefs.getULong("cdU", 0);
  prefs.end();
  Serial.print("[nvs] lastW="); Serial.print(lastWaterEpoch);
  Serial.print(" cdU="); Serial.println(cooldownUntilEpoch);
}

void saveWaterState() {
#if DEMO_MODE
  return;   // demo: hemat flash, state tidak perlu tahan reboot
#endif
  prefs.begin("swater", false);
  prefs.putULong("lastW", lastWaterEpoch);
  prefs.putULong("cdU", cooldownUntilEpoch);
  prefs.end();
}

// ---------- kalibrasi: validasi, simpan, muat ----------
bool calOk(const Cal &c) {
  if (!(c.tankFullCm >= 0.5f && c.tankFullCm < c.tankEmptyCm &&
        c.tankEmptyCm <= TANK_INVALID_CM)) return false;
  if (!(c.tankAreaCm2 >= 10.0f && c.tankAreaCm2 <= 5000.0f)) return false;
  if (!(c.soilWetRaw >= 0 && c.soilWetRaw + 100 < c.soilDryRaw &&
        c.soilDryRaw <= 4095)) return false;
  if (!(c.potVolL >= 0.0f && c.potVolL <= 200.0f)) return false;
  return true;
}

void loadCal() {
  calPrefs.begin("swcal", true);
  Cal c;
  c.tankFullCm  = calPrefs.getFloat("tfull",  TANK_FULL_CM);
  c.tankEmptyCm = calPrefs.getFloat("tempty", TANK_EMPTY_CM);
  c.tankAreaCm2 = calPrefs.getFloat("tarea",  TANK_AREA_CM2);
  c.soilDryRaw  = calPrefs.getInt("sdry", SOIL_ADC_DRY);
  c.soilWetRaw  = calPrefs.getInt("swet", SOIL_ADC_WET);
  c.potVolL     = calPrefs.getFloat("potl", 0.0f);
  calSeq        = calPrefs.getInt("cseq", 0);
  calPrefs.end();
  if (calOk(c)) cal = c;
  else Serial.println("[cal] NVS rusak -> pakai default CONFIG");
  Serial.printf("[cal] penuh %.1fcm kosong %.1fcm area %.0fcm2 kering %d basah %d pot %.2fL\n",
                cal.tankFullCm, cal.tankEmptyCm, cal.tankAreaCm2,
                cal.soilDryRaw, cal.soilWetRaw, cal.potVolL);
}

void saveCal() {
  calPrefs.begin("swcal", false);
  calPrefs.putFloat("tfull", cal.tankFullCm);
  calPrefs.putFloat("tempty", cal.tankEmptyCm);
  calPrefs.putFloat("tarea", cal.tankAreaCm2);
  calPrefs.putInt("sdry", cal.soilDryRaw);
  calPrefs.putInt("swet", cal.soilWetRaw);
  calPrefs.putFloat("potl", cal.potVolL);
  calPrefs.putInt("cseq", calSeq);
  calPrefs.end();
}

// kapasitas tangki (L) dari geometri kalibrasi
float tankCapL() {
  return cal.tankAreaCm2 * (cal.tankEmptyCm - cal.tankFullCm) / 1000.0f;
}

// volume air sekarang (L). 0 kalau echo tidak valid.
float tankLiters() {
  if (!tankValid) return 0.0f;
  float v = cal.tankAreaCm2 * (cal.tankEmptyCm - tankCm) / 1000.0f;
  float cap = tankCapL();
  return constrain(v, 0.0f, cap);
}

// olah RAW -> persen. Dipisah supaya raw tetap data mentah yang dikirim apa adanya.
// Arah didukung dua-duanya lewat konstanta DRY/WET:
//   DRY=3500,WET=600  -> raw tinggi = kering (kondisi Juna sekarang)
float soilPctFromRaw(int raw) {
#if !USE_SOIL
  (void)raw;
  return 100.0f;
#else
  float pct = (float)(cal.soilDryRaw - raw) * 100.0f / (float)(cal.soilDryRaw - cal.soilWetRaw);
  return constrain(pct, 0.0f, 100.0f);
#endif
}

float readSoilPct() {
#if !USE_SOIL
  return 100.0f;  // YL off: dianggap selalu basah, logika siram pindah ke timer
#endif
  soilRaw = analogRead(PIN_SOIL);   // RAW mentah = sumber kebenaran
  return soilPctFromRaw(soilRaw);   // % diolah terpisah, bukan disimpan sebagai "data"
}

// Probe lepas -> pin ADC mengambang dan nilainya TERKUNCI di ekstrem (biasanya 4095 tepat).
// Media kering asli tetap berderak beberapa LSB. Jadi "lepas" dideteksi dari nilai tinggi
// DAN rentang nyaris nol, bukan dari nilai tinggi saja: media sangat kering tidak boleh
// salah dianggap probe lepas (itu akan memblokir siraman padahal medianya memang kering).
void updateSoilRail() {
#if !USE_SOIL
  soilRail = false;
  return;
#endif
  static int buf[SOIL_RAIL_N];
  static int n = 0, idx = 0;
  buf[idx] = soilRaw;
  idx = (idx + 1) % SOIL_RAIL_N;
  if (n < SOIL_RAIL_N) n++;
  if (n < SOIL_RAIL_N) { soilRail = false; return; }
  int mn = 4095, mx = 0;
  for (int i = 0; i < n; i++) {
    if (buf[i] < mn) mn = buf[i];
    if (buf[i] > mx) mx = buf[i];
  }
  soilRail = (mn >= SOIL_RAW_RAIL) && (mx - mn <= SOIL_RAIL_SPAN);
}

float readTankPctRaw() {
#if !USE_TANK_SENSOR
  return 100.0f;
#endif
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  long us = pulseIn(PIN_ECHO, HIGH, 30000UL); // timeout 30ms = ~5m
  if (us <= 0) { tankCm = -1; return -1; }     // no echo -> invalid
  float cm = us / 58.0f;
  tankCm = cm;
  // Echo di luar jangkauan wadah = sampah / sensor lepas. JANGAN dianggap "kosong 0%",
  // karena itu bikin alarm palsu dan pompa terblokir terus.
  if (cm > TANK_INVALID_CM) return -1;
  // dua titik kalibrasi (bisa diubah dari dashboard): full -> 100%, empty -> 0%
  float level = (cal.tankEmptyCm - cm) / (cal.tankEmptyCm - cal.tankFullCm) * 100.0f;
  return constrain(level, 0.0f, 100.0f);
}

// median filter: buang outlier ultrasonik di ember sempit (angka loncat 52-64%)
float readTankPct() {
#if !USE_TANK_SENSOR
  tankValid = true;   // tanpa sensor: level dianggap diketahui (tidak ada yang diukur)
  return 100.0f;
#endif
  static float buf[TANK_MEDIAN_N];
  static int n = 0, idx = 0;
  float v = readTankPctRaw();
  if (v < 0) { tankValid = false; return tankPct; }   // echo hilang/sampah -> pakai nilai terakhir
  tankValid = true;
  buf[idx] = v;
  idx = (idx + 1) % TANK_MEDIAN_N;
  if (n < TANK_MEDIAN_N) n++;
  float tmp[TANK_MEDIAN_N];
  for (int i = 0; i < n; i++) tmp[i] = buf[i];
  for (int i = 1; i < n; i++) {                // insertion sort
    float k = tmp[i];
    int j = i - 1;
    while (j >= 0 && tmp[j] > k) { tmp[j + 1] = tmp[j]; j--; }
    tmp[j + 1] = k;
  }
  return tmp[n / 2];
}

void setPump(bool on) {
  if (on == pumpActive) return;
  pumpActive = on;
  // MODUL LOW-TRIGGER 5V, ESP32 cuma 3.3V -> 3.3V di IN TIDAK cukup buat OFF
  // (Juna: IN->GND=ON, IN->3V3=ON, IN dicabut=OFF, IN->5V diharapkan OFF).
  // ON  = OUTPUT LOW
  // OFF = INPUT high-Z -> IN floating -> pull-up internal modul (5V) -> relay OFF
  if (on) {
    pinMode(PIN_RELAY, OUTPUT);
    digitalWrite(PIN_RELAY, LOW);
    // catat waktu siram pakai epoch + simpan ke NVS -> reboot tidak menghapus riwayat
    unsigned long ep = nowEpoch();
    if (ep) {
      lastWaterEpoch = ep;
      saveWaterState();
    }
  } else {
    if (relayOffHigh) {
      pinMode(PIN_RELAY, OUTPUT);
      digitalWrite(PIN_RELAY, HIGH);   // tarik tegas ke 3.3V (kalau modul akui HIGH = OFF)
    } else {
      pinMode(PIN_RELAY, INPUT);       // high-Z: andalkan pull-up modul
    }
    pumpOffAt = millis();
    // Cooldown dihitung dari saat pompa MATI, bukan saat nyala. Kalau dihitung dari saat
    // nyala, jeda mati efektif = cooldown - durasi siram (demo: 6s - 4s = 2s) sehingga
    // pompa bisa nyala lagi sebelum level tangki sempat dinilai -> siram terus.
    unsigned long ep = nowEpoch();
    if (ep) {
      cooldownUntilEpoch = ep + (PUMP_COOLDOWN_MS / 1000UL);
      saveWaterState();
    }
  }
}

void beep(int times, int ms) {
  for (int i = 0; i < times; i++) {
    buzzDrive(true);
    delay(ms);
    buzzDrive(false);
    delay(ms);
  }
}

void lcdPrint(int col, int row, const char* s) {
  if (!USE_LCD || !lcdOk) return;
  char buf[17];
  strncpy(buf, s, 16);
  buf[16] = '\0';
  int len = strlen(buf);
  for (int i = len; i < 16; i++) buf[i] = ' ';
  buf[16] = '\0';
  lcdSetCursor(col, row);
  lcdWrite(buf);
}

// ---------- setup ----------
void setup() {
  Serial.begin(SERIAL_BAUD);
  Serial.println("[boot] Smart Watering ESP32");
#if DEMO_MODE
  Serial.println("[demo] MODE DEMO AKTIF - timing dipercepat, state tidak disimpan ke NVS");
  Serial.print("[demo] siram "); Serial.print(PUMP_DURATION_MS / 1000UL);
  Serial.print("s | cooldown "); Serial.print(PUMP_COOLDOWN_MS / 1000UL);
  Serial.print("s | baca sensor "); Serial.print(SENSOR_READ_MS);
  Serial.println("ms");
#endif

  pinMode(PIN_SOIL, INPUT);
  pinMode(PIN_DHT, INPUT_PULLUP);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  buzzDrive(false);            // idle = senyap (polaritas menyesuaikan BUZZER_ACTIVE_LOW)
  pinMode(PIN_RELAY, INPUT);   // START SAFE: high-Z = relay OFF (pull-up 5V modul)
  // jadwal siram dipulihkan dari NVS (epoch) -> reboot/brownout tidak menghapus cooldown
  loadWaterState();
  loadCal();                   // kalibrasi tangki & pot (bisa diubah dari dashboard)
  pumpOffAt = millis();

  if (USE_FLOW_SENSOR) {
    pinMode(PIN_FLOW, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(PIN_FLOW), onFlowPulse, FALLING);
  }

  if (USE_LCD) {
    lcdBegin();
    lcdRow(0, "\x01 SMART WATERING");   // droplet + judul
    for (int k = 0; k <= 12; k++) {     // animasi bar terisi saat boot
      char tmp[17];
      int i = 0;
      for (; i < k; i++) tmp[i] = (char)2;
      tmp[i] = 0;
      lcdRow(1, tmp);
      delay(70);
    }
    lcdRow(1, "  SIAP...");
  }

  #if USE_DHT
  dht.begin();
#endif
#if DEMO_MODE
  delay(400);   // demo: boot cepat
#else
  delay(1500); // stabilisasi power buffer sekitar
#endif
#if USE_WIFI
  wifiInit();
  clockInit();     // jam asli untuk timestamp + cooldown lintas-reboot
  if (timeValid() && cooldownUntilEpoch == 0) {
    cooldownUntilEpoch = nowEpoch() + (BOOT_COOLDOWN_MS / 1000UL);
    saveWaterState();
    Serial.println("[guard] boot cooldown dipasang (NVS belum punya jadwal)");
  }
#endif
#if SELFTEST
  Serial.println("[selftest] buzzer beep 3x (0.8s)");
  beep(3, 250);
  delay(300);
  Serial.println("[selftest] relay ON 2s - cek LED relay nyala");
  setPump(true);   // OUTPUT LOW -> ON
  delay(2000);
  Serial.println("[selftest] relay OFF");
  setPump(false);  // INPUT high-Z -> OFF
  delay(500);
  beep(1, 60);
#endif
  Serial.println("[boot] ready");
  // boot beep singkat: bukti cepat buzzer benar-benar berbunyi, tanpa selftest relay
  Serial.println("[boot] buzzer test 2x 80ms");
  beep(2, 80);
}

// ---------- loop ----------
void loop() {
  unsigned long now = millis();

#if USE_WIFI
  wifiEnsure();
  if (now - lastCmdPoll >= CMD_POLL_MS) { lastCmdPoll = now; cmdPoll(); }
#endif

  // sensor read every 2s
  if (now - lastSensorRead >= SENSOR_READ_MS) {
    lastSensorRead = now;

    soilPct = readSoilPct();
#if USE_DHT
    // DHT11: timimg sensitif, WiFi radio bisa ganggu -> baca 1x per 2s (spec butuh >=1s jarak),
    // kalau 5x gagal berturut2 reinit sensor (kadang DHT macet & butuh begin ulang)
    humPct = dht.readHumidity();
    tempC = dht.readTemperature();
    if (isnan(humPct) || isnan(tempC)) {
      dhtFailCount++;
      if (dhtFailCount >= 5) {
        dhtFailCount = 0;
        dht.begin();
        Serial.println("[dht] reinit sensor");
        delay(300);
        humPct = dht.readHumidity();
        tempC = dht.readTemperature();
      }
      if (isnan(humPct) || isnan(tempC)) { humPct = -1; tempC = -1; }
    } else {
      dhtFailCount = 0;
    }
#else
    tempC = -1; humPct = -1;  // DHT off
#endif
    tankPct = readTankPct();

    // Probe tanah lepas / di udara = BUKAN "tanah kering" (lihat updateSoilRail).
#if USE_SOIL
    updateSoilRail();
#endif

    // Level tangki hanya dianggap benar saat pompa DIAM cukup lama.
    // Backflow: level turun saat pompa nyedot lalu naik lagi setelah mati (air di selang
    // turun balik ke tangki ~2.8 cm). Jadi nilai "diam" disimpan terpisah, bukan dipakai
    // langsung — kalau tidak, tiap siklus nyiram dianggap tangki kosong.
    bool tankSettled = !pumpActive && (millis() - pumpOffAt >= TANK_SETTLE_MS);
    if (tankSettled && tankValid) tankPctStable = tankPct;

    // Fail-closed: level belum pernah terukur (tankPctStable < 0) = dianggap TIDAK aman.
    tankAlarm = tankValid && tankPctStable >= 0.0f && (tankPctStable < TANK_DRY_LEVEL);

    // auto-recovery: tanah kebaca basah (>65%) = sensor jelas hidup -> lepas fault
    if (sensorFault && soilPct > SOIL_WET_THRESHOLD) {
      sensorFault = false;
      soilFailStreak = 0;
      Serial.println("[soil] fault cleared (tanah kebaca basah)");
    }
  }

  // flow integration every 5s
  if (USE_FLOW_SENSOR && now - lastFlowRead >= 5000) {
    unsigned long dt = now - lastFlowRead;
    unsigned long dPulse = flowPulses;
    flowPulses = 0;
    flowRateLpm = (float)dPulse / FLOW_PULSE_PER_L / (dt / 60000.0f);
    flowLitres += (float)dPulse / FLOW_PULSE_PER_L;
    lastFlowRead = now;
  }

  // ---------- kontrol pompa ----------
  if (stopRequested) {                  // perintah OFF/AUTO dieksekusi seketika
    stopRequested = false;
    if (pumpActive) {
      setPump(false);
      Serial.println("[pump] OFF (perintah dashboard)");
    }
  }

  // ---------- diagnosa relay: klik 1s ON / 1s OFF selama RELAY_TEST_MS ----------
  if (relayTest) {
    // Tes relay juga bypass guard: yang minta tes adalah Juna sendiri, bukan logika otomatis.
    // Konsekuensi: kalau tangki kosong, pompa ikut muter kering selama tes.
    if (now - relayTestStart >= RELAY_TEST_MS) {
      relayTest = false;
      if (pumpActive) setPump(false);
      else if (relayOffHigh) { pinMode(PIN_RELAY, OUTPUT); digitalWrite(PIN_RELAY, HIGH); }
      else { pinMode(PIN_RELAY, INPUT); }
      Serial.println("[test] relay test selesai");
    } else if (now - relayWiggleAt >= 1000) {
      relayWiggleAt = now;
      wiggleState = !wiggleState;
      if (wiggleState) {
        pinMode(PIN_RELAY, OUTPUT);
        digitalWrite(PIN_RELAY, LOW);
        Serial.println("[test] relay ON  (pin LOW)");
      } else {
        if (relayOffHigh) { pinMode(PIN_RELAY, OUTPUT); digitalWrite(PIN_RELAY, HIGH); }
        else { pinMode(PIN_RELAY, INPUT); }
        Serial.println("[test] relay OFF");
      }
    }
  } else if (pumpActive) {
    if ((long)(now - pumpUntil) >= 0) setPump(false);                 // overflow-safe
    if (!manualMode && now - pumpStartedAt >= PUMP_MAX_DURATION_MS) setPump(false); // anti-ngenci
  }

  // verifikasi respon HARUS jalan sebelum siklus siram berikutnya
  // (kalau ditaruh setelah blok pompa, soilAtWater ke-reset tiap siraman -> false fail)
#if !DEMO_MODE
  if (soilCheckAt && (long)(now - soilCheckAt) >= 0) {
    soilCheckAt = 0;
    if (soilPct <= soilAtWater + 2.0f) {
      soilFailStreak++;
      Serial.print("[soil] NO RESPONSE after watering, fail=");
      Serial.println(soilFailStreak);
      if (soilFailStreak >= SOIL_FAULT_AFTER) {
        sensorFault = true;
        Serial.println("[soil] SENSOR FAULT - pompa diblok, cek probe/wiring!");
      }
    } else {
      soilFailStreak = 0;
    }
  }
#endif  // !DEMO_MODE

#if USE_SOIL
  // debounce: wajib N baca kering berturut-turut (anti noise 1-sample yang langsung nyalain pompa)
  static int dryStreak = 0;
  if (soilPct < SOIL_DRY_THRESHOLD) { if (dryStreak < 255) dryStreak++; } else { dryStreak = 0; }
  bool wantWater = (dryStreak >= SOIL_DEBOUNCE_N) && !soilRail;   // probe lepas/floating -> jangan siram
#else
  bool wantWater = (now - lastWaterAtMs >= WATER_INTERVAL_MS);
#endif

  // ---------- guard berlapis: SEMUA harus lolos, kalau tidak pompa TIDAK boleh nyala ----------
  bool clockOk    = timeValid();                                  // jam asli wajib sinkron
  // NTP bisa nyusul setelah setup (butuh internet). Kalau cooldown belum pernah diisi,
  // pasang guard boot begitu jam valid -> jangan biarkan pompa bebas seketika.
  if (clockOk && cooldownUntilEpoch == 0) {
    cooldownUntilEpoch = nowEpoch() + (BOOT_COOLDOWN_MS / 1000UL);
    saveWaterState();
    Serial.println("[guard] NTP sync telat -> boot cooldown dipasang");
  }
  bool cooldownOk = clockOk && (nowEpoch() >= cooldownUntilEpoch); // cooldown epoch (tahan reboot)
  bool minOffOk   = (now - pumpOffAt) >= PUMP_MIN_OFF_MS;          // jeda fisik setelah relay mati
#if USE_TANK_SENSOR
  // Fail-closed: sensor harus valid DAN level diam terakhir >= ambang kering.
  // tankPctStable < 0 (belum pernah terukur) ikut diblok, bukan dianggap penuh.
  bool tankOk     = tankValid && (tankPctStable >= TANK_DRY_LEVEL);
#else
  bool tankOk     = true;                                          // tanpa sensor level: tidak ada yang bisa diukur
#endif
#if USE_SOIL
  bool soilOk     = !soilRail && !sensorFault;                     // probe lepas / fault = jangan siram
#else
  bool soilOk     = true;
#endif
  // rate limit per jam: pagar terakhir kalau cooldown dikonfigurasi terlalu pendek
  if (clockOk) {
    unsigned long epH = nowEpoch() / 3600UL;
    if (epH != hourStamp) { hourStamp = epH; waterCountHour = 0; }
  }
  bool rateOk = clockOk && (waterCountHour < PUMP_MAX_PER_HOUR);
  // tankOk sudah mencakup tankAlarm (kosong) + sensor invalid, jadi tidak diulang di sini.
  bool canWater   = !pumpActive && wantWater && tankOk && soilOk
                    && clockOk && cooldownOk && minOffOk && rateOk && !relayTest && !manualOff;

  if (manualMode) {
    // ---- override manual dari dashboard ----
    // Manual adalah prioritas tertinggi: tidak ada guard yang boleh membatalkannya.
    // Satu-satunya yang menghentikan adalah tombol OFF/AUTO, atau batas waktu MANUAL_MAX_MS.
    if ((long)(now - manualStartedAt) >= (long)MANUAL_MAX_MS) {
      manualMode = false;
      Serial.println("[man] batas manual habis -> balik AUTO");
    } else if (!pumpActive) {
      pumpStartedAt = now;
      pumpUntil = now + MANUAL_MAX_MS;
      setPump(true);
      Serial.println("[pump] ON (manual dashboard)");
    }
  } else if (canWater) {
    pumpStartedAt = now;
    pumpUntil = pumpStartedAt + PUMP_DURATION_MS;
    // fencing status SEBELUM pompa nyala, dan hanya kalau belum ada episode berjalan.
    // Kalau di-rearm tiap siraman, verifikasi 30 menit tidak pernah jalan saat cooldown pendek
    // (setiap ON menggeser soilCheckAt maju) -> sensorFault tidak pernah ketahuan. Itu bug lama.
#if !DEMO_MODE
    if (soilCheckAt == 0) {
      soilAtWater = soilPct;
      soilCheckAt = pumpStartedAt + SOIL_CHECK_AFTER_MS;
    }
#endif
    setPump(true);          // setPump() sudah menyimpan lastWaterEpoch ke NVS
    waterCountHour++;
#if USE_SOIL
    dryStreak = 0;   // harus kering lagi N kali sebelum siklus berikut (anti loop rapat saat cooldown pendek)
#else
    lastWaterAtMs = now;
#endif
    Serial.print("[pump] ON");
#if USE_SOIL
    Serial.print(" soil="); Serial.print(soilPct); Serial.print("% raw="); Serial.print(soilRaw); Serial.println();
#else
    Serial.println(" (timer)"); 
#endif
  }

  // ---------- display ----------
  // LCD belum ketemu? coba scan ulang tiap 15s (kabel longgar bisa balik sendiri)
  if (USE_LCD && !lcdOk && now - lastLcdRetry >= 15000) {
    lastLcdRetry = now;
    Serial.println("[lcd] rescan...");
    lcdBegin();
    if (lcdOk) {
      lcdPrint(0, 0, "Smart Watering");
      lcdPrint(0, 1, "LCD reconnect");
    }
  }

  if (USE_LCD && now - lastLcdUpdate >= 500) {
    lastLcdUpdate = now;
    char b[20];
    const char spinner[] = "|/-\\";
    char spin = spinner[(now / 500UL) % 4];
    bool graph = !pumpActive && (((now / 3000UL) % 2) == 1);   // grafis hanya saat idle, layar pompa prioritas

    if (graph) {
      // ---- layar grafis: droplet + bar level + liter ----
      float vol = tankValid ? tankLiters() : 0.0f;
      int halves = (int)((tankPct * 9 * 2.0f + 50.0f) / 100.0f);
      if (halves < 0) halves = 0;
      if (halves > 18) halves = 18;
      char r1[17];
      int n = snprintf(r1, sizeof(r1), "%c%3d%% ", (char)1, (int)tankPct);
      for (int i = 0; i < 9; i++) r1[n++] = lcdBarCell(i, halves);
      r1[n] = 0;
      lcdRow(0, r1);
      snprintf(b, sizeof(b), "%.2fL TNH%3d%% %c", vol, (int)soilPct, spin);
      lcdRow(1, b);
    } else if (pumpActive) {
      long rem = (long)(pumpUntil - now);
      int sec = rem > 0 ? (int)(rem / 1000) : 0;
      snprintf(b, sizeof(b), "SIRAM %ds", sec);
      lcdRow(0, b);
      snprintf(b, sizeof(b), "AIR%3d%% TNH%3d%%", (int)tankPct, (int)soilPct);
      lcdRow(1, b);
    } else {
      snprintf(b, sizeof(b), "TNH%3d%% AIR%3d%%", (int)soilPct, (int)tankPct);
      lcdRow(0, b);
      const char *st;
      bool blink = false;
      if (manualMode) {                       // manual = prioritas tampilan, jangan ketutup alarm
        snprintf(b, sizeof(b), "MANUAL %lds", (long)(MANUAL_MAX_MS - (now - manualStartedAt)) / 1000);
        st = b;
      } else if (manualOff) {
        st = "OFF MANUAL";
      } else if (sensorFault) {
        st = "CEK PROBE TNH"; blink = true;
      } else if (soilRail) {
        st = "PROBE TNH LEPAS"; blink = true;
      } else if (!tankValid) {
        st = "SENSOR AIR ERR"; blink = true;
      } else if (tankAlarm) {
        st = "AIR HABIS!"; blink = true;
      } else if (!timeValid()) {
        st = "NTP BLM SINKRON";
      } else {
        long cd = (long)(cooldownUntilEpoch - nowEpoch());
        if (cd < 0) cd = 0;
        if (cd >= 60) { snprintf(b, sizeof(b), "CD %ldm", cd / 60); st = b; }
        else if (cd > 0) { snprintf(b, sizeof(b), "CD %lds", cd); st = b; }
        else st = "SIAP";
      }
      if (blink && ((now / 500UL) % 2)) st = "";   // kedip saat alarm
      lcdRow(1, st);
    }
  }

  // ---------- telemetry ke VPS (30 detik) ----------
#if USE_WIFI
  if (now - lastTelemetry >= TELEMETRY_INTERVAL_MS) {
    lastTelemetry = now;
    sendTelemetry();
  }
#endif

  // ---------- serial log ----------
  if (now - lastSerial >= 5000) {
    lastSerial = now;
#if USE_SOIL
    Serial.print("[m] raw="); Serial.print(soilRaw);
    Serial.print(" soil="); Serial.print(soilPct);
#else
    unsigned long nextIn2 = (now >= lastWaterAtMs) ? (WATER_INTERVAL_MS - (now - lastWaterAtMs)) : 0;
    Serial.print("[m] timer next="); Serial.print((int)(nextIn2 / 3600000UL));
    Serial.print("h"); Serial.print((int)((nextIn2 % 3600000UL) / 60000UL)); Serial.print("m");
#endif
    #if USE_DHT
    Serial.print(" T="); Serial.print(tempC);
    Serial.print(" H="); Serial.print(humPct);
#endif
    Serial.print(" tank="); Serial.print(tankPct);
    Serial.print(" cm="); Serial.print(tankCm);
    Serial.print(" tok="); Serial.print(tankValid ? 1 : 0);
    Serial.print(" flow="); Serial.print(flowRateLpm);
    Serial.print(" L/min tot="); Serial.print(flowLitres);
    Serial.print(" pump="); Serial.print(pumpActive ? "ON" : "off");
    Serial.print(" fault="); Serial.print(sensorFault ? 1 : 0);
    long cds;
    if (!timeValid()) {
      cds = -1;                                   // -1 = jam belum sinkron
    } else {
      long raw = (long)(cooldownUntilEpoch - nowEpoch());
      cds = raw > 0 ? raw : 0;
    }
    Serial.print(" cd="); Serial.print(cds);
    Serial.print(" lcd="); Serial.print(lcdOk ? "ok" : "NONE");
    if (lcdOk) { Serial.print("@0x"); Serial.print(lcdAddr, HEX); }
    Serial.print(" man="); Serial.print(manualMode ? 1 : 0);
    Serial.print(" alarm="); Serial.println(tankAlarm ? "LOW" : "ok");
  }

  // ---- alarm buzzer ----
  // Bunyi kalau ADA MASALAH, bukan cuma kombinasi tertentu:
  //   tangki kritis, probe tanah fault/lepas, atau sensor tangki tidak terbaca.
  bool alarmBeep;
#if USE_SOIL
  alarmBeep = tankAlarm || sensorFault || soilRail || !tankValid;
#else
  alarmBeep = tankAlarm || !tankValid;
#endif
  if (alarmBeep) {
    if (!alarmLatched) { alarmLatched = true; alarmStartedAt = now; }
  } else {
    alarmLatched = false;
  }

  // Episode bunyi habis -> diam sebentar -> kalau masalah masih ada, bunyi lagi.
  if (alarmBeep && (now - alarmStartedAt >= BUZZER_ALARM_LIMIT_MS + BUZZER_ALARM_REARM_MS)) {
    alarmStartedAt = now;
    Serial.println("[buz] masalah masih ada -> alarm diulang");
  }

  bool buzzOn = false;
  if (buzTestUntil != 0 && (long)(now - buzTestUntil) < 0) {
    // tes buzzer dari dashboard: 3 bip tegas, menang atas pola alarm
    unsigned long ph = (now - buzTestStartAt) % 400UL;
    buzzOn = (ph < 200);
  } else if (buzTestUntil != 0) {
    buzTestUntil = 0;
    Serial.println("[buz] tes selesai");
  } else if (alarmBeep && (now - alarmStartedAt < BUZZER_ALARM_LIMIT_MS)) {
    unsigned long ph = now % 10000UL;
    buzzOn = (ph < 200) || (ph >= 400 && ph < 600) || (ph >= 800 && ph < 1000);
  }
  buzzDrive(buzzOn);   // idle selalu kondisi senyap, bukan LOW mentah (bug buzzer nyala terus)
}