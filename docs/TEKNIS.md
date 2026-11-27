# Smart Watering — ESP32 (v6, single-file)

Sistem penyiraman otomatis berbasis ESP32 DevKit V1 + expansion board 30-pin.
Satu-satunya dokumen yang jadi acuan. Kalau ada yang beda dengan dokumen lain, **ini yang benar**.

Build aktif sekarang: **mode demo** (`#define DEMO_MODE 1`). Jadwal panggung + checklist ada di
`DEMO_RUNBOOK.md`. Ubah ke `0` untuk nilai produksi/pemakaian harian.

## Isi folder

| File | Fungsi |
|---|---|
| `smart_watering.ino` | firmware lengkap, satu file (config sudah inline) — siap ArduinoDroid |
| `watering_receiver.py` | receiver telemetry di VPS (port 8182, systemd `watering-receiver`) |
| `index.html` | dashboard, deploy ke `/var/www/junspace/watering/index.html` |
| `WIRING.md` | detail kabel, daya, dan alasan tiap keputusan |
| `DEMO_RUNBOOK.md` | skenario demo, tabel timing demo vs produksi, troubleshooting panggung |
| `_legacy/` | arsip v5: `config.h.v5`, `build_merge.py`, `smart_watering.v5.ino.txt` |

Sejak v6 config ikut di dalam `.ino` (ArduinoDroid tidak selalu menemukan header tambahan),
jadi `build_merge.py` tidak dipakai lagi. Edit konstanta langsung di blok `CONFIG` paling atas.


## Hardware

```
ESP32 DevKit V1 + expansion board
soil YL-38      VCC 3V3   A0 GPIO34
HC-SR04         VCC 5V    TRIG GPIO5   ECHO GPIO18
relay modul     VCC 3V3   GND board    IN GPIO25   COM baterai 18650   NO pompa(+)
pompa           -  GND baterai + GND board
buzzer          +  GPIO26  -  GND
LCD 16x2 I2C    VCC 5V    SDA GPIO21   SCL GPIO22 (0x27)
ESP32           5V adaptor sendiri (JANGAN satu rail dengan pompa)
```

Relay: **ON = pin LOW**, **OFF = pin ditarik 3.3V**. Modul ini butuh VCC 3V3 supaya
ambangnya cocok dengan GPIO ESP32. `high-Z` dilarang (pin ngambang = relay nyala).

## Tangki (kalibrasi aktif, diubah dari dashboard 20 Nov)

```
sensor 13.9 cm di atas dasar
100%  = cm 4.2   (air 10 cm, batas aman sensor)   ~1.79 L
  0%  = cm 14.8  (pompa kehabisan isapan, diukur saat pompa JALAN)
alarm = 10% (cm 14.1)
backflow: setelah pompa mati, air di selang balik ke tangki dan level naik lagi
```

Kalibrasi awal (12 Nov) memakai 3.9/11.9 cm dengan luas 154 cm2 (~1.50 L). Nilai itu sudah
diganti: luas penampang 169 cm2, rentang 10.6 cm, kapasitas 1.79 L. Yang berlaku adalah
angka di atas — cek `latest.json` field `tfull`/`tempty`/`tarea` untuk memastikan.
Karena backflow, level turun saat menyiram lalu naik lagi. Alarm baru dinilai
setelah pompa diam `TANK_SETTLE_MS` (60 detik) supaya tidak bunyi tiap siklus.
0% **harus** diukur saat pompa jalan — angka setelah settle bukan level pompa.

## Logika siram (nilai produksi; mode demo pakai angka di tabel `DEMO_RUNBOOK.md`)

```
baca tanah + tangki tiap 2 detik (median 5 sample untuk ultrasonik)
siram kalau: tanah < 38% selama 3 bacaan (6 detik)
             DAN level tangki diam >= 10% (fail-closed: belum terukur = diblokir)
             DAN sensor tangki valid, probe tanah tidak lepas/fault
             DAN jam NTP valid
             DAN cooldown 30 menit sudah lewat (dihitung dari pompa MATI)
             DAN pompa sudah mati >= 6 detik
             DAN siraman di jam ini < 6
dosis siram 8 detik pompa-nyala (default produksi), batas absolut 60 detik
pompa TIDAK nyala terus: dosis dipecah pulsa 400 ms nyala / 800 ms jeda
  -> air meresap dulu, tidak langsung luber dari pot kecil
  -> total volume sama (dosis = akumulasi waktu pompa nyala), waktu dinding = 3x dosis
cooldown & waktu siram disimpan di NVS (tahan reboot)
fault probe tanah: tanah tidak naik 2% setelah 30 menit -> blokir pompa;
                   lepas otomatis kalau tanah > 65% atau lewat manual ON
probe lepas = pin mengambang, nilainya terkunci di rail ADC (raw >= 4085 selama 5 sampel,
  rentang <= 2 LSB) -> blokir + alarm. Media kering asli berderak, jadi tidak ikut dianggap lepas
level tangki dinilai hanya saat pompa diam >= 60 s (anti backflow: level palsu turun
  saat pompa nyedot). Nilai diam disimpan terpisah dan itulah yang dipakai gate.
manual ON & tes relay **bypass semua guard** (tangki kosong, probe lepas, jam, cooldown):
  tombol manual menang, karena tombol yang tidak bereaksi saat dipakai lebih berbahaya.
  Konsekuensi: pompa bisa jalan kering kalau tangki memang kosong.
manual OFF menahan pompa mati (`manualOff`) sampai tombol AUTO ditekan, jadi auto tidak
  langsung menyalakan lagi di siklus berikutnya.
```

Tidak ada kondisi "tidak ada air tapi tetap nyiram": gate pompa memakai level diam, bukan
timer alarm. Alarm hanya indikator; yang mengunci pompa adalah gate `tankOk`/`soilOk`.

Di `DEMO_MODE 1`: dosis 1,2 s pompa-nyala (3 pulsa 0,4 s = 3,6 s dinding), cooldown 6 s (dari pompa mati -> siklus ~9,6 s), debounce 2 baca,
NVS tidak dipakai, jam virtual dipakai kalau NTP gagal, cek respon tanah dimatikan.
Rail probe dan guard tangki TETAP aktif — probe dicabut atau tangki kosong tidak akan
memicu siraman, hanya alarm.

## Ritme (produksi / demo)

```
LCD            500 ms (2 layar bergantian tiap 3 detik, animasi bar + spinner)
sensor         2 s / 1 s
poll perintah  5 s / 3 s
telemetry     30 s / 4 s
log serial     5 s
```

## Server

```
POST https://junspace.cloud/watering/telemetry   (28 -> 22 field, ada "fw")
GET  https://junspace.cloud/watering/cmd          {"mode":"auto|on|off", "seq":N, "off_drive":"high|float", "btest":N}
POST https://junspace.cloud/watering/cmd          {"mode":"on"} / {"mode":"off"} / {"mode":"auto"}
file: latest.json, history.jsonl (maks 5000 baris), cmd.json
dashboard: https://junspace.cloud/watering/
```
Perintah bersifat level (bukan antrean): satu perintah bisa hilang kalau board sedang tidak poll.
Poll pertama setelah boot hanya menyinkronkan `seq`, tidak mengeksekusi.

## Flash (S23 + ArduinoDroid, tanpa laptop)

```
adb push ~/juns-brain/projects/smart_watering/smart_watering.ino \
        /sdcard/ArduinoDroid/sketchbook/smart_watering/smart_watering.ino
```
Firmware sudah satu file, tidak perlu merge. Di ArduinoDroid: Sketch -> Close,
Open from -> Device -> smart_watering -> `.ino` -> Done, pastikan Board type = ESP32 ->
ESP32 Dev Module (OK), lalu Compile + Upload over USB.
Jangan tekan BACK di editor setelah build. Port ADB wireless berubah-ubah: scan 30000-50000.

## Batasan yang diketahui

- `setInsecure()` di TLS; telemetry dan perintah tidak pakai autentikasi.
- ECHO HC-SR04 5V langsung ke GPIO18 (di luar spec, perlu divider 1k/2k).
- Tanpa dioda flyback di pompa (aman karena catu terpisah, tetap disarankan).
- Kalibrasi tanah (`SOIL_ADC_DRY 3500` / `WET 600`) masih nilai awal, belum diukur ulang.
- Persentase tangki = tinggi, bukan volume (tabung kerucut, beda ~3%).