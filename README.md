# Smart Watering — Sistem Penyiram Tanaman Otomatis Berbasis IoT

**Tema proyek:** Smart Agriculture / Otomasi Penyiraman Tanaman

Sistem penyiraman tanaman otomatis berbasis **ESP32 DevKit V1** yang memantau kelembapan
tanah dan ketinggian air tangki, lalu menyiram secara otomatis hanya ketika tanah kering
**dan** seluruh kondisi keamanan terpenuhi. Seluruh data sensor dikirim ke server melalui
internet dan dapat dipantau serta dikendalikan dari jarak jauh melalui dashboard web.

Proyek Akhir Praktikum Internet of Things, Semester Gasal 2026/2027.

---

## Fungsi utama

| Fungsi | Keterangan |
|---|---|
| Pemantauan kelembapan tanah | Sensor kapasitif YL-38 pada ADC ESP32, dikonversi ke persen |
| Pemantauan level air tangki | Sensor ultrasonik HC-SR04 + median filter 5 sampel |
| Penyiraman otomatis | Pompa DC melalui modul relay, dosis terukur, dengan cooldown |
| Pengaman berlapis | Pompa dikunci bila tangki kosong, probe lepas, atau jam belum sinkron |
| Pemantauan jarak jauh | Telemetri HTTPS ke server, dashboard web real-time |
| Pengendalian jarak jauh | Perintah manual ON / OFF / AUTO dari dashboard |
| Indikator lokal | LCD 16x2 I2C + buzzer alarm |
| Kalibrasi dari jarak jauh | Titik kalibrasi tangki dan probe dapat diubah dari dashboard |

## Struktur repositori

```
firmware/smart_watering.ino     Firmware ESP32 (satu file, siap Arduino IDE / ArduinoDroid)
server/watering_receiver.py     Penerima telemetri + penyedia endpoint perintah (Python stdlib)
dashboard/index.html            Dashboard web pemantauan & pengendalian
docs/WIRING.md                  Detail wiring, daya, dan alasan tiap keputusan teknis
docs/TEKNIS.md                  Referensi logika siram, timing, dan batasan sistem
docs/PENGUJIAN.md               Skenario pengujian, tabel hasil, dan troubleshooting
```

## Komponen perangkat keras

| Komponen | Fungsi | Pin ESP32 |
|---|---|---|
| ESP32 DevKit V1 + expansion board | Mikrokontroler + WiFi | — |
| YL-38 (probe kapasitif tanah) | Mengukur kelembapan tanah | A0 → GPIO34 |
| HC-SR04 (ultrasonik) | Mengukur jarak ke permukaan air tangki | TRIG GPIO5, ECHO GPIO18 |
| Modul relay 1 channel | Saklar pompa | IN GPIO25 |
| Pompa DC 5V | Aktuator penyiraman | via relay COM/NO |
| LCD 16x2 I2C (PCF8574) | Indikator lokal | SDA GPIO21, SCL GPIO22 |
| Buzzer | Alarm kondisi bermasalah | GPIO26 |
| Baterai 18650 | Catu terpisah untuk relay + pompa | — |

## Perangkat lunak

- **Arduino IDE / ArduinoDroid** dengan board package `esp32` (Espressif)
- Library bawaan ESP32 core: `WiFi`, `WiFiClientSecure`, `HTTPClient`, `Preferences`
- `Wire` untuk I2C, `time` untuk sinkronisasi NTP
- **Python 3** (standard library saja) untuk server penerima telemetri
- **Caddy** sebagai reverse proxy TLS di sisi server
- Dashboard: HTML + CSS + JavaScript murni, tanpa framework

## Alur komunikasi

```
ESP32 ──HTTPS POST──> /watering/telemetry ──> receiver :8182 ──> latest.json, history.jsonl
ESP32 ──HTTPS GET───> /watering/cmd       <── receiver        <── cmd.json
Browser ──GET───────> /watering/          (dashboard statis)
Browser ──POST──────> /watering/cmd       (kirim perintah manual)
```

Telemetri dikirim setiap 4 detik pada mode demo dan 30 detik pada mode produksi.
Perintah bersifat *level*, bukan antrean: dashboard menaikkan nomor `seq`, dan ESP32
mengeksekusi perintah hanya ketika `seq` berubah.

## Cara menjalankan

### 1. Firmware

Buka `firmware/smart_watering.ino` di Arduino IDE. Sesuaikan blok konfigurasi paling atas:

```c
#define WIFI_SSID "SSID_HOTSPOT_ANDA"     // harus 2.4 GHz, ESP32 tidak mendukung 5 GHz
#define WIFI_PASS "PASSWORD_HOTSPOT_ANDA"
#define TELEMETRY_URL "https://<domain-anda>/watering/telemetry"
#define CMD_URL       "https://<domain-anda>/watering/cmd"
```

Pilih board **ESP32 Dev Module**, lalu Upload.

Saklar mode ada di baris `#define DEMO_MODE`:

- `1` — mode demo: timing dipercepat (siram 4 detik, jeda 6 detik) agar siklus terlihat
  dalam hitungan detik, state tidak ditulis ke flash, dan jam virtual dipakai bila NTP gagal
- `0` — mode produksi: siram 8 detik, jeda 30 menit, plafon 6 siraman per jam,
  state disimpan ke NVS sehingga tahan reboot

### 2. Server

```bash
sudo cp server/watering-receiver.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now watering-receiver
```

Service mendengarkan di `127.0.0.1:8182`; reverse proxy meneruskan
`/watering/*` ke port tersebut dan menyajikan `dashboard/index.html`.

### 3. Dashboard

Salin `dashboard/index.html` ke direktori yang disajikan reverse proxy
(mis. `/var/www/<situs>/watering/index.html`), lalu buka `https://<domain-anda>/watering/`.

## Batasan yang diketahui

- Koneksi TLS memakai `setInsecure()`; telemetri dan endpoint perintah belum memakai autentikasi
- Pin ECHO HC-SR04 (5 V) terhubung langsung ke GPIO18 tanpa pembagi tegangan — di luar spesifikasi
- Belum ada dioda flyback pada pompa (aman karena catu terpisah, tetap disarankan)
- Kalibrasi probe tanah masih memakai nilai awal, belum diukur ulang per media tanam
- Persentase level tangki dihitung dari tinggi, bukan volume sebenarnya (tangki berbentuk kerucut)

## Kredit
Kelompok 55 — Praktikum Internet of Things IF-H, Program Studi Informatika,
Universitas Pembangunan Nasional "Veteran" Yogyakarta.

- Kevin Ridoi Parhusip (123240084)
- Muhammad Arjun Nabila (123240156)
- Muhammad Fariz Syahada (123240158)
- Muhammad Farelino Kelfin (123240205)

Video demonstrasi: https://youtu.be/-GFPBL04m3Y
Artikel: `docs/artikel/` (versi web: https://junnss238.github.io/smart-watering-esp32/artikel/)
