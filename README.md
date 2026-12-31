# Dokumentasi Proyek Voice AI Assistant (ESP32 + Homelab Server)

Proyek ini adalah sistem asisten suara pintar interaktif berbasis **ESP32** yang terhubung ke server lokal/homelab melalui jaringan WiFi. Asisten memiliki kepribadian ekspresif, dapat diajak mengobrol dua arah secara otomatis (*Auto-Mic*), menyapa saat baru menyala, mengingatkan waktu setiap pergantian jam pas (`xx:00`), serta mengajak ngobrol sendiri setiap 30 detik saat dalam kondisi *standby*.

---
# Konfigurasi untuk server nya [Config Server](Config-Server.md)

## 1. Daftar Modul & Komponen (Hardware)

1. **Mikrokontroler:** ESP32-S3 DevKitC-1 (44-pin, WiFi 2.4 GHz; gunakan port USB-C **`UART`/`COM`** untuk upload & Serial Monitor)
2. **Modul Mikrofon:** INMP441 (Omnidirectional I2S MEMS Microphone)
3. **Modul Amplifier:** MAX98357A (I2S 3W Class D Amplifier)
4. **Speaker:** Speaker Pasif 4 Ohm / 8 Ohm (3W - 5W)
5. **Display:** OLED 0.96" SSD1306 (I2C, alamat `0x3C`)
6. **Input Manual:** Push Button / Touch Sensor (TTP223) — auto-kalibrasi aktif-LOW/HIGH saat booting

---

## 2. Konfigurasi Pin ESP32-S3 (Wiring Diagram)

Sistem ini menggunakan satu bus **I2S (`I2S_NUM_0`)** yang bergantian antara mode rekam (*RX* dari INMP441) dan mode putar suara (*TX* ke MAX98357A). Pin dipilih khusus agar aman di **ESP32-S3** (menghindari pin internal Flash/PSRAM `26–37`, USB `19–20`, dan pin strapping):

### A. Modul Speaker Amplifier (MAX98357A -> ESP32-S3)
| Pin MAX98357A | Pin ESP32-S3 | Keterangan |
| :--- | :--- | :--- |
| **VIN** | **5V** *(atau **3V3**)* | Gunakan `5V` (pastikan pad jumper `IN-OUT` di board aktif), atau `3V3` untuk volume sedang |
| **GND** | **GND** | Ground |
| **BCLK** | **GPIO 42** | Bit Clock I2S TX (`PIN_I2S_BCLK`) |
| **LRC / WS** | **GPIO 41** | Left/Right Word Select I2S TX (`PIN_I2S_WS`) |
| **DIN** | **GPIO 40** | Data Input Audio I2S TX (`PIN_I2S_DOUT`) |
| **GAIN / SD** | *Kosongkan* | Biarkan *floating* (jangan hubungkan `SD` ke GND) |

### B. Modul Mikrofon (INMP441 -> ESP32-S3)
| Pin INMP441 | Pin ESP32-S3 | Keterangan |
| :--- | :--- | :--- |
| **VDD** | **3V3** | **WAJIB 3.3V** (Jangan dihubungkan ke 5V!) |
| **GND** | **GND** | Ground |
| **L/R** | **GND** | Pilih kanal (jika mic hening saat tes, pindahkan ke `3V3` atau sesuaikan `channel_format` di `main.cpp`) |
| **SCK** | **GPIO 5** | Serial Clock I2S RX (`PIN_MIC_SCK`) |
| **WS** | **GPIO 6** | Word Select I2S RX (`PIN_MIC_WS`) |
| **SD** | **GPIO 7** | Serial Data Output I2S RX (`PIN_MIC_SD`) |

### C. Tombol Touch Sensor TTP223 / Push Button (Manual Trigger & WiFiManager)
| Pin TTP223 | Pin ESP32-S3 | Keterangan |
| :--- | :--- | :--- |
| **VCC** | **3V3** | **Wajib 3.3V** untuk modul Touch TTP223 agar LED & sensor menyala |
| **GND** | **GND** | Ground |
| **I/O** | **GPIO 4** | Auto-kalibrasi aktif-HIGH/LOW (`PIN_BTN`) |

### D. Display TFT IPS 1.3" 240×240 ST7789 (7-Pin SPI Tanpa CS)
| Pin LCD IPS | Pin ESP32-S3 | Keterangan |
| :--- | :--- | :--- |
| **GND** | **GND** | Ground |
| **VCC** | **3V3** | **Wajib 3.3V** (GPIO ESP32-S3 tidak toleran 5V) |
| **SCL** | **GPIO 9** | `PIN_LCD_SCL` (SCLK) |
| **SDA** | **GPIO 8** | `PIN_LCD_SDA` (MOSI) |
| **RES** | **GPIO 10** | `PIN_LCD_RES` (Reset) |
| **DC** | **GPIO 11** | `PIN_LCD_DC` (Data/Command) |
| **BLK** | **GPIO 12** | `PIN_LCD_BLK` (Backlight, mati otomatis saat Mode Sleep) |

Alamat I2C `0x3C` (`OLED_ADDR`). Kalau layar tidak terdeteksi, firmware hanya menulis `[ERR] OLED tidak terdeteksi` di Serial dan lanjut tanpa layar.

---

## 3. Pengaturan & Build Firmware (`src/main.cpp` + `.env`)

Kode firmware menggunakan **VS Code + PlatformIO** dengan target board **`esp32-s3-devkitc-1`**:

```text
platformio.ini      # board esp32-s3-devkitc-1, library, hook pre:load_env.py
load_env.py         # membaca file .env saat build agar rahasia tidak masuk ke main.cpp
.env.example        # template konfigurasi aman untuk GitHub (copy ke .env)
src/main.cpp        # firmware utama (WSS Cloudflare Tunnel + WiFiManager + I2S)
src/emosional.h     # animasi emosional OLED + layar progres tombol & WiFi Setup
```

### Langkah Konfigurasi Aman (`.env`)
Agar password WiFi, domain Cloudflare Tunnel, dan token API tidak ikut ter-push ke GitHub, simpan semua kredensial di file `.env` (sudah di-ignore di `.gitignore`):

```bash
cp .env.example .env
# Edit .env: isi WIFI_SSID (wajib 2.4 GHz), WIFI_PASS, SERVER_HOST, dan SERVER_TOKEN
pio run                 # build
pio run -t upload       # upload ke ESP32-S3 (colok ke port USB-C UART/COM)
pio device monitor      # Serial Monitor 115200
```

> **Catatan Koneksi Cloudflare Tunnel (`wss://`) & WiFiManager:**
> - Secara default `#define USE_WSS_TUNNEL 1` aktif: ESP32-S3 terhubung ke server melalui **WebSocket TLS (`wss://<SERVER_HOST>:443`)** dengan header **`X-API-Token`** sehingga bisa diakses dari jaringan mana pun tanpa IP private.
> - **WiFiManager Bawaan (`AIBot-Setup`):** Tahan tombol/touch selama **10 detik** (atau otomatis terbuka jika gagal konek WiFi 15 detik saat boot). Hubungkan HP ke WiFi `AIBot-Setup`, buka `http://192.168.4.1`, pilih WiFi 2.4 GHz, isi password/host/token, lalu klik **Simpan & Restart** (tersimpan permanen di memori NVS ESP32).

---

## 4. Alur Kerja & Skema Tombol

| Aksi Tombol / Touch | Fungsi |
| :--- | :--- |
| **Tap singkat (< 0.8 dtk)** | Bicara manual (`'B'`) / hentikan sesi |
| **Tahan 3 – 4.9 detik** *(lepas)* | Toggle **Auto-Prompt** ON/OFF |
| **Tahan 5 – 9.9 detik** *(lepas)* | Toggle **Mode Modem-Sleep** ON/OFF |
| **Tahan 10 detik** | Buka **WiFiManager Setup Portal (`AIBot-Setup`)** |

1. **Saat Baru Menyala (Booting):**
   * Pastikan `server.py` di PC sudah berjalan terlebih dahulu.
   * Nyalakan ESP32. Setelah terhubung ke WiFi, ESP32 otomatis mengirim sinyal `'W'` dan speaker akan menyapa: *"Halo, aku udah siap nemenin kamu. Kalau butuh ngobrol, tekan tombol untuk komunikasi ya."*
2. **Mengajak Ngobrol Manual:**
   * Tekan tombol pada **GPIO 4** (atau ketik karakter apa saja lalu Enter di Serial Monitor `pio device monitor`).
   * Saat muncul status `[MIC ON] Silakan bicara...`, langsung bicara ke mikrofon.
   * Berhenti bicara sejenak (~0.6 detik), server otomatis mendeteksi keheningan dan memproses jawaban.
3. **Fitur Auto-Mic (Percakapan Dua Arah Tanpa Tombol):**
   * Setiap kali AI selesai menjawab dan kalimatnya mengandung pertanyaan (flag `'L'`), kamu **tidak perlu menekan tombol lagi**.
   * Tunggu hingga speaker selesai bicara (`[SPEAKER OFF]`), maka mikrofon akan otomatis menyala kembali (`[MIC ON]`).
   * Jika kamu tidak ingin menjawab lagi, cukup diam saja sampai *mic* mati sendiri, lalu sistem akan kembali ke mode *Standby*.
   4.  **Mode Panggil (Wake Word "sayang"):**
     * Saat *standby*, AI secara aktif memantau suara lewat mic (deteksi volume/RMS). Ucapkan kata **"sayang"** (bisa juga "sayank" atau "sa yang") untuk memanggil AI tanpa menyentuh tombol.
     * Kata "saya" **tidak** akan memicu (contoh: "saya mau makan" tidak akan memanggil AI).
     * Jika kata panggil terdeteksi, AI akan menjawab, lalu menyempatkan bertanya sekali: *"Ada yang perlu dibantu lagi?"*
     * Jawab "ya" untuk satu giliran tambahan, atau "tidak/udah" untuk mengakhiri sesi dan kembali *standby*.
   5.  **Fitur Sapaan Otomatis (Standby 30 Detik & Jam Pas):**
     * Saat kondisi hening (*Standby*), biarkan perangkat menyala tanpa menekan tombol.
     * Setelah 30 detik hening penuh sejak interaksi terakhir, AI akan otomatis bicara sendiri sesuai *mood* acak (manja, lapar, sedih, bernyanyi, atau bertanya kabar) dan langsung menyalakan mikrofon untuk mendengar jawabanmu.
     * Setiap pergantian jam tepat di menit `:00` (misal 04:00, 05:00, 13:00), AI akan otomatis memberi tahu waktu saat ini.

---

## 5. Troubleshooting Hardware (Masalah Umum)

* **Tertulis `[ERR] Tidak bisa konek ke server` di Serial Monitor:**
  * Pastikan `server.py` sudah dijalankan di PC.
  * Cek IP PC dengan perintah `ip a` atau `hostname -I` di terminal Linux, pastikan sama dengan `SERVER_IP` di kode ESP32.
  * Pastikan ESP32 dan PC berada di jaringan WiFi/subnet yang sama.
* **Suara kita tidak terdeteksi / Mic selalu merekam sampai 10 detik penuh:**
  * Cek kabel pin **L/R** pada modul INMP441, pastikan terhubung ke **GND**.
  * Cek nilai `rms=...` di terminal server saat kamu diam dan bicara, lalu sesuaikan angka `SPEECH_RMS` di `server.py`.
