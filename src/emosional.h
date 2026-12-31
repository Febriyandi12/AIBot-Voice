#pragma once
// ===================== ANIMASI EMOSIONAL STANDBY =====================
// Layar penuh, non-blocking (berbasis waktu millis), tanpa gambar bitmap.
// Berisi: driver ST7789 (optimized + fix wakeup 7-pin), 24 scene standby variatif,
//         faceDraw lip-sync, OTA UI, dan FreeRTOS uiTask.

#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <time.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <math.h>

#define C_W 1
#define C_B 0
#ifndef SSD1306_DISPLAYOFF
#define SSD1306_DISPLAYOFF 0xAE
#endif
#ifndef SSD1306_DISPLAYON
#define SSD1306_DISPLAYON  0xAF
#endif

// Adapter Canvas 128x64 -> TFT IPS 240x240 ST7789 (SPI_MODE3, 7-pin tanpa CS)
// Adapter Canvas 128x64 -> TFT IPS 240x240 ST7789 (SPI_MODE3, 7-pin tanpa CS)
class St7789CompatDisplay : public GFXcanvas1 {
public:
  St7789CompatDisplay() : GFXcanvas1(128, 64) {}

  bool beginTft(int sda, int scl, int res, int dc, int blk) {
    pinSda = sda;
    pinScl = scl;
    pinRes = res;
    pinDc  = dc;
    pinBlk = blk;
    if (pinBlk >= 0) {
      pinMode(pinBlk, OUTPUT);
      digitalWrite(pinBlk, HIGH);
    }

    // 1. Paksa jalur SCL masuk idle HIGH (SPI_MODE3) SEBELUM hardware reset
    spiBus.begin(pinScl, -1, pinSda, -1); // SCLK, MISO(-1), MOSI(SDA), SS(-1)
    spiBus.beginTransaction(SPISettings(20000000, MSBFIRST, SPI_MODE3));
    spiBus.transfer(0x00);
    spiBus.endTransaction();

    // 2. Hardware reset bersih saat SCL sudah stabil HIGH (cegah phantom bit)
    if (pinRes >= 0) {
      pinMode(pinRes, OUTPUT);
      digitalWrite(pinRes, HIGH);
      delay(20);
      digitalWrite(pinRes, LOW);
      delay(50);
      digitalWrite(pinRes, HIGH);
      delay(150);
    }

    if (tft) delete tft;
    // Oper res = -1 agar library tidak mereset ulang di tengah transisi SPI
    tft = new Adafruit_ST7789(&spiBus, -1, pinDc, -1);
    tft->init(240, 240, SPI_MODE3);
    tft->setSPISpeed(20000000); // 20 MHz: lebih kebal bit-slip pada modul 7-pin tanpa CS
    tft->setRotation(0);

    // Tes singkat bingkai cyan 150ms saat boot untuk memastikan panel sinkron
    tft->fillScreen(ST77XX_BLACK);
    tft->drawRect(0, 0, 240, 240, 0x07FF);
    delay(150);
    tft->fillScreen(ST77XX_BLACK);

    for (int x = 0; x < 240; x++) {
      uint8_t sx = (uint8_t)((x * 128) / 240);
      xByte[x] = sx >> 3;
      xMask[x] = (uint8_t)(0x80 >> (sx & 7));
    }
    for (int y = 0; y < 160; y++) {
      yMap[y] = (uint8_t)((y * 64) / 160);
    }
    ready = true;
    Serial.println(F("[TFT] ST7789 240x240 init OK (20MHz, MODE3)"));
    return true;
  }

  void clearDisplay() {
    fillScreen(0);
  }

  void ssd1306_command(uint8_t cmd) {
    if (!ready || !tft) {
      Serial.printf("[TFT-WAKE] Skip cmd=0x%02X (ready=%d tft=%p)\n", (unsigned)cmd, (int)ready, (void*)tft);
      return;
    }
    if (cmd == SSD1306_DISPLAYOFF) {
      Serial.printf("[TFT-WAKE] DISPLAYOFF -> clear BLACK lalu pinBlk=%d LOW\n", pinBlk);
      tft->fillScreen(ST77XX_BLACK);
      if (pinBlk >= 0) digitalWrite(pinBlk, LOW);
      clockVisible = false;
      lastClockMin = -1;
      lastClockDay = -1;
      lastClockCheckMs = 0;
    } else if (cmd == SSD1306_DISPLAYON) {
      Serial.printf("[TFT-WAKE] DISPLAYON -> pinBlk=%d HIGH + HW-RESET(RES=%d) + re-init ST7789\n", pinBlk, pinRes);
      // 1. Nyalakan backlight DULUAN dan beri jeda 30ms agar lonjakan arus inrush selesai
      if (pinBlk >= 0) {
        pinMode(pinBlk, OUTPUT);
        digitalWrite(pinBlk, HIGH);
      }
      vTaskDelay(30 / portTICK_PERIOD_MS);

      // 2. Paksa SCL idle HIGH (SPI_MODE3) SEBELUM pulse RES (identik dengan urutan boot)
      spiBus.beginTransaction(SPISettings(20000000, MSBFIRST, SPI_MODE3));
      spiBus.transfer(0x00);
      spiBus.endTransaction();

      // 3. Hardware reset bersih lewat pin RES untuk memulihkan bit-slip / brownout pada ST7789 7-pin
      if (pinRes >= 0) {
        pinMode(pinRes, OUTPUT);
        digitalWrite(pinRes, HIGH);
        vTaskDelay(20 / portTICK_PERIOD_MS);
        digitalWrite(pinRes, LOW);
        vTaskDelay(50 / portTICK_PERIOD_MS);
        digitalWrite(pinRes, HIGH);
        vTaskDelay(150 / portTICK_PERIOD_MS);
      }

      // 4. Re-init controller ST7789 pada spiBus yang sama (res=-1 agar tidak reset ganda)
      if (tft) delete tft;
      tft = new Adafruit_ST7789(&spiBus, -1, pinDc, -1);
      tft->init(240, 240, SPI_MODE3);
      tft->setSPISpeed(20000000);
      tft->setRotation(0);

      // Kilas singkat bingkai cyan 80ms sebagai penanda fisik sinkronisasi berhasil
      tft->fillScreen(ST77XX_BLACK);
      tft->drawRect(0, 0, 240, 240, 0x07FF);
      vTaskDelay(80 / portTICK_PERIOD_MS);
      tft->fillScreen(ST77XX_BLACK);

      clockVisible = false;
      lastClockMin = -1;
      lastClockDay = -1;
      lastClockCheckMs = 0;
      Serial.println(F("[TFT-WAKE] DISPLAYON HW-RESET + re-init selesai"));
    }
  }

  void setThemeColor(uint16_t fg, uint16_t accent = 0x0000) {
    (void)accent;
    themeFg = fg;
  }

  void updateClockBar(bool show) {
    if (!ready || !tft) return;
    if (!show) {
      if (clockVisible) {
        tft->fillRect(0, 0, 240, 38, ST77XX_BLACK);
        tft->fillRect(0, 202, 240, 38, ST77XX_BLACK);
        clockVisible = false;
        lastClockMin = -1;
      }
      return;
    }

    unsigned long now = millis();
    if (clockVisible && (now - lastClockCheckMs < 1000UL)) return;
    lastClockCheckMs = now;

    struct tm t;
    if (!getLocalTime(&t, 0) || t.tm_year + 1900 < 2024) return;
    if (clockVisible && t.tm_min == lastClockMin && t.tm_mday == lastClockDay) return;

    lastClockMin = t.tm_min;
    lastClockDay = t.tm_mday;
    clockVisible = true;

    static const char *HARI[]  = {"Min", "Sen", "Sel", "Rab", "Kam", "Jum", "Sab"};
    static const char *BULAN[] = {"Jan", "Feb", "Mar", "Apr", "Mei", "Jun", "Jul", "Agu", "Sep", "Okt", "Nov", "Des"};
    char timeStr[8];
    char dateStr[20];
    snprintf(timeStr, sizeof(timeStr), "%02d:%02d", t.tm_hour, t.tm_min);
    snprintf(dateStr, sizeof(dateStr), "%s, %02d %s %04d",
             HARI[t.tm_wday % 7], t.tm_mday, BULAN[t.tm_mon % 12], t.tm_year + 1900);

    // 1. JAM BESAR di bar atas (Size 4 = tinggi 32px, rata tengah)
    tft->fillRect(0, 0, 240, 38, ST77XX_BLACK);
    tft->setTextWrap(false);
    tft->setTextColor(0xFFFF, ST77XX_BLACK);
    tft->setTextSize(4);
    int timeX = (240 - ((int)strlen(timeStr) * 24)) / 2;
    tft->setCursor(timeX > 0 ? timeX : 0, 4);
    tft->print(timeStr);

    // 2. TANGGAL BESAR di bar bawah (Size 2 = tinggi 16px, rata tengah)
    tft->fillRect(0, 202, 240, 38, ST77XX_BLACK);
    tft->setTextColor(0x9CF3, ST77XX_BLACK);
    tft->setTextSize(2);
    int dateX = (240 - ((int)strlen(dateStr) * 12)) / 2;
    tft->setCursor(dateX > 0 ? dateX : 0, 212);
    tft->print(dateStr);
  }

  void display() {
    if (!ready || !tft) return;
    const uint8_t *buf = getBuffer();
    static uint16_t strip[240 * 16];
    const uint16_t fgColor = themeFg;
    const uint16_t bgColor = 0x0000;

    tft->startWrite();
    tft->setAddrWindow(0, 40, 240, 160);
    for (int y0 = 0; y0 < 160; y0 += 16) {
      uint16_t *dst = strip;
      for (int dy = 0; dy < 16; dy++) {
        const uint8_t *row = buf + ((size_t)yMap[y0 + dy] << 4);
        for (int x = 0; x < 240; x++) {
          *dst++ = (row[xByte[x]] & xMask[x]) ? fgColor : bgColor;
        }
      }
      tft->writePixels(strip, 240 * 16);
    }
    tft->endWrite();
  }

  // ---- Tampilan MAPS Native 240x240 Penuh (Ikon Arah Diperbesar 3x = 144x144 px) ----
  void drawMapsFullScreen(bool active, bool btConnected, const uint8_t *icon48,
                          const char *title, const char *eta) {
    if (!ready || !tft) return;
    tft->fillScreen(ST77XX_BLACK);
    tft->setTextWrap(false);

    // 1. Header Bar Atas (y = 0..26)
    tft->setTextSize(2);
    tft->setCursor(6, 5);
    if (active) {
      tft->setTextColor(0x07E0, ST77XX_BLACK); // Hijau cerah
      tft->print(F("MAPS"));
    } else if (btConnected) {
      tft->setTextColor(0x07FF, ST77XX_BLACK); // Cyan
      tft->print(F("BT OK"));
    } else {
      tft->setTextColor(0xFFE0, ST77XX_BLACK); // Kuning
      tft->print(F("BT WAIT"));
    }

    struct tm ti;
    if (getLocalTime(&ti, 0) && ti.tm_year + 1900 >= 2024) {
      char tbuf[8];
      snprintf(tbuf, sizeof(tbuf), "%02d:%02d", ti.tm_hour, ti.tm_min);
      tft->setTextColor(0xFFFF, ST77XX_BLACK);
      tft->setCursor(174, 5);
      tft->print(tbuf);
    } else {
      tft->setTextColor(0x8410, ST77XX_BLACK);
      tft->setCursor(150, 5);
      tft->print(F("2x:EXIT"));
    }
    tft->drawFastHLine(0, 26, 240, 0x3186);

    if (active && icon48) {
      // 2. Ikon Penunjuk Arah 48x48 diskala 3x -> 144x144 px (tajam 1:1 di tengah atas)
      const int scale = 3;
      const int outW = 48 * scale; // 144 px
      const int outH = 48 * scale; // 144 px
      const int x0 = (240 - outW) / 2; // 48
      const int y0 = 30;
      static uint16_t lineBuf[144];
      const uint16_t fg = 0x07E0; // Hijau neon kontras tinggi
      const uint16_t bg = 0x0000;

      tft->startWrite();
      tft->setAddrWindow(x0, y0, outW, outH);
      for (int sy = 0; sy < 48; sy++) {
        const uint8_t *srcRow = icon48 + (sy * 6);
        uint16_t *dst = lineBuf;
        for (int sx = 0; sx < 48; sx++) {
          uint16_t col = (srcRow[sx >> 3] & (0x80 >> (sx & 7))) ? fg : bg;
          *dst++ = col;
          *dst++ = col;
          *dst++ = col;
        }
        // Kirim 3 baris identik per baris sumber (skala vertikal 3x)
        tft->writePixels(lineBuf, outW);
        tft->writePixels(lineBuf, outW);
        tft->writePixels(lineBuf, outW);
      }
      tft->endWrite();

      // 3. Jarak / Instruksi Utama (y = 180)
      if (title && title[0]) {
        int len = (int)strlen(title);
        int sz = (len <= 12) ? 3 : 2;
        int charW = sz * 6;
        int tx = (240 - len * charW) / 2;
        if (tx < 2) tx = 2;
        tft->setTextSize(sz);
        tft->setTextColor(0xFFFF, ST77XX_BLACK);
        tft->setCursor(tx, (sz == 3) ? 180 : 184);
        tft->print(title);
      }

      // 4. Estimasi Waktu / ETA (y = 214)
      if (eta && eta[0]) {
        int len = (int)strlen(eta);
        int sz = (len <= 19) ? 2 : 1;
        int charW = sz * 6;
        int ex = (240 - len * charW) / 2;
        if (ex < 2) ex = 2;
        tft->setTextSize(sz);
        tft->setTextColor(0x87F0, ST77XX_BLACK);
        tft->setCursor(ex, (sz == 2) ? 214 : 218);
        tft->print(eta);
      }
    } else {
      // Layar standby Mode Maps saat menunggu koneksi BT atau belum mulai navigasi
      uint16_t accent = btConnected ? 0x07E0 : 0x07FF;
      // Ikon panah navigasi besar di tengah (y = 44..132)
      tft->drawCircle(120, 88, 42, accent);
      tft->drawCircle(120, 88, 41, accent);
      tft->fillTriangle(120, 56, 94, 114, 120, 100, accent);
      tft->fillTriangle(120, 56, 146, 114, 120, 100, accent);

      tft->setTextSize(2);
      if (!btConnected) {
        tft->setTextColor(0xFFE0, ST77XX_BLACK);
        tft->setCursor(42, 146);
        tft->print(F("BT: BYMAX-NAV"));
        tft->setTextColor(0xFFFF, ST77XX_BLACK);
        tft->setCursor(24, 174);
        tft->print(F("Konek Chronos HP"));
      } else {
        tft->setTextColor(0x07E0, ST77XX_BLACK);
        tft->setCursor(42, 146);
        tft->print(F("HP TERHUBUNG!"));
        tft->setTextColor(0xFFFF, ST77XX_BLACK);
        tft->setCursor(24, 174);
        tft->print(F("Buka Google Maps"));
      }
      tft->setTextColor(0x9CF3, ST77XX_BLACK);
      tft->setCursor(12, 212);
      tft->print(F("Tap 2x: Keluar Maps"));
    }
  }

  void drawMapsExitBanner() {
    if (!ready || !tft) return;
    tft->fillScreen(ST77XX_BLACK);
    tft->drawRoundRect(10, 68, 220, 104, 12, 0x07FF);
    tft->setTextWrap(false);
    tft->setTextSize(2);
    tft->setTextColor(0x07FF, ST77XX_BLACK);
    tft->setCursor(42, 94);
    tft->print(F("KELUAR MAPS.."));
    tft->setTextColor(0xFFFF, ST77XX_BLACK);
    tft->setCursor(30, 128);
    tft->print(F("Kembali ke AI"));
  }

private:
  SPIClass spiBus{FSPI};
  Adafruit_ST7789 *tft = nullptr;
  int pinSda = -1;
  int pinScl = -1;
  int pinRes = -1;
  int pinDc  = -1;
  int pinBlk = -1;
  bool ready = false;
  uint16_t themeFg = 0x07FF;
  bool clockVisible = false;
  int lastClockMin = -1;
  int lastClockDay = -1;
  unsigned long lastClockCheckMs = 0;
  uint8_t xByte[240];
  uint8_t xMask[240];
  uint8_t yMap[160];
};

St7789CompatDisplay display;

// Status eksternal dari main.cpp
extern volatile bool sleepMode;
extern volatile bool autoTalkEnabled;
extern volatile int otaProgressPct;
extern char otaStatusText[32];
extern volatile bool mapsMode;
extern volatile bool mapsBtConnected;
extern volatile bool navDirty;

// ---- FreeRTOS UI State & Mode ----
enum UiMode : uint8_t {
  UI_BOOT_WAKE = 0,
  UI_STANDBY,
  UI_LISTENING,
  UI_THINKING,
  UI_TALKING,
  UI_SLEEP,
  UI_AUTO_STATUS,
  UI_HOLD_3S,
  UI_RADIO_ON,
  UI_WIFI_SETUP,
  UI_OTA_UPDATE,
  UI_MAPS_MODE,
  UI_MAPS_EXIT
};

static volatile UiMode        uiMode = UI_BOOT_WAKE;
static volatile int           uiLevel = 0;
static volatile unsigned long uiStateMs = 0;

static const char* uiModeName(UiMode m) {
  switch (m) {
    case UI_BOOT_WAKE:   return "BOOT_WAKE";
    case UI_STANDBY:     return "STANDBY";
    case UI_LISTENING:   return "LISTENING";
    case UI_THINKING:    return "THINKING";
    case UI_TALKING:     return "TALKING";
    case UI_SLEEP:       return "SLEEP";
    case UI_AUTO_STATUS: return "AUTO_STATUS";
    case UI_HOLD_3S:     return "HOLD_3S";
    case UI_RADIO_ON:    return "RADIO_ON";
    case UI_WIFI_SETUP:  return "WIFI_SETUP";
    case UI_OTA_UPDATE:  return "OTA_UPDATE";
    case UI_MAPS_MODE:   return "MAPS_MODE";
    case UI_MAPS_EXIT:   return "MAPS_EXIT";
    default:             return "UNKNOWN";
  }
}

static void setUiMode(UiMode m, int lvl = 0) {
  uiLevel = lvl;
  if (uiMode != m || m == UI_BOOT_WAKE) {
    UiMode prev = uiMode;
    uiStateMs = millis();
    uiMode = m;
    Serial.printf("[UI-CMD] setUiMode: %s(%d) -> %s(%d) | sleepMode=%d\n",
                  uiModeName(prev), (int)prev, uiModeName(m), (int)m, (int)sleepMode);
  }
}

// ---- Glue Animasi Emosional Standby ----
enum { STATE_IDLE, STATE_SCENE };
static uint8_t currentState = STATE_IDLE;
static unsigned long stateDuration = 0;
static unsigned long lastStateChange = 0;

struct Note { uint16_t f; uint16_t ms; };
static void playSequence(const Note *, int) {} 

enum {
  SC_ANJING, SC_PUSING, SC_KAGET, SC_BERSIN, SC_JOGET, SC_TAKUT,
  SC_MANJA, SC_SEDIH, SC_MARAH, SC_NGANTUK, SC_KEDIP, SC_MAKAN, SC_KETAWA, SC_MIKIR,
  SC_PEMANDANGAN, SC_MEMOTRET, SC_NGOPI, SC_HUJAN, SC_ROKET,
  SC_AKUARIUM, SC_PONG, SC_PANTAI, SC_CAMPING, SC_MUSIK_LOFI,
  SC_COUNT
};

const uint16_t sceneDur[SC_COUNT] = {
  // Lama (14)
  9000, 5000, 3000, 3600, 6000, 4000,
  5500, 5500, 4500, 6000, 4500, 5500, 4500, 5000,
  // Baru (10)
  7500, 6500, 6000, 6500, 6500,
  7000, 7000, 6500, 6500, 6000
};
uint8_t sceneId = 255;
uint8_t sceneStep = 0;
unsigned long sceneStart = 0;

static bool scOnce(unsigned long t, unsigned long at) {
  if (sceneStep == 0 && t >= at) { sceneStep = 1; return true; }
  return false;
}

// ---------- potongan gambar bantu ----------
static void scSpiral(int cx, int cy, int r, unsigned long t) {
  display.fillCircle(cx, cy, r, C_W);
  float a0 = t / 120.0f;
  int px = cx, py = cy;
  for (int i = 1; i <= 24; i++) {
    float a = a0 + i * 0.62f;
    float rr = (r - 1) * i / 24.0f;
    int x = cx + (int)(cosf(a) * rr);
    int y = cy + (int)(sinf(a) * rr);
    display.drawLine(px, py, x, y, C_B);
    px = x; py = y;
  }
}

static void scStars(int cx, int cy, int rx, unsigned long t) {
  for (int i = 0; i < 3; i++) {
    float a = t / 200.0f + i * 2.094f;
    int x = cx + (int)(cosf(a) * rx);
    int y = cy + (int)(sinf(a) * 3);
    display.drawLine(x - 2, y, x + 2, y, C_W);
    display.drawLine(x, y - 2, x, y + 2, C_W);
  }
}

static void scRect(int cx, int s, int dx, int y, int w, int h, uint16_t c) {
  display.fillRect(s > 0 ? cx + dx : cx - dx - w + 1, y, w, h, c);
}

static void scDog(int cx, int s, unsigned long t) {
  int f = (t / 110) & 1;
  int la = f ? 9 : 5, lb = f ? 5 : 9;
  scRect(cx, s, -13, 53, 3, la, C_W);
  scRect(cx, s, -8, 53, 3, lb, C_W);
  scRect(cx, s, 1, 53, 3, lb, C_W);
  scRect(cx, s, 6, 53, 3, la, C_W);
  display.fillRoundRect(s > 0 ? cx - 14 : cx - 8, 42, 23, 11, 3, C_W);
  display.fillCircle(cx + s * 12, 40, 6, C_W);
  display.fillTriangle(cx + s * 6, 37, cx + s * 9, 29, cx + s * 11, 37, C_W);
  scRect(cx, s, 16, 39, 6, 4, C_W);
  scRect(cx, s, 20, 39, 2, 2, C_B);
  scRect(cx, s, 13, 37, 2, 2, C_B);
  if (f) scRect(cx, s, 17, 43, 2, 3, C_W);
  int w = (int)(sinf(t / 55.0f) * 3);
  display.drawLine(cx - s * 14, 44, cx - s * 19, 38 + w, C_W);
  display.drawLine(cx - s * 14, 45, cx - s * 19, 39 + w, C_W);
}

static void scHeart(int cx, int cy, int r) {
  display.fillCircle(cx - r / 2, cy - r / 3, r / 2, C_W);
  display.fillCircle(cx + r / 2, cy - r / 3, r / 2, C_W);
  display.fillTriangle(cx - r, cy - r / 4, cx + r, cy - r / 4, cx, cy + r, C_W);
}

// ---------- 14 ADEGAN LAMA (TETAP UTUH) ----------
static void scAnjing(unsigned long t) {
  float a = t / 650.0f;
  int cx = 64 + (int)(24 * sinf(a));
  int s = (cosf(a) >= 0) ? 1 : -1;
  int bx = 64 + (int)(52 * sinf(a + 0.6f));
  int by = 57 - (int)(fabsf(sinf(t / 150.0f)) * 20);
  if (t < 5800) {
    int dx = (bx - 64) / 9;
    display.fillRoundRect(29 + dx, 3, 22, 18, 6, C_W);
    display.fillRoundRect(77 + dx, 3, 22, 18, 6, C_W);
  } else {
    if (scOnce(t, 5800)) {
      const Note dz[] = {{700, 70}, {500, 70}, {800, 70}, {450, 70}, {900, 70}, {380, 120}};
      playSequence(dz, 6);
    }
    scSpiral(40, 12, 9, t);
    scSpiral(88, 12, 9, t);
    scStars(64, 25, 40, t);
  }
  display.fillCircle(bx, by, 4, C_W);
  display.fillCircle(bx - 1, by - 1, 1, C_B);
  scDog(cx, s, t);
}

static void scPusing(unsigned long t) {
  int sx = (int)(sinf(t / 220.0f) * 6);
  scSpiral(36 + sx, 32, 14, t);
  scSpiral(92 + sx, 32, 14, t);
  scStars(64 + sx, 8, 44, t);
  for (int x = 50; x < 80; x++)
    display.drawPixel(x + sx, 56 + (int)(sinf(x / 3.0f + t / 90.0f) * 2), C_W);
}

static void scKaget(unsigned long t) {
  int j = ((t / 45) & 1) ? 1 : -1;
  int k = t < 160 ? (int)(t / 20) : 8;
  int w = 28 + k, h = 32 + k * 5 / 4;
  display.fillRoundRect(34 - w / 2 + j, 34 - h / 2, w, h, 12, C_W);
  display.fillRoundRect(94 - w / 2 + j, 34 - h / 2, w, h, 12, C_W);
  if (t >= 160) {
    display.fillCircle(34 + j, 34, 3, C_B);
    display.fillCircle(94 + j, 34, 3, C_B);
    display.fillRect(61 + j, 14, 6, 22, C_W);
    display.fillRect(61 + j, 41, 6, 6, C_W);
  }
}

static void scBersin(unsigned long t) {
  if (t < 1700) {
    int p = (int)(t * 100 / 1700);
    int h = 32 - p * 22 / 100;
    int cy = 32 - p * 8 / 100;
    display.fillRoundRect(22, cy - h / 2, 28, h, 7, C_W);
    display.fillRoundRect(78, cy - h / 2, 28, h, 7, C_W);
    display.fillCircle(64, 54, 1 + p * 5 / 100, C_W);
  } else if (t < 3000) {
    if (scOnce(t, 1700)) {
      const Note ch[] = {{3200, 40}, {0, 10}, {1800, 70}, {900, 160}};
      playSequence(ch, 4);
    }
    int j = random(-3, 4);
    for (int o = 0; o < 2; o++) {
      display.drawLine(24 + j, 22 + o, 46 + j, 32 + o, C_W);
      display.drawLine(46 + j, 32 + o, 24 + j, 42 + o, C_W);
      display.drawLine(104 + j, 22 + o, 82 + j, 32 + o, C_W);
      display.drawLine(82 + j, 32 + o, 104 + j, 42 + o, C_W);
    }
    display.fillCircle(64 + j, 50, 8, C_W);
    int d = (int)((t - 1700) / 22);
    for (int i = 0; i < 6; i++) {
      float a = 0.3f + i * 0.5f;
      float r = d + i * 4;
      display.fillCircle(64 + (int)(cosf(a) * r), 50 + (int)(sinf(a) * r), 2, C_W);
    }
  } else {
    int h = 4 + (int)((t - 3000) / 20);
    if (h > 32) h = 32;
    display.fillRoundRect(22, 32 - h / 2, 28, h, 7, C_W);
    display.fillRoundRect(78, 32 - h / 2, 28, h, 7, C_W);
  }
}

static void scJoget(unsigned long t) {
  int bx = (int)(sinf(t / 260.0f) * 8);
  int by = 30 + (int)(sinf(t / 130.0f) * 5);
  for (int o = 0; o < 3; o++) {
    display.drawLine(24 + bx, by + 6 + o, 36 + bx, by - 6 + o, C_W);
    display.drawLine(36 + bx, by - 6 + o, 48 + bx, by + 6 + o, C_W);
    display.drawLine(80 + bx, by + 6 + o, 92 + bx, by - 6 + o, C_W);
    display.drawLine(92 + bx, by - 6 + o, 104 + bx, by + 6 + o, C_W);
  }
  for (int o = 0; o < 2; o++) {
    display.drawLine(54 + bx, by + 14 + o, 58 + bx, by + 19 + o, C_W);
    display.drawLine(58 + bx, by + 19 + o, 70 + bx, by + 19 + o, C_W);
    display.drawLine(70 + bx, by + 19 + o, 74 + bx, by + 14 + o, C_W);
  }
  const int nx[4] = {4, 14, 114, 124};
  for (int i = 0; i < 4; i++) {
    int y = 62 - (int)((t / 18 + i * 16) % 64);
    int x = nx[i] + (int)(sinf(t / 200.0f + i) * 3);
    display.fillCircle(x, y, 2, C_W);
    display.drawLine(x + 2, y, x + 2, y - 7, C_W);
    display.drawLine(x + 2, y - 7, x + 5, y - 5, C_W);
  }
}

static void scTakut(unsigned long t) {
  int jx = random(-2, 3), jy = random(-1, 2);
  int p = ((t / 170) & 1) ? 3 : -3;
  display.fillRoundRect(24 + jx, 20 + jy, 24, 28, 10, C_W);
  display.fillRoundRect(80 + jx, 20 + jy, 24, 28, 10, C_W);
  display.fillCircle(36 + p + jx, 34 + jy, 4, C_B);
  display.fillCircle(92 + p + jx, 34 + jy, 4, C_B);
  for (int o = 0; o < 2; o++) {
    display.drawLine(24 + jx, 16 + o + jy, 46 + jx, 9 + o + jy, C_W);
    display.drawLine(82 + jx, 9 + o + jy, 104 + jx, 16 + o + jy, C_W);
  }
  for (int x = 50; x < 78; x++)
    display.drawPixel(x + jx, 56 + jy + (((x / 3) & 1) ? 2 : 0), C_W);
  int y = 10 + (int)((t / 25) % 36);
  display.fillCircle(114, y + 3, 3, C_W);
  display.fillTriangle(111, y + 2, 117, y + 2, 114, y - 4, C_W);
}

static void scManja(unsigned long t) {
  int sx = (int)(sinf(t / 300.0f) * 4);
  int blink = (t % 2200 < 140) ? 4 : 26;
  display.fillRoundRect(22 + sx, 30 - blink / 2, 26, blink, 9, C_W);
  display.fillRoundRect(80 + sx, 30 - blink / 2, 26, blink, 9, C_W);
  if (blink > 10) {
    int sp = ((t / 200) & 1) ? 1 : 0;
    display.fillCircle(30 + sx, 25, 4 + sp, C_B);
    display.fillCircle(88 + sx, 25, 4 + sp, C_B);
    display.fillCircle(39 + sx, 33, 2, C_B);
    display.fillCircle(97 + sx, 33, 2, C_B);
  }
  for (int i = 0; i < 3; i++) {
    display.drawLine(14 + i * 4 + sx, 46, 17 + i * 4 + sx, 42, C_W);
    display.drawLine(102 + i * 4 + sx, 46, 105 + i * 4 + sx, 42, C_W);
  }
  display.drawLine(55 + sx, 46, 60 + sx, 50, C_W);
  display.drawLine(60 + sx, 50, 64 + sx, 46, C_W);
  display.drawLine(64 + sx, 46, 68 + sx, 50, C_W);
  display.drawLine(68 + sx, 50, 73 + sx, 46, C_W);
  const int hx[3] = {10, 64, 118};
  for (int i = 0; i < 3; i++) {
    int hy = 58 - (int)((t / 22 + i * 20) % 54);
    scHeart(hx[i] + (int)(sinf(t / 180.0f + i) * 3), hy, 4);
  }
}

static void scSedih(unsigned long t) {
  int sy = (int)(sinf(t / 250.0f) * 2);
  display.fillRoundRect(24, 24 + sy, 26, 20, 7, C_W);
  display.fillRoundRect(78, 24 + sy, 26, 20, 7, C_W);
  display.fillTriangle(22, 22 + sy, 50, 22 + sy, 22, 30 + sy, C_B);
  display.fillTriangle(106, 22 + sy, 78, 22 + sy, 106, 30 + sy, C_B);
  for (int o = 0; o < 2; o++) {
    display.drawLine(22, 22 + o + sy, 46, 15 + o + sy, C_W);
    display.drawLine(82, 15 + o + sy, 106, 22 + o + sy, C_W);
  }
  for (int i = 0; i < 2; i++) {
    int ty = 44 + (int)((t / 14 + i * 10) % 20);
    display.fillCircle(36, ty, 2, C_W);
    display.fillCircle(92, ty, 2, C_W);
  }
  for (int x = -10; x <= 10; x++) {
    int y = 56 + (x * x) / 22;
    display.drawPixel(64 + x, y, C_W);
    display.drawPixel(64 + x, y + 1, C_W);
  }
}

static void scMarah(unsigned long t) {
  int jx = ((t / 40) & 1) ? 1 : -1;
  display.fillRoundRect(22 + jx, 24, 28, 22, 6, C_W);
  display.fillRoundRect(78 + jx, 24, 28, 22, 6, C_W);
  display.fillTriangle(20 + jx, 22, 52 + jx, 22, 52 + jx, 34, C_B);
  display.fillTriangle(108 + jx, 22, 76 + jx, 22, 76 + jx, 34, C_B);
  for (int o = 0; o < 3; o++) {
    display.drawLine(22 + jx, 18 + o, 50 + jx, 30 + o, C_W);
    display.drawLine(106 + jx, 18 + o, 78 + jx, 30 + o, C_W);
  }
  display.drawRoundRect(48 + jx, 50, 32, 10, 3, C_W);
  for (int x = 54; x < 76; x += 6) display.drawLine(x + jx, 50, x + jx, 59, C_W);
  if ((t / 180) & 1) {
    int vx = 112, vy = 12;
    display.drawLine(vx - 5, vy - 2, vx - 2, vy - 2, C_W);
    display.drawLine(vx - 2, vy - 5, vx - 2, vy - 2, C_W);
    display.drawLine(vx + 5, vy - 2, vx + 2, vy - 2, C_W);
    display.drawLine(vx + 2, vy - 5, vx + 2, vy - 2, C_W);
    display.drawLine(vx - 5, vy + 2, vx - 2, vy + 2, C_W);
    display.drawLine(vx - 2, vy + 5, vx - 2, vy + 2, C_W);
    display.drawLine(vx + 5, vy + 2, vx + 2, vy + 2, C_W);
    display.drawLine(vx + 2, vy + 5, vx + 2, vy + 2, C_W);
  }
}

static void scNgantuk(unsigned long t) {
  int h = t < 1200 ? 24 - (int)(t * 20 / 1200) : 4;
  display.fillRoundRect(22, 34 - h / 2, 28, h, 2, C_W);
  display.fillRoundRect(78, 34 - h / 2, 28, h, 2, C_W);
  int br = 4 + (int)((sinf(t / 350.0f) + 1.0f) * 5.0f);
  display.drawCircle(72 + br / 2, 46 - br / 2, br, C_W);
  display.drawPixel(70 + br, 43 - br, C_W);
  int mr = t < 1200 ? 6 - (int)(t * 4 / 1200) : 2;
  display.fillCircle(60, 52, mr, C_W);
  for (int i = 0; i < 3; i++) {
    int zy = 52 - (int)((t / 28 + i * 16) % 46);
    int zx = 104 + i * 6;
    int sz = 4 + i * 2;
    display.drawLine(zx, zy, zx + sz, zy, C_W);
    display.drawLine(zx + sz, zy, zx, zy + sz, C_W);
    display.drawLine(zx, zy + sz, zx + sz, zy + sz, C_W);
  }
}

static void scKedip(unsigned long t) {
  if (t < 2000) {
    int dx = (int)(sinf(t / 260.0f) * 8);
    display.fillRoundRect(22 + dx, 18, 26, 28, 9, C_W);
    display.fillRoundRect(80 + dx, 18, 26, 28, 9, C_W);
    display.fillCircle(35 + dx * 3 / 2, 32, 4, C_B);
    display.fillCircle(93 + dx * 3 / 2, 32, 4, C_B);
    display.drawLine(56, 52, 72, 52, C_W);
  } else {
    display.fillRoundRect(22, 18, 26, 28, 9, C_W);
    display.fillCircle(35, 30, 4, C_B);
    for (int o = 0; o < 3; o++) {
      display.drawLine(80, 24 + o, 102, 32 + o, C_W);
      display.drawLine(102, 32 + o, 80, 40 + o, C_W);
    }
    display.drawLine(52, 50, 62, 55, C_W);
    display.drawLine(62, 55, 76, 48, C_W);
    scHeart(114, 18 - (int)((t - 2000) / 180) % 8, 5);
  }
}

static void scMakan(unsigned long t) {
  if (t < 1800) {
    int fx = 124 - (int)(t * 60 / 1800);
    display.fillRoundRect(22, 16, 24, 24, 8, C_W);
    display.fillRoundRect(82, 16, 24, 24, 8, C_W);
    int mr = 3 + (int)(t * 8 / 1800);
    display.fillCircle(64, 50, mr, C_W);
    display.fillCircle(64, 50, mr > 3 ? mr - 3 : 1, C_B);
    display.fillCircle(fx, 50, 6, C_W);
    display.fillCircle(fx, 50, 2, C_B);
  } else {
    int ch = (int)(sinf(t / 95.0f) * 4);
    for (int o = 0; o < 3; o++) {
      display.drawLine(22, 30 + o, 34, 18 + o, C_W);
      display.drawLine(34, 18 + o, 46, 30 + o, C_W);
      display.drawLine(82, 30 + o, 94, 18 + o, C_W);
      display.drawLine(94, 18 + o, 106, 30 + o, C_W);
    }
    display.fillCircle(18, 44 + ch / 2, 5, C_W);
    display.fillCircle(110, 44 - ch / 2, 5, C_W);
    display.fillRoundRect(54, 46 + (ch > 0 ? ch : 0), 20, 8 - abs(ch), 3, C_W);
  }
}

static void scKetawa(unsigned long t) {
  int by = (int)(fabsf(sinf(t / 75.0f)) * 6);
  for (int o = 0; o < 3; o++) {
    display.drawLine(20, 20 + o - by, 44, 30 + o - by, C_W);
    display.drawLine(44, 30 + o - by, 20, 40 + o - by, C_W);
    display.drawLine(108, 20 + o - by, 84, 30 + o - by, C_W);
    display.drawLine(84, 30 + o - by, 108, 40 + o - by, C_W);
  }
  display.fillCircle(16, 34 - by, 3, C_W);
  display.fillCircle(112, 34 - by, 3, C_W);
  display.fillCircle(64, 46 - by, 13, C_W);
  display.fillRect(48, 32 - by, 32, 14, C_B);
  display.drawLine(50, 46 - by, 78, 46 - by, C_W);
}

static void scMikir(unsigned long t) {
  display.fillRoundRect(22, 22, 24, 24, 8, C_W);
  display.fillRoundRect(76, 22, 24, 24, 8, C_W);
  display.fillCircle(38, 28, 4, C_B);
  display.fillCircle(92, 28, 4, C_B);
  display.drawLine(22, 18, 46, 18, C_W);
  display.drawLine(76, 16, 88, 10, C_W);
  display.drawLine(88, 10, 100, 15, C_W);
  display.drawLine(56, 54, 70, 51, C_W);
  if (t > 500)  display.fillCircle(104, 38, 2, C_W);
  if (t > 1100) display.fillCircle(110, 28, 3, C_W);
  if (t > 1700 && t < 3200) {
    display.drawCircle(116, 14, 8, C_W);
    display.drawLine(114, 10, 118, 10, C_W);
    display.drawLine(118, 10, 116, 14, C_W);
    display.drawPixel(116, 17, C_W);
  } else if (t >= 3200) {
    display.fillCircle(116, 13, 6, C_W);
    display.fillRect(114, 19, 5, 3, C_W);
    if ((t / 120) & 1) {
      display.drawLine(116, 2, 116, 5, C_W);
      display.drawLine(105, 13, 108, 13, C_W);
      display.drawLine(124, 13, 127, 13, C_W);
    }
  }
}

// ---------- 10 ADEGAN BARU (PEMANDANGAN, MEMOTRET, DLL) ----------
static bool isNightNowCached() {
  static bool cachedNight = false;
  static unsigned long lastChk = 0;
  unsigned long now = millis();
  if (lastChk == 0 || now - lastChk >= 15000UL) {
    lastChk = now;
    struct tm ti;
    if (getLocalTime(&ti, 0) && ti.tm_year + 1900 >= 2024) {
      cachedNight = (ti.tm_hour < 6 || ti.tm_hour >= 18);
    }
  }
  return cachedNight;
}

// 15. Pemandangan Gunung + Danau (Otomatis Siang / Malam dari jam WIB)
static void scPemandangan(unsigned long t) {
  bool night = isNightNowCached();
  if (night) {
    // Bulan sabit + bintang kelap-kelip
    display.fillCircle(104, 13, 7, C_W);
    display.fillCircle(107, 11, 6, C_B);
    for (int i = 0; i < 10; i++) {
      int sx = (i * 23 + 7) % 88 + 4;
      int sy = (i * 13 + 3) % 20 + 2;
      if (((t / 300) + i) % 3 != 0) display.drawPixel(sx, sy, C_W);
    }
  } else {
    // Matahari + sinar berputar + awan berjalan + burung
    display.fillCircle(106, 13, 6, C_W);
    float a0 = t / 600.0f;
    for (int i = 0; i < 6; i++) {
      float a = a0 + i * 1.047f;
      display.drawLine(106 + (int)(cosf(a) * 8), 13 + (int)(sinf(a) * 8),
                       106 + (int)(cosf(a) * 11), 13 + (int)(sinf(a) * 11), C_W);
    }
    int cx = ((int)(t / 70) % 150) - 24;
    display.fillCircle(cx, 12, 4, C_W);
    display.fillCircle(cx + 5, 10, 5, C_W);
    display.fillCircle(cx + 10, 12, 4, C_W);
    display.fillRect(cx, 12, 10, 4, C_W);

    // Burung terbang
    int bx = 132 - ((int)(t / 50) % 145);
    int flap = ((t / 180) & 1) ? -2 : 2;
    display.drawLine(bx - 4, 20 + flap, bx, 20, C_W);
    display.drawLine(bx, 20, bx + 4, 20 + flap, C_W);
  }

  // Gunung berlapis
  display.drawTriangle(0, 47, 30, 21, 62, 47, C_W);
  display.drawTriangle(42, 47, 78, 17, 116, 47, C_W);
  display.fillTriangle(16, 47, 46, 26, 76, 47, C_B);
  display.drawTriangle(16, 47, 46, 26, 76, 47, C_W);
  display.fillTriangle(46, 26, 40, 32, 52, 32, C_W); // puncak bersalju
  display.fillTriangle(78, 17, 71, 24, 85, 24, C_W);

  // Garis tepi danau + riak pantulan
  display.drawFastHLine(0, 48, 128, C_W);
  int rx = 96 + (int)(sinf(t / 280.0f) * 5);
  display.drawFastHLine(rx, 52, 18, C_W);
  display.drawFastHLine(rx + 4, 56, 12, C_W);
  display.drawFastHLine(rx + 2, 60, 8, C_W);
  int rx2 = 16 + (int)(cosf(t / 350.0f) * 4);
  display.drawFastHLine(rx2, 54, 14, C_W);
  display.drawFastHLine(rx2 + 6, 59, 10, C_W);
}

// 16. Lagi Memotret (Viewfinder + Autofokus + Flash Cekrek)
static void scMemotret(unsigned long t) {
  // Flash putih penuh saat tombol shutter ditekan
  if (t >= 3700 && t < 4000) {
    display.fillScreen(C_W);
    return;
  }

  // 4 sudut siku viewfinder
  display.drawFastHLine(4, 4, 12, C_W);   display.drawFastVLine(4, 4, 10, C_W);
  display.drawFastHLine(112, 4, 12, C_W); display.drawFastVLine(123, 4, 10, C_W);
  display.drawFastHLine(4, 59, 12, C_W);  display.drawFastVLine(4, 50, 10, C_W);
  display.drawFastHLine(112, 59, 12, C_W);display.drawFastVLine(123, 50, 10, C_W);

  // Indikator REC / CAM
  if ((t / 260) & 1) display.fillCircle(14, 11, 2, C_W);
  display.setTextSize(1);
  display.setTextColor(C_W);
  display.setCursor(20, 8);
  display.print(F("CAM"));
  display.setCursor(90, 8);
  display.print(F("16MP"));

  // Objek mini lucu yang sedang difoto di tengah lensa
  display.drawCircle(64, 33, 10, C_W);
  display.fillCircle(60, 31, 1, C_W);
  display.fillCircle(68, 31, 1, C_W);
  display.drawLine(61, 37, 67, 37, C_W);

  // Kotak Autofokus (mencari lalu mengunci)
  int fx = 64, fy = 33, fw = 30, fh = 26;
  if (t < 2500) {
    fx = 64 + (int)(sinf(t / 260.0f) * 20);
    fy = 33 + (int)(cosf(t / 210.0f) * 8);
    fw = 34; fh = 28;
  } else if (t < 3700) {
    // Mengunci target (berkedip cepat)
    fw = 26; fh = 24;
  }
  if (t < 3700 && (t < 2500 || ((t / 120) & 1))) {
    display.drawRect(fx - fw / 2, fy - fh / 2, fw, fh, C_W);
    display.drawFastHLine(fx - 3, fy, 7, C_W);
    display.drawFastVLine(fx, fy - 3, 7, C_W);
  }

  // Info bawah / status tersimpan sesudah cekrek
  if (t >= 4000) {
    display.fillRoundRect(34, 48, 60, 11, 3, C_W);
    display.setTextColor(C_B);
    display.setCursor(40, 50);
    display.print(F("SNAP! OK"));
    display.setTextColor(C_W);
  } else {
    display.setCursor(22, 51);
    display.print(F("ISO400  F2.0"));
  }
}

// 17. Ngopi Santai + Uap Bergelombang
static void scNgopi(unsigned long t) {
  // 3 jalur uap hangat naik bergelombang
  for (int s = 0; s < 3; s++) {
    int bx = 50 + s * 13;
    for (int y = 0; y < 20; y += 2) {
      int wx = bx + (int)(sinf((y * 0.35f) - (t / 160.0f) + s * 1.3f) * 3.0f);
      display.drawPixel(wx, 24 - y, C_W);
      display.drawPixel(wx + 1, 24 - y, C_W);
    }
  }
  // Gagang cangkir
  display.drawCircle(89, 41, 7, C_W);
  display.drawCircle(89, 41, 6, C_W);
  // Badan cangkir
  display.fillRoundRect(42, 27, 44, 28, 6, C_W);
  display.fillRect(42, 27, 44, 6, C_W);
  // Wajah kawaii tersenyum di cangkir
  display.fillCircle(56, 39, 2, C_B);
  display.fillCircle(72, 39, 2, C_B);
  display.drawLine(61, 44, 67, 44, C_B);
  display.drawPixel(60, 43, C_B);
  display.drawPixel(68, 43, C_B);
  // Tatakan bawah
  display.fillRoundRect(32, 56, 64, 4, 2, C_W);
}

// 18. Hujan Cozy di Jendela
static void scHujan(unsigned long t) {
  // Kilat singkat sesekali di kaca kanan atas
  if ((t % 2900) < 110) {
    display.drawLine(96, 8, 86, 18, C_W);
    display.drawLine(86, 18, 93, 18, C_W);
    display.drawLine(93, 18, 84, 29, C_W);
  }
  // Rintik hujan miring
  for (int i = 0; i < 18; i++) {
    int rx = ((i * 23) + (int)(t / 45)) % 128;
    int ry = ((i * 19) + (int)(t / 16)) % 64;
    display.drawLine(rx, ry, rx - 3, ry + 7, C_W);
  }
  // Bingkai jendela (tepi + palang tengah)
  display.fillRect(0, 0, 128, 4, C_W);
  display.fillRect(0, 60, 128, 4, C_W);
  display.fillRect(0, 0, 4, 64, C_W);
  display.fillRect(124, 0, 4, 64, C_W);
  display.fillRect(62, 0, 4, 64, C_W);
  display.fillRect(0, 30, 128, 4, C_W);
  display.drawRect(5, 5, 56, 24, C_B);
  display.drawRect(67, 5, 56, 24, C_B);
}

// 19. Roket Luar Angkasa
static void scRoket(unsigned long t) {
  // Starfield mengalir ke kiri
  for (int i = 0; i < 16; i++) {
    int spd = 1 + (i % 3);
    int sx = 127 - (((i * 29) + (int)((t / 28) * spd)) % 130);
    int sy = (i * 17 + 5) % 58 + 3;
    display.drawFastHLine(sx, sy, spd > 2 ? 3 : 1, C_W);
  }
  // Planet bercincin melintas pelan
  int px = 136 - ((int)(t / 70) % 160);
  display.drawCircle(px, 14, 6, C_W);
  display.drawLine(px - 10, 17, px + 10, 11, C_W);

  // Roket mengapung naik-turun
  int ry = 35 + (int)(sinf(t / 260.0f) * 7);
  int flame = 8 + ((t / 70) % 3) * 4;
  // Api knalpot
  display.fillTriangle(42, ry - 4, 42, ry + 4, 42 - flame, ry, C_W);
  // Sayap + badan + moncong
  display.fillTriangle(46, ry - 7, 39, ry - 14, 56, ry - 7, C_W);
  display.fillTriangle(46, ry + 7, 39, ry + 14, 56, ry + 7, C_W);
  display.fillRoundRect(42, ry - 7, 28, 14, 4, C_W);
  display.fillTriangle(69, ry - 7, 69, ry + 7, 84, ry, C_W);
  display.fillCircle(59, ry, 3, C_B);
}

// 20. Akuarium Mini (Ikan, Rumput Laut, Gelembung)
static void scAkuarium(unsigned long t) {
  // Dasar pasir
  display.drawFastHLine(0, 58, 128, C_W);
  // Rumput laut bergoyang
  for (int s = 0; s < 3; s++) {
    int bx = 18 + s * 46;
    for (int h = 0; h < 20; h += 3) {
      int ox = (int)(sinf(t / 240.0f + h * 0.25f + s) * 2.5f);
      display.fillCircle(bx + ox, 57 - h, 1, C_W);
    }
  }
  // Gelembung naik
  for (int b = 0; b < 5; b++) {
    int bx = 24 + b * 22;
    int by = 56 - (((int)(t / 30) + b * 17) % 54);
    display.drawCircle(bx, by, 1 + (b & 1), C_W);
  }
  // Ikan 1 ke kanan
  int fx1 = ((int)(t / 26) % 156) - 14;
  int fy1 = 22 + (int)(sinf(t / 220.0f) * 5);
  display.fillRoundRect(fx1 - 7, fy1 - 4, 14, 9, 4, C_W);
  display.fillTriangle(fx1 - 7, fy1, fx1 - 12, fy1 - 4, fx1 - 12, fy1 + 4, C_W);
  display.drawPixel(fx1 + 4, fy1 - 1, C_B);

  // Ikan 2 ke kiri
  int fx2 = 142 - (((int)(t / 34) + 50) % 156);
  int fy2 = 40 + (int)(cosf(t / 260.0f) * 4);
  display.fillRoundRect(fx2 - 6, fy2 - 3, 12, 7, 3, C_W);
  display.fillTriangle(fx2 + 6, fy2, fx2 + 11, fy2 - 3, fx2 + 11, fy2 + 3, C_W);
  display.drawPixel(fx2 - 3, fy2 - 1, C_B);
}

// 21. Mini Pong Mandiri (Bymax Main Sendiri)
static void scPong(unsigned long t) {
  display.drawFastHLine(0, 1, 128, C_W);
  display.drawFastHLine(0, 62, 128, C_W);
  for (int y = 5; y < 60; y += 6) display.drawFastVLine(64, y, 3, C_W);

  // Gerak bola deterministik memantul halus di dalam arena
  float tx = fmodf(t * 0.055f, 192.0f);
  int bx = 14 + (int)(tx <= 96.0f ? tx : (192.0f - tx));
  float ty = fmodf(t * 0.041f + 22.0f, 100.0f);
  int by = 7 + (int)(ty <= 50.0f ? ty : (100.0f - ty));

  // Dua paddle AI mengikuti tinggi bola
  int pyL = constrain(by - 7, 4, 46);
  int pyR = constrain(by - 7, 4, 46);
  display.fillRect(7, pyL, 3, 14, C_W);
  display.fillRect(118, pyR, 3, 14, C_W);
  display.fillRect(bx - 2, by - 2, 4, 4, C_W);
}

// 22. Pantai & Senja (Pohon Kelapa + Ombak)
static void scPantai(unsigned long t) {
  // Matahari senja di horizon
  display.fillCircle(90, 39, 13, C_W);
  display.fillRect(74, 40, 34, 16, C_B);
  display.drawFastHLine(0, 40, 128, C_W);

  // Pulau kecil + batang pohon kelapa di kiri
  display.fillCircle(20, 54, 16, C_W);
  display.fillRect(0, 50, 44, 14, C_B);
  display.drawLine(20, 44, 24, 28, C_W);
  display.drawLine(21, 44, 25, 28, C_W);
  display.drawLine(24, 28, 29, 16, C_W);
  display.drawLine(25, 28, 30, 16, C_W);

  // Daun kelapa melambai
  int sway = (int)(sinf(t / 320.0f) * 2.5f);
  display.drawLine(29, 16, 15, 13 + sway, C_W);
  display.drawLine(29, 16, 17, 21 + sway, C_W);
  display.drawLine(30, 16, 44, 13 - sway, C_W);
  display.drawLine(30, 16, 42, 22 - sway, C_W);
  display.drawLine(29, 16, 28 + sway, 8, C_W);

  // Ombak bergulung di laut
  int phase = (int)(t / 120);
  for (int x = 38; x < 126; x += 14) {
    int y1 = 46 + (((x + phase) / 7) & 1);
    int y2 = 54 + (((x - phase) / 7) & 1);
    display.drawFastHLine(x, y1, 9, C_W);
    display.drawFastHLine(x - 4, y2, 10, C_W);
  }
}

// 23. Camping Malam & Api Unggun
static void scCamping(unsigned long t) {
  // Bulan & bintang
  display.fillCircle(16, 11, 5, C_W);
  display.fillCircle(18, 9, 4, C_B);
  for (int i = 0; i < 8; i++) {
    int sx = 34 + i * 12;
    int sy = 5 + ((i * 7) % 14);
    if (((t / 280) + i) % 3 != 0) display.drawPixel(sx, sy, C_W);
  }

  // Garis tanah
  display.drawFastHLine(0, 56, 128, C_W);

  // Tenda di kiri
  display.fillTriangle(14, 56, 38, 28, 62, 56, C_W);
  display.fillTriangle(31, 56, 38, 40, 45, 56, C_B);

  // Api unggun di kanan (kayu + kobaran berkedip + percikan)
  display.drawLine(82, 55, 104, 51, C_W);
  display.drawLine(82, 51, 104, 55, C_W);
  int fl = (int)(sinf(t / 90.0f) * 3.0f);
  display.fillTriangle(86, 52, 93 + fl / 2, 32 - abs(fl), 100, 52, C_W);
  display.fillTriangle(89, 52, 93, 41, 97, 52, C_B);
  for (int e = 0; e < 3; e++) {
    int ey = 36 - (((int)(t / 40) + e * 11) % 26);
    int ex = 93 + (int)(sinf(t / 150.0f + e * 2.0f) * 5);
    display.drawPixel(ex, ey, C_W);
  }
}

// 24. Musik Lo-Fi (Piringan Hitam Vinyl + Equalizer)
static void scMusikLofi(unsigned long t) {
  // Piringan hitam berputar di kiri
  int cx = 34, cy = 32;
  display.drawCircle(cx, cy, 22, C_W);
  display.drawCircle(cx, cy, 16, C_W);
  display.drawCircle(cx, cy, 10, C_W);
  display.fillCircle(cx, cy, 4, C_W);
  display.drawPixel(cx, cy, C_B);

  float a = (t % 1600) * (6.283185f / 1600.0f);
  display.drawLine(cx + (int)(cosf(a) * 6), cy + (int)(sinf(a) * 6),
                   cx + (int)(cosf(a) * 20), cy + (int)(sinf(a) * 20), C_W);
  // Tonearm
  display.fillCircle(58, 10, 2, C_W);
  display.drawLine(58, 10, 52, 27, C_W);

  // Equalizer 6-bar di kanan
  for (int b = 0; b < 6; b++) {
    int h = 6 + (int)(fabsf(sinf((t / 140.0f) + b * 0.85f)) * 28.0f);
    display.fillRect(72 + b * 8, 56 - h, 5, h, C_W);
  }
  // Not balok melayang di atas EQ
  int ny = 20 - ((int)(t / 45) % 14);
  display.fillCircle(96, ny, 2, C_W);
  display.drawLine(98, ny, 98, ny - 7, C_W);
  display.drawLine(98, ny - 7, 102, ny - 5, C_W);
}

void sceneDraw() {
  unsigned long t = millis() - sceneStart;
  display.clearDisplay();
  switch (sceneId) {
    case SC_ANJING:      scAnjing(t);      break;
    case SC_PUSING:      scPusing(t);      break;
    case SC_KAGET:       scKaget(t);       break;
    case SC_BERSIN:      scBersin(t);      break;
    case SC_JOGET:       scJoget(t);       break;
    case SC_TAKUT:       scTakut(t);       break;
    case SC_MANJA:       scManja(t);       break;
    case SC_SEDIH:       scSedih(t);       break;
    case SC_MARAH:       scMarah(t);       break;
    case SC_NGANTUK:     scNgantuk(t);     break;
    case SC_KEDIP:       scKedip(t);       break;
    case SC_MAKAN:       scMakan(t);       break;
    case SC_KETAWA:      scKetawa(t);      break;
    case SC_MIKIR:       scMikir(t);       break;
    case SC_PEMANDANGAN: scPemandangan(t); break;
    case SC_MEMOTRET:    scMemotret(t);    break;
    case SC_NGOPI:       scNgopi(t);       break;
    case SC_HUJAN:       scHujan(t);       break;
    case SC_ROKET:       scRoket(t);       break;
    case SC_AKUARIUM:    scAkuarium(t);    break;
    case SC_PONG:        scPong(t);        break;
    case SC_PANTAI:      scPantai(t);      break;
    case SC_CAMPING:     scCamping(t);     break;
    case SC_MUSIK_LOFI:  scMusikLofi(t);   break;
  }
  display.display();
}

void startScene() {
  uint8_t s;
  do { s = (uint8_t)random(0, SC_COUNT); } while (s == sceneId);
  sceneId = s;
  sceneStep = 0;
  sceneStart = lastStateChange = millis();
  stateDuration = sceneDur[s];
  currentState = STATE_SCENE;

  switch (s) {
    case SC_ANJING: {
      const Note n[] = {{500, 50}, {350, 60}, {0, 90}, {500, 50}, {350, 60}};
      playSequence(n, 5);
      break;
    }
    case SC_PUSING: {
      const Note n[] = {{700, 80}, {450, 80}, {800, 80}, {400, 80}, {900, 80}, {350, 160}};
      playSequence(n, 6);
      break;
    }
    case SC_KAGET: {
      const Note n[] = {{2400, 60}, {0, 30}, {3200, 140}};
      playSequence(n, 3);
      break;
    }
    case SC_BERSIN: {
      const Note n[] = {{700, 90}, {0, 40}, {900, 90}, {0, 40}, {1200, 160}};
      playSequence(n, 5);
      break;
    }
    case SC_JOGET: {
      const Note n[] = {{523, 100}, {659, 100}, {784, 100}, {659, 100}, {523, 100},
                        {784, 150}, {0, 50}, {659, 100}, {523, 200}};
      playSequence(n, 9);
      break;
    }
    case SC_TAKUT: {
      const Note n[] = {{320, 40}, {0, 35}, {320, 40}, {0, 35}, {320, 40}, {0, 35},
                        {320, 40}, {0, 35}, {320, 40}, {0, 35}, {320, 40}, {0, 35}};
      playSequence(n, 12);
      break;
    }
  }
}

static void drawBootWakeUp(unsigned long t) {
  display.clearDisplay();
  if (t < 1300) {
    display.fillRoundRect(22, 32, 28, 4, 2, C_W);
    display.fillRoundRect(78, 32, 28, 4, 2, C_W);
    int br = 4 + (int)((sinf(t / 220.0f) + 1.0f) * 5.0f);
    display.drawCircle(72 + br / 2, 46 - br / 2, br, C_W);
    display.drawPixel(70 + br, 43 - br, C_W);
    display.fillCircle(60, 52, 2, C_W);
    for (int i = 0; i < 3; i++) {
      int zy = 50 - (int)((t / 24 + i * 15) % 44);
      int zx = 102 + i * 7;
      int sz = 4 + i * 2;
      display.drawLine(zx, zy, zx + sz, zy, C_W);
      display.drawLine(zx + sz, zy, zx, zy + sz, C_W);
      display.drawLine(zx, zy + sz, zx + sz, zy + sz, C_W);
    }
  } else if (t < 2600) {
    unsigned long u = t - 1300;
    int sy = (int)(sinf(u / 180.0f) * 3);
    int sx = (int)(sinf(u / 110.0f) * 2);
    for (int o = 0; o < 2; o++) {
      display.drawLine(24 + sx, 24 + sy + o, 46 + sx, 31 + sy + o, C_W);
      display.drawLine(46 + sx, 31 + sy + o, 24 + sx, 38 + sy + o, C_W);
      display.drawLine(104 + sx, 24 + sy + o, 82 + sx, 31 + sy + o, C_W);
      display.drawLine(82 + sx, 31 + sy + o, 104 + sx, 38 + sy + o, C_W);
    }
    int mr = (u < 650) ? (3 + (int)(u * 9 / 650)) : (12 - (int)((u - 650) * 8 / 650));
    if (mr < 3) mr = 3;
    display.fillCircle(64 + sx, 50 + sy, mr, C_W);
    display.fillCircle(64 + sx, 50 + sy, mr - 2, C_B);
    if (u < 280) {
      for (int i = 0; i < 5; i++) {
        float a = i * 1.25f;
        int r = 6 + (int)(u / 25);
        display.drawPixel(76 + (int)(cosf(a) * r), 42 + (int)(sinf(a) * r), C_W);
      }
    }
  } else if (t < 3500) {
    unsigned long u = t - 2600;
    bool blink = (u > 220 && u < 340) || (u > 560 && u < 680);
    int h = blink ? 3 : 14;
    display.fillRoundRect(22, 32 - h / 2, 28, h, 5, C_W);
    display.fillRoundRect(78, 32 - h / 2, 28, h, 5, C_W);
    if (!blink) {
      display.fillCircle(36, 33, 4, C_B);
      display.fillCircle(92, 33, 4, C_B);
      display.fillRect(20, 22, 32, 6, C_B);
      display.fillRect(76, 22, 32, 6, C_B);
      display.drawLine(22, 28, 50, 28, C_W);
      display.drawLine(78, 28, 106, 28, C_W);
    }
    display.drawLine(58, 52, 70, 52, C_W);
  } else {
    display.fillRoundRect(20, 16, 30, 30, 10, C_W);
    display.fillRoundRect(78, 16, 30, 30, 10, C_W);
    display.fillCircle(35, 31, 6, C_B);
    display.fillCircle(93, 31, 6, C_B);
    display.fillCircle(32, 27, 2, C_W);
    display.fillCircle(90, 27, 2, C_W);
    for (int i = 0; i < 3; i++) {
      display.drawLine(12 + i * 4, 48, 15 + i * 4, 44, C_W);
      display.drawLine(104 + i * 4, 48, 107 + i * 4, 44, C_W);
    }
    for (int x = -12; x <= 12; x++) {
      int y = 50 + (6 - (x * x) / 24);
      display.drawPixel(64 + x, y, C_W);
      display.drawPixel(64 + x, y + 1, C_W);
    }
  }
  display.display();
}

static void playBootWakeUp() {
  unsigned long start = millis();
  while (millis() - start < 4200) {
    drawBootWakeUp(millis() - start);
    vTaskDelay(35 / portTICK_PERIOD_MS);
  }
}

static void faceDraw(bool talking, int level = 0) {
  unsigned long t = millis();
  display.clearDisplay();

  int swayX = (int)(sinf(t / 420.0f) * 2.0f);
  int bobY  = (int)(cosf(t / 340.0f) * 1.5f);
  bool blink = ((t % 2900) < 130);

  int lx = 22 + swayX, rx = 80 + swayX;
  int ey = 16 + bobY;

  if (talking) {
    int browLift = (level > 5) ? 2 : 0;
    display.drawLine(lx + 2, ey - 4 - browLift, lx + 22, ey - 6 - browLift, C_W);
    display.drawLine(rx + 4, ey - 6 - browLift, rx + 24, ey - 4 - browLift, C_W);

    if (blink) {
      for (int o = 0; o < 2; o++) {
        display.drawLine(lx + 2,  ey + 13 + o, lx + 13, ey + 8 + o, C_W);
        display.drawLine(lx + 13, ey + 8 + o,  lx + 24, ey + 13 + o, C_W);
        display.drawLine(rx + 2,  ey + 13 + o, rx + 13, ey + 8 + o, C_W);
        display.drawLine(rx + 13, ey + 8 + o,  rx + 24, ey + 13 + o, C_W);
      }
    } else if (level > 6) {
      for (int o = 0; o < 3; o++) {
        display.drawLine(lx + 2,  ey + 18 + o, lx + 13, ey + 7 + o, C_W);
        display.drawLine(lx + 13, ey + 7 + o,  lx + 24, ey + 18 + o, C_W);
        display.drawLine(rx + 2,  ey + 18 + o, rx + 13, ey + 7 + o, C_W);
        display.drawLine(rx + 13, ey + 7 + o,  rx + 24, ey + 18 + o, C_W);
      }
    } else {
      display.fillRoundRect(lx, ey, 26, 25, 9, C_W);
      display.fillRoundRect(rx, ey, 26, 25, 9, C_W);
      int px = (int)(sinf(t / 550.0f) * 2.0f);
      display.fillCircle(lx + 14 + px, ey + 13, 5, C_B);
      display.fillCircle(rx + 12 + px, ey + 13, 5, C_B);
      display.fillCircle(lx + 11 + px, ey + 10, 2, C_W);
      display.fillCircle(rx + 9 + px,  ey + 10, 2, C_W);
      display.drawPixel(lx + 17 + px,  ey + 16, C_W);
      display.drawPixel(rx + 15 + px,  ey + 16, C_W);
    }

    display.drawLine(13 + swayX,  43 + bobY, 18 + swayX,  41 + bobY, C_W);
    display.drawLine(17 + swayX,  44 + bobY, 22 + swayX,  42 + bobY, C_W);
    display.drawLine(106 + swayX, 42 + bobY, 111 + swayX, 44 + bobY, C_W);
    display.drawLine(110 + swayX, 41 + bobY, 115 + swayX, 43 + bobY, C_W);

    int mx = 64 + swayX, my = 50 + bobY;
    if (level <= 1) {
      for (int x = -7; x <= 7; x++) {
        display.drawPixel(mx + x, my + (x * x) / 22, C_W);
        display.drawPixel(mx + x, my + 1 + (x * x) / 22, C_W);
      }
    } else if (level <= 5) {
      int mw = 12 + level;
      int mh = 4 + level;
      display.fillRoundRect(mx - mw / 2, my - mh / 2, mw, mh, mh / 2, C_W);
      display.fillRoundRect(mx - mw / 2 + 2, my - mh / 2 + 2, mw - 4, mh - 4, (mh - 4) / 2, C_B);
      display.fillCircle(mx, my + mh / 2 - 2, 3, C_W);
    } else {
      int r = 7 + (level > 10 ? 4 : (level - 5));
      display.fillCircle(mx, my - 2, r, C_W);
      display.fillRect(mx - r - 1, my - r - 3, 2 * r + 3, r, C_B);
      display.fillCircle(mx, my + r - 5, r / 2, C_B);
      display.drawLine(mx - r, my - 2, mx + r, my - 2, C_W);
    }
  } else {
    int lookX = (int)(sinf(t / 450.0f) * 2.0f);
    int tiltY = (int)(cosf(t / 550.0f) * 1.5f);
    display.drawLine(lx + 2, ey - 6 + tiltY, lx + 20, ey - 9 + tiltY, C_W);
    display.drawLine(lx + 2, ey - 5 + tiltY, lx + 20, ey - 8 + tiltY, C_W);
    display.drawLine(rx + 6, ey - 8 - tiltY, rx + 24, ey - 5 - tiltY, C_W);

    if (blink) {
      display.drawLine(lx + 2, ey + 13, lx + 24, ey + 13, C_W);
      display.drawLine(rx + 2, ey + 13, rx + 24, ey + 13, C_W);
    } else {
      display.fillRoundRect(lx, ey + tiltY, 26, 25, 9, C_W);
      display.fillRoundRect(rx, ey - tiltY, 26, 25, 9, C_W);
      display.fillCircle(lx + 13 + lookX, ey + 12 + tiltY, 6, C_B);
      display.fillCircle(rx + 13 + lookX, ey + 12 - tiltY, 6, C_B);
      display.fillCircle(lx + 10 + lookX, ey + 9 + tiltY, 2, C_W);
      display.fillCircle(rx + 10 + lookX, ey + 9 - tiltY, 2, C_W);
    }

    int wavePhase = (t / 180) % 3;
    int activeWaves = (level > 5) ? 3 : ((level > 1) ? 2 : (wavePhase + 1));
    for (int w = 0; w < activeWaves; w++) {
      int dx = w * 4;
      int h = 5 + w * 3 + (level > 0 ? (level / 2) : 0);
      if (h > 16) h = 16;
      display.drawLine(14 - dx, 25 - h, 11 - dx, 25, C_W);
      display.drawLine(11 - dx, 25,     14 - dx, 25 + h, C_W);
      display.drawLine(114 + dx, 25 - h, 117 + dx, 25, C_W);
      display.drawLine(117 + dx, 25,     114 + dx, 25 + h, C_W);
    }

    int mx = 64 + swayX, my = 46 + bobY;
    if (level > 1) {
      int r = 3 + (level > 8 ? 3 : level / 3);
      display.fillCircle(mx, my, r, C_W);
      display.fillCircle(mx, my, r - 2, C_B);
    } else {
      for (int x = -6; x <= 6; x++) {
        display.drawPixel(mx + x, my + (x * x) / 18, C_W);
      }
    }

    for (int b = 0; b < 7; b++) {
      int bx = 40 + b * 8;
      int animH = 2 + (int)(fabsf(sinf((t / 110.0f) + b * 0.9f)) * (2.5f + level * 0.8f));
      if (animH > 9) animH = 9;
      display.fillRect(bx, 63 - animH, 4, animH, C_W);
    }
  }
  display.display();
}

static void drawCassetteTape(int level) {
  display.clearDisplay();

  display.drawRoundRect(16, 2, 96, 46, 4, C_W);
  display.drawPixel(20, 5, C_W);
  display.drawPixel(107, 5, C_W);
  display.drawPixel(20, 44, C_W);
  display.drawPixel(107, 44, C_W);

  display.drawLine(34, 48, 42, 40, C_W);
  display.drawLine(42, 40, 86, 40, C_W);
  display.drawLine(86, 40, 94, 48, C_W);
  display.drawPixel(50, 44, C_W);
  display.drawPixel(78, 44, C_W);

  display.drawRect(24, 6, 80, 31, C_W);
  display.drawLine(24, 14, 103, 14, C_W);
  display.setTextSize(1);
  display.setTextColor(C_W);
  display.setCursor(38, 7);
  display.print(F("RADIO FM"));

  display.drawRect(52, 17, 24, 14, C_W);
  display.drawLine(48, 30, 80, 30, C_W);

  int cx1 = 42, cx2 = 86, cy = 24;
  display.drawCircle(cx1, cy, 7, C_W);
  display.drawCircle(cx2, cy, 7, C_W);
  display.drawCircle(cx1, cy, 2, C_W);
  display.drawCircle(cx2, cy, 2, C_W);

  // Gunakan float FPU (sinf/cosf) agar jauh lebih ringan daripada double
  float angle = (millis() % 1000) * (6.283185f / 1000.0f);
  for (int i = 0; i < 3; i++) {
    float a = angle + i * 2.094395f;
    int dx = (int)(cosf(a) * 5.0f);
    int dy = (int)(sinf(a) * 5.0f);
    display.drawLine(cx1, cy, cx1 + dx, cy + dy, C_W);
    display.drawLine(cx2, cy, cx2 + dx, cy + dy, C_W);
  }

  int barH = level;
  if (barH > 8) barH = 8;
  if (barH > 0) {
    display.fillRect(5, 42 - barH * 4, 4, barH * 4, C_W);
    display.fillRect(119, 42 - barH * 4, 4, barH * 4, C_W);
  }

  display.setTextSize(1);
  display.setCursor(16, 54);
  display.print(F("1x:CH 2x:V- 3x:V+"));

  display.display();
}

static unsigned long lastScene = 0;
static void sceneTick() {
  unsigned long now = millis();
  if (now - sceneStart >= stateDuration) startScene();
  if (lastScene != 0 && now - lastScene < 75) return;
  lastScene = now;
  sceneDraw();
}

static void applyUiThemeColor(UiMode m) {
  switch (m) {
    case UI_BOOT_WAKE:   display.setThemeColor(0x07FF, 0x05BF); break;
    case UI_LISTENING:   display.setThemeColor(0x07E8, 0x0540); break;
    case UI_THINKING:    display.setThemeColor(0xB41F, 0x781F); break;
    case UI_TALKING:     display.setThemeColor(0x07FF, 0x067F); break;
    case UI_SLEEP:       display.setThemeColor(0x333F, 0x199F); break;
    case UI_RADIO_ON:    display.setThemeColor(0xFCA0, 0xD340); break;
    case UI_WIFI_SETUP:  display.setThemeColor(0x3DDF, 0x03DF); break;
    case UI_OTA_UPDATE:  display.setThemeColor(0x07F8, 0x04D0); break;
    case UI_AUTO_STATUS: display.setThemeColor(autoTalkEnabled ? 0x07E0 : 0xF986, autoTalkEnabled ? 0x04E0 : 0xA000); break;
    case UI_HOLD_3S: {
      unsigned long h = millis() - uiStateMs;
      if (h < 3000)       display.setThemeColor(0xFFE0, 0xB580);
      else if (h < 5000)  display.setThemeColor(0x07E0, 0x04E0);
      else if (h < 10000) display.setThemeColor(0xFD20, 0xB300);
      else                display.setThemeColor(0x3DDF, 0x03DF);
      break;
    }
    case UI_STANDBY:
    default: {
      if (currentState == STATE_SCENE) {
        switch (sceneId) {
          case SC_MARAH:       display.setThemeColor(0xF800, 0xB000); break;
          case SC_SEDIH:       display.setThemeColor(0x3B9F, 0x199F); break;
          case SC_MANJA:       display.setThemeColor(0xF995, 0xB0D0); break;
          case SC_KETAWA:
          case SC_JOGET:
          case SC_MAKAN:       display.setThemeColor(0xFFE0, 0xC5E0); break;
          case SC_KAGET:
          case SC_TAKUT:       display.setThemeColor(0xFD20, 0xB300); break;
          case SC_PUSING:
          case SC_BERSIN:      display.setThemeColor(0xC19F, 0x781F); break;
          case SC_NGANTUK:     display.setThemeColor(0x43BF, 0x219F); break;
          case SC_MIKIR:       display.setThemeColor(0x07F8, 0x04D0); break;
          // Tema warna 10 scene baru
          case SC_PEMANDANGAN: display.setThemeColor(isNightNowCached() ? 0x6C9F : 0x5EFF); break;
          case SC_MEMOTRET:    display.setThemeColor(0xE7FF); break;
          case SC_NGOPI:       display.setThemeColor(0xFD66); break;
          case SC_HUJAN:       display.setThemeColor(0x5DDF); break;
          case SC_ROKET:       display.setThemeColor(0xFEA0); break;
          case SC_AKUARIUM:    display.setThemeColor(0x07F5); break;
          case SC_PONG:        display.setThemeColor(0x07E0); break;
          case SC_PANTAI:      display.setThemeColor(0xFB84); break;
          case SC_CAMPING:     display.setThemeColor(0xFC60); break;
          case SC_MUSIK_LOFI:  display.setThemeColor(0xD8FF); break;
          default:             display.setThemeColor(0x07FF, 0x04BF); break;
        }
      } else {
        display.setThemeColor(0x07FF, 0x04BF);
      }
      break;
    }
  }
}

static void uiTask(void *pv) {
  bool oledOff = false;
  bool logFirstWakeFrame = false;
  UiMode lastMode = UI_BOOT_WAKE;
  uint8_t staticDrawnMode = 255;
  int lastOtaPct = -1;
  char lastOtaText[32] = "";

  startScene();
  for (;;) {
    UiMode m = uiMode;
    if (oledOff && m != UI_SLEEP) {
      Serial.printf("[UI-TASK] Bangun terdeteksi! oledOff=1 & mode=%s(%d) -> kirim DISPLAYON\n",
                    uiModeName(m), (int)m);
      display.ssd1306_command(SSD1306_DISPLAYON);
      oledOff = false;
      logFirstWakeFrame = true;
      lastScene = 0;
      staticDrawnMode = 255;
    }

    if (m != lastMode) {
      Serial.printf("[UI-TASK] Transisi mode: %s(%d) -> %s(%d) | oledOff=%d\n",
                    uiModeName(lastMode), (int)lastMode, uiModeName(m), (int)m, (int)oledOff);
      lastScene = 0;
      staticDrawnMode = 255;
      lastOtaPct = -1;
      if (m == UI_STANDBY) {
        startScene();
      } else if (m == UI_THINKING) {
        sceneId = SC_MIKIR;
        sceneStart = millis();
      } else if (m == UI_SLEEP) {
        sceneId = SC_NGANTUK;
        sceneStart = millis();
      }
      lastMode = m;
    }

    applyUiThemeColor(m);
    bool showClock = (m != UI_SLEEP && m != UI_WIFI_SETUP && m != UI_HOLD_3S && m != UI_OTA_UPDATE && m != UI_MAPS_MODE && m != UI_MAPS_EXIT);
    display.updateClockBar(showClock);

    switch (m) {
      case UI_BOOT_WAKE: {
        unsigned long elapsed = millis() - uiStateMs;
        if (elapsed < 4200) {
          drawBootWakeUp(elapsed);
          vTaskDelay(35 / portTICK_PERIOD_MS);
        } else {
          setUiMode(sleepMode ? UI_SLEEP : UI_STANDBY);
          vTaskDelay(10 / portTICK_PERIOD_MS);
        }
        break;
      }
      case UI_STANDBY:
        sceneTick();
        if (logFirstWakeFrame) {
          Serial.println(F("[UI-TASK] Frame pertama pasca-bangun (STANDBY) selesai digambar"));
          logFirstWakeFrame = false;
        }
        vTaskDelay(30 / portTICK_PERIOD_MS);
        break;
      case UI_LISTENING:
        faceDraw(false, uiLevel);
        vTaskDelay(50 / portTICK_PERIOD_MS);
        break;
      case UI_THINKING:
        sceneDraw();
        vTaskDelay(70 / portTICK_PERIOD_MS);
        break;
      case UI_TALKING:
        faceDraw(true, uiLevel);
        if (logFirstWakeFrame) {
          Serial.println(F("[UI-TASK] Frame pertama pasca-bangun (TALKING) selesai digambar"));
          logFirstWakeFrame = false;
        }
        vTaskDelay(90 / portTICK_PERIOD_MS);
        break;
      case UI_SLEEP:
        if (millis() - uiStateMs < 1500) {
          sceneDraw();
          vTaskDelay(70 / portTICK_PERIOD_MS);
        } else {
          if (!oledOff) {
            Serial.println(F("[UI-TASK] UI_SLEEP >= 1500ms -> matikan layar (DISPLAYOFF)"));
            display.clearDisplay();
            display.display();
            display.ssd1306_command(SSD1306_DISPLAYOFF);
            oledOff = true;
          }
          vTaskDelay(120 / portTICK_PERIOD_MS);
        }
        break;
      case UI_AUTO_STATUS:
        if (millis() - uiStateMs < 1800) {
          if (staticDrawnMode != UI_AUTO_STATUS) {
            display.clearDisplay();
            display.drawRoundRect(4, 8, 120, 48, 6, C_W);
            display.setTextSize(1);
            display.setTextColor(C_W);
            display.setCursor(18, 18);
            display.print(F("AUTO NGOMONG 1M:"));
            display.setTextSize(2);
            display.setCursor(autoTalkEnabled ? 40 : 34, 34);
            display.print(autoTalkEnabled ? F("ON") : F("OFF"));
            display.display();
            staticDrawnMode = UI_AUTO_STATUS;
          }
          vTaskDelay(60 / portTICK_PERIOD_MS);
        } else {
          setUiMode(sleepMode ? UI_SLEEP : UI_STANDBY);
        }
        break;
      case UI_HOLD_3S: {
        display.clearDisplay();
        display.drawRoundRect(2, 2, 124, 60, 6, C_W);
        display.setTextSize(1);
        display.setTextColor(C_W);

        unsigned long held = millis() - uiStateMs;
        if (held < 3000) {
          display.setCursor(8, 8);
          display.print(F("TAHAN TOMBOL:"));
          display.setCursor(8, 19);
          display.print(F("3s:Auto  5s:Sleep"));
          display.setCursor(8, 30);
          display.print(F("10s:WiFi 2x:Maps"));
        } else if (held < 5000) {
          display.setCursor(8, 8);
          display.print(F(">>> 3 DETIK! <<<"));
          display.setCursor(8, 20);
          display.print(F("Lepas: Auto 1M"));
          display.setCursor(8, 32);
          display.print(F("Tahan: Sleep/WiFi"));
        } else if (held < 10000) {
          display.setCursor(8, 8);
          display.print(F(">>> 5 DETIK! <<<"));
          display.setCursor(8, 20);
          display.print(F("Lepas: Mode SLEEP"));
          display.setCursor(8, 32);
          display.print(F("Tahan 10s: WiFi AP"));
        } else {
          display.setCursor(10, 14);
          display.setTextSize(2);
          display.print(F("WIFI AP.."));
          display.setTextSize(1);
        }

        display.drawRect(8, 46, 112, 10, C_W);
        display.drawLine(8 + 32, 44, 8 + 32, 57, C_W);
        display.drawLine(8 + 54, 44, 8 + 54, 57, C_W);
        int barW = (int)((held > 10000 ? 10000 : held) * 108 / 10000);
        if (barW > 0) display.fillRect(10, 48, barW, 6, C_W);

        display.display();
        vTaskDelay(45 / portTICK_PERIOD_MS);
        break;
      }
      case UI_RADIO_ON:
        drawCassetteTape(uiLevel);
        vTaskDelay(90 / portTICK_PERIOD_MS);
        break;
      case UI_WIFI_SETUP:
        if (staticDrawnMode != UI_WIFI_SETUP) {
          display.clearDisplay();
          display.drawRoundRect(2, 2, 124, 60, 6, C_W);
          display.setTextSize(1);
          display.setTextColor(C_W);
          display.setCursor(16, 7);
          display.print(F("WIFI SETUP MODE"));
          display.drawLine(6, 18, 122, 18, C_W);
          display.setCursor(8, 24);
          display.print(F("SSID: AIBot-Setup"));
          display.setCursor(8, 36);
          display.print(F("IP  : 192.168.4.1"));
          display.setCursor(8, 49);
          display.print(F("Tap tombol = Batal"));
          display.display();
          staticDrawnMode = UI_WIFI_SETUP;
        }
        vTaskDelay(120 / portTICK_PERIOD_MS);
        break;
      case UI_OTA_UPDATE: {
        int pct = otaProgressPct;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        if (pct != lastOtaPct || strncmp(lastOtaText, otaStatusText, sizeof(lastOtaText)) != 0) {
          lastOtaPct = pct;
          strncpy(lastOtaText, otaStatusText, sizeof(lastOtaText) - 1);
          lastOtaText[sizeof(lastOtaText) - 1] = '\0';

          display.clearDisplay();
          display.drawRoundRect(2, 2, 124, 60, 6, C_W);
          display.setTextSize(1);
          display.setTextColor(C_W);
          display.setCursor(16, 7);
          display.print(F("FIRMWARE UPDATE"));
          display.drawLine(6, 17, 122, 17, C_W);
          display.setCursor(8, 22);
          display.print(lastOtaText);

          char pctBuf[22];
          snprintf(pctBuf, sizeof(pctBuf), "%d%% (Jangan cabut)", pct);
          display.setCursor(8, 34);
          display.print(pctBuf);

          display.drawRect(8, 46, 112, 10, C_W);
          int barW = (pct * 108) / 100;
          if (barW > 0) display.fillRect(10, 48, barW, 6, C_W);
          display.display();
        }
        vTaskDelay(100 / portTICK_PERIOD_MS);
        break;
      }
      case UI_MAPS_MODE: {
        static bool lastShownActive = false;
        static int  lastMapsMin = -1;
        bool activeNow = navActive && (!navOffMs || (millis() - navOffMs < 30000UL));
        if (navActive && navOffMs && (millis() - navOffMs >= 30000UL)) {
          navActive = false;
          activeNow = false;
        }
        int curMin = -1;
        struct tm ti;
        if (getLocalTime(&ti, 0) && ti.tm_year + 1900 >= 2024) curMin = ti.tm_min;

        if (staticDrawnMode != UI_MAPS_MODE || navDirty || activeNow != lastShownActive || curMin != lastMapsMin) {
          navDirty = false;
          lastShownActive = activeNow;
          lastMapsMin = curMin;
          staticDrawnMode = UI_MAPS_MODE;
          display.drawMapsFullScreen(activeNow, mapsBtConnected, navIcon, navTitle, navEta);
        }
        vTaskDelay(100 / portTICK_PERIOD_MS);
        break;
      }
      case UI_MAPS_EXIT:
        if (staticDrawnMode != UI_MAPS_EXIT) {
          display.drawMapsExitBanner();
          staticDrawnMode = UI_MAPS_EXIT;
        }
        vTaskDelay(100 / portTICK_PERIOD_MS);
        break;
    }
  }
}

static bool uiInit(int sda = 8, int scl = 9, int res = 10, int dc = 11, int blk = 12) {
  if (!display.beginTft(sda, scl, res, dc, blk)) {
    Serial.println(F("[ERR] TFT IPS ST7789 gagal init"));
    return false;
  }
  uiStateMs = millis();
  uiMode = UI_BOOT_WAKE;
  return true;
}