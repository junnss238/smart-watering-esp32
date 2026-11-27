# Smart Watering — Runbook Demo (build `DEMO_MODE 1`)

Firmware: `smart_watering.ino` di folder ini (single-file, siap ArduinoDroid).
Saklar mode: baris `#define DEMO_MODE 1` di blok paling atas. Ubah ke `0` untuk build produksi.

## 1. Yang berubah di mode demo

| Parameter | Produksi | Demo |
|---|---|---|
| Dosis siram (pompa nyala) | 8 s | 1,2 s (3 pulsa 0,4 s) |
| Cooldown antar siram | 30 menit | 6 s |
| Pompa wajib mati dulu | 6 s | 1.5 s |
| Plafon siram per jam | 6 | 999 (praktis bebas) |
| Guard boot | 10 s | 3 s |
| Baca sensor | 2 s | 1 s |
| Debounce kering | 3 baca (6 s) | 2 baca (2 s) |
| Telemetry ke dashboard | 30 s | 4 s |
| Poll perintah dashboard | 5 s | 3 s |
| Manual ON auto-off | 2 menit | 20 s |
| Alarm tangki dinilai setelah pompa mati | 60 s | 3 s |
| Alarm bunyi maksimal | 60 s | 15 s |
| Tes relay | 30 s | 10 s |

Tiga hal yang dimatikan khusus demo (biar panggung tidak gagal):

1. **Jam virtual.** Kalau NTP gagal (venue tanpa internet), `nowEpoch()` pakai `DEMO_EPOCH_BASE + millis()`. Tanpa ini, `clockOk = false` dan pompa diblokir total.
2. **State NVS tidak dibaca/ditulis.** Tiap boot mulai bersih: tidak ada cooldown 30 menit nyangkut dari sesi sebelumnya, dan flash tidak cepat aus karena siklus 10 detik.
3. **Cek respon tanah dimatikan.** Siram 4 detik tidak akan menaikkan bacaan pot secara terukur, jadi `fault` probe tidak akan pernah nyala.
   Rail probe **tetap aktif di demo**: probe dicabut = pin mengambang dan nilainya terkunci di ~4095 selama 5 sampel -> dianggap lepas, pompa diblokir + alarm. Media kering asli tetap berderak beberapa LSB, jadi tidak ikut dianggap lepas. Untuk demo "kering", taruh probe di media kering (raw ~3000-4050), jangan dicabut.

Sisanya tetap real: relay, pompa, LCD, alarm tangki, dashboard, perintah manual.

## 2. Checklist 10 menit sebelum tampil

```
[ ] Tangki diisi > 50%  (live 20 Nov: tank_pct 0.0 / cm 14.8 -> pompa DIBLOKIR alarm)
[ ] Probe tanah DITANAM di media kering (raw 3000-4050). Jangan dicabut: pin mengambang terkunci di ~4095 -> dianggap probe lepas, pompa diblokir + alarm
[ ] Hotspot 2.4 GHz nyala, SSID + password sama dengan WIFI_SSID / WIFI_PASS di firmware
[ ] Adaptor ESP32 sendiri, TIDAK satu rail dengan pompa; baterai 18650 untuk relay+pompa terisi
[ ] LCD nyala, tampil "SIAP" atau "CD .." (kalau alamat I2C beda, LCD kosong -> cek lcd_addr di serial)
[ ] Buka https://junspace.cloud/watering/ di laptop/HP yang ikut presentasi
[ ] Serial monitor 115200 kalau mau lihat log; kalau tidak, abaikan
```

Kalau alarm bunyi mengganggu saat latihan, matikan sumber masalahnya atau tunggu jeda 20 detik — tidak ada tombol mute, alarm memang harus tetap bunyi.

## 2b. Alarm buzzer

Bunyi kalau **ada masalah**, apa pun jenisnya:

| Kondisi | Telemetri | Bunyi |
|---|---|---|
| Tangki kritis (<10%) | `alarm:1` | ya |
| Probe tanah fault / lepas | `alarm:2` | ya |
| Sensor tangki tidak terbaca | `alarm:3` | ya |
| Semua normal | `alarm:0` | diam |

Pola 3 bip pendek tiap 10 detik. Episode bunyi 20 detik (demo) / 60 detik (produksi),
jeda 20 detik / 5 menit, lalu bunyi lagi selama masalah belum beres.

Tidak ada tombol mute — alarm selalu bunyi selama masalah ada, karena mute permanen pernah
bikin buzzer mati diam-diam dan masalah tidak ketahuan. Tombol **Tes buzzer** di dashboard
mengirim `btest` (counter) ke ESP32 -> 3 bip 200 ms, hanya untuk cek hardware, tidak
mengubah alarm maupun mode pompa. Saat boot ada 2 bip pendek sebagai bukti hardware hidup.

Buzzer digerakkan `tone()` 2.7 kHz (`BUZZER_DRIVE_TONE 1`) -> bunyi untuk buzzer pasif
(piezo) maupun aktif. Kalau setelah flash tetap diam: cek wiring pin 26 ke + buzzer,
atau set `BUZZER_DRIVE_TONE 0` kalau hardware-nya buzzer aktif DC.

## 3. Timeline presentasi (3 menit)

```
0:00  Nyalakan ESP32. Serial: "[boot] Smart Watering ESP32" + "[demo] MODE DEMO AKTIF"
      -> tunjukkan board, sensor, pompa, LCD
0:15  Dashboard sudah menerima telemetry (interval 4 s). Tunjuk angka tanah + level tangki
0:25  Tarik probe dari media kering -> tanah turun < 38%
0:30  Setelah 2 bacaan kering (2 s) pompa mulai. LCD pindah ke layar pompa. Pompa nyala 0,4 s, jeda 0,8 s, ulang 3x (total 3,6 s)
0:35  Pompa mati, LCD balik ke "CD 6s" -> hitung mundur cooldown (dihitung dari pompa MATI)
0:45  Masih kering -> siklus kedua otomatis. Satu siklus = 3,6 s siram + 6 s jeda = ~9,6 s
1:00  Tekan ON di dashboard -> manual 20 s, lalu balik AUTO sendiri
1:30  Angkat sensor ultrasonik / keluarkan dari tangki -> level 0% -> setelah 3 s alarm bunyi,
      pompa DIKUNCI (bukan nyiram terus). Turunkan lagi -> alarm pulih, siklus jalan lagi
2:00  Tutup: jelaskan guard yang tetap real (tanki kosong, probe lepas, cooldown, plafon/jam)
```

Kalimat kunci yang jujur dan aman: *"durasi dan jeda di demo ini dipercepat supaya alurnya kelihatan; di pemakaian harian tinggal ganti satu define ke nilai produksi."*

## 4. Kalau ada yang gagal

| Gejala | Sebab paling sering | Fix cepat |
|---|---|---|
| Pompa tidak nyala, LCD "TANK!" | Level tangki < 10% atau sensor invalid | Isi tangki. Bypass `DEMO_REQUIRE_TANK_SENSOR` sudah DIHAPUS — pompa memang sengaja dikunci saat tangki kosong/tidak terbaca, itu perilaku benar |
| Manual ON tidak nyala | Board offline (telemetri berhenti) | Cek serial `[cmd]` — kalau tidak ada baris apa pun, board tidak poll ke server |
| Manual OFF lalu nyala sendiri | Dulu perilaku auto; sekarang OFF menahan mati sampai AUTO ditekan | Tekan AUTO kalau memang mau kembali otomatis |
| Pompa tidak nyala, dashboard `alarm: 1` | Sama seperti di atas | Cek `tstable` di latest.json: < 10 = level diam memang kosong, -1 = belum pernah terukur |
| Dashboard `alarm: 2` | Probe tanah lepas (raw >= 4085) atau fault | Tanam probe di media; `srail:1` = probe menyentuh rail |
| Dashboard `alarm: 3` | Ultrasonik tidak ada echo / jarak > 22 cm | Cek wiring TRIG/ECHO, posisi sensor, permukaan air terlalu dekat |
| Pompa tidak nyala, LCD "CD .." | Sisa cooldown dari sesi sebelum flash | Reboot board (demo tidak simpan state, jadi langsung bersih) |
| Pompa tidak nyala, tidak ada pesan | Relay tidak dapat 3V3 / baterai lemah | Cek VCC modul relay, ukur baterai |
| Dashboard kosong | Hotspot mati / SSID beda / board offline | Serial: cek `[wifi]`; dashboard tetap jalan tanpa board, data terakhir yang tampil |
| Tanah selalu 0% walau basah | Probe lepas / kabel A0 longgar | Cek `soil_raw`: 4095 = lepas, ~300-800 = basah |

## 5. Balik ke produksi

```
#define DEMO_MODE 0
```
Lalu flash ulang. Tidak ada baris lain yang perlu disentuh: semua nilai produksi ada di cabang `#else`.
