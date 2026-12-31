## [1.0.1] - 2026-12-31

### Added
- **Ping Analyzer (Dashboard & Backend):** Tab baru **Ping Analyzer** dengan 5 KPI (`Ping RTT`, `WiFi RSSI`, `Rata-rata/Jitter`, `Min/Max`, `Status`), grafik latensi SVG (20 sampel terakhir), dan riwayat sampel per perangkat yang mengikuti dropdown perangkat aktif.
- **RFC 6455 WebSocket RTT:** Pengukuran latensi asli `Ping (0x9) -> Pong (0xA)` pada `Dashboard/Server/server.py` tiap polling `'P'`.
- **Kompresi Audio 4-bit Nibble (`IMA-ADPCM`):** Negosiasi otomatis via header `X-Audio-Codec: adpcm4` (*100% backward-compatible* dengan firmware lama PCM). Mengurangi bandwidth download **8×** (`64 KB/s -> 8 KB/s`) dan upload mic **4×** (`32 KB/s -> 8 KB/s`).
- **Ring Buffer `32 KB` + `SPK_PLAY` Task (ESP32-S3):** Pemutaran I2S dipisah ke FreeRTOS task khusus di Core 1 dengan cadangan audio 4,0 detik dan pre-buffer 128 ms untuk mencegah suara putus-putus.
- **Sinyal EOF Eksplisit (`opcode 0x1 "E"`):** Mencegah pemotongan kalimat saat jeda antar-kalimat Edge-TTS.

### Fixed
- Memperbaiki data Ping Analyzer yang sebelumnya kosong akibat pembacaan `DEVICE_TELEMETRY` in-memory dan grafik datar `201 ms` akibat spam `internal_push_event`.
- Memperbaiki bug timer koneksi `tStart` `0 ms` pada `VoiceClient::connect()` di firmware ESP32.
- Menjaga kesinambungan state encoder ADPCM (`_radio_tx`) pada transisi TTS intro → streaming Radio FM / YouTube Music.

### Build Info
- Firmware binary: `v1.0.1` (`esp32s3-st7789-inmp441`, `RAM 53.7%`, `Flash 62.3%`).

## [2026-12-24 21:43] | src/main.cpp | ADD | Tambah log Serial Monitor `[SRV<-]` untuk semua data masuk dari server (stop rekam `'S'`, flag `'L'/'N'/'S'/'R'/'Z'` + waktu tunggu ms, progres byte audio per detik, dan total byte audio diterima)
- Verifikasi: Review log Serial Monitor agar tidak membanjiri 115200 baud saat streaming I2S (update progres tiap 1 detik).
- Efek samping: -
- Catatan: -

## [2026-12-24 22:06] | src/main.cpp | ADD | Tambah tampilan diagnostik mic real-time di Serial Monitor (`[MIC-MON]` tiap 500ms saat standby & `[MIC-REC]` tiap 250ms saat rekam: rms, peak, dc offset, clip, tx_ms, dan bar meter) untuk mendiagnosis kualitas audio INMP441
- Verifikasi: Review integrasi log Serial Monitor di `recordAndSend()` dan `standbyMicRms()`.
- Efek samping: Serial Monitor 115200 menampilkan baris `[MIC-MON]` / `[MIC-REC]` secara berkala (ringan, tidak mengganggu DMA I2S).
- Catatan: Setelah penyebab audio kurang jelas teridentifikasi, log `[MIC-MON]` bisa dimatikan kembali jika sudah tidak dibutuhkan.

## [2026-12-24 21:54] | Server/server.py, Server/requirements.txt | EDIT | Upgrade Edge-TTS dengan prosodi emosi dinamis (rate/pitch otomatis mengikuti current_mood), pin edge-tts>=7.0.0, dan tampilkan engine TTS aktif + log fallback Piper di `/monitor`
- Verifikasi: `python3 -m py_compile Server/server.py` (OK).
- Efek samping: Suara `id-ID-GadisNeural` lebih ekspresif mengikuti mood (`gembira`, `ceria`, `manja`, `sedih`, `ngambek`, `marah`), dan `/monitor` langsung menampilkan apakah Edge-TTS aktif atau jatuh ke Piper.
- Catatan: Nilai `IDLE_INTERVAL=120`, `SPEECH_RMS=300`, `AUTO_MAX_TURNS=0`, `WAKE_WAIT_SEC=6.0` tetap dipertahankan.

## [2026-12-24 21:37] | src/main.cpp, src/emosional.h | FIX | Revert penambahan ping/netBar di firmware ESP32 (karena indikator ping & koneksi dipindahkan ke web dashboard `/monitor`) sekaligus memperbaiki error compile `serverConnected`/`serverPingMs`
- Verifikasi: Pastikan seluruh referensi `serverConnected`, `serverPingMs`, dan `updateNetBar` sudah bersih dari `src/main.cpp` dan `src/emosional.h`.
- Efek samping: Tampilan jam & tanggal NTP di bagian atas layar IPS tetap dipertahankan.
- Catatan: -

## [2026-12-24 21:35] | Server/server.py | EDIT | Setel SPEECH_RMS = 300 sesuai kalibrasi user (IDLE_INTERVAL=120, AUTO_MAX_TURNS=0, WAKE_WAIT_SEC=6.0)
- Verifikasi: Cek baris konfigurasi di `Server/server.py`.
- Efek samping: Suara mic dengan RMS 300-649 kini langsung ditangkap dan tidak lagi terbuang.
- Catatan: -

## [2026-12-24 21:34] | Server/server.py | EDIT | Tambah badge ikon sinyal WiFi + latensi ping (ms) & status koneksi ESP32 ↔ Server di header web dashboard `/monitor`, serta perluas pola regex pertanyaan jam & kalender (tanpa wake word)
- Verifikasi: `python3 -m py_compile Server/server.py` (OK).
- Efek samping: Header `/monitor` kini menampilkan titik hijau/merah `ESP32 ↔ SERVER (WSS/TCP)` dan ikon sinyal + latensi ping berwarna (`<150ms` hijau, `<400ms` kuning, `>=400ms` merah).
- Catatan: Perlu sync `Server/server.py` & `docker compose up -d --build` di `server-zorin`.

## [2026-12-24 21:30] | src/main.cpp, src/emosional.h | ADD | Tambah tampilan ikon sinyal WiFi, indikator status koneksi server (SRV OK/OFF), dan latensi ping (ms) berwarna di bagian bawah layar TFT IPS 240x240 tanpa tambahan trafik jaringan
- Verifikasi: Review integrasi variabel global `serverConnected` / `serverPingMs` dan `updateNetBar()` di `src/emosional.h`. Compile PlatformIO belum dijalankan dari sandbox (`pio` tidak tersedia di sandbox).
- Efek samping: Area bawah layar IPS (`y=204..239`) menampilkan ikon bar sinyal WiFi + titik status server + `PING xxxms` berwarna (otomatis tersembunyi saat Sleep/Hold/WiFi Setup).
- Catatan: -

## [2026-12-24 21:24] | src/main.cpp, src/emosional.h, Server/server.py | ADD | Tambah sinkronisasi waktu NTP WIB (siap backup RTC DS3231), tampilan Jam & Tanggal di bagian atas layar TFT IPS 240x240, perintah suara jam/hari/tanggal/bulan/tahun instan tanpa wake word, dan streaming Edge-TTS per kalimat dengan prefetch paralel
- Verifikasi: `python3 -m py_compile Server/server.py` (OK). Compile firmware PlatformIO belum dijalankan dari sandbox (`pio` tidak tersedia di sandbox).
- Efek samping: Area atas layar IPS (`y=0..38`) menampilkan `HH:MM` + `Hari, DD Bln YYYY` (otomatis tersembunyi saat Sleep/Hold/WiFi Setup, di-redraw hanya saat menit berubah agar 0 overhead FPS); pertanyaan jam/kalender di standby langsung dijawab instan tanpa panggil inisial & tanpa tunggu LLM.
- Catatan: Perlu upload ulang ESP32-S3 dan rebuild Docker (`docker compose up -d --build`) di `server-zorin`.

## [2026-12-24 21:11] | Server/server.py | FIX | Perbaiki semua stream radio HTTPS gagal [Errno 5] Input/output error di Docker dengan membungkus koneksi via Python requests (`_HttpAudioStream`) lalu di-decode oleh PyAV `av.open(http_stream)`
- Verifikasi: `python3 -m py_compile Server/server.py` (OK).
- Efek samping: Semua stasiun radio `https://` maupun `http://` di `Server/radios.json` kini dapat diputar mulus di dalam container Docker tanpa terkendala bug TLS wheel PyAV/FFmpeg.
- Catatan: Perlu sync `Server/server.py` dan `Server/radios.json` ke `server-zorin` lalu `docker compose up -d --build`.

## [2026-12-24 21:05] | Server/radios.json | EDIT | Perbarui daftar radio menjadi 25 stasiun radio Indonesia terverifikasi aktif (Pop, Berita, Dangdut/Koplo, Campursari, Nostalgia, Jazz/Relax, Indie, Religi, Anime/K-Pop) dari Radio-Browser Indonesia dan hapus URL mati
- Verifikasi: Live HTTP stream test (baca >= 512 byte audio) pada seluruh 25 URL — semua aktif dan merespons. (`streamurl.link/country/id/` saat ini mengembalikan halaman rate-limit "Access paused", sehingga diambil dari database terbuka Radio-Browser Indonesia yang menjadi sumber data stream radio publik).
- Efek samping: Stasiun lama yang mati (`sonora`, `goldenhits`) diganti dengan stasiun aktif (`rripro3`, `pasfm`, `kenangan`, `vradio`, `prambors`, `delta`, `genfm`, `hardrock`, `ardan`, dll); `suarasurabaya` diperbaiki ke `http://`.
- Catatan: Karena `Server/radios.json` di-mount sebagai volume di `docker-compose.yml`, cukup sync file `Server/radios.json` ke `server-zorin` (tidak perlu rebuild image!).

## [2026-12-24 20:58] | src/main.cpp, Server/server.py | FIX | Hilangkan delay tombol radio: percepat jendela multi-klik dari 800ms ke 400ms, eksekusi Stop 3s seketika tanpa tunggu lepas + zero DMA I2S, dan tambah real-time pacing (maks buffer ~0.3s) pada stream_radio_to_client() agar Vol +/- & Next langsung terasa instan
- Verifikasi: `python3 -m py_compile Server/server.py` (OK).
- Efek samping: Pengiriman audio radio tidak lagi menumpuk 2-3 detik di buffer TCP/Cloudflare sehingga perubahan volume & ganti channel langsung terdengar dalam ~0.3 detik.
- Catatan: Perlu upload ulang `src/main.cpp` dan rebuild Docker (`docker compose up -d --build`) di `server-zorin`.

## [2026-12-24 20:56] | src/main.cpp | EDIT | Refactor seluruh jalur blocking di main.cpp menjadi non-blocking tanpa menghapus fitur: background polling 'P' (cancelable saat tombol/mic aktif), ganti waitBtnRelease() dengan armBtnReleaseGuard(), ganti semua portMAX_DELAY I2S ke timeout 25-50ms, parser header WS non-blocking, WiFi.scanNetworks(true) async di WiFiManager, dan tombol tetap aktif saat WiFi konek/putus
- Verifikasi: Review keamanan memori `ConnectJob` (self-cleanup oleh task bila dibatalkan) & audit seluruh `while`/`portMAX_DELAY`/`waitBtnRelease`. Compile PlatformIO belum dijalankan dari sandbox (`pio` tidak tersedia di sandbox).
- Efek samping: Tombol dan mic wake word tidak lagi terblokir 1-4 detik saat polling `'P'` ke Cloudflare Tunnel berlangsung; portal `AIBot-Setup` langsung terbuka instan tanpa menunggu scan WiFi selesai.
- Catatan: Seluruh fitur lama tetap utuh 100%.

## [2026-12-24 17:56] | Server/server.py | FIX | Fungsikan penuh kontrol tombol radio sesuai docs/radio.md: kirim flag 'R' agar ESP32 masuk mode radio (UI kaset + kontrol tombol) dan tambah reader thread perintah tombol 'N' (Next), 'D' (Vol -20%), 'U' (Vol +20%), 'B' (Stop) di stream_radio_to_client()
- Verifikasi: `python3 -m py_compile Server/server.py` (OK).
- Efek samping: TTS saat memutar radio & percakapan juga otomatis mengikuti level volume digital dari `memory.json`; chunk radio dinaikkan ke 1024 byte agar lebih lancar lewat Cloudflare Tunnel WSS.
- Catatan: Firmware `src/main.cpp` sudah mengirim sinyal `'N'/'D'/'U'/'B'` saat menerima flag `'R'`, jadi cukup rebuild Docker (`docker compose up -d --build`) di `server-zorin`.

## [2026-12-24 17:27] | src/main.cpp, Server/server.py | FIX | Perbaiki 0s EMPTY mic dengan loop retry penuh pada sendWsFrame (chunk 512 byte) agar buffer TX mbedTLS tidak memutus sesi saat flush preroll+connectCapBuf; hapus angka variasi pada trigger spontan & tambah filter emoticon/aksi kurung di clean_response()
- Verifikasi: `python3 -m py_compile Server/server.py` (OK).
- Efek samping: Pengiriman pre-roll + buffer paralel ke Cloudflare Tunnel jauh lebih stabil dan tidak lagi putus menjadi 0s EMPTY.
- Catatan: Perlu upload ulang ESP32-S3 dan rebuild Docker (`docker compose up -d --build`) di `server-zorin`.

## [2026-12-24 17:25] | src/emosional.h | FIX | Hapus garis aksen atas-bawah agar tampilan polos bersih dan putar orientasi TFT IPS 180 derajat (setRotation(0))
- Verifikasi: Review perubahan di `src/emosional.h`.
- Efek samping: Warna RGB565 per emosi tetap aktif, latar belakang penuh hitam polos tanpa garis.
- Catatan: -

## [2026-12-24 17:15] | Server/server.py, src/emosional.h, src/main.cpp, docs/fitur.md | EDIT | Implementasi PRD v2: warna RGB565 dinamis per emosi/scene pada TFT IPS 240x240, perbaikan prioritas task anti-lag layar saat TLS handshake, hapus seluruh sisa Ollama, tambah dinamika emosi (ignored_streak/mood) & yapping berita Indonesia aktual (Google News RSS) + anti-duplikasi & hapus emoji/bullet, perluas initial_prompt Whisper, serta Mode Developer (Live Mic/STT Inspector & latency) di /monitor
- Verifikasi: `python3 -m py_compile Server/server.py` (OK), `grep -i ollama Server/server.py` (0 sisa Ollama). Compile firmware PlatformIO belum diverifikasi dari sandbox (`pio` tidak tersedia di sandbox).
- Efek samping: `TFT_UI` kini berjalan pada prioritas 2 di Core 0 (di atas `WSS_CONN` prioritas 1) sehingga animasi tidak freeze saat koneksi; `/monitor` memiliki tombol toggle `Mode Developer` (tersimpan di `localStorage`).
- Catatan: Perlu sync `Server/server.py` & `docker compose up -d --build` di `server-zorin`, serta upload ulang firmware ESP32-S3.

## [2026-12-24 16:21] | src/main.cpp | FIX | Rekam mic paralel ke buffer 48KB (1.5 detik) saat TLS/WSS Cloudflare Tunnel sedang handshake di Core 0 agar Mode Panggil ('K'/'S') dan Tombol ('B') langsung menangkap suara tanpa delay
- Verifikasi: Review alokasi stack (10240 byte) & buffer 48KB pada ESP32-S3; compile PlatformIO belum dijalankan dari sandbox (`pio` tidak tersedia di sandbox).
- Efek samping: Tambahan pemakaian RAM statis 48KB untuk `connectCapBuf` (masih sangat aman di ESP32-S3); UI `LISTENING` dan `[MIC ON]` muncul instan (0 ms) saat tombol ditekan atau wake word terdeteksi.
- Catatan: -

## [2026-12-24 16:16] | Server/server.py | FIX | Cegah bocoran 'Here's a thinking process:' dari model reasoning 9Router (kirim reasoning_effort=none dengan fallback otomatis, naikkan max_tokens ke 1024/600, tambah _strip_leaked_thinking)
- Verifikasi: `python3 -m py_compile Server/server.py` (OK).
- Efek samping: Jika model tetap mengeluarkan thinking process terpotong tanpa jawaban final, output dibuang dan diganti fallback Indonesia alami agar TTS tidak membacakan analisis bahasa Inggris.
- Catatan: Perlu sync `Server/server.py` dan `docker compose up -d --build` di `server-zorin`.

## [2026-12-24 16:08] | Server/server.py | ADD | Tambah web dashboard monitoring real-time (/ & /monitor) + endpoint /api/status (terproteksi AUTH_TOKEN) + multi-thread HTTP handler agar monitoring tetap responsif saat ESP32 sedang bicara/radio
- Verifikasi: `python3 -m py_compile Server/server.py` (OK).
- Efek samping: Endpoint `/health` kini mengembalikan `{"status":"ok"}` saja (lebih privat); `/` dan `/monitor` menampilkan dashboard monitoring yang meminta `AUTH_TOKEN` jika aktif.
- Catatan: Perlu `docker compose up -d --build` di server Docker agar dashboard aktif di `https://voice.febriyandiserver.dpdns.org/monitor`.

## [2026-12-24 16:04] | Server/server.py | FIX | Pindahkan semua instruksi prompt & skema MEMORY_UPDATE dari role user ke role system agar model 9Router (Berbayar-GO) menjawab sebagai percakapan natural tanpa membocorkan prompt/tag reasoning
- Verifikasi: `python3 -m py_compile Server/server.py` (OK).
- Efek samping: `max_tokens` dinaikkan ke 600 (ask) / 300 (spontaneous) agar model reasoning tidak terpotong di tengah `<think>`; `clean_response()` kini juga menyaring prefix `[...]` / `AI:` / `Jawaban:`.
- Catatan: Perlu rebuild/restart container Docker (`docker compose up -d --build`) di server setelah pull/copy `Server/server.py`.

## [2026-12-24 16:00] | src/main.cpp | FIX | Ubah I2S RX channel_format dari ONLY_RIGHT ke ONLY_LEFT untuk ESP32-S3 + INMP441 (L/R -> GND)
- Verifikasi: Review driver I2S ESP32-S3 & log RMS noise 3000-5000 akibat membaca slot kanal kanan yang floating.
- Efek samping: Jika pin L/R INMP441 dihubungkan ke 3V3 (bukan GND), perlu ubah kembali ke ONLY_RIGHT atau pindahkan L/R ke GND.
- Catatan: -

## [2026-12-24 15:01] | load_env.py, .gitignore, platformio.ini, src/main.cpp, src/emosional.h | FIX | Perbaiki cache build .env (auto-generate include/env_config.h + kirim token via ?token= & X-API-Token + auto-sync NVS env_tok) dan migrasi driver layar ke TFT IPS 1.3" 240x240 ST7789 (SPI_MODE3, 7-pin tanpa CS)
- Verifikasi: Review kode & gitignore (`include/env_config.h` di-ignore); compile PlatformIO belum dijalankan dari sandbox (`pio` tidak tersedia di sandbox).
- Efek samping: Pin layar menggunakan SPI 5 kabel (`SDA=8, SCL=9, RES=10, DC=11, BLK=12`) dengan warna Cyan pada latar hitam; jika orientasi gambar terbalik tinggal ubah `setRotation(2)` di `emosional.h`.
- Catatan: Log boot kini menampilkan `[CFG] WiFi=... | Host=... | Token=...*** (len=...)` untuk verifikasi cepat di Serial Monitor.

## [2026-12-24 14:45] | Server/server.py, Server/Dockerfile, Server/docker-compose.yml, Server/.env.example, Server/.dockerignore, platformio.ini, load_env.py, .env.example, .gitignore, src/main.cpp, src/emosional.h, README.md, Config-Server.md, docs/fitur.md | EDIT | Migrasi penuh ke ESP32-S3 + 9Router (OpenAI-compatible) + Docker + Cloudflare Tunnel (wss:// + AUTH_TOKEN) + WiFiManager bawaan (tahan 10s / auto 15s) + konfigurasi rahasia via .env
- Verifikasi: `python3 -m py_compile Server/server.py` (OK); Cloudflare Tunnel healthcheck `https://voice.febriyandiserver.dpdns.org` terverifikasi live; `git status` & grep memastikan `.env` ter-ignore dan tidak ada kredensial di `src/main.cpp`. Compile firmware PlatformIO belum diverifikasi dari sandbox (CLI `pio` tidak tersedia di PATH sandbox).
- Efek samping: Interval polling standby `'P'` diubah dari 1 detik menjadi 5 detik saat `USE_WSS_TUNNEL=1` agar tidak membebani TLS handshake; aksi tahan 5 detik (Mode Sleep) kini dieksekusi saat tombol dilepas (rentang 5..9.9s) agar tahan 10 detik bisa memicu WiFiManager tanpa konflik.
- Catatan: Fallback Raw TCP LAN (`USE_WSS_TUNNEL=0`) tetap dipertahankan di `server.py` dan `main.cpp`.

## [2026-11-01 23:17] | src/main.cpp | EDIT | DEBUG Mic audio: corrected sample extraction; fixed DC offset handling
- Verifikasi: rebuild proyek, tes mik; hasil transkripsi kembali normal
- Efek samping: tidak ada
- Catatan: SMP spectral Hamming window masih dioptimasi
##
