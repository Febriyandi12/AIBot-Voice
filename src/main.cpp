/*
 * Voice AI ESP32-S3: mic (INMP441) + speaker (MAX98357A) + TFT IPS 240x240 ST7789
 * Fase 3: Auto-Generate Device Pairing Code (BMX-XXXXXXXX:KEY) di WiFiManager,
 *         Multi-Device WSS Auth, dan Smart Compatibility OTA HTTPS + SHA-256 Rollback.
 */
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <ChronosESP32.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <time.h>
#include <driver/i2s.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <math.h>
#include <esp_ota_ops.h>
#include <mbedtls/md.h>
#if __has_include("env_config.h")
#include "env_config.h"
#endif

// ---- State Mode Maps Dedicated (BT Only) ----
volatile bool mapsMode = false;
volatile bool mapsBtConnected = false;
volatile bool navActive = false;
volatile bool navDirty = false;
volatile unsigned long navOffMs = 0;
char navTitle[24] = "";
char navEta[24]   = "";
uint8_t navIcon[288];   // ikon 48x48, 1bpp

// ---- Identitas Firmware & Profil Hardware (Penanda Kompatibilitas OTA) ----
#define FW_VERSION        "1.0.1"
#define HW_PROFILE        "esp32s3-st7789-inmp441"
#define HW_REV            "rev1"

#ifndef DASHBOARD_API_URL
#define DASHBOARD_API_URL "https://app.febriyandiserver.dpdns.org"
#endif

// Status OTA global (dibaca oleh emosional.h)
volatile int otaProgressPct = 0;
char otaStatusText[32] = "Menyiapkan...";

ChronosESP32 chronos("BYMAX-NAV");

static void navCb(Config config, uint32_t a, uint32_t b) {
  if (config != CF_NAV_DATA && config != CF_NAV_ICON) return;
  Navigation &n = chronos.getNavigation();
  Serial.printf("[NAV] active=%d title=%s eta=%s\n", n.active, n.title.c_str(), n.eta.c_str());
  if (!n.active) {                     // jangan timpa data terakhir (tahan 30 dtk)
    if (!navOffMs) navOffMs = millis();
    navDirty = true;
    return;
  }
  navOffMs = 0;
  strlcpy(navTitle, n.title.c_str(), sizeof(navTitle));
  strlcpy(navEta, n.eta.c_str(), sizeof(navEta));
  memcpy(navIcon, n.icon, sizeof(navIcon));
  navActive = true;
  navDirty = true;
}

#include "emosional.h"

#ifndef WIFI_SSID
#define WIFI_SSID       ""
#endif
#ifndef WIFI_PASS
#define WIFI_PASS       ""
#endif
#define AP_SETUP_SSID   "AIBot-Setup"

// 1 = Koneksi lewat Cloudflare Tunnel (wss:// port 443)
// 0 = Koneksi lokal LAN langsung (Raw TCP port 8765)
#define USE_WSS_TUNNEL  1
#ifndef SERVER_HOST
#define SERVER_HOST     "example.com"
#endif
#define SERVER_WSS_PORT 443

// Fallback jika USE_WSS_TUNNEL = 0 (LAN lokal)
#ifndef SERVER_IP
#define SERVER_IP       "192.168.1.100"
#endif
#define SERVER_PORT     8765

// #define POLL_INTERVAL_MS (USE_WSS_TUNNEL ? 5000UL : 1000UL)
#define POLL_INTERVAL_MS (USE_WSS_TUNNEL ? 20000UL : 2000UL)

// Waktu 2-lapis: NTP (WIB GMT+7) + siap backup RTC DS3231
#define USE_RTC_DS3231   0
#define NTP_GMT_OFFSET   (7 * 3600)
#define NTP_SERVER_1     "pool.ntp.org"
#define NTP_SERVER_2     "time.google.com"

static void syncTimeNtp() {
  configTime(NTP_GMT_OFFSET, 0, NTP_SERVER_1, NTP_SERVER_2);
}

// Konfigurasi aktif (dimuat dari NVS Preferences)
static String cfgSsid    = WIFI_SSID;
static String cfgPass    = WIFI_PASS;
static String cfgHost    = SERVER_HOST;
static String cfgDashUrl = DASHBOARD_API_URL;
static String cfgDevUid  = ""; // Format: BMX-XXXXXXXX (permanen dari eFuse MAC)
static String cfgDevKey  = ""; // Format: 24-char random key (tersimpan permanen di NVS)

#define PIN_BTN      14  // tombol push (aktif LOW)

// TFT IPS 1.3" 240x240 ST7789 (7-pin SPI tanpa CS)
#define PIN_LCD_SDA  8   // MOSI
#define PIN_LCD_SCL  9   // SCLK
#define PIN_LCD_RES  10  // RES / RST
#define PIN_LCD_DC   11  // DC
#define PIN_LCD_BLK  12  // BLK (Backlight)

// Speaker (MAX98357A)
#define PIN_I2S_BCLK 42
#define PIN_I2S_WS   41
#define PIN_I2S_DOUT 40

// Mic (INMP441)
#define PIN_MIC_SCK  5
#define PIN_MIC_WS   6
#define PIN_MIC_SD   7

#define SAMPLE_RATE  16000
#define SPEECH_RMS   1800 //300  // ambang gerbang volume untuk Mode Panggil

unsigned long lastPoll = 0;
unsigned long lastMicCheck = 0;

// Status sistem global (diakses juga oleh emosional.h)
volatile bool sleepMode = false;
volatile bool autoTalkEnabled = true;
static volatile bool otaPendingFlag = false;
static volatile int lastServerPingMs = -1;

static uint8_t btnIdleState = HIGH;
static unsigned long btnDownSince = 0;

// ---- Generator Identitas Unik Perangkat (BMX-XXXXXXXX:KEY) ----
static String generateDeviceUid() {
  uint64_t mac = ESP.getEfuseMac();
  uint32_t uid32 = (uint32_t)((mac >> 16) & 0xFFFFFFFFULL);
  char buf[16];
  snprintf(buf, sizeof(buf), "BMX-%08lX", (unsigned long)uid32);
  return String(buf);
}

static String generateRandomKey(int len = 24) {
  static const char chars[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
  String out;
  out.reserve(len);
  for (int i = 0; i < len; i++) {
    out += chars[esp_random() % (sizeof(chars) - 1)];
  }
  return out;
}

static String getPairingCode() {
  return cfgDevUid + ":" + cfgDevKey;
}

static void setOtaUiStatus(const char *txt, int pct) {
  strncpy(otaStatusText, txt, sizeof(otaStatusText) - 1);
  otaStatusText[sizeof(otaStatusText) - 1] = '\0';
  otaProgressPct = pct;
}

static bool btnDown() {
  static bool debouncedDown = false;
  static bool lastRawDown = false;
  static unsigned long lastChangeMs = 0;

  bool rawDown = (digitalRead(PIN_BTN) != btnIdleState);
  if (rawDown != lastRawDown) {
    lastRawDown = rawDown;
    lastChangeMs = millis();
  }
  if (millis() - lastChangeMs >= 40) {
    debouncedDown = rawDown;
  }
  return debouncedDown;
}

static bool btnTriggered() {
  if (!btnDown()) {
    btnDownSince = 0;
    return false;
  }
  if (btnDownSince == 0) btnDownSince = millis();
  return (millis() - btnDownSince >= 60);
}

static void waitBtnRelease() {
  unsigned long t0 = millis();
  while (btnDown()) {
    vTaskDelay(10 / portTICK_PERIOD_MS);
    if (millis() - t0 > 6000) break;
  }
  vTaskDelay(50 / portTICK_PERIOD_MS);
  btnDownSince = 0;
}

static int pollBtnAction() {
  static unsigned long pressStartMs = 0;
  static unsigned long pendingReleaseMs = 0;
  static int pendingTaps = 0;
  static bool wasDown = false;
  static bool hold3Notified = false;
  static bool hold5Notified = false;
  static bool hold10Triggered = false;
  static bool holdShown = false;

  bool down = btnDown();
  unsigned long now = millis();

  // Jika ada 1 tap tertunda dan tidak ada tap ke-2 dalam 380ms -> sahkan sebagai Tap 1x
  if (!down && !wasDown && pendingTaps == 1 && (now - pendingReleaseMs >= 380)) {
    pendingTaps = 0;
    return 1;
  }

  if (down) {
    if (!wasDown) {
      wasDown = true;
      pressStartMs = now;
      hold3Notified = false;
      hold5Notified = false;
      hold10Triggered = false;
      holdShown = false;
    }

    unsigned long held = now - pressStartMs;
    if (!hold10Triggered && held >= 10000) { hold10Triggered = true; pendingTaps = 0; return 100; }
    if (!hold5Notified && held >= 5000)    { hold5Notified = true; pendingTaps = 0; return 50; }
    if (!hold3Notified && held >= 3000)    { hold3Notified = true; pendingTaps = 0; return 30; }
    if (!holdShown && held >= 350)         { holdShown = true; pendingTaps = 0; return 10; }
  } else if (!down && wasDown) {
    unsigned long held = now - pressStartMs;
    wasDown = false;

    if (hold10Triggered) {
      hold10Triggered = false; hold5Notified = false; hold3Notified = false; pendingTaps = 0;
      return 0;
    }
    hold5Notified = false;
    hold3Notified = false;

    if (held >= 5000) { pendingTaps = 0; return 5; }
    if (held >= 3000) { pendingTaps = 0; return 3; }
    if (held < 40 || held >= 800) { pendingTaps = 0; return 0; }

    // Tap singkat (<800ms): cek apakah ini tap ke-2 dalam jendela 380ms
    if (pendingTaps == 1 && (now - pendingReleaseMs < 550)) {
      pendingTaps = 0;
      return 2; // Double-tap cepat -> Toggle Mode Maps BT
    }
    pendingTaps = 1;
    pendingReleaseMs = now;
  }
  return 0;
}


static bool micListening = false;
static bool radioPlaying = false;
static unsigned long micMutedUntil = 0;
static volatile bool serverReplied = false;

static void i2sStop(i2s_port_t port) {
  i2s_zero_dma_buffer(port);
  i2s_driver_uninstall(port);
  micListening = false;
}

static bool i2sStart(bool tx) {
  if (micListening) i2sStop(I2S_NUM_0);
  i2s_port_t port = I2S_NUM_0;
  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | (tx ? I2S_MODE_TX : I2S_MODE_RX));
  cfg.sample_rate = SAMPLE_RATE;
  cfg.bits_per_sample = tx ? I2S_BITS_PER_SAMPLE_16BIT : I2S_BITS_PER_SAMPLE_32BIT;
  cfg.channel_format = tx ? I2S_CHANNEL_FMT_RIGHT_LEFT : I2S_CHANNEL_FMT_ONLY_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count = 16;
  cfg.dma_buf_len = tx ? 512 : 256;
  cfg.use_apll = false;
  cfg.tx_desc_auto_clear = true;
  if (i2s_driver_install(port, &cfg, 0, NULL) != ESP_OK) return false;

  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  if (tx) {
    pins.bck_io_num = PIN_I2S_BCLK;
    pins.ws_io_num = PIN_I2S_WS;
    pins.data_out_num = PIN_I2S_DOUT;
    pins.data_in_num = I2S_PIN_NO_CHANGE;
  } else {
    pinMode(PIN_MIC_SD, INPUT);
    pins.bck_io_num = PIN_MIC_SCK;
    pins.ws_io_num = PIN_MIC_WS;
    pins.data_out_num = I2S_PIN_NO_CHANGE;
    pins.data_in_num = PIN_MIC_SD;
  }

  i2s_set_pin(port, &pins);
  i2s_zero_dma_buffer(port);
  return true;
}

// ---- Smart Compatibility OTA HTTPS + Verifikasi SHA-256 + Anti-Brick Rollback ----
static bool otaReportProgress(const String &jobId, const char *status, int pct, const char *errMsg = nullptr) {
  if (jobId.isEmpty() || cfgDashUrl.isEmpty()) return false;
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  String url = cfgDashUrl;
  if (url.endsWith("/")) url.remove(url.length() - 1);
  url += F("/api/device/ota/progress");

  if (!http.begin(client, url)) return false;
  http.setTimeout(6000);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-ID", cfgDevUid);
  http.addHeader("X-Device-Key", cfgDevKey);

  JsonDocument doc;
  doc["job_id"] = jobId;
  doc["status"] = status;
  doc["progress_pct"] = pct;
  if (errMsg && errMsg[0]) doc["error_message"] = errMsg;

  String body;
  serializeJson(doc, body);
  int code = http.POST(body);
  http.end();
  return (code >= 200 && code < 300);
}

static void confirmPendingOtaAfterReboot() {
  // Konfirmasi ke bootloader ESP32-S3 bahwa firmware saat ini sehat (batal rollback)
  esp_ota_mark_app_valid_cancel_rollback();

  Preferences prefs;
  if (!prefs.begin("aibot", false)) return;
  String pendingJob = prefs.getString("ota_job", "");
  String pendingVer = prefs.getString("ota_ver", "");
  if (!pendingJob.isEmpty()) {
    if (pendingVer == FW_VERSION) {
      Serial.printf("[OTA] Konfirmasi sukses update ke v%s (job=%s)\n", FW_VERSION, pendingJob.c_str());
      otaReportProgress(pendingJob, "success", 100);
    } else {
      Serial.printf("[OTA] Deteksi rollback! Target v%s, berjalan v%s\n", pendingVer.c_str(), FW_VERSION);
      otaReportProgress(pendingJob, "rolled_back", 0, "Bootloader mengembalikan firmware lama");
    }
    prefs.remove("ota_job");
    prefs.remove("ota_ver");
  }
  prefs.end();
}

static void checkAndRunOta() {
  if (WiFi.status() != WL_CONNECTED || cfgDashUrl.isEmpty()) return;

  // Pastikan mic/speaker berhenti sebelum transaksi TLS OTA
  if (micListening) i2sStop(I2S_NUM_0);
  WiFi.setSleep(true);

  const esp_partition_t *nextPart = esp_ota_get_next_update_partition(NULL);
  uint32_t flashMb   = ESP.getFlashChipSize() / (1024UL * 1024UL);
  uint32_t psramMb   = ESP.getPsramSize() / (1024UL * 1024UL);
  uint32_t otaSlotKb = nextPart ? (uint32_t)(nextPart->size / 1024UL) : 0;

  String baseUrl = cfgDashUrl;
  if (baseUrl.endsWith("/")) baseUrl.remove(baseUrl.length() - 1);

  String jobId, targetVer, expectedSha, downloadUrl;
  int expectedSize = 0;
  bool shouldUpdate = false;

  {
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    if (!http.begin(client, baseUrl + F("/api/device/ota/manifest"))) {
      Serial.println(F("[OTA] Gagal inisialisasi koneksi manifest"));
      return;
    }
    http.setTimeout(8000);
    http.addHeader("Content-Type", "application/json");
    http.addHeader("X-Device-ID", cfgDevUid);
    http.addHeader("X-Device-Key", cfgDevKey);

    JsonDocument reqDoc;
    reqDoc["fw_version"]  = FW_VERSION;
    reqDoc["hw_profile"]  = HW_PROFILE;
    reqDoc["hw_rev"]      = HW_REV;
    reqDoc["flash_mb"]    = flashMb;
    reqDoc["psram_mb"]    = psramMb;
    reqDoc["ota_slot_kb"] = otaSlotKb;
    String reqBody;
    serializeJson(reqDoc, reqBody);

    int code = http.POST(reqBody);
    if (code == 401 || code == 403) {
      Serial.printf("[OTA] Perangkat belum terdaftar di Dashboard (HTTP %d). Kode: %s\n",
                    code, getPairingCode().c_str());
      http.end();
      return;
    }
    if (code != 200) {
      Serial.printf("[OTA] Cek manifest gagal (HTTP %d)\n", code);
      http.end();
      return;
    }

    String respBody = http.getString();
    http.end();

    JsonDocument resDoc;
    if (deserializeJson(resDoc, respBody) != DeserializationError::Ok) {
      Serial.println(F("[OTA] JSON manifest tidak valid"));
      return;
    }

    const char *maxSup = resDoc["max_supported_version"] | "-";
    const char *upSt   = resDoc["update_status"] | "-";
    Serial.printf("[OTA] FW=v%s | MaxHW=v%s | Status=%s | Slot=%luKB\n",
                  FW_VERSION, maxSup, upSt, (unsigned long)otaSlotKb);

    shouldUpdate = resDoc["should_update"] | false;
    if (!shouldUpdate) return;

    jobId        = resDoc["job_id"] | "";
    targetVer    = resDoc["target_version"] | "";
    expectedSha  = resDoc["sha256"] | "";
    downloadUrl  = resDoc["download_url"] | "";
    expectedSize = resDoc["file_size_bytes"] | 0;
  }

  if (jobId.isEmpty() || downloadUrl.isEmpty() || expectedSize <= 0) return;

  Serial.printf("[OTA] Mulai update ke v%s (%d byte)...\n", targetVer.c_str(), expectedSize);
  char titleBuf[32];
  snprintf(titleBuf, sizeof(titleBuf), "Unduh v%s...", targetVer.c_str());
  setOtaUiStatus(titleBuf, 2);
  setUiMode(UI_OTA_UPDATE);

  otaReportProgress(jobId, "downloading", 5);

  bool ok = false;
  String failReason = "";

  {
    WiFiClientSecure dlClient;
    dlClient.setInsecure();
    HTTPClient dlHttp;
    dlHttp.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    if (!dlHttp.begin(dlClient, downloadUrl)) {
      failReason = "Gagal buka URL download";
    } else {
      dlHttp.setTimeout(25000);
      dlHttp.addHeader("X-Device-ID", cfgDevUid);
      dlHttp.addHeader("X-Device-Key", cfgDevKey);
      int code = dlHttp.GET();
      if (code != 200) {
        failReason = String("HTTP download error: ") + code;
      } else {
        int contentLen = dlHttp.getSize();
        if (contentLen <= 0) contentLen = expectedSize;

        if (!Update.begin((size_t)contentLen, U_FLASH)) {
          failReason = String("Update.begin gagal: ") + Update.errorString();
        } else {
          mbedtls_md_context_t shaCtx;
          mbedtls_md_init(&shaCtx);
          mbedtls_md_setup(&shaCtx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0);
          mbedtls_md_starts(&shaCtx);

          WiFiClient *stream = dlHttp.getStreamPtr();
          uint8_t buf[1024];
          size_t written = 0;
          unsigned long lastDataMs = millis();

          while (written < (size_t)contentLen) {
            int avail = stream->available();
            if (avail > 0) {
              int toRead = (avail > (int)sizeof(buf)) ? (int)sizeof(buf) : avail;
              int n = stream->readBytes(buf, toRead);
              if (n > 0) {
                lastDataMs = millis();
                mbedtls_md_update(&shaCtx, buf, (size_t)n);
                if (Update.write(buf, (size_t)n) != (size_t)n) {
                  failReason = String("Flash write error: ") + Update.errorString();
                  break;
                }
                written += (size_t)n;
                int pct = (int)((written * 95ULL) / (size_t)contentLen);
                otaProgressPct = pct;
              }
            } else {
              if (!dlHttp.connected() || millis() - lastDataMs > 15000) {
                failReason = "Koneksi terputus saat unduh .bin";
                break;
              }
              vTaskDelay(5 / portTICK_PERIOD_MS);
            }
          }

          uint8_t hash[32];
          mbedtls_md_finish(&shaCtx, hash);
          mbedtls_md_free(&shaCtx);

          if (failReason.isEmpty()) {
            setOtaUiStatus("Verifikasi SHA256...", 97);
            char hexSha[65];
            for (int i = 0; i < 32; i++) sprintf(hexSha + i * 2, "%02x", hash[i]);
            hexSha[64] = '\0';

            if (!expectedSha.equalsIgnoreCase(hexSha)) {
              Update.abort();
              failReason = "SHA-256 tidak cocok (file korup)";
            } else if (!Update.end(true)) {
              failReason = String("Update.end gagal: ") + Update.errorString();
            } else {
              ok = true;
            }
          } else {
            Update.abort();
          }
        }
      }
      dlHttp.end();
    }
  }

  if (ok) {
    setOtaUiStatus("Sukses! Restart...", 100);
    Preferences prefs;
    if (prefs.begin("aibot", false)) {
      prefs.putString("ota_job", jobId);
      prefs.putString("ota_ver", targetVer);
      prefs.end();
    }
    otaReportProgress(jobId, "rebooting", 100);
    Serial.printf("[OTA] Flashing v%s berhasil & terverifikasi SHA-256! Restarting...\n", targetVer.c_str());
    vTaskDelay(1200 / portTICK_PERIOD_MS);
    ESP.restart();
  } else {
    Serial.printf("[OTA-ERR] %s\n", failReason.c_str());
    setOtaUiStatus("Update gagal!", 0);
    otaReportProgress(jobId, "failed", 0, failReason.c_str());
    vTaskDelay(2000 / portTICK_PERIOD_MS);
    setUiMode(sleepMode ? UI_SLEEP : UI_STANDBY);
  }
}

// ---- Kompresi Audio 4-bit Nibble (IMA-ADPCM Mono 16kHz: 4x Upload, 8x Download) ----
#define USE_ADPCM4 (USE_WSS_TUNNEL)

static const int8_t IMA_INDEX_TABLE[16] = {
  -1, -1, -1, -1, 2, 4, 6, 8,
  -1, -1, -1, -1, 2, 4, 6, 8
};
static const int16_t IMA_STEP_TABLE[89] = {
  7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
  50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
  253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
  1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
  3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
  11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

struct ImaAdpcmState {
  int32_t predictor;
  int8_t  index;
  bool    hasHalf;
  uint8_t lowNib;
};

static inline void imaAdpcmInit(ImaAdpcmState *st) {
  st->predictor = 0;
  st->index = 0;
  st->hasHalf = false;
  st->lowNib = 0;
}

static inline uint8_t imaAdpcmEncodeSample(ImaAdpcmState *st, int16_t sample) {
  int step = IMA_STEP_TABLE[st->index];
  int diff = (int)sample - st->predictor;
  uint8_t nib = 0;
  if (diff < 0) {
    nib = 8;
    diff = -diff;
  }
  int diffq = step >> 3;
  if (diff >= step) { nib |= 4; diff -= step; diffq += step; }
  step >>= 1;
  if (diff >= step) { nib |= 2; diff -= step; diffq += step; }
  step >>= 1;
  if (diff >= step) { nib |= 1; diffq += step; }

  st->predictor = (nib & 8) ? (st->predictor - diffq) : (st->predictor + diffq);
  if (st->predictor > 32767) st->predictor = 32767;
  else if (st->predictor < -32768) st->predictor = -32768;

  int ni = (int)st->index + IMA_INDEX_TABLE[nib];
  if (ni < 0) ni = 0;
  else if (ni > 88) ni = 88;
  st->index = (int8_t)ni;
  return nib;
}

static inline int16_t imaAdpcmDecodeNibble(ImaAdpcmState *st, uint8_t nib) {
  nib &= 0x0F;
  int step = IMA_STEP_TABLE[st->index];
  int diffq = step >> 3;
  if (nib & 4) diffq += step;
  if (nib & 2) diffq += (step >> 1);
  if (nib & 1) diffq += (step >> 2);

  st->predictor = (nib & 8) ? (st->predictor - diffq) : (st->predictor + diffq);
  if (st->predictor > 32767) st->predictor = 32767;
  else if (st->predictor < -32768) st->predictor = -32768;

  int ni = (int)st->index + IMA_INDEX_TABLE[nib];
  if (ni < 0) ni = 0;
  else if (ni > 88) ni = 88;
  st->index = (int8_t)ni;
  return (int16_t)st->predictor;
}

// ---- Transport Client: mendukung WSS (Cloudflare Tunnel) & Raw TCP (LAN) ----
class VoiceClient {
public:
  bool connect(const char *host, uint16_t port, uint32_t timeoutMs) {
#if USE_WSS_TUNNEL
    wsReady = false;
    audioEof = false;
    frameRemaining = 0;
    tls.setInsecure();
    tls.setTimeout((timeoutMs + 999) / 1000);
    if (!tls.connect(host, port)) return false;
    tls.setNoDelay(true);

    // Handshake WebSocket RFC 6455 Multi-Device: kirim Device ID, Key, Telemetri & Codec ADPCM4
    String req;
    req.reserve(420);
    req += F("GET /?device_id=");
    req += cfgDevUid;
    req += F("&device_key=");
    req += cfgDevKey;
    req += F(" HTTP/1.1\r\nHost: ");
    req += host;
    req += F("\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
             "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
             "Sec-WebSocket-Version: 13\r\n"
             "X-Device-ID: ");
    req += cfgDevUid;
    req += F("\r\nX-Device-Key: ");
    req += cfgDevKey;
    req += F("\r\nX-WiFi-RSSI: ");
    req += String(WiFi.RSSI());
    req += F("\r\nX-Ping-Ms: ");
    req += String(lastServerPingMs);
#if USE_ADPCM4
    req += F("\r\nX-Audio-Codec: adpcm4");
#endif
    req += F("\r\n\r\n");

    unsigned long t0 = millis();
    tls.print(req);

    String statusLine = "";
    bool got101 = false;
    bool hdrDone = false;
    while (millis() - t0 < timeoutMs && tls.connected()) {
      if (!tls.available()) {
        vTaskDelay(2 / portTICK_PERIOD_MS);
        continue;
      }
      String line = tls.readStringUntil('\n');
      line.trim();
      if (statusLine.isEmpty()) {
        statusLine = line;
        if (statusLine.indexOf("101") >= 0) got101 = true;
      }
      if (line.isEmpty()) {
        hdrDone = true;
        break;
      }
    }
    if (!hdrDone || !got101) {
      Serial.print(F("[WSS-ERR] Handshake gagal: "));
      Serial.println(statusLine);
      tls.stop();
      return false;
    }

    int hsRtt = (int)(millis() - t0);
    if (hsRtt > 0) lastServerPingMs = hsRtt;
    wsReady = true;
    return true;
#else
    if (!tcp.connect(host, port, timeoutMs)) return false;
    tcp.setNoDelay(true);
    return true;
#endif
  }

  bool isAudioEof() const {
#if USE_WSS_TUNNEL
    return audioEof;
#else
    return false;
#endif
  }

  void clearAudioEof() {
#if USE_WSS_TUNNEL
    audioEof = false;
#endif
  }

  void setNoDelay(bool nd) {
#if USE_WSS_TUNNEL
    tls.setNoDelay(nd);
#else
    tcp.setNoDelay(nd);
#endif
  }

  bool connected() {
#if USE_WSS_TUNNEL
    return wsReady && (tls.connected() || frameRemaining > 0 || tls.available() > 0);
#else
    return tcp.connected();
#endif
  }

  int available() {
#if USE_WSS_TUNNEL
    if (!wsReady) return 0;
    if (frameRemaining > 0) {
      int av = tls.available();
      return (av < (int)frameRemaining) ? av : (int)frameRemaining;
    }
    while (wsReady && tls.available() >= 2) {
      if (!parseNextFrame()) break;
      if (frameRemaining > 0) {
        int av = tls.available();
        return (av < (int)frameRemaining) ? av : (int)frameRemaining;
      }
    }
    return 0;
#else
    return tcp.available();
#endif
  }

  int read() {
#if USE_WSS_TUNNEL
    uint8_t b = 0;
    return (read(&b, 1) == 1) ? b : -1;
#else
    return tcp.read();
#endif
  }

  int read(uint8_t *buf, size_t size) {
#if USE_WSS_TUNNEL
    if (!wsReady || size == 0) return 0;
    if (frameRemaining == 0) {
      if (available() <= 0) return 0;
    }
    size_t want = (size < frameRemaining) ? size : frameRemaining;
    int n = tls.read(buf, want);
    if (n > 0) frameRemaining -= (size_t)n;
    return n;
#else
    return tcp.read(buf, size);
#endif
  }

  size_t write(uint8_t b) { return write(&b, 1); }

  size_t write(const uint8_t *data, size_t len) {
#if USE_WSS_TUNNEL
    if (!wsReady || len == 0) return 0;
    size_t sentTotal = 0;
    while (sentTotal < len) {
      size_t chunk = len - sentTotal;
      if (chunk > 4096) chunk = 4096; // sebelumnya 512
      if (!sendWsFrame(0x2, data + sentTotal, chunk)) {
        wsReady = false;
        break;
      }
      sentTotal += chunk;
    }
    return sentTotal;
#else
    return tcp.write(data, len);
#endif
  }

  void stop() {
#if USE_WSS_TUNNEL
    if (wsReady && tls.connected()) sendWsFrame(0x8, nullptr, 0);
    wsReady = false;
    audioEof = false;
    frameRemaining = 0;
    tls.stop();
#else
    tcp.stop();
#endif
  }

private:
#if USE_WSS_TUNNEL
  WiFiClientSecure tls;
  bool wsReady = false;
  volatile bool audioEof = false;
  size_t frameRemaining = 0;

  bool readExact(uint8_t *dst, size_t n, uint32_t timeoutMs = 1500) {
    size_t got = 0;
    unsigned long t0 = millis();
    while (got < n) {
      int r = tls.read(dst + got, n - got);
      if (r > 0) got += (size_t)r;
      else {
        if (!tls.connected() || millis() - t0 > timeoutMs) return false;
        vTaskDelay(1 / portTICK_PERIOD_MS);
      }
    }
    return true;
  }

  bool sendWsFrame(uint8_t opcode, const uint8_t *payload, size_t len) {
    uint8_t hdr[8];
    size_t hlen = 0;
    hdr[hlen++] = 0x80 | (opcode & 0x0F);
    if (len < 126) {
      hdr[hlen++] = 0x80 | (uint8_t)len;
    } else {
      hdr[hlen++] = 0x80 | 126;
      hdr[hlen++] = (uint8_t)((len >> 8) & 0xFF);
      hdr[hlen++] = (uint8_t)(len & 0xFF);
    }
    uint32_t r = esp_random();
    uint8_t mask[4] = {
      (uint8_t)(r & 0xFF), (uint8_t)((r >> 8) & 0xFF),
      (uint8_t)((r >> 16) & 0xFF), (uint8_t)((r >> 24) & 0xFF)
    };
    memcpy(hdr + hlen, mask, 4);
    hlen += 4;

    uint8_t out[4108];
    memcpy(out, hdr, hlen);
    for (size_t i = 0; i < len; i++) out[hlen + i] = payload[i] ^ mask[i & 3];
    size_t total = hlen + len;
    size_t sent = 0;
    unsigned long t0 = millis();
    while (sent < total) {
      if (!tls.connected()) return false;
      size_t w = tls.write(out + sent, total - sent);
      if (w > 0) sent += w;
      else {
        if (millis() - t0 > 2000) return false;
        vTaskDelay(2 / portTICK_PERIOD_MS);
      }
    }
    return true;
  }

  bool parseNextFrame() {
    uint8_t hdr[2];
    if (!readExact(hdr, 2, 300)) { wsReady = false; return false; }
    uint8_t opcode = hdr[0] & 0x0F;
    bool masked = (hdr[1] & 0x80) != 0;
    uint64_t plen = hdr[1] & 0x7F;
    if (plen == 126) {
      uint8_t ext[2];
      if (!readExact(ext, 2, 300)) { wsReady = false; return false; }
      plen = ((uint16_t)ext[0] << 8) | ext[1];
    } else if (plen == 127) {
      uint8_t ext[8];
      if (!readExact(ext, 8, 300)) { wsReady = false; return false; }
      plen = 0;
      for (int i = 0; i < 8; i++) plen = (plen << 8) | ext[i];
    }
    uint8_t mkey[4] = {0, 0, 0, 0};
    if (masked && !readExact(mkey, 4, 300)) { wsReady = false; return false; }
    if (opcode == 0x1) {
      uint8_t tbuf[16];
      size_t tn = (plen < sizeof(tbuf)) ? (size_t)plen : sizeof(tbuf);
      if (tn > 0) readExact(tbuf, tn, 300);
      size_t extra = (size_t)plen - tn;
      while (extra > 0) {
        uint8_t dummy[32];
        size_t n = (extra < sizeof(dummy)) ? extra : sizeof(dummy);
        if (!readExact(dummy, n, 300)) break;
        extra -= n;
      }
      if (tn >= 1 && tbuf[0] == 'E') audioEof = true;
      return true;
    }
    if (opcode == 0x8) { wsReady = false; tls.stop(); return false; }
    if (opcode == 0x9) {
      uint8_t pbuf[128];
      size_t pn = (plen < sizeof(pbuf)) ? (size_t)plen : sizeof(pbuf);
      if (pn > 0) readExact(pbuf, pn, 300);
      sendWsFrame(0xA, pbuf, pn);
      return true;
    }
    if (opcode == 0xA) {
      uint8_t dummy[64];
      size_t rem = (size_t)plen;
      while (rem > 0) {
        size_t n = (rem < sizeof(dummy)) ? rem : sizeof(dummy);
        if (!readExact(dummy, n, 300)) break;
        rem -= n;
      }
      return true;
    }
    frameRemaining = (size_t)plen;
    return true;
  }
#else
  WiFiClient tcp;
#endif
};

#if USE_ADPCM4
static void adpcmTxPush(
    VoiceClient &cli, ImaAdpcmState &enc,
    uint8_t *batch, size_t &batchLen, size_t flushThreshold,
    const int16_t *samples, int count, unsigned long &maxTxMs) {
  for (int i = 0; i < count; i++) {
    uint8_t nib = imaAdpcmEncodeSample(&enc, samples[i]);
    if (!enc.hasHalf) {
      enc.lowNib = nib;
      enc.hasHalf = true;
    } else {
      batch[batchLen++] = (uint8_t)(enc.lowNib | (nib << 4));
      enc.hasHalf = false;
      if (batchLen >= flushThreshold) {
        unsigned long tTx = millis();
        cli.write(batch, batchLen);
        unsigned long txMs = millis() - tTx;
        if (txMs > maxTxMs) maxTxMs = txMs;
        batchLen = 0;
      }
    }
  }
}
#endif

static bool recordAndSend(
    VoiceClient &cli,
    const int16_t *preroll = nullptr, int preroll_n = 0,
    const int16_t *connBuf = nullptr, int connBuf_n = 0) {
  if (!connBuf || connBuf_n == 0) Serial.println(F("\n[MIC ON] Silakan bicara..."));
  if (!sleepMode) setUiMode(UI_LISTENING, 0);
  int32_t raw[256];
  int16_t pcm[256];
  size_t br;

  if (!micListening) {
    if (!i2sStart(false)) { Serial.println(F("[ERR] I2S RX gagal start")); return false; }
    for (int warm = 0; warm < 16; warm++) i2s_read(I2S_NUM_0, raw, sizeof(raw), &br, portMAX_DELAY);
  }
  micListening = false;

  unsigned long maxTxMsWin = 0;
#if USE_ADPCM4
  ImaAdpcmState micEnc;
  imaAdpcmInit(&micEnc);
  static uint8_t adpcmTxBatch[640]; // Batch 512 byte = 1024 sampel = 64ms audio (15 frame/detik!)
  size_t adpcmTxLen = 0;
  if (preroll && preroll_n > 0) {
    adpcmTxPush(cli, micEnc, adpcmTxBatch, adpcmTxLen, 512, preroll, preroll_n, maxTxMsWin);
  }
  if (connBuf && connBuf_n > 0) {
    adpcmTxPush(cli, micEnc, adpcmTxBatch, adpcmTxLen, 512, connBuf, connBuf_n, maxTxMsWin);
  }
#else
  if (preroll && preroll_n > 0) cli.write((const uint8_t *)preroll, preroll_n * sizeof(int16_t));
  if (connBuf && connBuf_n > 0) cli.write((const uint8_t *)connBuf, connBuf_n * sizeof(int16_t));
#endif

  bool btnReleased = !btnDown();
  btnDownSince = 0;
  unsigned long lastMicLogMs = 0;
  int maxPeakWin = 0, clipCountWin = 0;
  float hpPrevX = 0.0f, hpPrevY = 0.0f;
  bool hpInit = false;
  while (cli.connected() && !cli.available()) {
    if (!btnDown()) {
      btnReleased = true;
      btnDownSince = 0;
    } else if (btnReleased && btnTriggered()) {
      Serial.println(F("[BTN] Tombol ditekan -> sesi dihentikan"));
      i2sStop(I2S_NUM_0);
      cli.stop();
      unsigned long t0 = millis();
      waitBtnRelease();
      if (millis() - t0 >= 2800) { autoTalkEnabled = !autoTalkEnabled; setUiMode(UI_AUTO_STATUS); }
      return false;
    }
    i2s_read(I2S_NUM_0, raw, sizeof(raw), &br, portMAX_DELAY);
    int n = br / 4;
    int32_t sumS = 0;
    long sum = 0;
    float sumSq = 0.0f;
    for (int i = 0; i < n; i++) {
      int32_t s = constrain(raw[i] >> 15, -32768, 32767); // 2x gain (lebih bersih dari >> 14)
      sumS += s;
      // 1-pole High-Pass Filter (~120 Hz @ 16kHz): buang DC drift & rumble/hum 50Hz
      if (!hpInit) { hpPrevX = (float)s; hpPrevY = 0.0f; hpInit = true; }
      float y = 0.955f * (hpPrevY + (float)s - hpPrevX);
      hpPrevX = (float)s;
      hpPrevY = y;
      int16_t ac = (int16_t)constrain((int32_t)y, -32768, 32767);
      pcm[i] = ac;
      int ab = ac < 0 ? -ac : ac;
      sum += ab;
      sumSq += (float)ac * (float)ac;
      if (ab > maxPeakWin) maxPeakWin = ab;
      if (ab >= 32000) clipCountWin++;
    }
    int16_t mean = (n > 0) ? (int16_t)(sumS / n) : 0;

#if USE_ADPCM4
    adpcmTxPush(cli, micEnc, adpcmTxBatch, adpcmTxLen, 512, pcm, n, maxTxMsWin);
#else
    unsigned long tTx = millis();
    cli.write((uint8_t*)pcm, n * 2);
    unsigned long txMs = millis() - tTx;
    if (txMs > maxTxMsWin) maxTxMsWin = txMs;
#endif
    
    if (n > 0 && millis() - lastMicLogMs >= 250) {
      lastMicLogMs = millis();
      int rms = (int)sqrtf(sumSq / (float)n);
      int bar = min(10, rms / 250);
      char meter[11];
      for (int k = 0; k < 10; k++) meter[k] = (k < bar) ? '#' : '.';
      meter[10] = '\0';
      Serial.printf("[MIC-REC] rms=%5d peak=%5d dc=%6d clip=%d tx=%lums [%s]\n",
                    rms, maxPeakWin, (int)mean, clipCountWin, maxTxMsWin, meter);
      maxPeakWin = 0; clipCountWin = 0; maxTxMsWin = 0;
    }

    int lvl = (n > 0) ? (int)((sum / n) / 140) : 0;
    if (lvl > 10) lvl = 10;
    uiLevel = lvl;
  }
#if USE_ADPCM4
  if (cli.connected() && !cli.available()) {
    if (micEnc.hasHalf) {
      uint8_t z = imaAdpcmEncodeSample(&micEnc, 0);
      adpcmTxBatch[adpcmTxLen++] = (uint8_t)(micEnc.lowNib | (z << 4));
      micEnc.hasHalf = false;
    }
    if (adpcmTxLen > 0) cli.write(adpcmTxBatch, adpcmTxLen);
  }
#endif
  i2sStop(I2S_NUM_0);
  if (cli.available()) {
    char stopFlag = (char)cli.read();
    Serial.printf("[SRV<-] Stop rekam diterima: '%c'\n", stopFlag);
  }
  Serial.println(F("[MIC OFF] Memproses jawaban..."));
  if (!sleepMode) setUiMode(UI_THINKING);
  return true;
}

// ---- Ring Buffer Lock-Free 32 KB (4.0 detik ADPCM4) + Dedicated FreeRTOS Speaker Task ----
#define AUDIO_RING_SIZE 32768
#define AUDIO_RING_MASK (AUDIO_RING_SIZE - 1)
static uint8_t audioRing[AUDIO_RING_SIZE];
static volatile size_t ringHead = 0;
static volatile size_t ringTail = 0;
static volatile bool spkStopReq = false;
static volatile bool spkEof     = false;
static volatile bool spkRunning = false;
static volatile size_t spkPreThreshold = 1024;

static inline size_t ringAvail() {
  return (ringHead - ringTail) & AUDIO_RING_MASK;
}

static inline size_t ringFree() {
  return (AUDIO_RING_SIZE - 1) - ringAvail();
}

static size_t ringWrite(const uint8_t *src, size_t len) {
  size_t availFree = ringFree();
  if (len > availFree) len = availFree;
  size_t h = ringHead;
  size_t first = AUDIO_RING_SIZE - h;
  if (first >= len) {
    memcpy(audioRing + h, src, len);
  } else {
    memcpy(audioRing + h, src, first);
    memcpy(audioRing, src + first, len - first);
  }
  __sync_synchronize();
  ringHead = (h + len) & AUDIO_RING_MASK;
  return len;
}

static size_t ringRead(uint8_t *dst, size_t len) {
  size_t avail = ringAvail();
  if (len > avail) len = avail;
  size_t t = ringTail;
  size_t first = AUDIO_RING_SIZE - t;
  if (first >= len) {
    memcpy(dst, audioRing + t, len);
  } else {
    memcpy(dst, audioRing + t, first);
    memcpy(dst + first, audioRing, len - first);
  }
  __sync_synchronize();
  ringTail = (t + len) & AUDIO_RING_MASK;
  return len;
}

static void speakerPlayerTask(void *pv) {
  unsigned long tPre = millis();
  while (!spkStopReq && !spkEof && ringAvail() < spkPreThreshold && (millis() - tPre < 450)) {
    vTaskDelay(2 / portTICK_PERIOD_MS);
  }
  Serial.printf("[SPK-TASK] Mulai putar | buffered=%u byte\n", (unsigned)ringAvail());

#if USE_ADPCM4
  ImaAdpcmState dec;
  imaAdpcmInit(&dec);
  uint8_t inBuf[256];      // 256 byte ADPCM = 512 sampel mono = 32ms
  int16_t stereoOut[1024]; // 512 frame stereo (L=R) = 2048 byte
#else
  uint8_t pcmBuf[1024];
#endif

  while (!spkStopReq) {
#if USE_ADPCM4
    size_t got = ringRead(inBuf, sizeof(inBuf));
    if (got == 0) {
      if (spkEof) break;
      uiLevel = 0;
      vTaskDelay(2 / portTICK_PERIOD_MS);
      continue;
    }
    long sum = 0;
    size_t oi = 0;
    for (size_t i = 0; i < got; i++) {
      uint8_t b = inBuf[i];
      int16_t s0 = imaAdpcmDecodeNibble(&dec, b & 0x0F);
      int16_t s1 = imaAdpcmDecodeNibble(&dec, (b >> 4) & 0x0F);
      stereoOut[oi++] = s0;
      stereoOut[oi++] = s0;
      stereoOut[oi++] = s1;
      stereoOut[oi++] = s1;
      sum += (s0 < 0 ? -s0 : s0) + (s1 < 0 ? -s1 : s1);
    }
    int avg = (got > 0) ? (int)(sum / (long)(got * 2)) : 0;
    int lvl = avg / 450;
    if (lvl > 12) lvl = 12;
    uiLevel = lvl;

    size_t w = 0;
    i2s_write(I2S_NUM_0, stereoOut, oi * sizeof(int16_t), &w, portMAX_DELAY);
#else
    size_t got = ringRead(pcmBuf, sizeof(pcmBuf));
    if (got == 0) {
      if (spkEof) break;
      uiLevel = 0;
      vTaskDelay(2 / portTICK_PERIOD_MS);
      continue;
    }
    size_t w = 0;
    i2s_write(I2S_NUM_0, pcmBuf, got, &w, portMAX_DELAY);
    const int16_t *samples = (const int16_t *)pcmBuf;
    int count = got / 2;
    long sum = 0;
    for (int i = 0; i < count; i += 4) {
      int16_t s = samples[i];
      sum += s < 0 ? -s : s;
    }
    int avg = (count >= 4) ? (int)(sum / (count / 4)) : 0;
    int lvl = avg / 450;
    if (lvl > 12) lvl = 12;
    uiLevel = lvl;
#endif
  }

  uiLevel = 0;
  spkRunning = false;
  vTaskDelete(NULL);
}

static bool receiveAndPlay(VoiceClient &cli) {
  cli.clearAudioEof();
  bool btnReleased = !btnDown();
  btnDownSince = 0;
  unsigned long tWait = millis();
  while (cli.connected() && !cli.available() && millis() - tWait < 35000) {
    if (!btnDown()) {
      btnReleased = true;
      btnDownSince = 0;
    } else if (btnReleased && btnTriggered()) {
      cli.stop();
      waitBtnRelease();
      return false;
    }
    vTaskDelay(5 / portTICK_PERIOD_MS);
  }
  if (!cli.available()) {
    Serial.println(F("[SRV<-] Timeout / tidak ada data masuk dari server"));
    return false;
  }

  char flag = cli.read();
  Serial.printf("[WAKE-DBG][SRV<-] Flag='%c' (0x%02X) | sleepMode=%d | tunggu=%lums | avail=%d\n",
                flag, (unsigned)(uint8_t)flag, (int)sleepMode, millis() - tWait, cli.available());
  if (flag == 'Z') {
    Serial.printf("[WAKE-DBG] Flag 'Z' (diabaikan server) -> sleepMode tetap=%d\n", (int)sleepMode);
    return false;
  }
  if (flag == 'O') {
    Serial.println(F("[OTA] Server mengirim sinyal update ('O')!"));
    otaPendingFlag = true;
    return false;
  }
  serverReplied = true;
  bool enterSleep = (flag == 'S');
  radioPlaying = (flag == 'R');
  if (radioPlaying) {
    setUiMode(UI_RADIO_ON, 0);
    micMutedUntil = millis() + 3600000;
    Serial.println(F("[RADIO] Mode radio aktif (mic off)"));
  }

  unsigned long tAudio = millis();
  while (!cli.available() && !cli.isAudioEof() && cli.connected() && millis() - tAudio < 300) {
    vTaskDelay(5 / portTICK_PERIOD_MS);
  }
  if ((flag == 'N' || flag == 'S') && !cli.available()) {
    Serial.printf("[WAKE-DBG] Keluar awal! flag='%c' tanpa audio dalam 300ms | enterSleep=%d | sleepMode=%d\n",
                  flag, (int)enterSleep, (int)sleepMode);
    if (enterSleep) {
      sleepMode = true;
      WiFi.setSleep(WIFI_PS_MIN_MODEM);
      setUiMode(UI_SLEEP);
    }
    return false;
  }

  if (sleepMode) {
    Serial.printf("[WAKE-DBG] Perintah bangun dari server (flag='%c') -> sleepMode=0\n", flag);
    sleepMode = false;
    WiFi.setSleep(false);
  }
  setUiMode(radioPlaying ? UI_RADIO_ON : UI_TALKING, 0);

  if (!i2sStart(true)) {
    Serial.println(F("[ERR] I2S TX gagal start"));
    return false;
  }

  // Siapkan Ring Buffer 32 KB (4.0 dtk ADPCM4) & jalankan Speaker Task terpisah
  ringHead = 0;
  ringTail = 0;
  spkStopReq = false;
  spkEof = false;
  spkRunning = true;
  spkPreThreshold = USE_ADPCM4 ? 1024 : 8192;
  if (xTaskCreatePinnedToCore(speakerPlayerTask, "SPK_PLAY", 4096, NULL, 3, NULL, 1) != pdPASS) {
    spkRunning = false;
    i2sStop(I2S_NUM_0);
    Serial.println(F("[ERR] Gagal membuat SPK_PLAY task"));
    return false;
  }

  btnReleased = !btnDown();
  btnDownSince = 0;
  uint8_t rxTmp[1024];
  unsigned long lastData = millis();
  unsigned long totalRxBytes = 0;
  unsigned long lastRxLogMs = millis();
  unsigned long radioClickWindow = 0;
  int radioClickCount = 0;
  unsigned long radioPressStart = 0;
  bool radioBtnWasDown = false;
  bool userStopped = false;
  const float bytesPerSec = USE_ADPCM4 ? 8000.0f : 64000.0f;

  while (true) {
    if (cli.isAudioEof() && cli.available() <= 0) break;
    if (!radioPlaying && millis() - lastData >= 6000) break;
    if (!cli.connected() && cli.available() <= 0) break;

    if (radioPlaying) {
      bool btnDownNow = btnDown();
      if (btnDownNow && !radioBtnWasDown) {
        radioPressStart = millis();
        radioBtnWasDown = true;
        if (millis() - radioClickWindow < 400) radioClickCount++;
        else radioClickCount = 1;
        radioClickWindow = millis();
      } else if (btnDownNow && radioBtnWasDown && (millis() - radioPressStart >= 3000)) {
        Serial.println(F("[RADIO-BTN] Stop (tahan 3s)"));
        cli.write('B');
        radioPlaying = false;
        userStopped = true;
        break;
      } else if (!btnDownNow && radioBtnWasDown) {
        radioBtnWasDown = false;
        radioClickWindow = millis();
      }
      if (radioClickCount > 0 && !btnDownNow && millis() - radioClickWindow >= 400) {
        if (radioClickCount == 1) { Serial.println(F("[RADIO-BTN] Next channel")); cli.write('N'); }
        else if (radioClickCount == 2) { Serial.println(F("[RADIO-BTN] Vol -")); cli.write('D'); }
        else { Serial.println(F("[RADIO-BTN] Vol +")); cli.write('U'); }
        radioClickCount = 0;
      }
    } else {
      if (!btnDown()) {
        btnReleased = true;
        btnDownSince = 0;
      } else if (btnReleased && btnTriggered()) {
        Serial.println(F("[BTN] Tombol ditekan -> hentikan sesi"));
        userStopped = true;
        spkStopReq = true;
        cli.stop();
        unsigned long tWaitSpk = millis();
        while (spkRunning && millis() - tWaitSpk < 1000) vTaskDelay(2 / portTICK_PERIOD_MS);
        i2sStop(I2S_NUM_0);
        unsigned long t0 = millis();
        waitBtnRelease();
        if (millis() - t0 >= 2800) { autoTalkEnabled = !autoTalkEnabled; setUiMode(UI_AUTO_STATUS); }
        return false;
      }
    }

    size_t freeSpace = ringFree();
    int avail = cli.available();
    if (avail > 0 && freeSpace > 0) {
      size_t want = sizeof(rxTmp);
      if (want > freeSpace) want = freeSpace;
      int n = cli.read(rxTmp, want);
      if (n > 0) {
        ringWrite(rxTmp, (size_t)n);
        lastData = millis();
        totalRxBytes += (unsigned long)n;
        if (millis() - lastRxLogMs >= 1000) {
          lastRxLogMs = millis();
          Serial.printf("[SRV<-] Audio %s: %lu B (~%.1f dtk | buf=%u B)\n",
                        USE_ADPCM4 ? "ADPCM4" : "PCM",
                        totalRxBytes, totalRxBytes / bytesPerSec, (unsigned)ringAvail());
        }
      }
    } else {
      vTaskDelay(2 / portTICK_PERIOD_MS);
    }
  }

  if (userStopped) {
    spkStopReq = true;
  } else {
    spkEof = true;
  }

  // Tunggu Speaker Task menghabiskan sisa audio di Ring Buffer (tetap responsif terhadap tombol stop!)
  unsigned long tDrain = millis();
  while (spkRunning && millis() - tDrain < 6000) {
    if (!radioPlaying && btnReleased && btnTriggered()) {
      spkStopReq = true;
      cli.stop();
      userStopped = true;
      break;
    }
    if (!btnDown()) { btnReleased = true; btnDownSince = 0; }
    vTaskDelay(5 / portTICK_PERIOD_MS);
  }
  if (spkRunning) {
    spkStopReq = true;
    unsigned long tKill = millis();
    while (spkRunning && millis() - tKill < 500) vTaskDelay(2 / portTICK_PERIOD_MS);
  }

  vTaskDelay(60 / portTICK_PERIOD_MS);
  i2sStop(I2S_NUM_0);
  micMutedUntil = millis() + 500;
  if (radioPlaying) {
    radioPlaying = false;
    setUiMode(UI_STANDBY);
    Serial.println(F("[RADIO] Selesai"));
  }
  Serial.printf("[SPEAKER OFF] Total data %s: %lu byte (~%.1f dtk)\n",
                USE_ADPCM4 ? "ADPCM4" : "PCM", totalRxBytes, totalRxBytes / bytesPerSec);

  if (userStopped) {
    unsigned long t0 = millis();
    waitBtnRelease();
    if (millis() - t0 >= 2800) { autoTalkEnabled = !autoTalkEnabled; setUiMode(UI_AUTO_STATUS); }
    return false;
  }
  if (enterSleep) {
    Serial.println(F("[WAKE-DBG] enterSleep=1 (flag 'S') -> masuk UI_SLEEP"));
    sleepMode = true;
    WiFi.setSleep(WIFI_PS_MIN_MODEM);
    setUiMode(UI_SLEEP);
    return false;
  }
  return (flag == 'L');
}

#define WAKE_PREROLL_CHUNKS 20
static int16_t wakePreroll[WAKE_PREROLL_CHUNKS][256];
static int     wakePrerollIdx  = 0;
static bool    wakePrerollFull = false;
static int     wakeHits        = 0;
static float   standbyHpPrevX  = 0.0f;
static float   standbyHpPrevY  = 0.0f;
static bool    standbyHpInit   = false;

static void standbyMicStart() {
  if (micListening) return;
  if (!i2sStart(false)) return;
  int32_t raw[256];
  size_t br = 0;
  standbyHpPrevX = 0.0f;
  standbyHpPrevY = 0.0f;
  standbyHpInit  = false;
  for (int warm = 0; warm < 16; warm++) {
    i2s_read(I2S_NUM_0, raw, sizeof(raw), &br, portMAX_DELAY);
    int wn = br / 4;
    for (int i = 0; i < wn; i++) {
      int32_t s = constrain(raw[i] >> 15, -32768, 32767);
      if (!standbyHpInit) { standbyHpPrevX = (float)s; standbyHpPrevY = 0.0f; standbyHpInit = true; }
      float y = 0.955f * (standbyHpPrevY + (float)s - standbyHpPrevX);
      standbyHpPrevX = (float)s;
      standbyHpPrevY = y;
    }
  }
  wakePrerollIdx = 0;
  wakePrerollFull = false;
  wakeHits = 0;
  micListening = true;
}

static float standbyMicRms() {
  int32_t raw[256];
  float trigRms = 0.0f;
  for (int k = 0; k < 4; k++) {
    size_t br = 0;
    i2s_read(I2S_NUM_0, raw, sizeof(raw), &br, (k == 0) ? (5 / portTICK_PERIOD_MS) : 0);
    if (br < sizeof(raw)) break;
    int16_t *dst = wakePreroll[wakePrerollIdx];
    int32_t sumS = 0;
    float sumSq = 0.0f;
    for (int i = 0; i < 256; i++) {
      int32_t s = constrain(raw[i] >> 15, -32768, 32767);
      sumS += s;
      if (!standbyHpInit) { standbyHpPrevX = (float)s; standbyHpPrevY = 0.0f; standbyHpInit = true; }
      float y = 0.955f * (standbyHpPrevY + (float)s - standbyHpPrevX);
      standbyHpPrevX = (float)s;
      standbyHpPrevY = y;
      int16_t ac = (int16_t)constrain((int32_t)y, -32768, 32767);
      dst[i] = ac;
      sumSq += (float)ac * (float)ac;
    }
    int16_t mean = (int16_t)(sumS / 256);
    wakePrerollIdx = (wakePrerollIdx + 1) % WAKE_PREROLL_CHUNKS;
    if (wakePrerollIdx == 0) wakePrerollFull = true;
    float rms = sqrtf(sumSq / 256.0f);
    static unsigned long lastStandbyLogMs = 0;
    if (millis() - lastStandbyLogMs >= 500) {
      lastStandbyLogMs = millis();
      int pk = 0;
      for (int i = 0; i < 256; i++) {
        int ab = dst[i] < 0 ? -dst[i] : dst[i];
        if (ab > pk) pk = ab;
      }
      int bar = min(10, (int)(rms / 250.0f));
      char meter[11];
      for (int j = 0; j < 10; j++) meter[j] = (j < bar) ? '#' : '.';
      meter[10] = '\0';
      Serial.printf("[MIC-MON] rms=%5.0f peak=%5d dc=%6d [%s]\n", rms, pk, (int)mean, meter);
    }
    if (rms > SPEECH_RMS) {
      wakeHits++;
      if (wakeHits >= 2 && rms > trigRms) trigRms = rms;
    } else {
      wakeHits = 0;
    }
  }
  return trigRms;
}

static int wakeCollectPreroll(int16_t *out, int maxChunks) {
  int n = wakePrerollFull ? WAKE_PREROLL_CHUNKS : wakePrerollIdx;
  n = min(n, maxChunks);
  int start = (wakePrerollIdx - n + WAKE_PREROLL_CHUNKS) % WAKE_PREROLL_CHUNKS;
  for (int i = 0; i < n; i++) {
    memcpy(out + i * 256, wakePreroll[(start + i) % WAKE_PREROLL_CHUNKS], 256 * sizeof(int16_t));
  }
  return n * 256;
}

#define CONNECT_CAP_MAX 24000
static int16_t connectCapBuf[CONNECT_CAP_MAX];

struct ConnectTaskArgs {
  VoiceClient  *cli;
  const char   *host;
  uint16_t      port;
  uint32_t      timeoutMs;
  volatile bool done;
  volatile bool ok;
};

static void connectHelperTask(void *pv) {
  ConnectTaskArgs *a = (ConnectTaskArgs *)pv;
  a->ok = a->cli->connect(a->host, a->port, a->timeoutMs);
  a->done = true;
  vTaskDelete(NULL);
}

static void communicateWithServer(char mode, const int16_t *preroll = nullptr, int preroll_n = 0) {
  VoiceClient cli;
  int capLen = 0;
  bool connectedOk = false;

  bool needsMic = (mode == 'B' || mode == 'K' || mode == 'S');
#if USE_WSS_TUNNEL
  if (needsMic) {
    Serial.println(F("\n[MIC ON] Silakan bicara..."));
    if (!sleepMode) setUiMode(UI_LISTENING, 0);
    if (!micListening) {
      if (i2sStart(false)) {
        int32_t warmRaw[256];
        size_t br = 0;
        for (int warm = 0; warm < 8; warm++) i2s_read(I2S_NUM_0, warmRaw, sizeof(warmRaw), &br, portMAX_DELAY);
        micListening = true;
      }
    }

    ConnectTaskArgs args = { &cli, cfgHost.c_str(), SERVER_WSS_PORT, 8000, false, false };
    xTaskCreatePinnedToCore(connectHelperTask, "WSS_CONN", 10240, &args, 3, NULL, 0);

    int32_t raw[256];
    float connHpPrevX = 0.0f, connHpPrevY = 0.0f;
    bool connHpInit = false;
    while (!args.done) {
      if (micListening) {
        size_t br = 0;
        i2s_read(I2S_NUM_0, raw, sizeof(raw), &br, 20 / portTICK_PERIOD_MS);
        int n = br / 4;
        if (n > 0) {
          long sumAbs = 0;
          for (int i = 0; i < n; i++) {
            int32_t s = constrain(raw[i] >> 15, -32768, 32767);
            if (!connHpInit) { connHpPrevX = (float)s; connHpPrevY = 0.0f; connHpInit = true; }
            float y = 0.955f * (connHpPrevY + (float)s - connHpPrevX);
            connHpPrevX = (float)s;
            connHpPrevY = y;
            int16_t ac = (int16_t)constrain((int32_t)y, -32768, 32767);
            if (capLen < CONNECT_CAP_MAX) connectCapBuf[capLen++] = ac;
            sumAbs += ac < 0 ? -ac : ac;
          }
          int lvl = (int)((sumAbs / n) / 140);
          if (lvl > 10) lvl = 10;
          uiLevel = lvl;
        }
      } else {
        vTaskDelay(10 / portTICK_PERIOD_MS);
      }
    }
    connectedOk = args.ok;
  } else {
    connectedOk = cli.connect(cfgHost.c_str(), SERVER_WSS_PORT, (mode == 'P') ? 4000 : 8000);
  }
#else
  connectedOk = cli.connect(SERVER_IP, SERVER_PORT, (mode == 'P') ? 300 : 3000);
#endif

  if (!connectedOk) {
    if (micListening && needsMic) i2sStop(I2S_NUM_0);
    if (mode == 'B' || mode == 'K' || mode == 'S' || mode == 'W') Serial.println(F("[ERR] Tidak bisa konek ke server (pastikan sudah daftar di Dashboard)"));
    if (!sleepMode || uiMode != UI_SLEEP) setUiMode(sleepMode ? UI_SLEEP : UI_STANDBY);
    lastPoll = millis();
    return;
  }

  cli.setNoDelay(true);
  cli.write((uint8_t)mode);
  if (mode == 'P') {
    unsigned long tWait = millis();
    while (cli.connected() && (cli.available() <= 0) && (millis() - tWait < 3500)) {
      vTaskDelay(2 / portTICK_PERIOD_MS);
    }
  }

  if (mode == 'B') {
    if (!recordAndSend(cli, nullptr, 0, connectCapBuf, capLen)) { cli.stop(); lastPoll = millis(); return; }
  } else if (mode == 'K' || mode == 'S') {
    if (!recordAndSend(cli, preroll, preroll_n, connectCapBuf, capLen)) { cli.stop(); lastPoll = millis(); return; }
  }

  while (cli.connected() || cli.available()) {
    bool shouldListenNext = receiveAndPlay(cli);
    if (shouldListenNext && cli.connected()) {
      if (!recordAndSend(cli)) break;
    } else {
      break;
    }
  }

  cli.stop();

  // Jika server membalas flag 'O' (OTA pending), langsung eksekusi OTA setelah soket WSS tutup penuh
  if (otaPendingFlag) {
    otaPendingFlag = false;
    checkAndRunOta();
  }

  Serial.printf("[WAKE-DBG] Selesai sesi mode='%c' | serverReplied=%d | sleepMode=%d | uiMode=%s(%d)\n",
                mode, (int)serverReplied, (int)sleepMode, uiModeName(uiMode), (int)uiMode);
  if (sleepMode) {
    WiFi.setSleep(WIFI_PS_MIN_MODEM);
    if (uiMode != UI_SLEEP) setUiMode(UI_SLEEP);
  } else {
    setUiMode(UI_STANDBY);
  }
  lastPoll = millis();
}

// ---- WiFiManager Built-in + Auto-Generate Pairing Code (NVS Preferences) ----
static void loadSavedConfig() {
  cfgDevUid = generateDeviceUid();
  Preferences prefs;
  if (prefs.begin("aibot", false)) {
    cfgSsid    = prefs.getString("ssid",     WIFI_SSID);
    cfgPass    = prefs.getString("pass",     WIFI_PASS);
    cfgHost    = prefs.getString("host",     SERVER_HOST);
    cfgDashUrl = prefs.getString("dash_url", DASHBOARD_API_URL);
    cfgDevKey  = prefs.getString("dev_key",  "");
    if (cfgDevKey.length() < 16) {
      cfgDevKey = generateRandomKey(24);
      prefs.putString("dev_key", cfgDevKey);
      Serial.println(F("[CFG] Device Key baru di-generate otomatis & disimpan permanen di NVS."));
    }
    prefs.end();
  }
  Serial.println(F("=================================================="));
  Serial.printf("[CFG] FW=%s | HW=%s (%s)\n", FW_VERSION, HW_PROFILE, HW_REV);
  Serial.printf("[CFG] WiFi=%s | VoiceHost=%s\n", cfgSsid.c_str(), cfgHost.c_str());
  Serial.printf("[CFG] Dashboard=%s\n", cfgDashUrl.c_str());
  Serial.printf("[PAIRING] Kode Daftar Dashboard: %s\n", getPairingCode().c_str());
  Serial.println(F("=================================================="));
}

static void saveConfig(const String &ssid, const String &pass, const String &host, const String &dashUrl) {
  Preferences prefs;
  if (prefs.begin("aibot", false)) {
    prefs.putString("ssid", ssid);
    prefs.putString("pass", pass);
    if (host.length() > 0) prefs.putString("host", host);
    if (dashUrl.length() > 0) prefs.putString("dash_url", dashUrl);
    prefs.end();
  }
}

static void regenerateDeviceKey() {
  cfgDevKey = generateRandomKey(24);
  Preferences prefs;
  if (prefs.begin("aibot", false)) {
    prefs.putString("dev_key", cfgDevKey);
    prefs.end();
  }
  Serial.printf("[PAIRING] Key baru di-generate: %s\n", getPairingCode().c_str());
}

static String htmlEscape(const String &s) {
  String out;
  out.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&') out += F("&amp;");
    else if (c == '<') out += F("&lt;");
    else if (c == '>') out += F("&gt;");
    else if (c == '"') out += F("&quot;");
    else out += c;
  }
  return out;
}

static void startWifiManagerPortal(bool allowCancel = true) {
  if (micListening) i2sStop(I2S_NUM_0);
  sleepMode = false;
  WiFi.setSleep(true);
  setUiMode(UI_WIFI_SETUP);

  Serial.println(F("\n[WIFI-MGR] Membuka Portal Setup WiFi..."));
  Serial.println(F("[WIFI-MGR] Konek HP ke WiFi: AIBot-Setup -> buka http://192.168.4.1"));
  Serial.printf("[WIFI-MGR] Kode Pendaftaran: %s\n", getPairingCode().c_str());

  WiFi.disconnect(true);
  vTaskDelay(100 / portTICK_PERIOD_MS);
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SETUP_SSID);
  IPAddress apIP = WiFi.softAPIP();

  int nNet = WiFi.scanNetworks();
  String netListHtml;
  netListHtml.reserve(512);
  for (int i = 0; i < nNet && i < 12; i++) {
    String s = WiFi.SSID(i);
    if (s.isEmpty()) continue;
    String esc = htmlEscape(s);
    netListHtml += F("<button type='button' class='net' data-s=\"");
    netListHtml += esc;
    netListHtml += F("\" onclick=\"document.getElementById('s').value=this.dataset.s\">");
    netListHtml += esc;
    netListHtml += F(" (");
    netListHtml += String(WiFi.RSSI(i));
    netListHtml += F(" dBm)</button>");
  }
  WiFi.scanDelete();

  DNSServer dns;
  dns.start(53, "*", apIP);

  WebServer web(80);
  bool saved = false;

  auto sendPortalPage = [&]() {
    String pcode = getPairingCode();
    String html;
    html.reserve(3200);
    html += F("<!DOCTYPE html><html><head><meta charset='utf-8'>"
              "<meta name='viewport' content='width=device-width,initial-scale=1'>"
              "<title>Bymax WiFi &amp; Pairing Setup</title>"
              "<style>body{font-family:sans-serif;background:#0f172a;color:#f8fafc;margin:0;padding:14px}"
              ".box{max-width:420px;margin:auto;background:#1e293b;padding:18px;border-radius:12px}"
              "h2{margin:0 0 10px;font-size:18px}label{display:block;font-size:12px;margin:10px 0 4px;color:#cbd5e1}"
              "input{width:100%;box-sizing:border-box;padding:10px;border-radius:8px;border:1px solid #475569;background:#0f172a;color:#fff;font-size:13px}"
              ".pair{background:#0b1120;border:1px solid #38bdf8;border-radius:10px;padding:12px;margin-bottom:14px}"
              ".mono{font-family:monospace;font-size:12px;color:#38bdf8}"
              ".row{display:flex;gap:8px;margin-top:8px}"
              ".btn{width:100%;margin-top:14px;padding:12px;border:0;border-radius:8px;background:#2563eb;color:#fff;font-weight:700;font-size:15px}"
              ".bcopy{flex:1;padding:9px;border:0;border-radius:8px;background:#16a34a;color:#fff;font-weight:700;font-size:13px}"
              ".breg{padding:9px 10px;border:0;border-radius:8px;background:#334155;color:#cbd5e1;font-size:12px}"
              ".nets{display:flex;flex-wrap:wrap;gap:6px;margin-bottom:10px}"
              ".net{background:#334155;color:#e2e8f0;border:0;padding:6px 10px;border-radius:6px;font-size:12px}</style></head>"
              "<body><div class='box'><h2>Bymax AI Setup</h2>"
              "<div class='pair'><div style='font-size:12px;font-weight:700;margin-bottom:6px'>1. Kode Pendaftaran Dashboard</div>"
              "<input id='pc' class='mono' readonly value='");
    html += htmlEscape(pcode);
    html += F("'><div class='row'>"
              "<button type='button' class='bcopy' id='bc' onclick='copyCode()'>Salin Kode</button>"
              "<form method='POST' action='/regen' style='margin:0' onsubmit='return confirm(\"Buat key baru? Perangkat harus didaftarkan ulang di Dashboard.\")'>"
              "<button type='submit' class='breg'>Reset Key</button></form></div>"
              "<div style='font-size:11px;color:#94a3b8;margin-top:6px'>Salin kode ini lalu tempel di menu <b>+ Daftar ESP32</b> pada Dashboard. (FW v" FW_VERSION " | " HW_PROFILE ")</div></div>"
              "<div style='font-size:12px;font-weight:700;margin-bottom:6px'>2. Koneksi WiFi &amp; Server</div>");
    if (netListHtml.length() > 0) {
      html += F("<div class='nets'>");
      html += netListHtml;
      html += F("</div>");
    }
    html += F("<form method='POST' action='/save'>"
              "<label>WiFi 2.4GHz SSID</label><input id='s' name='ssid' required value='");
    html += htmlEscape(cfgSsid);
    html += F("'><label>WiFi Password</label><input name='pass' type='password' value='");
    html += htmlEscape(cfgPass);
    html += F("'><label>Voice Server Host (WSS Tunnel)</label><input name='host' value='");
    html += htmlEscape(cfgHost);
    html += F("'><label>Dashboard API URL (untuk OTA Update)</label><input name='dash' value='");
    html += htmlEscape(cfgDashUrl);
    html += F("'><button class='btn' type='submit'>Simpan &amp; Restart</button></form>"
              "<script>function copyCode(){var el=document.getElementById('pc');el.select();el.setSelectionRange(0,999);"
              "var ok=false;try{ok=document.execCommand('copy');}catch(e){}"
              "if(!ok&&navigator.clipboard){navigator.clipboard.writeText(el.value).catch(function(){});}"
              "var b=document.getElementById('bc');b.textContent='Tersalin!';setTimeout(function(){b.textContent='Salin Kode';},2000);}</script>"
              "</div></body></html>");
    web.send(200, "text/html", html);
  };

  web.on("/", HTTP_GET, sendPortalPage);
  web.on("/regen", HTTP_POST, [&]() {
    regenerateDeviceKey();
    web.sendHeader("Location", "/", true);
    web.send(302, "text/plain", "");
  });
  web.on("/save", HTTP_POST, [&]() {
    String newSsid = web.arg("ssid");
    String newPass = web.arg("pass");
    String newHost = web.arg("host");
    String newDash = web.arg("dash");
    newSsid.trim(); newHost.trim(); newDash.trim();
    if (newSsid.length() > 0) {
      saveConfig(newSsid, newPass, newHost, newDash);
      saved = true;
      web.send(200, "text/html",
               F("<html><body style='font-family:sans-serif;background:#0f172a;color:#fff;text-align:center;padding:40px'>"
                 "<h2>Tersimpan!</h2><p>ESP32-S3 sedang restart dan menyambung ke WiFi baru.<br>Jangan lupa tempel kode perangkat Anda di Dashboard.</p></body></html>"));
    } else {
      web.send(400, "text/plain", "SSID tidak boleh kosong");
    }
  });
  web.onNotFound([&]() {
    web.sendHeader("Location", String("http://") + apIP.toString() + "/", true);
    web.send(302, "text/plain", "");
  });
  web.begin();

  waitBtnRelease();
  unsigned long tStart = millis();
  while (!saved && millis() - tStart < 180000UL) {
    dns.processNextRequest();
    web.handleClient();
    if (allowCancel && btnTriggered()) {
      Serial.println(F("[WIFI-MGR] Dibatalkan lewat tombol."));
      waitBtnRelease();
      break;
    }
    vTaskDelay(10 / portTICK_PERIOD_MS);
  }

  web.stop();
  dns.stop();
  WiFi.softAPdisconnect(true);

  if (saved) {
    vTaskDelay(1000 / portTICK_PERIOD_MS);
    ESP.restart();
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(cfgSsid.c_str(), cfgPass.c_str());
  setUiMode(UI_STANDBY);
  lastPoll = millis();
}

static void enterMapsMode() {
  if (mapsMode) return;
  Serial.println(F("\n[MAPS] Masuk Mode Maps Dedicated (BT ON, WiFi & AI OFF)..."));
  if (micListening) i2sStop(I2S_NUM_0);
  sleepMode = false;
  radioPlaying = false;
  navActive = false;
  navOffMs = 0;
  navDirty = true;
  mapsBtConnected = false;

  // Matikan WiFi total saat Mode Maps aktif agar BLE 100% stabil tanpa bentrok 2.4 GHz
  WiFi.disconnect(false);
  WiFi.mode(WIFI_OFF);
  vTaskDelay(80 / portTICK_PERIOD_MS);

  chronos.setConfigurationCallback(navCb);
  chronos.begin();

  mapsMode = true;
  setUiMode(UI_MAPS_MODE);
  Serial.println(F("[MAPS] BT 'BYMAX-NAV' aktif. Tap 2x cepat tombol untuk keluar ke Mode AI."));
}

static void exitMapsMode() {
  if (!mapsMode) return;
  Serial.println(F("\n[MAPS] Keluar Mode Maps -> restart bersih ke Mode AI (WiFi ON, BT OFF)..."));
  setUiMode(UI_MAPS_EXIT);
  vTaskDelay(700 / portTICK_PERIOD_MS);
  ESP.restart();
}

static void wifiConnect() {
  loadSavedConfig();
  if (cfgSsid.isEmpty()) startWifiManagerPortal(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(cfgSsid.c_str(), cfgPass.c_str());
  Serial.printf("\nKonek WiFi (%s)", cfgSsid.c_str());
  unsigned long t0 = millis();
  unsigned long lastDot = millis();
  while (WiFi.status() != WL_CONNECTED) {
    // Tetap dukung Tap 2x cepat masuk Mode Maps saat di jalan tanpa WiFi
    if (pollBtnAction() == 2) {
      enterMapsMode();
      return;
    }
    vTaskDelay(20 / portTICK_PERIOD_MS);
    if (millis() - lastDot >= 200) {
      lastDot = millis();
      Serial.print('.');
    }
    if (millis() - t0 >= 15000UL) {
      Serial.println(F("\n[WIFI] Gagal konek 15 detik -> otomatis buka WiFiManager!"));
      startWifiManagerPortal(false);
      t0 = millis();
    }
  }
  syncTimeNtp();
  while (uiMode == UI_BOOT_WAKE) {
    if (pollBtnAction() == 2) {
      enterMapsMode();
      return;
    }
    vTaskDelay(20 / portTICK_PERIOD_MS);
  }
  Serial.print(F("\nIP ESP32: "));
  Serial.println(WiFi.localIP());
  Serial.println(F("Siap! 1x:Bicara, 2x:Mode Maps BT, 3s:Auto, 5s:Sleep, 10s:WiFi Setup."));
}

static void wakeFromSleep() {
  Serial.printf("[WAKE-DBG] wakeFromSleep() dipanggil (sleepMode=%d -> 0)\n", (int)sleepMode);
  if (!sleepMode) return;
  sleepMode = false;
  WiFi.setSleep(false);
}

static bool handleButton() {
  int act = pollBtnAction();
  if (act == 2) {
    if (mapsMode) exitMapsMode();
    else enterMapsMode();
    return true;
  }
  if (mapsMode) {
    // Saat Mode Maps aktif, semua aksi tombol selain Tap 2x cepat diblokir
    if (Serial.available()) {
      while (Serial.available()) {
        char c = Serial.read();
        if (c == 'm' || c == 'M') { exitMapsMode(); return true; }
      }
    }
    return false;
  }
  if (act == 10 || act == 30 || act == 50) { setUiMode(UI_HOLD_3S); return true; }
  if (act == 100) { startWifiManagerPortal(true); return true; }
  if (act == 3) {
    autoTalkEnabled = !autoTalkEnabled;
    setUiMode(UI_AUTO_STATUS);
    lastPoll = millis();
    return true;
  }
  if (act == 5) {
    sleepMode = !sleepMode;
    Serial.printf("[WAKE-DBG] Tombol tahan 5s -> sleepMode=%d\n", (int)sleepMode);
    if (sleepMode) {
      WiFi.setSleep(WIFI_PS_MIN_MODEM);
      setUiMode(UI_SLEEP);
    } else {
      WiFi.setSleep(false);
      setUiMode(UI_BOOT_WAKE);
    }
    lastPoll = millis();
    return true;
  }
  if (!btnDown() && act == 0 && uiMode == UI_HOLD_3S) setUiMode(sleepMode ? UI_SLEEP : UI_STANDBY);
  if (btnDown()) { vTaskDelay(10 / portTICK_PERIOD_MS); return true; }

  bool serialTrig = false;
  if (Serial.available()) {
    while (Serial.available()) {
      char c = Serial.read();
      if (c == 'm' || c == 'M') { enterMapsMode(); return true; }
      if (c == 'b' || c == 'B' || c == '\n' || c == '\r' || c == ' ') serialTrig = true;
    }
  }
  if (act == 1 || serialTrig) {
    Serial.printf("[WAKE-DBG] Pemicu manual (act=%d serial=%d) | sleepMode=%d\n", act, (int)serialTrig, (int)sleepMode);
    wakeFromSleep();
    communicateWithServer('B');
    waitBtnRelease();
    Serial.println(F("Standby..."));
    return true;
  }
  return false;
}

static void handleWakeMic() {
  if (millis() < micMutedUntil) return;
  standbyMicStart();
  if (!micListening) return;
  float rms = standbyMicRms();
  if (rms <= SPEECH_RMS) return;

  static int16_t prerollBuf[WAKE_PREROLL_CHUNKS * 256];
  int n = wakeCollectPreroll(prerollBuf, WAKE_PREROLL_CHUNKS);
  Serial.printf("[WAKE] RMS=%.0f pre-roll=%d sampel, kirim '%c' (sleepMode=%d)\n", rms, n, sleepMode ? 'S' : 'K', sleepMode);
  serverReplied = false;
  communicateWithServer(sleepMode ? 'S' : 'K', prerollBuf, n);

  if (serverReplied && !autoTalkEnabled && !sleepMode) autoTalkEnabled = true;
  Serial.println(sleepMode ? F("Tetap Sleep (bukan panggilan)...") : F("Standby..."));
  lastPoll = millis();
}

static void appTask(void *pv) {
  wifiConnect();
  if (!mapsMode) {
    // Konfirmasi boot sehat (anti-brick rollback) & laporkan profil hardware + cek OTA awal
    confirmPendingOtaAfterReboot();
    checkAndRunOta();
    communicateWithServer('W');
  }
  lastPoll = millis();
  for (;;) {
    if (mapsMode) {
      chronos.loop();
      bool connNow = chronos.isConnected();
      if (connNow != mapsBtConnected) {
        mapsBtConnected = connNow;
        navDirty = true;
        Serial.printf("[MAPS] Status BT HP: %s\n", connNow ? "TERHUBUNG" : "TERPUTUS");
      }
      handleButton();
      vTaskDelay(15 / portTICK_PERIOD_MS);
      continue;
    }

    if (handleButton()) continue;
    if (WiFi.status() != WL_CONNECTED) {
      WiFi.reconnect();
      vTaskDelay(50 / portTICK_PERIOD_MS);
      continue;
    }
    handleWakeMic();
    if (autoTalkEnabled && !sleepMode && millis() - lastPoll >= POLL_INTERVAL_MS) {
      lastPoll = millis();
      communicateWithServer('P');
    }
    vTaskDelay(15 / portTICK_PERIOD_MS);
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BTN, INPUT_PULLUP);
  delay(50);
  int highCount = 0;
  for (int i = 0; i < 10; i++) {
    if (digitalRead(PIN_BTN) == HIGH) highCount++;
    delay(5);
  }
  // chronos.setConfigurationCallback(navCb);
  // chronos.begin();
  btnIdleState = (highCount >= 5) ? HIGH : LOW;
  Serial.printf("[BTN] Level idle tombol terkalibrasi: %s\n", btnIdleState == HIGH ? "HIGH (aktif-LOW)" : "LOW (aktif-HIGH)");

  uiInit(PIN_LCD_SDA, PIN_LCD_SCL, PIN_LCD_RES, PIN_LCD_DC, PIN_LCD_BLK);
  xTaskCreatePinnedToCore(uiTask,  "TFT_UI", 6144,  NULL, 1, NULL, 1); // Core 1 agar Core 0 khusus WiFi/WSS
  xTaskCreatePinnedToCore(appTask, "APP",    16384, NULL, 2, NULL, 1);
}

void loop() {
  vTaskDelete(NULL);
}