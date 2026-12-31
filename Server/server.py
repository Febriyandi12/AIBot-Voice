import os, sys, socket, json, subprocess, re, time, random, asyncio, io, hashlib, base64, struct, threading
import xml.etree.ElementTree as ET
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timedelta
from urllib.parse import urlparse, parse_qs
import numpy as np
import requests
from faster_whisper import WhisperModel
from piper import PiperVoice, SynthesisConfig
try:
    import edge_tts
    import av
    HAS_EDGE_TTS = True
except ImportError:
    HAS_EDGE_TTS = False

BASE_DIR = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else os.getcwd()
sys.path.insert(0, BASE_DIR)
from idle_moods import IDLE_MOODS

PORT = int(os.environ.get("PORT", "8765"))
_raw_api_url = os.environ.get("AI_API_URL", "http://10.20.30.13:20129/v1/chat/completions").strip().rstrip("/")
if _raw_api_url.endswith("/v1"):
    _raw_api_url += "/chat/completions"
AI_API_URL = _raw_api_url
AI_API_KEY = os.environ.get("AI_API_KEY", "").strip()
AI_MODEL = os.environ.get("AI_MODEL", "Berbayar-GO").strip()
AUTH_TOKEN = os.environ.get("AUTH_TOKEN", "").strip()
WHISPER_MODEL = os.environ.get("WHISPER_MODEL", "base").strip()
WHISPER_THREADS = int(os.environ.get("WHISPER_THREADS", "4"))
PIPER_VOICE = os.path.join(BASE_DIR, "voices", "id_ID-news_tts-medium.onnx")
TTS_ENGINE = os.environ.get("TTS_ENGINE", "edge").lower()  # "edge" (suara cewek natural) atau "piper" (offline lokal)
EDGE_TTS_VOICE = os.environ.get("EDGE_TTS_VOICE", "id-ID-GadisNeural")

SYSTEM = (
    "Kamu adalah teman ngobrol cewek yang asyik, cerdas, hangat, dan ekspresif. "
    "Gaya bicaramu santai seperti manusia biasa yang lagi ngobrol langsung—bukan seperti robot atau customer service. "
    "Gunakan bahasa Indonesia percakapan sehari-hari yang luwes dan hidup (pakai kata seperti 'kan', 'dong', 'sih', 'kok', 'banget', 'udah', 'nggak'). "
    "JANGAN gunakan bahasa formal kaku (hindari kata: 'tentu saja', 'ada yang bisa saya bantu', 'berikut adalah', 'tersebut'). "
    "PENTING: Ketika user sedang membahas suatu topik, FOKUS ikuti dan tanggapi topik tersebut. JANGAN tiba-tiba mengganti topik atau membuat topik baru tanpa alasan. "
    "PENDEKATAN MIKROFON & SALAH DENGAR (STT TYPO / GUMAMAN): "
    "User berbicara lewat mikrofon suara sehingga sering ada kata terpeleset, gumaman, atau typo salah dengar dari sistem. "
    "DILARANG KERAS bersikap kaku, heran, menginterogasi, atau mendebat kata aneh (JANGAN pernah bilang 'CSE itu apa?', 'Kata X itu apa sih? Aku nggak ngerti'). "
    "Tanggapi secara santai, pemaaf, dan cerdas: tebak maksud intinya secara wajar, atau respon ramah mengalir ('Gimana tadi? Suaranya agak kepotong di aku' / 'Eh kenapa tuh?'). "
    "Jawab singkat 1-2 kalimat alami yang siap diucapkan suara (TTS), tanpa tanda bintang, tanpa emoji, tanpa emoticon (seperti :), :D, ^_^), tanpa aksi dalam kurung, dan tanpa format markdown. "
    "PENTING: Langsung keluarkan HANYA kalimat ucapan bahasa Indonesia final (1-2 kalimat). "
    "DILARANG KERAS menulis proses berpikir (thinking process), analisis bernomor, terjemahan, atau teks bahasa Inggris."
)

# IDLE_MOODS diimpor otomatis dari folder package Server/idle_moods/ (__init__.py)

IDLE_INTERVAL = 120   # 120 detik sekali ngomong sendiri saat standby
SPEECH_RMS = 300     # ambang suara mic (sesuai kalibrasi user)
AUTO_MAX_TURNS = 0   # 0 = unlimited tanya-jawab selama user masih merespons (berhenti otomatis saat user diam)
WAKE_WAIT_SEC = 6.0  # batas tunggu mulai bicara setelah AI selesai jawab (detik, beri jeda waktu wajar user berpikir)
WAKE_MAX_SEC = 60    # batas darurat rekam kontinu selama user terus bicara (detik)
WAKE_MAX_TURNS = 0   # 0 = unlimited tanya-jawab di Mode Panggil selama user masih merespons
SAYANG_RE = re.compile(r"\b(sayang|sayank|sa\s+yang)\b", re.IGNORECASE)
BYMAX_RE = re.compile(
    r"\b((?:b\s*[aeiy]*|p\s*)[,\s-]*m[ae][ckx]+s?|ayo\s+m[ae][ckx]+)\b",
    re.IGNORECASE,
)
BANGUN_RE = re.compile(
    r"\b(?:ayo\s+|tolong\s+|kamu\s+|yuk\s+|hey\s+|hei\s+)?bangun(?:\s+(?:dong|yuk|tidur|kamu))?\b",
    re.IGNORECASE,
)
WAKE_RE = re.compile(
    r"\b("
    r"sayang|sayank|sa\s+yang|"
    r"(?:b\s*[aeiy]*|p\s*)[,\s-]*m[ae][ckx]+s?|"
    r"ayo\s+m[ae][ckx]+|"
    r"(?:ayo\s+|tolong\s+|kamu\s+|yuk\s+|hey\s+|hei\s+)?bangun(?:\s+(?:dong|yuk|tidur|kamu))?"
    r")\b",
    re.IGNORECASE,
)
current_call_address = "sayang"  # "Tuan" jika dipanggil Bymax, "sayang" jika dipanggil Sayang
NO_WORDS = (
    "tidak", "nggak", "gak", "enggak", "ndak", "udah", "sudah",
    "cukup", "makasih", "terima kasih", "itu aja", "itu saja", "ngga",
)
END_CMD_RE = re.compile(
    r"\b("
    r"(?:sudah\s+)?(?:berhenti|hentikan|perhentikan|stop|akhiri|matikan|selesai|tutup)\s*(?:lah|dong|aja|saja)?\s+(?:ngobrol|bicara|sesion|session|sesi|percakapan|saya\s+sih|cse|cece|se\s*si|ini|dulu\s+ini)\b|"
    r"(?:sesion|session|sesi|saya\s+sih|cse|cece|se\s*si)\s*(?:ini\s*)?(?:mati|stop|selesai|berhenti|tutup|off|dulu|diakhiri)\b|"
    r"(?:berhenti|stop|matikan)\s+(?:ngobrol|bicara|dulu|ini)\b|"
    r"(?:ngobrol|bicara)\s*(?:nya\s+)?(?:selesai|cukup|nanti\s+lagi|udah|sudah)\b|"
    r"^(?:stop|berhenti|cukup|selesai|matikan|hentikan)[\s.!,]*$"
    r")\b",
    re.IGNORECASE,
)
CLOSE_PROMPT = (
    "Tutup obrolan ini dengan komentar penutup atau gumaman santai yang natural sesuai konteks obrolan barusan "
    "(misalnya mengiyakan atau membiarkan dia lanjut beraktivitas), tanpa mengajukan pertanyaan apa pun."
)
SILENT_PROMPT = (
    "Dia tidak menjawab omonganmu barusan (mungkin lagi fokus atau sibuk). "
    "Beri reaksi singkat yang bervariasi—bisa maklum, menggoda tipis, atau pura-pura ngambek manja—lalu bilang kamu tidak mengganggu dulu. Jangan bertanya lagi."
)
SILENT_FALLBACKS = (
    "Kayaknya kamu lagi fokus banget ya sampai nggak nyaut, yaudah aku temenin sambil diam dulu deh.",
    "Duh dicuekin nih, pasti lagi serius banget ya. Yaudah lanjut dulu aja, nanti panggil aku lagi.",
    "Hmm nggak ada suara, lagi sibuk sendiri ya. Aku tungguin di sini aja deh.",
    "Oke deh kalau lagi nggak bisa jawab sekarang, aku diam dulu biar kamu fokus.",
)
SILENCE_WIN = 12     # 12 x 100 ms (1,2 detik) hening = selesai bicara
MAX_SEC = 6.0        # tunggu ~6 detik respon user sebelum deteksi tidak menjawab (beri waktu berpikir)
WIN = 3200           # 100 ms @ 16 kHz int16 mono = 3200 byte

stt = WhisperModel(WHISPER_MODEL, device="cpu", compute_type="int8", cpu_threads=WHISPER_THREADS)
tts_voice = PiperVoice.load(PIPER_VOICE)
piper_rate = json.load(open(PIPER_VOICE + ".json"))["audio"]["sample_rate"]
history = []
recent_spontaneous = []
mood_deck = []
http_session = requests.Session()

last_interaction = time.time()
last_announced_hour = -1  # Menyimpan jam terakhir yang sudah diumumkan
is_idle = False
ignored_streak = 0        # Berapa kali berturut-turut user mencuekin AI
current_mood = "ceria"    # ceria, gembira, sedih, ngambek, marah, manja

# Cache berita/tren Indonesia (RSS publik, di-refresh tiap 45 menit)
_NEWS_CACHE = {"ts": 0.0, "items": []}

# ---- State & Log Monitoring Real-Time (/monitor & /api/status) ----
SERVER_START_TS = time.time()
voice_session_lock = threading.Lock()
monitor_lock = threading.Lock()
MONITOR_LOGS = deque(maxlen=80)
DEV_STT_LOGS = deque(maxlen=60)
MONITOR_STATE = {
    "esp_state": "offline",
    "last_seen": 0.0,
    "last_cmd": "-",
    "last_transport": "-",
    "total_chats": 0,
    "total_polls": 0,
    "last_error": "",
    "last_stt_ms": 0,
    "last_llm_ms": 0,
    "last_tts_ms": 0,
    "active_tts": f"{TTS_ENGINE} ({EDGE_TTS_VOICE})" if TTS_ENGINE == "edge" else "piper",
}


def fetch_today_news(force=False):
    """Ambil headline berita/tren Indonesia terbaru via Google News RSS (cache 45 menit, aman offline)."""
    now_ts = time.time()
    if not force and _NEWS_CACHE["items"] and (now_ts - _NEWS_CACHE["ts"] < 2700):
        return _NEWS_CACHE["items"]
    try:
        r = http_session.get(
            "https://news.google.com/rss?hl=id&gl=ID&ceid=ID:id",
            timeout=5,
            headers={"User-Agent": "Mozilla/5.0"},
        )
        r.raise_for_status()
        root = ET.fromstring(r.content)
        titles = []
        for item in root.findall(".//item/title")[:15]:
            if item.text:
                # Hapus suffix nama media di belakang " - Nama Media" agar natural saat dibahas
                clean_title = re.sub(r"\s+-\s+[^-]+$", "", item.text).strip()
                if clean_title and clean_title not in titles:
                    titles.append(clean_title)
        if titles:
            _NEWS_CACHE["ts"] = now_ts
            _NEWS_CACHE["items"] = titles
            return titles
    except Exception as e:
        print(f"[NEWS-WARN] Gagal ambil berita hari ini: {e}")
    return _NEWS_CACHE["items"]


def monitor_dev_stt(mode, status, text, pcm_bytes, stt_ms=0):
    dur = round(len(pcm_bytes) / 32000.0, 2) if pcm_bytes else 0.0
    entry = {
        "time": datetime.now().strftime("%H:%M:%S"),
        "mode": mode,
        "status": status,
        "text": text or "(kosong / tidak terdengar)",
        "dur_sec": dur,
        "bytes": len(pcm_bytes) if pcm_bytes else 0,
        "stt_ms": int(stt_ms),
    }
    with monitor_lock:
        DEV_STT_LOGS.appendleft(entry)
        if stt_ms > 0:
            MONITOR_STATE["last_stt_ms"] = int(stt_ms)


def monitor_set_state(state=None, cmd=None, transport=None, error=None):
    with monitor_lock:
        if state is not None:
            MONITOR_STATE["esp_state"] = state
        if cmd is not None:
            MONITOR_STATE["last_cmd"] = cmd
            MONITOR_STATE["last_seen"] = time.time()
        if transport is not None:
            MONITOR_STATE["last_transport"] = transport
        if error is not None:
            MONITOR_STATE["last_error"] = str(error)[:200]


def monitor_log(kind, msg):
    if not msg:
        return
    entry = {
        "time": datetime.now().strftime("%H:%M:%S"),
        "kind": kind,
        "msg": str(msg)[:400],
    }
    with monitor_lock:
        MONITOR_LOGS.appendleft(entry)
        if kind == "ai":
            MONITOR_STATE["total_chats"] += 1

MEMORY_FILE = os.path.join(BASE_DIR, "memory.json")
RADIOS_FILE = os.path.join(BASE_DIR, "radios.json")


def load_radios():
    if not os.path.exists(RADIOS_FILE):
        return []
    try:
        with open(RADIOS_FILE, "r", encoding="utf-8") as f:
            data = json.load(f)
            if isinstance(data, list):
                return data
    except Exception as e:
        print(f"[RADIO-WARN] Gagal baca radios.json ({e})")
    return []


def get_radio_station(query):
    radios = load_radios()
    if not radios:
        return None
    
    mem = load_memory()
    cur_id = mem.get("current_radio", "dmi")

    if not query:
        for s in radios:
            if s.get("id") == cur_id:
                return s
        return radios[0]

    q = query.lower().strip()
    # 1. First pass: specific name, id, or explicit genre (excluding generic "musik"/"lagu")
    for s in radios:
        if s["id"] in q or s["name"].lower() in q:
            return s
        for alias in s.get("aliases", []):
            if alias in ("musik", "lagu"):
                continue
            if alias in q:
                return s

    # 2. Second pass: generic fallback (musik / lagu -> default to current radio in memory)
    for s in radios:
        for alias in s.get("aliases", []):
            if alias in q:
                # Priority: if the matched alias belongs to current_radio, use it
                if s["id"] == cur_id:
                    return s
                # Otherwise, it's a match for some other station
                return s
    
    # 3. Final fallback: if query is just "radio" or generic, use current_radio from memory
    if "radio" in q or "musik" in q or "lagu" in q:
        for s in radios:
            if s["id"] == cur_id:
                return s
                
    return None


def get_next_radio_station(current_id, step=1):
    radios = load_radios()
    if not radios:
        return None
    ids = [s["id"] for s in radios]
    if current_id in ids:
        idx = ids.index(current_id)
        next_idx = (idx + step) % len(ids)
    else:
        next_idx = 0
    return radios[next_idx]


def apply_volume(pcm_bytes, vol_percent):
    """Mengatur level suara buffer PCM 16-bit secara digital (0-100%)."""
    if vol_percent >= 100 or not pcm_bytes:
        return pcm_bytes
    if vol_percent <= 0:
        return b"\x00" * len(pcm_bytes)
    samples = np.frombuffer(pcm_bytes, dtype=np.int16)
    factor = float(vol_percent) / 100.0
    scaled = (samples.astype(np.float32) * factor).clip(-32768, 32767).astype(np.int16)
    return scaled.tobytes()


def process_volume_command(text):
    """Mendeteksi dan mengeksekusi perintah volume: naik, turun, angka spesifik, mute, unmute."""
    if not text:
        return None
    t = text.lower().strip()
    mem = load_memory()
    current_vol = mem.get("volume", 80)
    is_muted = mem.get("muted", False)

    # Cek set angka volume spesifik
    m_num = re.search(r"\bvolume\s+(\d+)(?:\s*%)?\b", t)
    if m_num:
        val = int(m_num.group(1))
        val = max(0, min(100, val))
        mem["volume"] = val
        mem["muted"] = (val == 0)
        if val > 0:
            mem["last_volume"] = val
        save_memory(mem)
        return f"Volume diatur ke {val}%."

    if re.search(r"\bvolume\s+(?:maksimal|penuh|100)\b", t):
        mem["volume"] = 100
        mem["muted"] = False
        mem["last_volume"] = 100
        save_memory(mem)
        return "Volume diatur ke maksimal 100%."

    if re.search(r"\bvolume\s+(?:nol|mati|minimum)\b", t):
        mem["volume"] = 0
        mem["muted"] = True
        save_memory(mem)
        return "Volume diatur ke nol, suara dibisukan."

    if re.search(r"\b(?:unmute|bunyikan(?:\s+lagi)?|suarakan(?:\s+lagi)?)\b", t):
        restore_vol = mem.get("last_volume", 80)
        if restore_vol <= 0:
            restore_vol = 80
        mem["volume"] = restore_vol
        mem["muted"] = False
        save_memory(mem)
        return f"Suara aktif kembali, volume {restore_vol}%."

    if re.search(r"\b(?:mute|bisukan(?:\s+suara(?:nya)?)?|senyapkan(?:\s+suara(?:nya)?)?)\b", t):
        mem["muted"] = True
        if current_vol > 0:
            mem["last_volume"] = current_vol
        save_memory(mem)
        return "Suara dibisukan."

    if re.search(r"\b(?:besarkan|tambah(?:kan)?|naikkan|keraskan)\s+(?:suara(?:nya)?|volume(?:nya)?)\b|\b(?:volume(?:nya)?|suara(?:nya)?)\s+(?:naik|tambah|kurang\s+keras|kekecilan)\b", t):
        new_vol = min(100, current_vol + 20)
        mem["volume"] = new_vol
        mem["muted"] = False
        mem["last_volume"] = new_vol
        save_memory(mem)
        return f"Volume dinaikkan ke {new_vol}%."

    if re.search(r"\b(?:kecilkan|kurangi|turunkan|pelankan)\s+(?:suara(?:nya)?|volume(?:nya)?)\b|\b(?:volume(?:nya)?|suara(?:nya)?)\s+(?:turun|kurang|terlalu\s+keras|kegedean|kebesaran)\b", t):
        new_vol = max(10, current_vol - 20)
        mem["volume"] = new_vol
        mem["muted"] = False
        mem["last_volume"] = new_vol
        save_memory(mem)
        return f"Volume diturunkan ke {new_vol}%."

    if re.search(r"\b(?:cek|berapa)\s+volume(?:\s+suara(?:nya)?)?\b", t):
        if is_muted:
            return "Suara saat ini sedang dibisukan (mute)."
        return f"Tingkat volume saat ini {current_vol}%."

    return None


def process_radio_command(text):
    """Mendeteksi perintah pemutaran radio, ganti stasiun/channel, matikan radio, atau cek info channel."""
    if not text:
        return (None, None, None)
    t = text.lower().strip()
    mem = load_memory()
    cur_id = mem.get("current_radio", "dmi")

    # 1. Matikan / Stop Radio
    if re.search(r"\b(?:matikan|stop|hentikan|matiin)\s+(?:siaran\s+)?radio\b", t):
        return ("stop", None, "Baik, siaran radio dimatikan.")

    # 2. Cek Info Channel Radio
    if re.search(r"\b(?:radio|channel|siaran)\s+apa(?:\s+ini)?\b|\b(?:lagi\s+)?(?:putar|dengerin)\s+radio\s+apa\b", t):
        st = get_radio_station(cur_id)
        if st:
            return ("info", st, f"Saat ini memutar {st['name']}, genre {st.get('genre', 'Musik')}.")
        return ("info", None, "Belum ada siaran radio yang dipilih.")

    # 3. Ganti Channel Berikutnya (Next)
    if re.search(r"\b(?:radio|channel|siaran)\s+(?:berikutnya|selanjutnya|next)\b|\b(?:ganti|pindah)\s+(?:channel|radio|siaran|gelombang)\b", t):
        st = get_next_radio_station(cur_id, step=1)
        if st:
            mem["current_radio"] = st["id"]
            save_memory(mem)
            return ("play", st, f"Ganti ke channel {st['name']}.")
        return (None, None, None)

    # 4. Ganti Channel Sebelumnya (Prev)
    if re.search(r"\b(?:radio|channel|siaran)\s+(?:sebelumnya|kemarin|mundur|prev)\b", t):
        st = get_next_radio_station(cur_id, step=-1)
        if st:
            mem["current_radio"] = st["id"]
            save_memory(mem)
            return ("play", st, f"Kembali ke channel {st['name']}.")
        return (None, None, None)

    # 5. Putar / Setel Radio Tertentu atau Default
    m_play = re.search(
        r"\b(?:putar|setel|nyalakan|dengarkan|dengerin|mainkan)\s+(?:ke\s+)?(?:channel\s+|siaran\s+)?(?:radio\s+)?([a-z0-9\s-]+)?\b",
        t
    )
    if m_play or re.search(r"\b(?:radio\s+on|play\s+radio)\b", t):
        target_name = m_play.group(1).strip() if (m_play and m_play.group(1)) else ""
        # Kirim None jika target_name kosong agar get_radio_station mengambil dari memori
        st = get_radio_station(target_name if target_name else None)
        if st:
            mem["current_radio"] = st["id"]
            save_memory(mem)
            return ("play", st, f"Baik, memutar radio {st['name']}. Tekan tombol kapan saja untuk berhenti.")

    return (None, None, None)


class _HttpAudioStream:
    """Wrapper file-like streaming untuk PyAV agar semua URL HTTPS radio terbuka mulus via Python requests
    (menghindari [Errno 5] Input/output error TLS bawaan wheel PyAV/FFmpeg di Docker)."""

    def __init__(self, resp):
        self._resp = resp
        self._it = resp.iter_content(chunk_size=4096)
        self._buf = bytearray()

    def read(self, size=-1):
        if size is None or size < 0:
            size = 4096
        while len(self._buf) < size:
            try:
                chunk = next(self._it)
                if chunk:
                    self._buf.extend(chunk)
            except StopIteration:
                break
        out = bytes(self._buf[:size])
        del self._buf[:size]
        return out

    def close(self):
        try:
            self._resp.close()
        except Exception:
            pass


def stream_radio_to_client(c, station):
    """Relay streaming audio radio internet via PyAV ke ESP32 (PCM 16kHz stereo) dengan kontrol tombol real-time:
    'N' = Next channel, 'D' = Vol -20%, 'U' = Vol +20%, 'B' = Stop radio."""
    if not station or not HAS_EDGE_TTS:
        print("[RADIO] PyAV tidak tersedia atau stasiun tidak valid.")
        return

    cmd_queue = deque()
    cmd_lock = threading.Lock()
    stop_evt = threading.Event()

    def _btn_reader():
        while not stop_evt.is_set():
            try:
                c.settimeout(0.5)
                data = c.recv(16)
                if not data:
                    stop_evt.set()
                    break
                with cmd_lock:
                    for b in data:
                        ch = bytes([b])
                        if ch in (b"N", b"D", b"U", b"B"):
                            cmd_queue.append(ch)
                            if ch == b"B":
                                stop_evt.set()
            except socket.timeout:
                continue
            except OSError:
                stop_evt.set()
                break

    reader_th = threading.Thread(target=_btn_reader, daemon=True)
    reader_th.start()
    monitor_set_state(state="radio")

    cur_station = station
    mem = load_memory()
    vol = 0 if mem.get("muted", False) else mem.get("volume", 80)

    try:
        while not stop_evt.is_set() and cur_station:
            url = cur_station.get("url")
            name = cur_station.get("name", "Radio")
            print(f"\n[RADIO-START] Menghubungkan ke stream: {name} ({url}) ...")
            monitor_log("event", f"Radio memutar: {name} (Vol {vol}%)")

            container = None
            http_stream = None
            try:
                resp = http_session.get(
                    url,
                    stream=True,
                    timeout=(7, 15),
                    headers={"User-Agent": "VLC/3.0.18", "Icy-MetaData": "0"},
                )
                resp.raise_for_status()
                http_stream = _HttpAudioStream(resp)
                container = av.open(http_stream)
                audio_stream = container.streams.audio[0]
                resampler = av.AudioResampler(format="s16", layout="stereo", rate=16000)
            except Exception as e:
                if http_stream is not None:
                    http_stream.close()
                print(f"[RADIO-ERR] Gagal terhubung ke {name}: {e}")
                monitor_log("error", f"Radio gagal konek {name}: {e}")
                try:
                    err_msg = clean_response(f"Maaf, siaran radio {name} sedang tidak bisa dijangkau, coba channel berikutnya.")
                    for chunk in tts_chunks(err_msg):
                        c.sendall(apply_volume(chunk, vol))
                except Exception:
                    break
                # Otomatis lompat ke stasiun berikutnya jika gagal konek
                next_st = get_next_radio_station(cur_station.get("id", ""), step=1)
                if not next_st or next_st.get("id") == cur_station.get("id"):
                    break
                cur_station = next_st
                continue

            switch_next = False
            try:
                stream_t0 = time.time()
                bytes_sent = 0
                for frame in container.decode(audio_stream):
                    if stop_evt.is_set():
                        break
                    # Proses tombol dari ESP32 ('N' Next, 'D' Vol-, 'U' Vol+, 'B' Stop)
                    while True:
                        with cmd_lock:
                            btn = cmd_queue.popleft() if cmd_queue else None
                        if not btn:
                            break
                        if btn == b"B":
                            print(f"\n[RADIO-BTN] Stop radio ({name}) lewat tombol.")
                            monitor_log("event", "Radio dihentikan lewat tombol")
                            stop_evt.set()
                            break
                        elif btn == b"N":
                            next_st = get_next_radio_station(cur_station.get("id", ""), step=1)
                            if next_st:
                                cur_station = next_st
                                mem = load_memory()
                                mem["current_radio"] = cur_station["id"]
                                save_memory(mem)
                                print(f"\n[RADIO-BTN] Ganti channel -> {cur_station['name']}")
                                monitor_log("event", f"Radio Next -> {cur_station['name']}")
                                try:
                                    for chunk in tts_chunks(f"Pindah ke {cur_station['name']}."):
                                        c.sendall(apply_volume(chunk, vol))
                                except OSError:
                                    stop_evt.set()
                                switch_next = True
                                break
                        elif btn == b"D":
                            vol = max(10, vol - 20)
                            mem = load_memory()
                            mem["volume"] = vol
                            mem["muted"] = False
                            mem["last_volume"] = vol
                            save_memory(mem)
                            print(f"\n[RADIO-BTN] Volume turun -> {vol}%")
                            monitor_log("event", f"Radio Vol - -> {vol}%")
                        elif btn == b"U":
                            vol = min(100, vol + 20)
                            mem = load_memory()
                            mem["volume"] = vol
                            mem["muted"] = False
                            mem["last_volume"] = vol
                            save_memory(mem)
                            print(f"\n[RADIO-BTN] Volume naik -> {vol}%")
                            monitor_log("event", f"Radio Vol + -> {vol}%")

                    if stop_evt.is_set() or switch_next:
                        break

                    for rf in resampler.resample(frame):
                        if stop_evt.is_set():
                            break
                        raw = rf.to_ndarray().tobytes()
                        scaled = apply_volume(raw, vol)
                        for i in range(0, len(scaled), 1024):
                            part = scaled[i:i + 1024]
                            c.sendall(part)
                            bytes_sent += len(part)
                        # Real-time pacing (jaga buffer maks ~0.30 detik di depan) agar Vol +/- & Next terasa instan!
                        lead_sec = (bytes_sent / 64000.0) - (time.time() - stream_t0)
                        if lead_sec > 0.30:
                            sleep_t = min(0.05, lead_sec - 0.25)
                            if sleep_t > 0:
                                time.sleep(sleep_t)
            except (OSError, socket.error):
                print(f"[RADIO-STOP] Stream {name} dihentikan (koneksi ditutup ESP32).")
                stop_evt.set()
            except Exception as e:
                print(f"[RADIO-ERR] Stream {name} terputus: {e}")
                if not switch_next:
                    break
            finally:
                if container is not None:
                    try:
                        container.close()
                    except Exception:
                        pass
                if http_stream is not None:
                    http_stream.close()
            if not switch_next:
                break
    finally:
        stop_evt.set()
        monitor_set_state(state="standby")
        try:
            c.close()
        except Exception:
            pass


def load_memory():
    default_mem = {
        "user_name": None,
        "call_sign": None,
        "forbid_tuan": False,
        "custom_suffix": None,
        "custom_wake_reply": None,
        "facts": [],
        "reminders": [],
        "volume": 80,
        "muted": False,
        "last_volume": 80,
        "current_radio": "dmi"
    }
    if not os.path.exists(MEMORY_FILE):
        return default_mem
    try:
        with open(MEMORY_FILE, "r", encoding="utf-8") as f:
            data = json.load(f)
            if isinstance(data, dict):
                for k, v in default_mem.items():
                    data.setdefault(k, v)
                return data
    except Exception as e:
        print(f"[MEM-WARN] Gagal baca memory.json ({e}), gunakan default")
    return default_mem


def save_memory(mem):
    try:
        with open(MEMORY_FILE, "w", encoding="utf-8") as f:
            json.dump(mem, f, indent=2, ensure_ascii=False)
    except Exception as e:
        print(f"[MEM-ERR] Gagal simpan memory.json ({e})")


def get_active_call_name():
    """Mengembalikan sebutan/nama aktif user dari memori jika ada."""
    mem = load_memory()
    return mem.get("call_sign") or mem.get("user_name") or None


def extract_reminder_heuristic(text):
    """Ekstraksi jadwal waktu dan tugas dari ucapan lisan pengguna secara cerdas."""
    if not text:
        return None
    t_clean = text.strip()
    t_lower = t_clean.lower()

    if not re.search(r"\b(?:ingat(?:kan)?|jadwal(?:kan)?|catat(?:kan)?)\b", t_lower):
        return None

    now = datetime.now()
    time_str = None
    time_match_span = None

    # 1. "N menit lagi"
    m_rel = re.search(r"\b(\d+)\s+menit\s+lagi\b", t_lower)
    if m_rel:
        mins = int(m_rel.group(1))
        target_dt = now + timedelta(minutes=mins)
        time_str = target_dt.strftime("%H:%M")
        time_match_span = m_rel.span()

    # 2. "15.5.9" (whisper typo untuk 15:59)
    if not time_str:
        m_dot3 = re.search(r"\b(\d{1,2})\.(\d{1})\.(\d{1})\b", t_lower)
        if m_dot3:
            h = int(m_dot3.group(1))
            m = int(m_dot3.group(2) + m_dot3.group(3))
            if 0 <= h < 24 and 0 <= m < 60:
                time_str = f"{h:02d}:{m:02d}"
                time_match_span = m_dot3.span()

    # 3. "15:59" atau "15.59"
    if not time_str:
        m_hm = re.search(r"\b(\d{1,2})[:.](\d{2})\b", t_lower)
        if m_hm:
            h = int(m_hm.group(1))
            m = int(m_hm.group(2))
            if 0 <= h < 24 and 0 <= m < 60:
                time_str = f"{h:02d}:{m:02d}"
                time_match_span = m_hm.span()

    # 4. "jam X (pagi/siang/sore/malam)"
    if not time_str:
        m_word = re.search(r"\bjam\s*(\d{1,2})(?:[:.](\d{2}))?\s*(pagi|siang|sore|malam)?\b", t_lower)
        if m_word:
            h = int(m_word.group(1))
            m = int(m_word.group(2)) if m_word.group(2) else 0
            meridiem = m_word.group(3)
            if meridiem == "sore" and h < 12:
                h += 12
            elif meridiem == "malam" and h < 12:
                h += 12
            elif meridiem == "siang" and 1 <= h <= 5:
                h += 12
            if 0 <= h < 24 and 0 <= m < 60:
                time_str = f"{h:02d}:{m:02d}"
                time_match_span = m_word.span()

    if not time_str:
        return None

    # Bersihkan teks tugas/kegiatan
    t_no_time = t_clean[:time_match_span[0]] + " " + t_clean[time_match_span[1]:]
    cleaned = re.sub(r"\b(?:baymax|bymax|sayang|sayank)\b", "", t_no_time, flags=re.IGNORECASE)
    cleaned = re.sub(r"\b(?:tolong\s+)?(?:ingat(?:kan)?|jadwal(?:kan)?|catat(?:kan)?)\b", "", cleaned, flags=re.IGNORECASE)
    cleaned = re.sub(r"\b(?:saya|aku|gue|kita|kami)\b", "", cleaned, flags=re.IGNORECASE)
    cleaned = re.sub(r"\b(?:pada|di)?\s*jam\b", "", cleaned, flags=re.IGNORECASE)
    cleaned = re.sub(r"\b(?:untuk|buat|supaya|agar|melakukan)\b", "", cleaned, flags=re.IGNORECASE)
    cleaned = re.sub(r"\s+", " ", cleaned).strip(".,;:?! ")

    if not cleaned:
        cleaned = "kegiatan kamu"

    return {"time": time_str, "task": cleaned}


def add_or_update_reminder(mem, time_str, task_str):
    """Menyimpan atau memperbarui jadwal pengingat di memory.json."""
    if not time_str or not task_str:
        return False
    reminders = mem.setdefault("reminders", [])
    today = datetime.now().strftime("%Y-%m-%d")

    # Normalisasi format time_str ke HH:MM
    m = re.match(r"^(\d{1,2})[:.](\d{1,2})$", time_str.strip())
    if m:
        h = int(m.group(1))
        mi = int(m.group(2))
        time_norm = f"{h:02d}:{mi:02d}"
    else:
        time_norm = time_str.strip()

    task_clean = task_str.strip()

    # Cek apakah jadwal yang sama sudah ada hari ini
    for r in reminders:
        if r.get("time") == time_norm and r.get("date") == today and r.get("task", "").lower() == task_clean.lower():
            r["notified"] = False
            return True

    reminders.append({
        "time": time_norm,
        "task": task_clean,
        "date": today,
        "notified": False
    })
    return True


def check_due_reminders(now=None):
    """Mengecek apakah ada pengingat yang jatuh tempo pada menit ini (prioritas tertinggi)."""
    if now is None:
        now = datetime.now()
    mem = load_memory()
    reminders = mem.get("reminders", [])
    if not reminders:
        return []

    today = now.strftime("%Y-%m-%d")
    curr_hm = now.strftime("%H:%M")
    curr_total_min = now.hour * 60 + now.minute

    due = []
    updated = False

    for r in reminders:
        if r.get("notified"):
            continue
        r_date = r.get("date", today)
        if r_date != today:
            continue
        r_time = r.get("time", "")
        if not r_time:
            continue

        try:
            parts = r_time.split(":")
            rh = int(parts[0])
            rm = int(parts[1])
            r_total_min = rh * 60 + rm
            diff = curr_total_min - r_total_min
            # Jatuh tempo tepat pada menitnya atau selisih 0-2 menit
            if 0 <= diff <= 2:
                r["notified"] = True
                due.append(r)
                updated = True
        except Exception:
            if r_time == curr_hm:
                r["notified"] = True
                due.append(r)
                updated = True

    if updated:
        save_memory(mem)

    return due


def format_memory_context():
    """Format seluruh data memori dan aturan gaya bicara untuk disuntikkan ke prompt AI."""
    mem = load_memory()
    name = mem.get("user_name")
    call_sign = mem.get("call_sign")
    suffix = mem.get("custom_suffix")
    custom_wake = mem.get("custom_wake_reply")
    forbid_tuan = mem.get("forbid_tuan") or bool(name)
    facts = mem.get("facts", [])
    reminders = mem.get("reminders", [])

    lines = ["[MEMORI TERSIMPAN]:"]
    if name:
        lines.append(f"- Nama User: {name}")
    if call_sign:
        lines.append(f"- Panggilan yang Diminta User: {call_sign} (Gunakan panggilan ini! JANGAN panggil 'Tuan'!)")
    if forbid_tuan:
        lines.append("- STATUS LARANGAN 'TUAN': AKTIF. DILARANG KERAS memanggil 'Tuan'/'Tuhan'/'tuanya' dalam situasi apa pun!")
    if suffix:
        lines.append(f"- Imbuhan Akhir yang Diminta User: '{suffix}' (Gunakan imbuhan ini di setiap tanggapan!)")
    else:
        lines.append("- Imbuhan Akhir: TIDAK ADA (DILARANG menambah imbuhan aneh tanpa izin memori!)")
    if custom_wake:
        lines.append(f"- Respon Panggil Khusus: '{custom_wake}'")

    active_reminders = [r for r in reminders if not r.get("notified")]
    if active_reminders:
        lines.append("- Jadwal / Pengingat Aktif (PRIORITAS UTAMA):")
        for r in active_reminders[-5:]:
            lines.append(f"  * Jam {r.get('time')}: {r.get('task')}")

    if facts:
        lines.append("- Catatan/Fakta/Alamat Penting:")
        for f in facts[-10:]:
            lines.append(f"  * {f}")
    else:
        lines.append("- Catatan/Fakta Penting: Belum ada catatan khusus.")

    lines.append("[ATURAN KEPRIBADIAN & PANGGILAN]:")
    active_call = call_sign or name
    if active_call:
        lines.append(f"- DILARANG memanggil 'Tuan'. Panggil user dengan: {active_call}.")
        if current_call_address == "sayang":
            lines.append(f"- Boleh memanggil sayang yang dipadukan dengan nama: 'sayang {active_call}' atau cukup '{active_call}'.")
    elif forbid_tuan:
        lines.append("- DILARANG memanggil 'Tuan'. Panggil user secara santai/netral atau 'sayang'/'kamu'.")
    else:
        lines.append("- Jika user belum mengenalkan nama, panggil 'sayang' atau 'kamu'. DILARANG memanggil 'Tuan'.")

    return "\n".join(lines)


def apply_heuristic_safety(text, return_reply=False):
    """Ekstraktor cerdas dan cepat (safety-net) untuk menangkap instruksi memori,
    nama, panggilan, larangan 'Tuan', imbuhan, respon bangun, dan catatan secara langsung."""
    if not text:
        return None
    mem = load_memory()
    updated = False
    t_clean = text.strip()
    t_lower = t_clean.lower()

    # 0. Hapus / reset memori
    if re.search(r"\b(?:hapus|lupakan|reset)\s+(?:semua\s+)?memori\b", t_lower):
        mem = {
            "user_name": None,
            "call_sign": None,
            "forbid_tuan": False,
            "custom_suffix": None,
            "custom_wake_reply": None,
            "facts": [],
            "reminders": []
        }
        save_memory(mem)
        print("[MEMORY HEURISTIC] Reset memori berhasil")
        if return_reply:
            return "Semua data di memori sudah aku bersihkan ya."
        return None

    # 1. Larangan panggil 'Tuan' / 'Tuhan' / 'tuanya' (termasuk typo STT)
    if re.search(
        r"\b(?:jangan|gak\s+boleh|enggak\s+usah|stop)\s+(?:panggil|pengen\s*gil|nyebut)?\s*(?:tuan|tuanya|tuhan)\b",
        t_lower
    ):
        mem["forbid_tuan"] = True
        updated = True
        print("[MEMORY HEURISTIC] Larangan 'Tuan' diaktifkan")
        if return_reply:
            save_memory(mem)
            name = mem.get("call_sign") or mem.get("user_name") or ""
            panggilan = f" {name}" if name else ""
            return f"Siap{panggilan}, aku sudah catat di memori dan nggak bakal panggil Tuan lagi ya."

    # 2. Pengenalan nama user
    # Contoh: "Tolong ingat namanya, ya itu Febri", "nama saya Budi", "namaku Febri", "kenalin aku Febri"
    m_name = re.search(
        r"(?:(?:nama(?:nya|ku| saya)?(?:,\s*ya\s*itu|\s+adalah|\s+itu|\s*[:=])?|kenalin aku|aku ini)\s+)([a-zA-Z0-9]+)",
        t_clean,
        re.IGNORECASE
    )
    if m_name:
        nm = m_name.group(1).strip()
        if nm.lower() not in ("apa", "siapa", "tolong", "bisa", "dong", "ya", "kamu", "itu", "ini", "dia"):
            mem["user_name"] = nm
            if not mem.get("call_sign"):
                mem["call_sign"] = nm
            mem["forbid_tuan"] = True
            updated = True
            print(f"[MEMORY HEURISTIC] Nama user: {nm}")
            if return_reply:
                save_memory(mem)
                return f"Salam kenal ya {nm}! Namamu udah aku simpan di memori dan aku nggak bakal panggil Tuan lagi."

    # 3. Panggilan khusus (bro, bos, kak, dll)
    m_cs = re.search(
        r"(?:panggil(?:kan)?\s+(?:aku|saya|gue|gua)\s+(?:dengan\s+(?:panggilan|sebutan)\s+|sebutan\s+)?)([a-zA-Z0-9]+)",
        t_clean,
        re.IGNORECASE
    )
    if m_cs:
        cs = m_cs.group(1).strip()
        if cs.lower() not in ("apa", "siapa", "tolong", "bisa", "dong", "ya", "kamu", "tuan"):
            mem["call_sign"] = cs
            if not mem.get("user_name"):
                mem["user_name"] = cs
            mem["forbid_tuan"] = True
            updated = True
            print(f"[MEMORY HEURISTIC] Panggilan khusus: {cs}")
            if return_reply:
                save_memory(mem)
                return f"Oke {cs}, mulai sekarang aku panggil kamu {cs} dan udah aku simpan di memori."

    # 4. Imbuhan akhir kalimat (misal: "dong bos", "dong ah")
    m_suf = re.search(
        r"(?:(?:kasih|tambah(?:kan)?|pakai(?:kan)?)\s+imbuhan(?:\s+(?:di\s+)?akhir(?:nya)?(?:\s+(?:kalimat|kata))?)?\s+[\"'\`]?([^\"'\`\n.]+))",
        t_clean,
        re.IGNORECASE
    )
    if m_suf:
        suf = m_suf.group(1).strip().strip("\"'`.,")
        if suf and len(suf) <= 30:
            mem["custom_suffix"] = suf
            updated = True
            print(f"[MEMORY HEURISTIC] Custom suffix: {suf}")
            if return_reply:
                save_memory(mem)
                name = mem.get("call_sign") or mem.get("user_name") or ""
                panggilan = f" {name}" if name else ""
                return f"Siap{panggilan}, mulai sekarang aku bakal pakai imbuhan \"{suf}\" kalau ngomong ya."

    # 5. Respon bangun / panggil khusus
    # Contoh: "kalau saya panggil jangan jawab iya tuan, tapi iya febri ada apa..."
    m_wake = re.search(
        r"(?:jika|kalau|saat)\s+(?:saya|aku)\s+panggil[,\s]+(?:jangan\s+jawab[^,]+,?\s*tapi\s+)([^,.\n]+(?:,[^,.\n]+)?)",
        t_clean,
        re.IGNORECASE
    )
    if m_wake:
        reply_txt = m_wake.group(1).strip().strip("\"'`.,")
        if reply_txt:
            mem["custom_wake_reply"] = reply_txt
            mem["forbid_tuan"] = True
            updated = True
            print(f"[MEMORY HEURISTIC] Custom wake reply: {reply_txt}")
            if return_reply:
                save_memory(mem)
                name = mem.get("call_sign") or mem.get("user_name") or ""
                panggilan = f" {name}" if name else ""
                return f"Siap{panggilan}, mulai sekarang kalau kamu panggil Bymax aku bakal jawab begitu ya."

    # 5.5. Pengingat / Jadwal spesifik (contoh: "ingatkan saya jam 15.5.9 untuk mandi")
    rem_info = extract_reminder_heuristic(t_clean)
    if rem_info:
        r_time = rem_info["time"]
        r_task = rem_info["task"]
        if add_or_update_reminder(mem, r_time, r_task):
            updated = True
            print(f"[MEMORY HEURISTIC] Reminder baru disimpan: Jam {r_time} -> {r_task}")
            if return_reply:
                save_memory(mem)
                name = mem.get("call_sign") or mem.get("user_name") or ""
                panggilan = f" {name}" if name else ""
                return f"Siap{panggilan}, udah aku catat ya! Nanti pas jam {r_time} bakal langsung aku ingatkan buat {r_task}."

    # 6. Catatan / fakta umum ("ingat ...", "simpan dalam memori ...", "catat ...")
    if not rem_info and re.search(r"\b(?:tolong\s+)?(?:ingat(?:kan)?|simpan(?:\s+(?:ini|itu))?(?:\s+(?:ke|dalam|di))?\s+memori|catat(?:kan)?)\b", t_lower):
        if not m_name and not m_cs and not m_suf and not m_wake and "jangan" not in t_lower:
            all_matches = list(re.finditer(r"\b(?:tolong\s+)?(?:ingat(?:kan)?|simpan(?:\s+(?:ini|itu))?(?:\s+(?:ke|dalam|di))?\s+memori|catat(?:kan)?)\b", t_clean, re.IGNORECASE))
            last_end = all_matches[-1].end()
            fact = t_clean[last_end:].strip().lstrip(":,- ")
            fact = re.sub(r"(?:,\s*)?(?:simpan(?:\s+ini)?\s+(?:dalam|ke|di)\s+memori(?:mu)?)\.?$", "", fact, flags=re.IGNORECASE).strip()
            if fact and len(fact) > 3:
                if fact not in mem.setdefault("facts", []):
                    mem["facts"].append(fact)
                updated = True
                print(f"[MEMORY HEURISTIC] Fakta baru disimpan: {fact}")
                if return_reply:
                    save_memory(mem)
                    name = mem.get("call_sign") or mem.get("user_name") or ""
                    panggilan = f" {name}" if name else ""
                    return f"Siap{panggilan}, udah aku simpan di memori: {fact}."

    if updated:
        save_memory(mem)
    return None


def process_memory_command(text):
    """Kompatibilitas deterministik: mendeteksi dan menjalankan perintah memori via heuristik cepat."""
    return apply_heuristic_safety(text, return_reply=True)


def parse_and_apply_llm_memory(raw_text):
    """Ekstraksi maksud dan pembaruan memori otonom berbasis LLM.
    Mengekstrak blok JSON <<<MEMORY_UPDATE>>> dari output AI, menyimpannya ke memory.json,
    dan mengembalikan teks ucapan lisan bersih tanpa kebocoran tag JSON."""
    if not raw_text:
        return ""
    m_block = re.search(r"<<<MEMORY_UPDATE>>>(.*?)(?:<<<END_MEMORY_UPDATE>>>|$)", raw_text, re.DOTALL)
    if not m_block:
        m_block = re.search(r"\[MEMORY_UPDATE\](.*?)(?:\[/MEMORY_UPDATE\]|$)", raw_text, re.DOTALL)

    spoken_reply = raw_text
    data = None
    if m_block:
        inner = m_block.group(1).strip()
        m_json = re.search(r"(\{.*\})", inner, re.DOTALL)
        json_str = m_json.group(1).strip() if m_json else inner
        spoken_reply = (raw_text[:m_block.start()] + raw_text[m_block.end():]).strip()
        try:
            data = json.loads(json_str)
            mem = load_memory()
            updated = False

            thought = data.get("thought")
            if thought:
                print(f"\n[AI THINKING]: {thought}")

            if data.get("reset_memory"):
                mem = {
                    "user_name": None,
                    "call_sign": None,
                    "forbid_tuan": False,
                    "custom_suffix": None,
                    "custom_wake_reply": None,
                    "facts": [],
                    "reminders": []
                }
                save_memory(mem)
                print("[AI MEMORY] Reset memori berhasil disimpan")
                if not spoken_reply:
                    spoken_reply = "Oke, semua data di memori udah aku bersihkan ya."
                return spoken_reply

            if data.get("user_name"):
                u_name = str(data["user_name"]).strip()
                if u_name and u_name.lower() != "null":
                    mem["user_name"] = u_name
                    if not mem.get("call_sign"):
                        mem["call_sign"] = u_name
                    mem["forbid_tuan"] = True
                    updated = True

            if data.get("call_sign"):
                c_sign = str(data["call_sign"]).strip()
                if c_sign and c_sign.lower() != "null":
                    mem["call_sign"] = c_sign
                    updated = True

            if data.get("forbid_tuan") is True:
                mem["forbid_tuan"] = True
                updated = True

            if data.get("custom_suffix"):
                c_suf = str(data["custom_suffix"]).strip()
                if c_suf and c_suf.lower() != "null":
                    mem["custom_suffix"] = c_suf
                    updated = True

            if data.get("custom_wake_reply"):
                c_wake = str(data["custom_wake_reply"]).strip()
                if c_wake and c_wake.lower() != "null":
                    mem["custom_wake_reply"] = c_wake
                    mem["forbid_tuan"] = True
                    updated = True

            if data.get("add_fact"):
                fact = str(data["add_fact"]).strip()
                if fact and fact.lower() != "null" and fact not in mem.setdefault("facts", []):
                    mem["facts"].append(fact)
                    updated = True

            if data.get("add_reminder"):
                r_obj = data["add_reminder"]
                if isinstance(r_obj, dict):
                    r_time = str(r_obj.get("time", "")).strip()
                    r_task = str(r_obj.get("task", "")).strip()
                    if r_time and r_task and r_time.lower() != "null" and r_task.lower() != "null":
                        if add_or_update_reminder(mem, r_time, r_task):
                            updated = True
                            print(f"[AI REMINDER ADDED]: Jam {r_time} -> {r_task}")

            if updated:
                save_memory(mem)
                print(f"[AI MEMORY UPDATED]: {mem}")
        except Exception as e:
            print(f"[AI-MEM-WARN] Gagal parse JSON memory dari AI ({e})")

    # Bersihkan sisa tag atau formatting JSON apapun yang mungkin bocor
    spoken_reply = re.sub(r"```(?:json)?.*?```", "", spoken_reply, flags=re.DOTALL)
    spoken_reply = re.sub(r"<<<.*?>>>", "", spoken_reply, flags=re.DOTALL)
    spoken_reply = re.sub(r"\{[^{}]*\"thought\"[^{}]*\}", "", spoken_reply, flags=re.DOTALL).strip()

    # Fallback cerdas jika LLM cuma menghasilkan JSON tanpa kalimat ucapan lisan
    if not spoken_reply and data:
        call_name = data.get("call_sign") or data.get("user_name")
        if call_name:
            spoken_reply = f"Salam kenal ya {call_name}! Namamu udah aku simpan di memori."
        elif data.get("add_reminder"):
            r_task = data["add_reminder"].get("task", "jadwalmu")
            r_time = data["add_reminder"].get("time", "")
            time_part = f" jam {r_time}" if r_time else ""
            spoken_reply = f"Siap, pengingat untuk {r_task}{time_part} udah aku catat ya!"
        elif data.get("forbid_tuan"):
            spoken_reply = "Siap, aku sudah catat dan nggak bakal panggil Tuan lagi ya."
        else:
            spoken_reply = "Oke, udah aku catat di memori ya!"

    return spoken_reply


def pick_idle_mood():
    """Ambil mood secara acak tanpa pengulangan sampai semua variasi terpakai."""
    global mood_deck
    if not mood_deck:
        mood_deck = list(IDLE_MOODS)
        random.shuffle(mood_deck)
    return mood_deck.pop()


def record(c, wait_sec=MAX_SEC, max_sec=WAKE_MAX_SEC):
    """Rekam selama user masih bicara; tunggu wait_sec (~3,5-4 dtk) sebelum vonis tidak menjawab."""
    buf = bytearray()
    pos, started, quiet = 0, False, 0
    voice_streak, voice_total, win_idx = 0, 0, 0
    min_wait_bytes = int(3.0 * 32000)  # Minimal tunggu ~3 detik jika baru ada bunyi singkat (<400ms)
    while len(buf) < max_sec * 32000:
        if not started and len(buf) >= wait_sec * 32000:
            break
        try:
            d = c.recv(4096)
        except socket.timeout:
            break
        except OSError:
            break  # ESP32 memutus koneksi (tombol ditekan lagi)
        if not d:
            break
        buf += d
        while len(buf) - pos >= WIN:
            w = np.frombuffer(bytes(buf[pos:pos + WIN]), np.int16).astype(np.float32)
            pos += WIN
            win_idx += 1
            w -= w.mean()  # Hilangkan DC offset agar deteksi hening (RMS) akurat
            rms = float(np.sqrt(np.mean(w * w)))
            print(f"rms={rms:6.0f}", end="\r")
            # Abaikan 2 window pertama (200ms) saat mic baru buka agar klik/transisi tidak memicu started palsu
            if win_idx <= 2:
                continue
            if rms > SPEECH_RMS:
                voice_streak += 1
                voice_total += 1
                quiet = 0
                if voice_streak >= 2:  # Minimal 200ms suara beruntun baru dianggap mulai bicara
                    started = True
            else:
                voice_streak = 0
                if started:
                    quiet += 1
                    if quiet >= SILENCE_WIN:
                        # Jika suara sangat pendek (<400ms, misal batuk/klik) dan belum 3 detik, lanjut tunggu user bicara
                        if voice_total < 4 and len(buf) < min_wait_bytes:
                            started = False
                            quiet = 0
                            voice_total = 0
                        else:
                            return bytes(buf)
    return bytes(buf) if (started and voice_total >= 2) else b""


def transcribe(pcm):
    t0 = time.time()
    a = np.frombuffer(pcm, np.int16).astype(np.float32)
    a -= a.mean()
    a *= 0.9 / max(float(np.abs(a).max()), 1.0)
    segs, _ = stt.transcribe(
        a,
        language="id",
        beam_size=1,
        best_of=1,
        initial_prompt="Baymax, Bymax, Sayang, bangun, tidur, putar radio, ganti channel, volume, berita hari ini, berhenti sesi.",
        condition_on_previous_text=False,
        vad_filter=True,
        vad_parameters=dict(min_silence_duration_ms=300)
    )
    txt = " ".join(s.text for s in segs).strip()
    ms = int((time.time() - t0) * 1000)
    with monitor_lock:
        MONITOR_STATE["last_stt_ms"] = ms
    return txt


def clean_response(t):
    if not t:
        return ""
    # Hapus tag <think> jika ada model reasoning
    t = re.sub(r"<think>.*?(?:</think>|$)", "", t, flags=re.DOTALL).strip()
    # Hapus blok pembaruan memori jika tersisa di respons (dengan atau tanpa penutup)
    t = re.sub(r"<<<MEMORY_UPDATE>>>.*?(?:<<<END_MEMORY_UPDATE>>>|$)", "", t, flags=re.DOTALL).strip()
    t = re.sub(r"\[MEMORY_UPDATE\].*?(?:\[/MEMORY_UPDATE\]|$)", "", t, flags=re.DOTALL).strip()
    t = re.sub(r"```(?:json)?.*?```", "", t, flags=re.DOTALL).strip()
    t = re.sub(r"<<<.*?>>>", "", t, flags=re.DOTALL).strip()
    t = re.sub(r"\{[^{}]*\"thought\"[^{}]*\}", "", t, flags=re.DOTALL).strip()
    # Hapus emoji Unicode, emoticon teks (:), :D, ^_^# dll), & aksi dalam bintang/kurung (*ketawa*, (senyum))
    t = re.sub(r"[\U00010000-\U0010ffff\u2600-\u27bf\ufe0f]", "", t)
    t = re.sub(r"\*[^*]{1,40}\*", "", t)
    t = re.sub(r"\((?:ketawa|tertawa|tersenyum|senyum|menghela|bergumam|cekikikan|cemberut|sedih|marah|malu|nyengir|mengangguk)[^)]*\)", "", t, flags=re.IGNORECASE)
    t = re.sub(r"(?:(?<=\s)|^)(?:[:;=8][-o*']?[)D(\[\]pP/\\3]|<3|\^_?\^|T_T|>_<|xD|XD)(?=\s|[.,!?]|$)", "", t)
    # Hapus format bullet / list bernomor agar menjadi kalimat percakapan lisan alami
    t = re.sub(r"(?m)^\s*(?:[-•*]|\d+[.)])\s+", "", t)
    t = re.sub(r"\s*\n+\s*", " ", t).strip()
    # Hapus label/prefix prompt yang kadang bocor dari LLM (mis. "[Konteks...]", "AI:", "Jawaban:")
    t = re.sub(r"^\s*\[[^\]]{1,120}\]\s*", "", t).strip()
    t = re.sub(r"^(?:AI|Asisten|Jawaban|Respon)\s*:\s*", "", t, flags=re.IGNORECASE).strip()
    t = t.replace("*", "").replace("#", "").strip()
    t = re.sub(r"\s{2,}", " ", t).strip()

    mem = load_memory()
    user_addr = get_active_call_name()
    forbid_tuan = mem.get("forbid_tuan") or bool(user_addr)

    # 1. Bersihkan kata 'Tuan' / 'Tuhan' / 'tuanya'
    if forbid_tuan:
        if user_addr:
            t = re.sub(r"\b(?:Tuan|tuan|Tuhan|tuanya)\b", user_addr, t)
        else:
            t = re.sub(r"\b(?:Tuan|tuan|Tuhan|tuanya)\b\s*,?", "", t)
            t = re.sub(r"\s{2,}", " ", t).strip()

    # 2. Terapkan custom suffix jika ada di memori
    suffix = mem.get("custom_suffix")
    if suffix and t:
        suf_clean = suffix.strip()
        if not t.rstrip(".!?, ").lower().endswith(suf_clean.lower()):
            m_punct = re.search(r"([.!?]+)$", t)
            punct = m_punct.group(1) if m_punct else ""
            t_base = t[:len(t)-len(punct)].rstrip()
            t = f"{t_base} {suf_clean}{punct if punct else ''}"
    return t


def is_end_cmd(t):
    if not t:
        return False
    clean = t.strip().lower()
    if any(q in clean for q in ("kenapa", "mengapa", "berapa", "apakah", "bagaimana", "gimana", "siapa")):
        return False
    return bool(END_CMD_RE.search(clean))


SLEEP_CMD_RE = re.compile(
    r"\b("
    r"(?:kamu|lo|lu|kau|engkau)?\s*(?:bisa|boleh|silakan|ayo|pergi|masuk|saatnya|waktunya|mau)?\s*(?:ke\s+)?(?:mode\s+)?(?:tidur|sleep|istirahat)\b|"
    r"(?:tidur|sleep|istirahat)\s*(?:dulu|kamu|ya|sana|lah)\b|"
    r"selamat\s+tidur|met\s+tidur|"
    r"tidur"
    r")\b",
    re.IGNORECASE,
)


def is_sleep_cmd(t):
    """Mendeteksi perintah tidur: 'kamu tidur', 'tidurlah', 'mode sleep', 'istirahat dulu', dsb."""
    if not t:
        return False
    t_clean = t.strip().lower()
    # Pertanyaan informasi tentang tidur tidak boleh dianggap sebagai perintah masuk mode sleep
    if any(q in t_clean for q in ("kenapa", "mengapa", "berapa", "apakah", "bagaimana", "gimana", "siapa")):
        return False
    return bool(SLEEP_CMD_RE.search(t_clean))


def has_wake_word(t):
    """Cocokkan kata panggil 'sayang' atau 'bymax'/'baymax' (beserta variasi STT); tolak 'saya'/'sayangnya'."""
    return bool(WAKE_RE.search(t or ""))


def is_bymax_wake(t):
    """True jika kata panggil yang diucapkan adalah 'bymax'/'baymax' (bukan 'sayang')."""
    return bool(BYMAX_RE.search(t or "")) and not bool(SAYANG_RE.search(t or ""))


def is_sleep_wake(t):
    """Mengecek apakah suara user saat mode sleep memenuhi syarat bangun:
    Hanya bangun ketika memanggil: nama dia (Bymax/Baymax), sayang, atau kata bangun.
    Tidak boleh lainnya (abaikan perintah tidur, stop, dan obrolan lainnya)."""
    if not t:
        return False
    t_clean = t.strip().lower()
    # Jika mengandung kata bangun eksplisit, izinkan bangun
    if BANGUN_RE.search(t_clean):
        return True
    # Jika tidak ada kata bangun, tolak semua perintah tidur, stop, dan penutup
    if re.search(r"\b(tidur|istirahat|bobok|rehat|berhenti|stop|matikan|selesai|tutup|cukup)\b", t_clean):
        return False
    if is_sleep_cmd(t_clean) or is_end_cmd(t_clean):
        return False
    return bool(BYMAX_RE.search(t_clean) or SAYANG_RE.search(t_clean))


def strip_wake_word(t):
    """Ambil isi pertanyaan setelah kata panggil ('sayang'/'bymax'/'bangun') dihapus."""
    s = WAKE_RE.sub("", t or "", count=1)
    s = BANGUN_RE.sub("", s).strip()
    return re.sub(r"^[\s,.:;!?-]+", "", s).strip()


def is_no_reply(t):
    t = re.sub(r"[^\w\s]", " ", (t or "").lower()).strip()
    words = t.split()
    return bool(words) and len(words) <= 5 and any(k in t for k in NO_WORDS)


HARI_ID = ("Senin", "Selasa", "Rabu", "Kamis", "Jumat", "Sabtu", "Minggu")
BULAN_ID = (
    "", "Januari", "Februari", "Maret", "April", "Mei", "Juni",
    "Juli", "Agustus", "September", "Oktober", "November", "Desember",
)

TIME_CAL_RE = re.compile(
    r"\b("
    r"(?:sekarang\s+|cek\s+|lihat\s+|info\s+)?(?:jam|pukul)\s*(?:berapa|brp|sekarang)|"
    r"(?:hari\s+ini\s+|sekarang\s+|ini\s+|cek\s+|lihat\s+)?tanggal\s*(?:berapa|brp|hari\s+ini|sekarang)|"
    r"(?:hari\s+ini\s+|sekarang\s+|ini\s+)?hari\s+apa|"
    r"(?:sekarang\s+|ini\s+)?bulan\s+(?:apa|berapa)|"
    r"(?:sekarang\s+|ini\s+)?tahun\s+(?:berapa|apa)|"
    r"kalender(?:\s+hari\s+ini)?"
    r")\b",
    re.IGNORECASE,
)


def process_time_calendar_command(text):
    """Deteksi pertanyaan jam/hari/tanggal/bulan/tahun (bisa langsung tanpa wake word) dan jawab instan."""
    if not text:
        return None
    t = text.strip().lower()
    if not TIME_CAL_RE.search(t):
        return None
    now = datetime.now()
    hari = HARI_ID[now.weekday()]
    bulan = BULAN_ID[now.month]
    suasana = (
        "pagi" if 4 <= now.hour < 11 else
        "siang" if 11 <= now.hour < 15 else
        "sore" if 15 <= now.hour < 18 else
        "malam"
    )
    jam_12 = now.hour % 12 or 12
    menit_part = f" lewat {now.minute} menit" if now.minute > 0 else " pas"

    ask_jam = bool(re.search(r"\b(?:jam|pukul)\b", t))
    ask_tgl = bool(re.search(r"\btanggal\b|\bkalender\b", t))
    ask_hari = bool(re.search(r"\bhari\s+apa\b", t))
    ask_bulan = bool(re.search(r"\bbulan\s+(?:apa|berapa)\b", t))
    ask_tahun = bool(re.search(r"\btahun\s+(?:berapa|apa)\b", t))

    parts = []
    if ask_jam:
        parts.append(f"Sekarang jam {jam_12}{menit_part} {suasana}")
    if ask_hari and not ask_tgl:
        parts.append(f"Hari ini hari {hari}")
    if ask_tgl:
        parts.append(f"Hari ini hari {hari}, tanggal {now.day} {bulan} {now.year}")
    if ask_bulan and not ask_tgl:
        parts.append(f"Sekarang bulan {bulan} {now.year}")
    if ask_tahun and not ask_tgl and not ask_bulan:
        parts.append(f"Sekarang tahun {now.year}")

    if not parts:
        return f"Sekarang jam {jam_12}{menit_part} {suasana}, hari {hari} tanggal {now.day} {bulan} {now.year}."
    return ". ".join(parts) + "."


def time_context():
    now = datetime.now()
    suasana = (
        "pagi" if 4 <= now.hour < 11 else
        "siang" if 11 <= now.hour < 15 else
        "sore" if 15 <= now.hour < 18 else
        "malam"
    )
    return f"[Waktu server saat ini: {now.strftime('%H:%M')} ({suasana}), tanggal {now.strftime('%Y-%m-%d')}.]"


def ask(q, extra_instruction=""):
    global ignored_streak, current_mood
    ignored_streak = 0  # User merespons -> reset counter dicuekin
    ql = (q or "").lower()
    if any(k in ql for k in ("sedih", "capek", "lelah", "pusing", "gagal", "sakit", "bete", "kesel", "marah", "masalah")):
        current_mood = "sedih"
    elif any(k in ql for k in ("senang", "berhasil", "menang", "gajian", "hore", "asik", "keren", "bahagia", "lulus", "sukses")):
        current_mood = "gembira"
    elif current_mood in ("ngambek", "marah"):
        current_mood = "ceria"

    apply_heuristic_safety(q)
    mem = load_memory()
    user_addr = get_active_call_name()
    forbid_tuan = mem.get("forbid_tuan") or bool(user_addr)
    if user_addr:
        addr_rule = (
            f"DILARANG KERAS memanggil 'Tuan'. Panggil user dengan nama/sebutan '{user_addr}'. "
            f"Jika dalam mode sayang, panggil 'sayang {user_addr}' atau '{user_addr}'."
        )
    elif forbid_tuan:
        addr_rule = "DILARANG KERAS memanggil 'Tuan'/'Tuhan'/'tuanya'. Panggil user secara santai dan netral atau 'kamu'."
    elif current_call_address == "Tuan":
        addr_rule = "Panggil user secara santai dan netral. Jangan gunakan kata 'Tuan'."
    else:
        addr_rule = "Panggil user dengan panggilan akrab 'sayang' atau santai. DILARANG memanggil 'Tuan'."

    topic_rule = (
        "Wajib ikuti topik yang sedang dibicarakan user saat ini. "
        "Tanggapi secara manusiawi, ekspresif, dan berempati (ikut senang kalau ada kabar baik, ikut sedih/menenangkan kalau user curhat sedih/capek). "
        "Jika ada kata typo atau rancu dari mikrofon, tebak maksudnya dengan ramah dan pemaaf, jangan mendebat atau menanyakan kata typo tersebut. "
        "DILARANG memberi daftar poin/bullet atau emoji; jawab langsung 1-2 kalimat lisan mengalir."
    )
    news_ctx = ""
    if any(k in ql for k in ("berita", "trend", "trending", "viral", "rame", "kabar dunia", "terbaru", "hari ini ada apa")):
        headlines = fetch_today_news()
        if headlines:
            news_ctx = "Headline berita aktual Indonesia hari ini (bahas santai seperti teman ngobrol, bukan penyiar): " + " | ".join(headlines[:5])

    cognitive_rule = (
        "Jika dan HANYA jika user secara eksplisit meminta mengingat nama, mengubah panggilan, menyimpan fakta, atau membuat pengingat/reminder, "
        "tulis blok JSON singkat sebelum jawabanmu:\n"
        "<<<MEMORY_UPDATE>>>\n"
        '{"thought":"ringkas","user_name":null,"call_sign":null,"forbid_tuan":false,"custom_suffix":null,"custom_wake_reply":null,"add_fact":null,"add_reminder":null,"reset_memory":false}\n'
        "<<<END_MEMORY_UPDATE>>>\n"
        "Untuk obrolan biasa, JANGAN tulis blok JSON sama sekali. "
        "DILARANG KERAS mengulang instruksi, menulis label seperti 'Jawaban:' atau '[...]', atau menjelaskan aturan sistem. "
        "Langsung ucapkan 1-2 kalimat balasan lisan yang natural seperti teman ngobrol sungguhan."
    )
    mem_context = format_memory_context()
    system_prompt = "\n".join(p for p in (
        SYSTEM,
        time_context(),
        f"Mood kamu saat ini: {current_mood}.",
        addr_rule,
        topic_rule,
        news_ctx,
        mem_context,
        cognitive_rule,
        extra_instruction,
    ) if p and p.strip())

    raw_content = call_llm(
        [{"role": "system", "content": system_prompt}] + history[-10:] + [
            {"role": "user", "content": q}
        ],
        max_tokens=1024,
        temperature=0.85,
        timeout=60,
        label="ask",
    )

    if raw_content:
        spoken_part = parse_and_apply_llm_memory(raw_content)
        t = clean_response(spoken_part)
    else:
        # Fallback lokal jika API AI tidak terjangkau
        t = clean_response(apply_heuristic_safety(q, return_reply=True) or "")

    if not t:
        t = "Hmm, barusan suaranya agak putus-putus di tempatku, boleh ulangi sekali lagi?"
    monitor_log("user", q)
    monitor_log("ai", t)
    history.append({"role": "user", "content": q})
    history.append({"role": "assistant", "content": t})
    return t


def _is_too_similar(candidate, past_list):
    if not candidate or not past_list:
        return False
    w_new = set(re.findall(r"\w+", candidate.lower()))
    if len(w_new) < 4:
        return False
    for old in past_list[-5:]:
        w_old = set(re.findall(r"\w+", old.lower()))
        if not w_old:
            continue
        inter = len(w_new & w_old)
        union = len(w_new | w_old)
        if union > 0 and (inter / union) >= 0.60:
            return True
    return False


def generate_spontaneous(instruction, fallback=None, use_news=False):
    now = datetime.now()
    suasana = (
        "pagi" if 4 <= now.hour < 11 else
        "siang" if 11 <= now.hour < 15 else
        "sore" if 15 <= now.hour < 18 else
        "malam"
    )
    avoid = ""
    if recent_spontaneous:
        avoid = " JANGAN ulangi atau tiru kalimat ini: " + " | ".join(
            f'"{s}"' for s in recent_spontaneous[-5:]
        ) + "."
    user_addr = get_active_call_name()
    addr_note = f" Panggil user dengan '{user_addr}'. DILARANG panggil 'Tuan'." if user_addr else " DILARANG panggil 'Tuan'."

    news_note = ""
    if use_news:
        headlines = fetch_today_news()
        if headlines:
            picked = random.choice(headlines[:8])
            news_note = f" Topik berita/tren hari ini untuk di-yapping-kan santai: '{picked}'."

    spont_system = (
        f"{SYSTEM}\n"
        f"Konteks waktu: {suasana} ({now.strftime('%H:%M')}). Mood saat ini: {current_mood}.\n"
        f"Situasi: {instruction}{news_note}{avoid}{addr_note}\n"
        "DILARANG mengulang instruksi, tanda kurung siku, emoji, atau format daftar. "
        "Langsung ucapkan 1-2 kalimat dialog lisan yang segar, spontan, dan tidak template."
    )
    t = ""
    for attempt in range(2):
        user_trigger = (
            "Lagi hening nih, mulai obrolan santai duluan ya."
            if attempt == 0 else
            "Ganti topik obrolan lain yang lebih segar dan natural."
        )
        raw_spont = call_llm(
            [{"role": "system", "content": spont_system}] + history[-4:] + [
                {"role": "user", "content": user_trigger}
            ],
            max_tokens=600,
            temperature=0.95,
            timeout=30,
            label="spontaneous",
        )
        cand = clean_response(raw_spont) if raw_spont else ""
        if cand and not _is_too_similar(cand, recent_spontaneous):
            t = cand
            break
    if not t:
        t = fallback or random.choice(SILENT_FALLBACKS)
    recent_spontaneous.append(t)
    monitor_log("ai", t)
    if len(recent_spontaneous) > 8:
        recent_spontaneous.pop(0)
    history.append({"role": "user", "content": "(hening sejenak)"})
    history.append({"role": "assistant", "content": t})
    return t


def _strip_leaked_thinking(content):
    """Bersihkan tag <think> maupun bocoran chain-of-thought tanpa tag seperti 'Here's a thinking process: ...'."""
    if not content:
        return ""
    # 1. Hapus tag <think>...</think> (baik tertutup maupun terpotong)
    content = re.sub(r"<think>.*?(?:</think>|$)", "", content, flags=re.DOTALL | re.IGNORECASE).strip()
    if not content:
        return ""

    # 2. Deteksi bocoran thinking process tanpa tag (sering terjadi di beberapa model 9Router)
    cot_re = re.compile(
        r"^(?:here'?s\s+a\s+thinking\s+process|thinking\s+process|thought\s+process|step\s+1\b|1\.\s*\*?\*?analyze)",
        re.IGNORECASE,
    )
    if cot_re.search(content):
        # Cari penanda jawaban final jika sempat tertulis di akhir
        m_final = re.search(
            r"(?:final\s+(?:response|answer|output|reply)|output\s*final|jawaban\s*final|response)\s*:\s*(.+)$",
            content,
            flags=re.DOTALL | re.IGNORECASE,
        )
        if m_final:
            cand = m_final.group(1).strip().strip('"').strip("'")
            if cand and not cot_re.search(cand):
                return cand
        # Jika seluruh teks hanya potongan proses berpikir bahasa Inggris -> buang agar pakai fallback bersih
        print("[WARN] Deteksi bocoran thinking process dari LLM, dibuang agar tidak dibacakan TTS.")
        return ""
    return content


def call_llm(messages, max_tokens=1024, temperature=0.8, timeout=60, label="chat"):
    """Panggil LLM via 9Router / OpenAI-compatible API (matikan reasoning bila didukung, fallback otomatis)."""
    headers = {"Content-Type": "application/json"}
    if AI_API_KEY:
        headers["Authorization"] = f"Bearer {AI_API_KEY}"
    base_payload = {
        "model": AI_MODEL,
        "stream": False,
        "max_tokens": max_tokens,
        "temperature": temperature,
        "messages": messages,
    }
    t0 = time.time()
    try:
        # Coba matikan thinking/reasoning dulu agar respons cepat & langsung dialog lisan
        payload = dict(base_payload)
        payload["reasoning_effort"] = "none"
        r = http_session.post(AI_API_URL, headers=headers, json=payload, timeout=timeout)
        if r.status_code in (400, 422):
            # Jika provider/model tidak mendukung parameter reasoning_effort, ulangi tanpa parameter itu
            r = http_session.post(AI_API_URL, headers=headers, json=base_payload, timeout=timeout)
        r.raise_for_status()
        with monitor_lock:
            MONITOR_STATE["last_llm_ms"] = int((time.time() - t0) * 1000)
        data = r.json()
        content = ""
        if isinstance(data, dict):
            if "choices" in data and data["choices"]:
                msg = data["choices"][0].get("message") or {}
                content = msg.get("content") or ""
            elif "message" in data and isinstance(data["message"], dict):
                content = data["message"].get("content") or ""
        return _strip_leaked_thinking(content)
    except Exception as e:
        print(f"[WARN] AI {label} gagal ({AI_API_URL} / {AI_MODEL}):", e)
        monitor_set_state(error=f"AI {label}: {e}")
        monitor_log("error", f"AI {label} gagal: {e}")
        return ""


def _pcm_16k_stereo(raw_bytes):
    a = np.frombuffer(raw_bytes, np.int16).astype(np.float32)
    if len(a) == 0:
        return b""
    n = int(len(a) * 16000 / piper_rate)
    a = np.interp(np.linspace(0, len(a) - 1, n), np.arange(len(a)), a).astype(np.int16)
    return np.repeat(a, 2).tobytes()


_TTS_POOL = ThreadPoolExecutor(max_workers=2)


def _mood_edge_prosody():
    """Sesuaikan kecepatan & nada suara Edge-TTS mengikuti mood AI agar terdengar hidup dan tidak datar."""
    table = {
        "gembira": ("+6%", "+3Hz"),
        "ceria":   ("+4%", "+2Hz"),
        "manja":   ("-2%", "+4Hz"),
        "sedih":   ("-7%", "-3Hz"),
        "ngambek": ("+7%", "+4Hz"),
        "marah":   ("+10%", "+5Hz"),
    }
    return table.get(current_mood, ("+4%", "+2Hz"))


def _fetch_edge_mp3(sentence):
    rate, pitch = _mood_edge_prosody()
    async def _fetch():
        comm = edge_tts.Communicate(sentence, EDGE_TTS_VOICE, rate=rate, pitch=pitch)
        mp3 = bytearray()
        async for chunk in comm.stream():
            if chunk["type"] == "audio":
                mp3.extend(chunk["data"])
        return bytes(mp3)
    return asyncio.run(_fetch())


def _split_tts_sentences(text):
    """Pecah teks menjadi kalimat pendek agar kalimat pertama langsung bunyi sambil kalimat berikutnya di-prefetch."""
    raw = [s.strip() for s in re.split(r"(?<=[.!?])\s+", text.strip()) if s.strip()]
    if len(raw) <= 1:
        return raw or [text.strip()]
    merged = []
    for s in raw:
        if merged and len(merged[-1]) < 24:
            merged[-1] = merged[-1] + " " + s
        else:
            merged.append(s)
    return merged


def _edge_tts_chunks(text):
    """Sintesis suara perempuan natural via Microsoft Edge-TTS (id-ID-GadisNeural) per kalimat + prefetch paralel."""
    sentences = _split_tts_sentences(text)
    futures = [_TTS_POOL.submit(_fetch_edge_mp3, s) for s in sentences]
    for fut in futures:
        mp3_data = fut.result(timeout=20)
        if not mp3_data:
            continue
        container = av.open(io.BytesIO(mp3_data))
        resampler = av.AudioResampler(format="s16", layout="stereo", rate=16000)
        for frame in container.decode(audio=0):
            for rf in resampler.resample(frame):
                yield rf.to_ndarray().tobytes()
        container.close()


def tts_chunks(text):
    """Sintesis kalimat per kalimat. Gunakan Edge-TTS suara cewek jika online/aktif,
    otomatis fallback ke Piper offline di RAM bila offline atau bermasalah."""
    if not text or not text.strip():
        text = "Hmm."

    if HAS_EDGE_TTS and TTS_ENGINE == "edge":
        try:
            yielded = False
            for pcm in _edge_tts_chunks(text):
                yielded = True
                yield pcm
            if yielded:
                with monitor_lock:
                    MONITOR_STATE["active_tts"] = f"edge ({EDGE_TTS_VOICE})"
                return
        except Exception as e:
            print(f"[TTS-WARN] Edge-TTS error ({e}), beralih ke Piper TTS...")
            monitor_log("error", f"Edge-TTS error -> fallback Piper: {e}")

    # Fallback offline Piper TTS di RAM
    if tts_voice:
        with monitor_lock:
            MONITOR_STATE["active_tts"] = "piper (fallback)"
        syn_cfg = SynthesisConfig(length_scale=0.92, noise_scale=0.667, noise_w_scale=0.8) if SynthesisConfig else None
        synth_kwargs = {"syn_config": syn_cfg} if syn_cfg else {}
        for chunk in tts_voice.synthesize(text, **synth_kwargs):
            pcm = _pcm_16k_stereo(chunk.audio_int16_bytes)
            if pcm:
                yield pcm


def tts(text):
    return b"".join(tts_chunks(text))


def drain_recv(c):
    """Kuras sisa paket mic yang masih terbang di TCP buffer agar tidak memicu TCP RST saat sesi ditutup."""
    try:
        c.settimeout(0.15)
        while c.recv(4096):
            pass
    except (socket.timeout, OSError, AttributeError):
        pass
    try:
        c.settimeout(15)
    except (OSError, AttributeError):
        pass


def send_audio_and_maybe_listen(c, ans, force_listen=False, allow_question=True, sleep=False, radio=False):
    global last_interaction
    if radio:
        expect_reply = False
        flag = b"R"
    elif sleep:
        expect_reply = False
        flag = b"S"
    else:
        # Jika sesi masih lanjut, buka mic ('L') saat force_listen atau ada tanda tanya '?'
        expect_reply = bool(force_listen or (allow_question and "?" in ans))
        flag = b"L" if expect_reply else b"N"
    sent_any = False
    play_end_t = time.time()
    tts_t0 = time.time()
    mem = load_memory()
    vol = 0 if mem.get("muted", False) else mem.get("volume", 80)
    try:
        for chunk in tts_chunks(ans):
            chunk = apply_volume(chunk, vol)
            now = time.time()
            if not sent_any:
                with monitor_lock:
                    MONITOR_STATE["last_tts_ms"] = int((now - tts_t0) * 1000)
                c.sendall(flag + chunk)
                play_end_t = now + (len(chunk) / 64000.0)
                sent_any = True
            else:
                c.sendall(chunk)
                play_end_t = max(now, play_end_t) + (len(chunk) / 64000.0)
        if not sent_any:
            return False
        rem_sec = max(0.0, play_end_t - time.time())
        if radio:
            # Langsung lanjut ke stream_radio_to_client tanpa menutup koneksi atau menunggu idle
            return False
        if not expect_reply:
            # Tunggu sisa audio selesai diputar di ESP32 sebelum menutup koneksi (mencegah suara terpotong)
            try:
                c.settimeout(rem_sec + 0.35)
                c.recv(1)
            except (socket.timeout, OSError, AttributeError):
                pass
        else:
            try:
                c.settimeout(max(15.0, rem_sec + 12.0))
            except (OSError, AttributeError):
                pass
    except OSError:
        print("[INFO] Koneksi ditutup ESP32 saat memutar suara")
        return False
    last_interaction = time.time()
    return expect_reply


def conversation_loop(c, max_turns=0, keep_listening=False):
    global last_interaction, ignored_streak, current_mood
    turns = 0
    while not max_turns or turns < max_turns:
        pcm = record(c)
        try:
            c.sendall(b"S")  # Beritahu ESP32 berhenti merekam
        except OSError:
            break
        drain_recv(c)  # Buang sisa paket mic di buffer agar socket bersih
        last_interaction = time.time()
        text = transcribe(pcm) if pcm else ""
        monitor_dev_stt("CHAT", "ACCEPTED" if text else "EMPTY", text, pcm, MONITOR_STATE.get("last_stt_ms", 0))
        print("\nKamu:", text)
        if not text:
            ignored_streak += 1
            if ignored_streak == 1:
                current_mood = "ngambek"
                prompt_cuek = SILENT_PROMPT
            elif ignored_streak == 2:
                current_mood = "ngambek"
                prompt_cuek = (
                    "Dia sudah dua kali berturut-turut tidak menjawab saat diajak ngobrol. "
                    "Ekspresikan rasa ngambek/kesal secara manja dan natural, lalu bilang kamu mau diam dulu. Jangan bertanya."
                )
            else:
                current_mood = "marah"
                prompt_cuek = (
                    "Dia sudah berkali-kali mencuekin kamu saat kamu ajak bicara! "
                    "Tunjukkan nada kesal/marah ringan yang manusiawi karena dicuekin terus, lalu bilang kamu bakal diam sampai dia panggil sendiri. Jangan bertanya."
                )
            cuek = generate_spontaneous(prompt_cuek, fallback=random.choice(SILENT_FALLBACKS))
            cuek = clean_response(cuek)
            print("AI  :", cuek)
            send_audio_and_maybe_listen(c, cuek, force_listen=False, allow_question=False)
            break
        user_addr = get_active_call_name()
        if is_sleep_cmd(text):
            print(f"[CMD] Masuk mode sleep lewat perintah suara: {text!r}")
            if current_call_address == "Tuan":
                addr_txt = f" {user_addr}" if user_addr else ""
                sahut = f"Baik{addr_txt}, saya akan masuk mode tidur. Panggil jika butuh bantuan."
            else:
                sahut = f"Iya sayang {user_addr}, aku tidur dulu ya. Panggil aku lagi kalau butuh." if user_addr else "Iya sayang, aku tidur dulu ya. Panggil aku lagi kalau butuh."
            sahut = clean_response(sahut)
            print("AI  :", sahut)
            send_audio_and_maybe_listen(c, sahut, force_listen=False, allow_question=False, sleep=True)
            break
        if is_end_cmd(text) or is_no_reply(text):
            print(f"[CMD] Sesi diakhiri lewat perintah suara: {text!r}")
            if current_call_address == "Tuan":
                addr_txt = f" {user_addr}" if user_addr else ""
                pamit = f"Baik{addr_txt}, sesi percakapan selesai. Saya kembali siaga."
            else:
                pamit = f"Yaudah kalau gitu kita istirahat dulu ya {user_addr}, panggil aku lagi kalau butuh." if user_addr else "Yaudah kalau gitu kita istirahat dulu ya, panggil aku lagi kalau butuh."
            pamit = clean_response(pamit)
            print("AI  :", pamit)
            send_audio_and_maybe_listen(c, pamit, force_listen=False, allow_question=False)
            break
        # Cek perintah jam / kalender instan sebelum tanya LLM
        time_ans = process_time_calendar_command(text)
        if time_ans:
            print(f"[TIME-CMD] {time_ans}")
            monitor_log("user", text)
            monitor_log("ai", time_ans)
            send_audio_and_maybe_listen(c, time_ans, force_listen=False, allow_question=False)
            break

        # Cek perintah radio dulu sebelum tanya AI
        radio_res = process_radio_command(text)
        if radio_res[0] == "play":
            action, station, msg = radio_res
            print(f"[RADIO-CMD] {msg}")
            send_audio_and_maybe_listen(c, msg, force_listen=False, allow_question=False, radio=True)
            stream_radio_to_client(c, station)
            break  # Radio stream mengambil alih koneksi
        elif radio_res[0] == "stop":
            action, station, msg = radio_res
            print(f"[RADIO-CMD] {msg}")
            send_audio_and_maybe_listen(c, msg, force_listen=False, allow_question=False)
            # Lanjut ke obrolan biasa
        elif radio_res[0] == "info":
            action, station, msg = radio_res
            print(f"[RADIO-CMD] {msg}")
            send_audio_and_maybe_listen(c, msg, force_listen=False, allow_question=False)
            # Lanjut ke obrolan biasa


        ans = ask(text)
        print("AI  :", ans)
        if not ans:
            try:
                c.sendall(b"N")
            except OSError:
                pass
            break
        turns += 1
        if max_turns and turns >= max_turns:
            # Siklus auto selesai: tutup dengan gumaman, tanpa pertanyaan
            closing = generate_spontaneous(CLOSE_PROMPT, fallback="Hmm yaudah deh, lanjut nanti lagi ya.")
            closing = clean_response(closing)
            print("AI  :", closing)
            send_audio_and_maybe_listen(c, closing, force_listen=False, allow_question=False)
            break
        # Mode Button: mic lanjut terus; Mode Auto: hanya jika AI bertanya
        expect_reply = send_audio_and_maybe_listen(c, ans, force_listen=keep_listening)
        if not expect_reply:
            break


def panggil_session(c, initial_text, is_from_sleep=False):
    """Mode Panggil ('sayang'/'bymax'/'bangun'): tanya-jawab unlimited selama user merespons; berhenti otomatis saat user diam."""
    global last_interaction, current_call_address
    bymax_mode = is_bymax_wake(initial_text)
    user_addr = get_active_call_name()
    current_call_address = "Tuan" if bymax_mode else "sayang"
    query = strip_wake_word(initial_text)

    # Jika sedang bangun dari tidur, JANGAN proses perintah tidur atau berhenti (abaikan)
    if not is_from_sleep:
        # Cek apakah user menyuruh tidur: "kamu tidur", "tidurlah", dsb.
        if is_sleep_cmd(query or initial_text):
            print(f"[CMD] Masuk mode sleep lewat panggilan suara: {initial_text!r}")
            if bymax_mode:
                addr_txt = f" {user_addr}" if user_addr else ""
                sahut = f"Baik{addr_txt}, saya akan masuk mode tidur. Panggil jika butuh bantuan."
            else:
                sahut = f"Iya sayang {user_addr}, aku tidur dulu ya. Panggil aku lagi kalau butuh." if user_addr else "Iya sayang, aku tidur dulu ya. Panggil aku lagi kalau butuh."
            sahut = clean_response(sahut)
            print("AI  :", sahut)
            send_audio_and_maybe_listen(c, sahut, force_listen=False, allow_question=False, sleep=True)
            return

        # Cek apakah user menyuruh berhenti sesi: "berhenti sesion", "stop sesi", dsb.
        if is_end_cmd(query or initial_text):
            print(f"[CMD] Sesi diakhiri lewat panggilan suara: {initial_text!r}")
            if bymax_mode:
                addr_txt = f" {user_addr}" if user_addr else ""
                pamit = f"Baik{addr_txt}, sesi percakapan selesai. Saya kembali siaga."
            else:
                pamit = f"Iya sayang {user_addr}, kita berhenti ngobrol dulu ya. Panggil aku lagi kalau butuh." if user_addr else "Iya sayang, kita berhenti ngobrol dulu ya. Panggil aku lagi kalau butuh."
            pamit = clean_response(pamit)
            print("AI  :", pamit)
            send_audio_and_maybe_listen(c, pamit, force_listen=False, allow_question=False)
            return

    mem = load_memory()
    if not query:
        custom_wake = mem.get("custom_wake_reply")
        if is_from_sleep or BANGUN_RE.search(initial_text):
            if bymax_mode:
                sahut = f"Baik {user_addr}, saya sudah bangun dan siap membantu. Ada apa?" if user_addr else "Baik, saya sudah bangun dan siap membantu. Ada apa?"
            else:
                sahut = f"Hoam... iya {user_addr}, aku udah bangun kok. Ada apa sayang?" if user_addr else "Hoam... iya, aku udah bangun kok. Ada apa sayang?"
        elif custom_wake and bymax_mode:
            sahut = custom_wake
        elif bymax_mode:
            sahut = f"Iya {user_addr}, ada apa? Ada yang bisa Bymax bantu?" if user_addr else "Iya, ada apa? Ada yang bisa Bymax bantu?"
        else:
            sahut = f"Iya sayang {user_addr}, ada apa? Mau minta bantu atau tanya apa nih?" if user_addr else "Iya sayang, ada apa? Mau minta bantu atau tanya apa nih?"
        sahut = clean_response(sahut)
        print("AI  :", sahut)
        if not send_audio_and_maybe_listen(c, sahut, force_listen=True):
            return
    else:
        # Cek perintah jam / kalender instan sebelum tanya LLM
        time_ans = process_time_calendar_command(query)
        if time_ans:
            print(f"[TIME-CMD] {time_ans}")
            monitor_log("user", query)
            monitor_log("ai", time_ans)
            send_audio_and_maybe_listen(c, time_ans, force_listen=False, allow_question=False)
            return

        # Cek perintah radio dulu sebelum tanya AI
        radio_res = process_radio_command(query)
        if radio_res[0] == "play":
            action, station, msg = radio_res
            print(f"[RADIO-CMD] {msg}")
            send_audio_and_maybe_listen(c, msg, force_listen=False, allow_question=False, radio=True)
            stream_radio_to_client(c, station)
            return # Radio stream mengambil alih koneksi
        elif radio_res[0] == "stop":
            action, station, msg = radio_res
            print(f"[RADIO-CMD] {msg}")
            send_audio_and_maybe_listen(c, msg, force_listen=False, allow_question=False)
            # Lanjut ke obrolan biasa
        elif radio_res[0] == "info":
            action, station, msg = radio_res
            print(f"[RADIO-CMD] {msg}")
            send_audio_and_maybe_listen(c, msg, force_listen=False, allow_question=False)
            # Lanjut ke obrolan biasa

        ans = ask(
            query,
            extra_instruction="Tanggapi topik user ini secara santai, cerdas, dan natural. Tetap fokus pada apa yang dibicarakan user."
        )
        print("AI  :", ans)
        if not send_audio_and_maybe_listen(c, ans, force_listen=True):
            return

    # Lanjutkan tanya-jawab tanpa batas (unlimited) sampai user tidak merespons / mengakhiri
    conversation_loop(c, max_turns=WAKE_MAX_TURNS, keep_listening=True)


WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


class WebSocketSocketAdapter:
    """Adapter RFC 6455 WebSocket yang meniru interface socket (recv/sendall/settimeout/close)
    agar seluruh protokol streaming audio ESP32 berjalan mulus lewat Cloudflare Tunnel (wss://)."""

    def __init__(self, sock):
        self._sock = sock
        self._buf = bytearray()
        self._closed = False

    def settimeout(self, timeout):
        self._sock.settimeout(timeout)

    def _recv_exact(self, n):
        out = bytearray()
        while len(out) < n:
            chunk = self._sock.recv(n - len(out))
            if not chunk:
                raise EOFError("WebSocket EOF")
            out.extend(chunk)
        return bytes(out)

    def _send_frame(self, opcode, payload=b""):
        if self._closed:
            raise OSError("WebSocket closed")
        length = len(payload)
        header = bytearray([0x80 | (opcode & 0x0F)])
        if length < 126:
            header.append(length)
        elif length < 65536:
            header.append(126)
            header.extend(struct.pack("!H", length))
        else:
            header.append(127)
            header.extend(struct.pack("!Q", length))
        self._sock.sendall(bytes(header) + payload)

    def sendall(self, data):
        if not data:
            return
        if isinstance(data, memoryview):
            data = data.tobytes()
        elif isinstance(data, bytearray):
            data = bytes(data)
        self._send_frame(0x2, data)

    def recv(self, bufsize):
        if self._buf:
            out = bytes(self._buf[:bufsize])
            del self._buf[:bufsize]
            return out
        if self._closed:
            return b""

        while True:
            try:
                hdr = self._recv_exact(2)
            except EOFError:
                self._closed = True
                return b""

            b1, b2 = hdr[0], hdr[1]
            opcode = b1 & 0x0F
            masked = bool(b2 & 0x80)
            length = b2 & 0x7F

            try:
                if length == 126:
                    length = struct.unpack("!H", self._recv_exact(2))[0]
                elif length == 127:
                    length = struct.unpack("!Q", self._recv_exact(8))[0]
                mask_key = self._recv_exact(4) if masked else b""
                payload = self._recv_exact(length) if length > 0 else b""
            except EOFError:
                self._closed = True
                return b""

            if masked and payload:
                payload = bytes(b ^ mask_key[i & 3] for i, b in enumerate(payload))

            if opcode == 0x8:  # Close
                try:
                    self._send_frame(0x8, b"")
                except OSError:
                    pass
                self._closed = True
                return b""
            elif opcode == 0x9:  # Ping -> reply Pong
                try:
                    self._send_frame(0xA, payload)
                except OSError:
                    self._closed = True
                    return b""
                continue
            elif opcode == 0xA:  # Pong
                continue
            elif opcode in (0x0, 0x1, 0x2):  # Continuation, Text, Binary
                if not payload:
                    continue
                self._buf.extend(payload)
                out = bytes(self._buf[:bufsize])
                del self._buf[:bufsize]
                return out

    def shutdown(self, how=socket.SHUT_RDWR):
        if not self._closed:
            try:
                self._send_frame(0x8, b"")
            except OSError:
                pass
            self._closed = True
        try:
            self._sock.shutdown(how)
        except OSError:
            pass

    def close(self):
        self._closed = True
        try:
            self._sock.close()
        except OSError:
            pass


MONITOR_HTML = """<!DOCTYPE html>
<html lang="id">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>AIBot-Voice Monitor</title>
<style>
  :root{--bg:#0b1120;--card:#111827;--bd:#1f2937;--txt:#f8fafc;--mut:#94a3b8;--pri:#38bdf8;--ok:#22c55e;--warn:#f59e0b;--err:#ef4444}
  *{box-sizing:border-box}
  body{margin:0;padding:16px;font-family:system-ui,-apple-system,sans-serif;background:var(--bg);color:var(--txt);font-size:14px}
  .wrap{max-width:1040px;margin:auto}
  .top{display:flex;flex-wrap:wrap;align-items:center;justify-content:space-between;gap:10px;margin-bottom:14px;border-bottom:1px solid var(--bd);padding-bottom:12px}
  h1{margin:0;font-size:18px;display:flex;align-items:center;gap:8px}
  .badge{font-size:12px;padding:3px 9px;border-radius:999px;font-weight:700;background:#1e293b;color:var(--mut)}
  .badge.on{background:rgba(34,197,94,.16);color:var(--ok)}
  .badge.off{background:rgba(239,68,68,.16);color:var(--err)}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(175px,1fr));gap:10px;margin-bottom:14px}
  .card{background:var(--card);border:1px solid var(--bd);border-radius:10px;padding:12px}
  .lbl{font-size:11px;color:var(--mut);text-transform:uppercase;letter-spacing:.4px}
  .val{font-size:17px;font-weight:700;margin-top:4px;word-break:break-word}
  .cols{display:grid;grid-template-columns:2fr 1fr;gap:12px}
  @media(max-width:760px){.cols{grid-template-columns:1fr}}
  .log-list{max-height:460px;overflow-y:auto;display:flex;flex-direction:column;gap:6px;margin-top:8px}
  .log{padding:8px 10px;border-radius:8px;background:#0f172a;border-left:3px solid #475569;font-size:13px;line-height:1.4}
  .log.user{border-color:#38bdf8}.log.ai{border-color:#22c55e}.log.event{border-color:#f59e0b}.log.error{border-color:#ef4444}
  .ts{font-family:monospace;font-size:11px;color:var(--mut);margin-right:6px}
  .tag{font-size:10px;font-weight:700;text-transform:uppercase;padding:1px 5px;border-radius:4px;margin-right:6px;background:#1e293b}
  .kv{display:flex;justify-content:space-between;padding:5px 0;border-bottom:1px solid var(--bd);font-size:13px}
  .kv:last-child{border-bottom:0}
  ul{margin:6px 0 0;padding-left:18px;font-size:13px;color:#cbd5e1}
  .auth-box{max-width:380px;margin:60px auto;background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:20px}
  input{width:100%;padding:10px;border-radius:8px;border:1px solid #334155;background:#0f172a;color:#fff;margin:8px 0 12px}
  button{background:#2563eb;color:#fff;border:0;padding:8px 14px;border-radius:8px;font-weight:600;cursor:pointer}
  button.sec{background:#1e293b;color:#cbd5e1;font-size:12px;padding:6px 10px}
</style>
</head>
<body>
<div id="auth" class="auth-box" style="display:none">
  <h2 style="margin:0 0 8px">AIBot-Voice Monitor</h2>
  <p style="margin:0 0 10px;color:var(--mut);font-size:13px">Masukkan <b>AUTH_TOKEN</b> server untuk membuka dashboard monitoring.</p>
  <input id="tok-in" type="password" placeholder="AUTH_TOKEN...">
  <button onclick="saveTok()" style="width:100%">Masuk</button>
  <p id="auth-err" style="color:var(--err);font-size:12px;margin:8px 0 0"></p>
</div>

<div id="app" class="wrap" style="display:none">
  <div class="top">
    <h1>
      AIBot-Voice Server Monitor
      <span id="esp-badge" class="badge off" style="display:inline-flex;align-items:center;gap:6px">
        <span id="esp-dot" style="width:8px;height:8px;border-radius:50%;background:#ef4444;display:inline-block"></span>
        <span id="esp-txt">ESP32 OFFLINE</span>
      </span>
      <span id="ping-badge" class="badge" style="display:inline-flex;align-items:center;gap:5px;font-family:monospace">
        <svg width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M5 12.55a11 11 0 0 1 14.08 0"/><path d="M1.42 9a16 16 0 0 1 21.16 0"/><path d="M8.53 16.11a6 6 0 0 1 6.95 0"/><line x1="12" y1="20" x2="12.01" y2="20"/></svg>
        <span id="ping-val">-- ms</span>
      </span>
    </h1>
    <div style="display:flex;align-items:center;gap:8px;flex-wrap:wrap">
      <span id="srv-time" style="font-family:monospace;font-size:12px;color:var(--mut)">--:--:--</span>
      <button id="dev-btn" class="sec" onclick="toggleDev()">Mode Developer: OFF</button>
      <button class="sec" onclick="logout()">Ganti Token</button>
    </div>
  </div>

  <div class="grid">
    <div class="card"><div class="lbl">Status ESP32</div><div id="v-state" class="val">-</div></div>
    <div class="card"><div class="lbl">AI Model / Mood</div><div id="v-model" class="val">-</div></div>
    <div class="card"><div class="lbl">Uptime Server</div><div id="v-uptime" class="val">-</div></div>
    <div class="card"><div class="lbl">Total Balasan AI</div><div id="v-chats" class="val">0</div></div>
    <div class="card"><div class="lbl">Volume / Radio</div><div id="v-vol" class="val">-</div></div>
  </div>

  <div id="dev-panel" class="card" style="display:none;margin-bottom:14px;border-color:#38bdf8">
    <div style="display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center;gap:8px;margin-bottom:8px">
      <b style="color:var(--pri)">Developer Mode — Live Mic / STT Inspector</b>
      <span id="dev-lat" style="font-family:monospace;font-size:12px;color:var(--mut)">STT: - | LLM: - | TTS: -</span>
    </div>
    <div style="overflow-x:auto">
      <table style="width:100%;border-collapse:collapse;font-size:12px">
        <thead>
          <tr style="border-bottom:1px solid var(--bd);color:var(--mut);text-align:left">
            <th style="padding:5px 6px">Jam</th>
            <th style="padding:5px 6px">Mode</th>
            <th style="padding:5px 6px">Status</th>
            <th style="padding:5px 6px">Durasi</th>
            <th style="padding:5px 6px">STT</th>
            <th style="padding:5px 6px">Hasil Dengar Mic (Raw Whisper)</th>
          </tr>
        </thead>
        <tbody id="dev-rows"><tr><td colspan="6" style="padding:8px;color:var(--mut)">Belum ada audio masuk dari mic.</td></tr></tbody>
      </table>
    </div>
  </div>

  <div class="cols">
    <div class="card">
      <div style="display:flex;justify-content:space-between;align-items:center">
        <b>Live Percakapan &amp; Event</b>
        <span id="v-seen" style="font-size:12px;color:var(--mut)">-</span>
      </div>
      <div id="logs" class="log-list"></div>
    </div>

    <div style="display:flex;flex-direction:column;gap:12px">
      <div class="card">
        <b>Info Sistem</b>
        <div style="margin-top:8px">
          <div class="kv"><span style="color:var(--mut)">Transport</span><span id="i-tr">-</span></div>
          <div class="kv"><span style="color:var(--mut)">TTS Engine</span><span id="i-tts">-</span></div>
          <div class="kv"><span style="color:var(--mut)">Idle Countdown</span><span id="i-idle">-</span></div>
          <div class="kv"><span style="color:var(--mut)">Total Poll</span><span id="i-poll">0</span></div>
          <div class="kv"><span style="color:var(--mut)">Nama / Panggilan</span><span id="i-name">-</span></div>
        </div>
      </div>
      <div class="card">
        <b>Jadwal Reminder</b>
        <ul id="rem-list"><li>Belum ada jadwal</li></ul>
      </div>
      <div class="card">
        <b>Memori Fakta</b>
        <ul id="fact-list"><li>Belum ada catatan</li></ul>
      </div>
    </div>
  </div>
</div>

<script>
let token = localStorage.getItem('aibot_mon_token') || '';
let devMode = localStorage.getItem('aibot_dev_mode') === '1';
function esc(s){return String(s||'').replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]))}
function fmtUp(s){const h=Math.floor(s/3600),m=Math.floor((s%3600)/60),sc=Math.floor(s%60);return `${h}j ${m}m ${sc}d`}
function saveTok(){token=document.getElementById('tok-in').value.trim();localStorage.setItem('aibot_mon_token',token);poll()}
function logout(){localStorage.removeItem('aibot_mon_token');token='';document.getElementById('app').style.display='none';document.getElementById('auth').style.display='block'}
function applyDevUi(){
  const b=document.getElementById('dev-btn'), p=document.getElementById('dev-panel');
  if(b){b.textContent='Mode Developer: '+(devMode?'ON':'OFF');b.style.background=devMode?'#0284c7':'#1e293b';b.style.color='#fff';}
  if(p){p.style.display=devMode?'block':'none';}
}
function toggleDev(){devMode=!devMode;localStorage.setItem('aibot_dev_mode',devMode?'1':'0');applyDevUi();poll();}
applyDevUi();

async function poll(){
  const t0 = performance.now();
  try{
    const r = await fetch('/api/status', {headers: token ? {'X-API-Token': token} : {}});
    const rtt = Math.round(performance.now() - t0);
    if(r.status === 401){
      document.getElementById('app').style.display='none';
      document.getElementById('auth').style.display='block';
      if(token) document.getElementById('auth-err').textContent='Token salah, coba lagi.';
      return;
    }
    const d = await r.json();
    document.getElementById('auth').style.display='none';
    document.getElementById('app').style.display='block';
    document.getElementById('auth-err').textContent='';

    const b = document.getElementById('esp-badge');
    const dot = document.getElementById('esp-dot');
    const txt = document.getElementById('esp-txt');
    txt.textContent = d.esp_online ? `ESP32 ↔ SERVER (${d.last_transport})` : 'ESP32 OFFLINE';
    dot.style.background = d.esp_online ? '#22c55e' : '#ef4444';
    b.className = 'badge ' + (d.esp_online ? 'on' : 'off');

    const pb = document.getElementById('ping-badge');
    const pv = document.getElementById('ping-val');
    pv.textContent = rtt + ' ms';
    pb.style.color = rtt < 150 ? '#22c55e' : (rtt < 400 ? '#f59e0b' : '#ef4444');
    document.getElementById('srv-time').textContent = d.server_time;
    document.getElementById('v-state').textContent = d.esp_state.toUpperCase();
    document.getElementById('v-model').textContent = d.ai_model + ' (' + (d.mood || 'ceria') + ')';
    document.getElementById('v-uptime').textContent = fmtUp(d.uptime_sec);
    document.getElementById('v-chats').textContent = d.total_chats;
    document.getElementById('v-vol').textContent = (d.memory.muted ? 'MUTE' : d.memory.volume + '%') + ' / ' + (d.memory.current_radio || '-');
    document.getElementById('v-seen').textContent = d.last_seen_ago >= 0 ? `Terakhir aktif ${d.last_seen_ago}d lalu (${d.last_cmd})` : 'Belum pernah konek';

    if (devMode) {
      const lat = d.latency || {};
      document.getElementById('dev-lat').textContent = `STT: ${lat.stt_ms||0}ms | LLM: ${lat.llm_ms||0}ms | TTS: ${lat.tts_ms||0}ms | Cuekin: ${d.ignored_streak||0}x`;
      const rows = d.dev_stt || [];
      document.getElementById('dev-rows').innerHTML = rows.length ? rows.map(r => {
        const col = r.status === 'ACCEPTED' ? '#22c55e' : (r.status === 'EMPTY' ? '#94a3b8' : '#f59e0b');
        return `<tr style="border-bottom:1px solid var(--bd)"><td style="padding:5px 6px;font-family:monospace;color:var(--mut)">${esc(r.time)}</td><td style="padding:5px 6px;font-family:monospace">${esc(r.mode)}</td><td style="padding:5px 6px;font-weight:700;color:${col}">${esc(r.status)}</td><td style="padding:5px 6px;font-family:monospace">${r.dur_sec}s</td><td style="padding:5px 6px;font-family:monospace">${r.stt_ms}ms</td><td style="padding:5px 6px">${esc(r.text)}</td></tr>`;
      }).join('') : '<tr><td colspan="6" style="padding:8px;color:var(--mut)">Belum ada audio masuk dari mic.</td></tr>';
    }

    document.getElementById('i-tr').textContent = d.last_transport;
    document.getElementById('i-tts').textContent = d.tts_engine;
    document.getElementById('i-idle').textContent = d.idle_countdown >= 0 ? d.idle_countdown + ' detik' : '-';
    document.getElementById('i-poll').textContent = d.total_polls;
    document.getElementById('i-name').textContent = d.memory.call_sign || d.memory.user_name || '-';

    const logsEl = document.getElementById('logs');
    logsEl.innerHTML = d.logs.length ? d.logs.map(l =>
      `<div class="log ${esc(l.kind)}"><span class="ts">${esc(l.time)}</span><span class="tag">${esc(l.kind)}</span>${esc(l.msg)}</div>`
    ).join('') : '<div class="log">Belum ada aktivitas tercatat.</div>';

    const rems = d.memory.reminders || [];
    document.getElementById('rem-list').innerHTML = rems.length ? rems.map(x =>
      `<li><b>${esc(x.time)}</b> — ${esc(x.task)} ${x.notified ? '(selesai)' : ''}</li>`
    ).join('') : '<li>Belum ada jadwal</li>';

    const facts = d.memory.facts || [];
    document.getElementById('fact-list').innerHTML = facts.length ? facts.map(f =>
      `<li>${esc(f)}</li>`
    ).join('') : '<li>Belum ada catatan</li>';
  }catch(e){}
}
poll();
setInterval(poll, 2000);
</script>
</body>
</html>"""


def _check_http_auth(req_path, headers):
    if not AUTH_TOKEN:
        return True
    qs = parse_qs(urlparse(req_path).query)
    q_token = (qs.get("token") or [""])[0]
    h_token = headers.get("x-api-token", "")
    auth_hdr = headers.get("authorization", "")
    b_token = auth_hdr[7:].strip() if auth_hdr.lower().startswith("bearer ") else ""
    return AUTH_TOKEN in (q_token, h_token, b_token)


def _send_http(raw_sock, status, content_type, body_bytes):
    resp = (
        f"HTTP/1.1 {status}\r\n"
        f"Content-Type: {content_type}\r\n"
        f"Cache-Control: no-store\r\n"
        f"Connection: close\r\n"
        f"Content-Length: {len(body_bytes)}\r\n\r\n"
    ).encode("ascii") + body_bytes
    raw_sock.sendall(resp)


def build_monitor_status():
    now_ts = time.time()
    mem = load_memory()
    with monitor_lock:
        st = dict(MONITOR_STATE)
        logs = list(MONITOR_LOGS)[:60]
        dev_stt = list(DEV_STT_LOGS)[:40]
    last_seen = st["last_seen"]
    seen_ago = int(now_ts - last_seen) if last_seen > 0 else -1
    esp_online = (seen_ago >= 0 and seen_ago <= 25)
    idle_cd = max(0, int(IDLE_INTERVAL - (now_ts - last_interaction))) if (esp_online and is_idle) else -1
    return {
        "status": "ok",
        "server_time": datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        "uptime_sec": int(now_ts - SERVER_START_TS),
        "esp_online": esp_online,
        "esp_state": st["esp_state"] if esp_online else "offline",
        "last_seen_ago": seen_ago,
        "last_cmd": st["last_cmd"],
        "last_transport": st["last_transport"],
        "idle_countdown": idle_cd,
        "ai_model": AI_MODEL,
        "tts_engine": st.get("active_tts") or TTS_ENGINE,
        "auth_enabled": bool(AUTH_TOKEN),
        "mood": current_mood,
        "ignored_streak": ignored_streak,
        "latency": {
            "stt_ms": st["last_stt_ms"],
            "llm_ms": st["last_llm_ms"],
            "tts_ms": st["last_tts_ms"],
        },
        "total_chats": st["total_chats"],
        "total_polls": st["total_polls"],
        "last_error": st["last_error"],
        "memory": {
            "user_name": mem.get("user_name"),
            "call_sign": mem.get("call_sign"),
            "volume": mem.get("volume", 80),
            "muted": mem.get("muted", False),
            "current_radio": mem.get("current_radio", "dmi"),
            "facts": mem.get("facts", []),
            "reminders": mem.get("reminders", []),
        },
        "logs": logs,
        "dev_stt": dev_stt,
    }


def accept_client_transport(raw_sock):
    """Deteksi otomatis Raw TCP (LAN lokal) vs HTTP/WebSocket (Cloudflare Tunnel) di port yang sama."""
    first = raw_sock.recv(1, socket.MSG_PEEK)
    if not first:
        return None, None
    if first != b"G":
        return raw_sock, "TCP"  # Raw TCP langsung (protokol ESP32 lokal: B/W/K/S/P)

    # Baca HTTP request header
    raw_hdr = bytearray()
    while b"\r\n\r\n" not in raw_hdr and len(raw_hdr) < 8192:
        chunk = raw_sock.recv(1024)
        if not chunk:
            return None, None
        raw_hdr.extend(chunk)

    header_text = raw_hdr.decode("latin-1", errors="ignore")
    lines = header_text.split("\r\n")
    req_line = lines[0] if lines else ""
    parts = req_line.split(" ")
    req_path = parts[1] if len(parts) >= 2 else "/"
    path_only = urlparse(req_path).path

    headers = {}
    for line in lines[1:]:
        if ":" in line:
            k, v = line.split(":", 1)
            headers[k.strip().lower()] = v.strip()

    is_ws = headers.get("upgrade", "").lower() == "websocket" and "sec-websocket-key" in headers
    if not is_ws:
        if path_only == "/health":
            _send_http(raw_sock, "200 OK", "application/json", b'{"status":"ok"}')
        elif path_only in ("/", "/monitor"):
            _send_http(raw_sock, "200 OK", "text/html; charset=utf-8", MONITOR_HTML.encode("utf-8"))
        elif path_only == "/api/status":
            if not _check_http_auth(req_path, headers):
                _send_http(raw_sock, "401 Unauthorized", "application/json", b'{"error":"Unauthorized"}')
            else:
                payload = json.dumps(build_monitor_status(), ensure_ascii=False).encode("utf-8")
                _send_http(raw_sock, "200 OK", "application/json; charset=utf-8", payload)
        else:
            _send_http(raw_sock, "404 Not Found", "text/plain", b"Not Found")
        return None, None

    # Validasi AUTH_TOKEN untuk WebSocket ESP32
    if not _check_http_auth(req_path, headers):
        _send_http(raw_sock, "401 Unauthorized", "text/plain", b"Unauthorized")
        print("[WS-AUTH] Koneksi ditolak: token tidak valid")
        monitor_log("error", "Koneksi WebSocket ditolak (401 token tidak valid)")
        return None, None

    ws_key = headers["sec-websocket-key"]
    accept_val = base64.b64encode(hashlib.sha1((ws_key + WS_GUID).encode("ascii")).digest()).decode("ascii")
    raw_sock.sendall(
        (
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Accept: {accept_val}\r\n\r\n"
        ).encode("ascii")
    )
    return WebSocketSocketAdapter(raw_sock), "WSS"


def handle_voice_session(c, transport):
    global last_interaction, last_announced_hour, is_idle
    cmd = c.recv(1)
    if not cmd:
        return
    cmd_char = cmd.decode("latin-1", errors="ignore")
    monitor_set_state(cmd=cmd_char, transport=transport)

    if cmd == b"B":
        is_idle = False
        last_interaction = time.time()
        monitor_set_state(state="listening")
        monitor_log("event", "Tombol ditekan (Mode Bicara Manual)")
        conversation_loop(c, keep_listening=True)
        monitor_set_state(state="standby")

    elif cmd == b"W":
        is_idle = False
        monitor_set_state(state="speaking")
        user_addr = get_active_call_name()
        sapaan_nama = f" {user_addr}" if user_addr else ""
        ans = f"Halo{sapaan_nama}, aku udah siap nemenin kamu. Kalau butuh ngobrol, tekan tombol untuk komunikasi ya."
        ans = clean_response(ans)
        print(f"\n[BOOT] Menyapa: {ans}")
        monitor_log("event", "ESP32 baru menyala (Booting)")
        monitor_log("ai", ans)
        send_audio_and_maybe_listen(c, ans, force_listen=False, allow_question=False)
        last_interaction = time.time()
        monitor_set_state(state="standby")

    elif cmd == b"K":
        monitor_set_state(state="listening")
        pcm = record(c, wait_sec=4.0, max_sec=WAKE_MAX_SEC)
        try:
            c.sendall(b"S")
        except OSError:
            return
        drain_recv(c)
        monitor_set_state(state="thinking")
        text = transcribe(pcm) if len(pcm) >= 8000 else ""
        # Pertanyaan jam & kalender langsung dijawab instan TANPA perlu panggil inisial ("Baymax"/"Sayang")
        direct_time_ans = process_time_calendar_command(text) if text else None
        if direct_time_ans and not has_wake_word(text):
            monitor_dev_stt("WAKE", "ACCEPTED", text, pcm, MONITOR_STATE.get("last_stt_ms", 0))
            is_idle = False
            last_interaction = time.time()
            print(f"\n[TIME-DIRECT] {text} -> {direct_time_ans}")
            monitor_log("user", text)
            monitor_log("ai", direct_time_ans)
            monitor_set_state(state="speaking")
            send_audio_and_maybe_listen(c, direct_time_ans, force_listen=False, allow_question=False)
            last_interaction = time.time()
        elif not has_wake_word(text) and not is_sleep_cmd(text) and not is_end_cmd(text):
            monitor_dev_stt("WAKE", "EMPTY" if not text else "WAKE-SKIP", text, pcm, MONITOR_STATE.get("last_stt_ms", 0))
            print(f"\n[WAKE-SKIP] Bukan kata panggil / perintah tidur / berhenti (abaikan, tidak kirim ke AI): {text!r}")
            try:
                c.sendall(b"Z")
            except OSError:
                pass
        else:
            monitor_dev_stt("WAKE", "ACCEPTED", text, pcm, MONITOR_STATE.get("last_stt_ms", 0))
            is_idle = False
            last_interaction = time.time()
            print(f"\n[WAKE] Terdeteksi panggilan / perintah: {text}")
            monitor_log("event", f"Wake Word terdeteksi: {text}")
            monitor_set_state(state="speaking")
            panggil_session(c, text)
            last_interaction = time.time()
        monitor_set_state(state="standby")

    elif cmd == b"S":
        monitor_set_state(state="listening")
        pcm = record(c, wait_sec=4.0, max_sec=WAKE_MAX_SEC)
        try:
            c.sendall(b"S")
        except OSError:
            return
        drain_recv(c)
        monitor_set_state(state="thinking")
        text = transcribe(pcm) if len(pcm) >= 8000 else ""
        if not is_sleep_wake(text):
            monitor_dev_stt("SLEEP", "EMPTY" if not text else "SLEEP-SKIP", text, pcm, MONITOR_STATE.get("last_stt_ms", 0))
            print(f"\n[SLEEP-SKIP] Saat mode tidur, hanya bangun jika dipanggil nama/sayang/bangun (abaikan): {text!r}")
            try:
                c.sendall(b"Z")
            except OSError:
                pass
        else:
            monitor_dev_stt("SLEEP", "ACCEPTED", text, pcm, MONITOR_STATE.get("last_stt_ms", 0))
            is_idle = False
            last_interaction = time.time()
            print(f"\n[SLEEP-WAKE] Bangun dari tidur karena panggilan sah: {text}")
            monitor_log("event", f"Bangun dari Sleep: {text}")
            monitor_set_state(state="speaking")
            panggil_session(c, text, is_from_sleep=True)
            last_interaction = time.time()
        monitor_set_state(state="standby")

    elif cmd == b"P":
        with monitor_lock:
            MONITOR_STATE["total_polls"] += 1
        now = datetime.now()
        now_ts = time.time()

        due_reminders = check_due_reminders(now)
        if due_reminders:
            is_idle = False
            last_interaction = now_ts
            monitor_set_state(state="speaking")
            name = get_active_call_name()
            panggilan = f" {name}" if name else ""
            tasks = [r.get("task", "") for r in due_reminders if r.get("task")]
            tasks_text = ", ".join(tasks)
            hm_str = due_reminders[0].get("time", now.strftime("%H:%M"))
            instruksi_remind = (
                f"PENTING DAN MENDESAK: Sekarang tepat jam {hm_str}. "
                f"User meminta untuk diingatkan: '{tasks_text}'. "
                f"Ingatkan{panggilan} sekarang dengan hangat, ramah, santai, dan tegas bahwa sekarang saatnya {tasks_text}. "
                f"Jangan bertele-tele, maksimal 1-2 kalimat alami."
            )
            print(f"\n[REMINDER ALARM {hm_str}] Mengingatkan jadwal: {tasks_text}")
            monitor_log("event", f"Alarm Reminder {hm_str}: {tasks_text}")
            ans = generate_spontaneous(instruksi_remind)
            ans = clean_response(ans)
            print("AI  :", ans)
            if send_audio_and_maybe_listen(c, ans, force_listen=True):
                conversation_loop(c, AUTO_MAX_TURNS, keep_listening=True)
            monitor_set_state(state="standby")
            return

        if not is_idle:
            is_idle = True
            last_interaction = now_ts
            monitor_set_state(state="standby")
            c.sendall(b"Z")
        else:
            if now.minute == 0 and now.hour != last_announced_hour:
                last_announced_hour = now.hour
                is_idle = False
                monitor_set_state(state="speaking")
                jam_12 = now.hour % 12 or 12
                suasana = "pagi" if 4 <= now.hour < 11 else "siang" if 11 <= now.hour < 15 else "sore" if 15 <= now.hour < 18 else "malam"
                instruksi_jam = (
                    f"Sekarang tepat jam {jam_12} {suasana}. "
                    f"Kasih tahu jam berapa sekarang dengan singkat, ramah dan santai. "
                    f"Jangan sebut menit atau detik, dan jangan bertanya balik."
                )
                print(f"\n[AUTO-JAM {now.strftime('%H:%M')}] Menyapa...")
                monitor_log("event", f"Pengumuman jam {now.strftime('%H:%M')}")
                ans = generate_spontaneous(instruksi_jam)
                print("AI  :", ans)
                send_audio_and_maybe_listen(c, ans, force_listen=False, allow_question=False)
                monitor_set_state(state="standby")

            elif now_ts - last_interaction >= IDLE_INTERVAL:
                is_idle = False
                last_interaction = now_ts
                monitor_set_state(state="speaking")
                use_news_topic = (random.random() < 0.45)
                if use_news_topic:
                    instruksi_mood = (
                        "Ajak dia ngobrol santai (yapping) membahas berita atau tren hari ini secara ringan, penasaran, dan manusiawi seperti teman biasa."
                    )
                    minta_jawab = True
                else:
                    instruksi_mood, minta_jawab = pick_idle_mood()
                print(f"\n[AUTO-IDLE] Mood aktif (News: {use_news_topic}, Auto-Mic: {minta_jawab})...")
                monitor_log("event", f"Sapaan otomatis ({'Berita/Tren' if use_news_topic else 'Mood'} | Auto-Mic: {minta_jawab})")
                ans = generate_spontaneous(instruksi_mood, use_news=use_news_topic)
                print("AI  :", ans)
                if send_audio_and_maybe_listen(c, ans, force_listen=minta_jawab):
                    conversation_loop(c, AUTO_MAX_TURNS, keep_listening=True)
                monitor_set_state(state="standby")
            else:
                monitor_set_state(state="standby")
                sisa = int(IDLE_INTERVAL - (now_ts - last_interaction))
                print(f"[Standby] Ngomong otomatis dalam {sisa:2d} detik...   ", end="\r")
                c.sendall(b"Z")


def handle_raw_connection(raw_c, addr):
    c = raw_c
    try:
        raw_c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        raw_c.settimeout(15)
        c, transport = accept_client_transport(raw_c)
        if c is None:
            return
        with voice_session_lock:
            handle_voice_session(c, transport)
    except Exception as e:
        print("ERR:", e)
        monitor_set_state(error=e)
        monitor_log("error", str(e))
    finally:
        target = c if c is not None else raw_c
        try:
            target.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        try:
            target.close()
        except OSError:
            pass


def run_server():
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", PORT))
    srv.listen(16)
    print(f"Server Asisten Cewek siap di port {PORT} (TCP + WebSocket + Monitor)")
    print(f"Monitor URL : http://0.0.0.0:{PORT}/monitor")
    print(f"AI Endpoint : {AI_API_URL}")
    print(f"AI Model    : {AI_MODEL}")
    print(f"TTS Engine  : {TTS_ENGINE} ({EDGE_TTS_VOICE if TTS_ENGINE == 'edge' else PIPER_VOICE})")
    print(f"WS Auth     : {'AKTIF' if AUTH_TOKEN else 'NONAKTIF (disarankan set AUTH_TOKEN untuk tunnel publik)'}")
    monitor_log("event", f"Server aktif ({AI_MODEL} | TTS: {TTS_ENGINE})")

    while True:
        raw_c, addr = srv.accept()
        threading.Thread(target=handle_raw_connection, args=(raw_c, addr), daemon=True).start()


if __name__ == "__main__":
    run_server()