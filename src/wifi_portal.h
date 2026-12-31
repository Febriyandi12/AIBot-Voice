#pragma once
/*
 * WiFiManager Web Portal & NVS Preferences Config (AIBot-Voice)
 * Dipisahkan dari main.cpp agar struktur firmware lebih modular dan mudah dirawat.
 * Di-include dari main.cpp setelah variabel konfigurasi & helper perangkat dideklarasikan.
 */
#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <WebServer.h>
#include <DNSServer.h>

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
