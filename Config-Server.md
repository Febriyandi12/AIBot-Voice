# Dokumentasi Setup & Penggunaan Server (`server.py`)

Dokumen ini berisi panduan langkah demi langkah untuk menyiapkan lingkungan Python, menjalankan `server.py`, serta mengatur parameter sensitivitas mikrofon dan kepribadian AI agar berjalan lancar tanpa *error*.

---

## 1. Struktur Folder Proyek

Pastikan di dalam folder proyek kamu (misalnya `~/Documents/LLM/`) terdapat file dan folder berikut:
```text
~/Documents/LLM/
├── venv/                                   # Folder Python Virtual Environment
├── voices/
│   ├── id_ID-news_tts-medium.onnx          # Model suara Bahasa Indonesia Piper TTS
│   └── id_ID-news_tts-medium.onnx.json     # Konfigurasi model suara Piper TTS
└── server.py                               # Script utama server Voice AI
```

---

## 2. Instalasi Awal (Jika Pindah PC / Install Ulang)

Jika kamu baru pertama kali mengatur server di PC baru, jalankan perintah berikut di terminal:

```bash
# 1. Masuk ke direktori proyek
cd ~/Documents/LLM

# 2. Buat virtual environment (venv)
python3 -m venv venv

# 3. Aktifkan venv
source venv/bin/activate

# 4. Install semua library yang dibutuhkan di dalam venv
pip install --upgrade pip
pip install -r requirements.txt
# Atau manual: pip install numpy requests faster-whisper piper-tts edge-tts av
```

---

## 3. Menjalankan Server dengan Docker + 9Router + Cloudflare Tunnel (Direkomendasikan)

Server sudah mendukung **Docker Compose**, endpoint **9Router / OpenAI-compatible API**, serta **Cloudflare Tunnel (`wss://`)** dengan autentikasi token.

### A. Konfigurasi `Server/.env`
```bash
cd Server
cp .env.example .env
nano .env
```
Variabel penting di `Server/.env`:
- `AI_API_URL`: Endpoint OpenAI-compatible 9Router (contoh: `http://10.20.30.13:20129/v1/chat/completions`)
- `AI_API_KEY`: API Key dari dashboard 9Router (`sk-...`)
- `AI_MODEL`: Nama model / combo di 9Router (contoh: `Berbayar-GO`)
- `AUTH_TOKEN`: Token rahasia untuk mengamankan koneksi WebSocket ESP32 (`X-API-Token`, wajib sama dengan `SERVER_TOKEN` di `.env` firmware)
- `TZ`: `Asia/Jakarta` (agar jadwal reminder dan pengumuman jam `xx:00` akurat)

### B. Build & Jalankan Container Docker
```bash
docker compose up -d --build
docker compose logs -f
```
Pastikan pada log startup muncul `WS Auth : AKTIF`. Volume persisten otomatis menyimpan `memory.json`, `radios.json`, dan cache model Whisper (`whisper-cache`).

### C. Routing di Cloudflare Tunnel
Tambahkan **Published Application** pada tunnel kamu:
- **Hostname:** `voice.domainkamu.com`
- **Service:** `http://<IP-DOCKER>:8765`
- **Verifikasi:** Buka `https://voice.domainkamu.com/health` di browser — jika aktif akan menampilkan JSON status `{"status": "ok", ...}`.

---

## 3B. Cara Menjalankan Server Secara Lokal (Tanpa Docker / `venv`)

Jika menjalankan langsung di terminal Linux tanpa Docker:

```bash
cd Server
source venv/bin/activate
export AI_API_URL="http://10.20.30.13:20129/v1/chat/completions"
export AI_API_KEY="sk-api-key-9router-kamu"
export AI_MODEL="Berbayar-GO"
export AUTH_TOKEN="token-rahasia-kamu"
python3 server.py
```

---

## 4. Kalibrasi & Pengaturan Parameter Penting di `server.py`

Jika kondisi ruangan berubah (misal ada suara kipas angin/AC yang bising) atau kamu ingin mengubah kecepatan waktu tunggu, ubah variabel di bagian atas `server.py`:

### A. Mengatur Sensitivitas Mikrofon (`SPEECH_RMS`)
```python
SPEECH_RMS = 300     # Ambang batas suara bicara vs hening
SILENCE_WIN = 6      # 6 x 100 ms (0.6 detik) hening = dianggap selesai bicara
```
* **Cara Kalibrasi:** Perhatikan tulisan `rms=  xxx` di terminal saat `[MIC ON]` aktif tapi kamu sedang **diam**.
* Jika saat kamu diam angkanya sekitar `180 - 200`, maka pasang `SPEECH_RMS = 300` (sekitar 100 poin di atas angka *noise* ruangan).
* **Jika terlalu kecil** (di bawah angka *noise* ruangan): Server akan mengira kamu terus bicara dan baru berhenti setelah batas 10 detik (`MAX_SEC`) habis.
* **Jika terlalu besar** (misal `1000`): Suara bicaramu tidak akan dianggap sebagai bicara oleh server.

### B. Mengatur Waktu Sapaan Standby (`IDLE_INTERVAL`)
```python
IDLE_INTERVAL = 30   # Waktu tunggu hening (dalam detik) sebelum AI bicara sendiri
```
* Ubah angka `30` sesuai keinginan (misal `60` untuk 1 menit sekali, atau `30` untuk 30 detik sekali).
* Saat sedang *Standby*, terminal akan menampilkan hitung mundur: `[Standby] Ngomong otomatis dalam xx detik...`.

### C. Mengubah Kepribadian & Mood Asisten
* **Karakter Utama:** Ubah teks di variabel `SYSTEM = (...)` untuk mengganti gaya bahasa dasar.
* **Mood Spontan 30 Detik:** Tambahkan atau ubah daftar di dalam `IDLE_MOODS`:
  * Formatnya adalah `("Instruksi emosi/topik", True/False)`.
  * Nilai `True` di belakang berarti setelah AI selesai bicara, **mikrofon ESP32 akan otomatis menyala** untuk mendengarkan jawabanmu.
  * Nilai `False` berarti AI hanya bergumam/bernyanyi sendiri tanpa menyalakan mikrofon setelahnya.

### D. Konfigurasi Suara (TTS Engine)
Server mendukung dua mesin TTS dengan deteksi otomatis:
1. **Edge-TTS (`id-ID-GadisNeural`) [Default]:**
   * Menghasilkan suara perempuan muda Indonesia alami, intonasi lisan luwes dan ekspresif (bukan robot).
   * Membutuhkan koneksi internet pada server PC (gratis, tanpa API key).
2. **Piper TTS (`id_ID-news_tts-medium.onnx`) [Fallback]:**
   * Mode offline lokal di RAM. Otomatis dipakai jika koneksi internet terputus atau paket `edge-tts` belum terpasang.
* Konfigurasi di `server.py` atau environment variable:
  ```bash
  export TTS_ENGINE="edge"            # "edge" (suara cewek natural) atau "piper" (offline lokal)
  export EDGE_TTS_VOICE="id-ID-GadisNeural" # Suara perempuan alternatif: "id-ID-SitiNeural"
  ```

---

## 5. Protokol Komunikasi Dual-Mode (WebSocket `wss://` & Raw TCP)

Server di port **`8765`** otomatis mendeteksi jenis koneksi yang masuk:
* **WebSocket RFC 6455 (via Cloudflare Tunnel `wss://` port 443):** Memeriksa token `AUTH_TOKEN` dari header `X-API-Token` / `Authorization: Bearer` / query `?token=`. Jika tidak valid, koneksi ditolak dengan `401 Unauthorized`.
* **HTTP Healthcheck (`GET /` atau `GET /health`):** Mengembalikan JSON status untuk Docker healthcheck dan verifikasi tunnel.
* **Raw TCP (LAN Lokal):** Tetap didukung untuk koneksi langsung tanpa tunnel (`USE_WSS_TUNNEL = 0`).
* **Kode dari ESP32 ke Server:**
  * `'W'` (*Welcome*): Dikirim saat ESP32 baru selesai *booting*, direspon dengan sapaan selamat datang.
  * `'B'` (*Button*): Dikirim saat tombol ditekan untuk memulai rekam suara.
  * `'K'` / `'S'` (*Wake Word* / *Sleep Wake*): Mengirim pre-roll mic saat terdeteksi suara di atas ambang RMS.
  * `'P'` (*Poll*): Dikirim berkala (tiap 5 detik via WSS / 1 detik via LAN) untuk mengecek reminder, jam pas (`xx:00`), dan jadwal idle.
* **Kode dari Server ke ESP32:**
  * `'S'` (*Stop Recording* / *Enter Sleep*): Berhenti rekam atau perintah masuk Modem-Sleep.
  * `'Z'` (*Zzz / Standby*): Belum ada aksi/suara.
  * `'L'` + Data Audio (*Listen*): Putar suara AI, lalu **otomatis menyalakan mic** setelah selesai.
  * `'N'` + Data Audio (*No-Listen*): Putar suara AI, lalu kembali ke *Standby*.
  * `'R'` + Data Audio (*Radio*): Mode streaming radio internet.

---

## 6. Fitur Memori Persisten Otonom (`memory.json`) & Aturan Panggilan

Server dilengkapi memori persisten di file `Server/memory.json` berbasis **Dual-Layer Cognitive Processing**:
1. **Lapisan 1 (Safety-Net Heuristik Cepat):** Menangkap instruksi lisan fleksibel langsung di server sebelum LLM berjalan (termasuk toleransi typo fonetik STT Whisper seperti *"tuanya"*, *"Tuhan"*, *"pengen gil"*).
2. **Lapisan 2 (Ekstraksi Kognitif Otonom LLM):** Model Ollama menganalisis maksud ucapan user secara bebas, mengekstrak blok terstruktur `<<<MEMORY_UPDATE>>>`, memperbarui `memory.json`, lalu menjawab secara natural tanpa template kaku.

### A. Format `memory.json`
```json
{
  "user_name": "Febri",
  "call_sign": "Febri",
  "forbid_tuan": true,
  "custom_suffix": "bos",
  "custom_wake_reply": "Iya Febri ada apa, ada yang bisa Bymax bantu?",
  "facts": [
    "alamat rumah di Bandung",
    "suka kopi tubruk"
  ],
  "reminders": [
    {
      "time": "15:59",
      "task": "mandi",
      "date": "2026-11-01",
      "notified": false
    }
  ]
}
```

### B. Perintah Suara & Pengenalan Fleksibel
* **Pengenalan Nama & Larangan "Tuan":**
  * Ucapan: *"Tolong ingat namanya, ya itu Febri"*, *"namaku Febri"*, *"nama saya Budi"*, *"kenalin aku Andi"*
  * Efek: Bot mengingat nama. **MUTLAK DILARANG memanggil "Tuan"** begitu nama user sudah dikenalkan atau dilarang.
* **Toleransi Typo STT Lisan:**
  * Ucapan: *"Jadi jangan panggil tuanya"*, *"Baymax, jangan panggil Tuhan, panggil namah saja"*, *"Ingat dalam memori mu, jangan pengen gil tuan"*
  * Efek: Otomatis mengaktifkan flag `forbid_tuan = true` dan menghentikan sapaan "Tuan" di seluruh titik sistem.
* **Jadwal Pengingat Aktif (Active Reminder Scheduler) & Toleransi Typo Waktu:**
  * Ucapan: *"Baymax ingatkan saya jam 15.5.9 untuk melakukan mandi"*, *"ingatkan aku jam 16:30 jemput adik"*, *"ingatkan 10 menit lagi matikan kompor"*
  * Efek: Otomatis memetakan format waktu typo Whisper (`15.5.9` -> `15:59`) atau durasi relatif ("N menit lagi") ke skema aktif `reminders`. Saat menit tiba, server polling memprioritaskan peringatan ini di atas sapaan lainnya.
* **Penutupan Sesi Toleran Typo Fonetik Whisper:**
  * Ucapan: *"Hentikan saya sih ini"*, *"Hentikan CSE ini"*, *"Matikan sesi ini"*, *"sesion mati"*, *"stop ngobrol"*
  * Efek: Otomatis mengakhiri sesi percakapan tanpa bingung atau bertanya kaku.
* **Kustomisasi Respon Saat Dipanggil (Wake Reply):**
  * Ucapan: *"kalau saya panggil jangan jawab iya tuan, tapi iya febri ada apa, ada yang bisa Bymax bantu"*
  * Efek: Menyimpan teks ke `custom_wake_reply` dan digunakan setiap kali kata panggil Bymax diucapkan.
* **Panggilan Bebas / Santai & Imbuhan Akhir:**
  * Ucapan: *"panggil aku bro"*, *"kasih imbuhan di akhir kalimat dengan bos"*, *"pakai imbuhan dong ah"*
  * Efek: Bot hanya boleh memanggil sebutan santai (*bro*, *bos*, dll) dan imbuhan jika **secara eksplisit diminta user dan tersimpan di memori**.
* **Catatan / Fakta Bebas:**
  * Ucapan: *"ingat alamat rumah saya di Bandung jalan merdeka nomor 5"*
  * Efek: Disimpan ke daftar `facts` dan disuntikkan ke konteks percakapan.
* **Reset Memori:**
  * Ucapan: *"hapus semua memori"*, *"reset memori"*

---

## 7. Troubleshooting Server Python

1. **`ModuleNotFoundError: No module named 'faster_whisper'`:**
   * Kamu lupa menjalankan `source venv/bin/activate` sebelum mengeksekusi `python3 server.py`.
2. **`[WSS-ERR] Handshake gagal: HTTP/1.1 401 Unauthorized`:**
   * Nilai `SERVER_TOKEN` di `.env` firmware (atau di portal WiFiManager) tidak sama dengan `AUTH_TOKEN` di `Server/.env` Docker.
3. **`[WARN] AI ask gagal` / error autentikasi 9Router:**
   * Pastikan `AI_API_URL`, `AI_API_KEY`, dan `AI_MODEL` di `Server/.env` sudah benar dan server Docker dapat menjangkau endpoint 9Router.
3. **`IndentationError: unexpected indent`:**
   * Di Python, kesejajaran spasi di awal baris sangat ketat. Pastikan setiap blok di dalam `if`, `elif`, dan `else` menjorok tepat kelipatan 4 spasi dan tidak tercampur dengan karakter *Tab*.
4. **`OSError: [Errno 98] Address already in use`:**
   * Ada proses `server.py` sebelumnya yang masih berjalan di latar belakang. Matikan dengan menekan `Ctrl + C` atau jalankan `pkill -f server.py` di terminal, lalu jalankan ulang.