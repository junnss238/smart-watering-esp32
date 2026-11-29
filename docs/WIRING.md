# Smart Watering ESP32 — Wiring Guide v3 (12 Nov 2026)

> Perubahan besar vs v2: **relay VCC ke 3V3**, **pompa punya catu sendiri (baterai 18650)**,
> board pakai expansion board 30-pin. Versi ini terbukti jalan (flash 12 Nov 02:35, nol reset).

## Yang berubah dan kenapa

| Masalah lama | Akar | Solusi v3 |
|---|---|---|
| Pompa nyala terus walau `pump 0` | Ambang modul relay di antara 3.3V dan 5V: IN→GND klik, IN→3V3 **masih** ON, IN→5V baru OFF. GPIO ESP32 cuma 3.3V | **VCC relay ke 3V3** → 3.3V = OFF. Firmware `RELAY_OFF_DRIVE_HIGH 1` |
| Board reset tiap pompa nyala (11x dalam 90 menit) | Arus pompa lewat rail yang sama dengan ESP32 (USB HP / expansion board) | **Pompa dari baterai 18650**, ESP32 dari adaptor. GND disatuin |
| Buzzer bunyi terus | Firmware di-flash dari `config.h` lama (`BUZZER_ACTIVE_LOW 1`) | `BUZZER_ACTIVE_LOW 0` + override runtime `buz_pol high` |
| Alarm TANK LOW permanen | `TANK_EMPTY_CM 7.0` padahal sensor baca 13.9 cm | `TANK_FULL_CM 3.9` / `TANK_EMPTY_CM 13.9` |

## Koneksi final

| Komponen | Pin komponen | Tujuan |
|---|---|---|
| Soil YL-38 | VCC | **3V3** (JANGAN 5V — ADC GPIO34 max 3.3V) |
| | A0 | GPIO34 |
| | GND | GND board |
| HC-SR04 | VCC | 5V |
| | TRIG | GPIO5 |
| | ECHO | GPIO18 (langsung, tanpa divider — di luar spec, belum diperbaiki) |
| Relay modul | **VCC** | **3V3** ← kunci, bukan 5V |
| | GND | GND board |
| | IN | GPIO25 |
| | **COM** | **+ baterai 18650 (5V)** |
| | **NO** | **pompa (+)** |
| | NC | kosong |
| Pompa | + (merah) | relay NO |
| | − (hitam) | GND baterai + GND board (satu titik) |
| Buzzer | + | GPIO26 |
| | − | GND |
| LCD 16x2 I2C | VCC | 5V |
| | SDA / SCL | GPIO21 / GPIO22 (addr 0x27) |
| ESP32 | 5V | adaptor 5V (bukan USB HP) |

## Daya (WAJIB dipisah)

```
ADAPTOR 5V    -> expansion board -> ESP32 + relay koil + LCD + sensor
BATERAI 18650 -> COM relay -> pompa
GND keduanya disatukan di satu titik
```

Kalau pompa ikut rail ESP32: pompa start ~700 mA, rail 5V drop, ESP32 brownout, board reboot,
modul relay kehilangan tegangan koil → pompa nyala sendiri. Ini loop yang kejadian 11 Nov.

Dioda flyback 1N4007 di terminal pompa: **belum terpasang**, sangat disarankan (katoda ke sisi +).

## Geometri tangki (terukur 11-12 Nov)

```
tabung: diameter atas 14 cm, bawah 12 cm, tinggi 12 cm
sensor ultrasonik: 13.9 cm di atas dasar
tinggi air maksimum: 10 cm  -> sensor baca 3.9 cm = 100%
tinggi air saat pompa kehabisan isapan (DIUKUR SAAT POMPA JALAN): 2.0 cm -> cm 11.9 = 0%
kapasitas total ~1.50 L, dipakai untuk logika ~1.23 L
```

**Backflow — wajib tahu:** selang tidak pakai check valve, jadi begitu pompa mati air di selang
turun balik ke tangki: cm 11.9 -> 9.1 dalam ~90 detik (~0.40 L). Karena itu:

- Level di dashboard **turun saat nyiram, naik lagi setelahnya**. Bukan sensor ngaco.
- Kalibrasi 0% **harus** diukur saat pompa JALAN. Angka setelah settle (9.1) itu bukan level pompa.
- `TANK_SETTLE_MS 60s`: alarm air rendah baru dinilai setelah pompa diam 60 detik, kalau tidak
  alarm akan bunyi tiap siklus karena level menyentuh dasar saat menyedot.

Kalibrasi `config.h`: `TANK_FULL_CM 3.9`, `TANK_EMPTY_CM 11.9`, `TANK_DRY_LEVEL 10`, `TANK_INVALID_CM 22`.

Kalau mau hilangin goyangan level: pasang **check valve** (one-way) di outlet pompa, atau taruh
ujung selang lebih tinggi dari permukaan air tangki.

## Relay (pelajaran 11-12 Nov)

- Modul ini **bukan** active-low 3.3V: OFF butuh 5V di pin IN, sedangkan ESP32 max 3.3V.
- Solusi terbukti: **VCC modul dipindah ke 3V3** → ambang ikut turun, 3.3V jadi OFF, GND jadi ON.
- Kondisi sekarang: ON = pin LOW, OFF = pin ditarik 3.3V (`RELAY_OFF_DRIVE_HIGH 1`).
- **JANGAN** balik ke `high-Z` (INPUT): pin ngambang = relay nyala = pompa jalan terus.
- Koil dapat arus lebih kecil di 3.3V — kalau klik melemah/hangat, ganti modul 3.3V atau pakai transistor NPN.

## Flash (S23 + ArduinoDroid)

ArduinoDroid **tidak menemukan `config.h`** kalau sketch dibuka dari folder. Solusi: gabung dulu.

```
python3 build_merge.py      # config.h -> ~/.hermes/cache/scratch/smart_watering_merged.ino
adb push ~/.hermes/cache/scratch/smart_watering_merged.ino \
        /sdcard/ArduinoDroid/sketchbook/smart_watering/smart_watering.ino
```
Lalu di ArduinoDroid: Menu -> Sketch -> Close, buka ulang dari Device, baru Compile.

Wajib: Board type = **ESP32 -> ESP32 Dev Module -> OK** (ada dialog konfirmasi, bukan cuma tap baris).
Kalau error menyebut `strftime` atau `begin` tanpa overload, board masih bukan ESP32.

## WiFi & Telemetry

- SSID + password hotspot: isi `WIFI_SSID` / `WIFI_PASS` di blok CONFIG firmware (tidak disimpan di repo)
- POST HTTPS tiap 30s ke https://junspace.cloud/watering/telemetry (Caddy -> receiver 8182)
- Dashboard: https://junspace.cloud/watering/ (auto-refresh 15s)
- Field telemetry terbaru: `fault`, `reason` (esp_reset_reason), `tank_ok`, `rdrv`, `rtest`, `mute`, `bpol`

## Kalibrasi soil (belum diulang)

`SOIL_ADC_DRY 3500` / `SOIL_ADC_WET 600` masih nilai lama (VCC 3.3V, kering = raw tinggi).
Terukur 11 Nov: tanah lembab raw 2737-2810 (~24-26%). Kalibrasi ulang: probe di udara = DRY,
probe di air = WET.