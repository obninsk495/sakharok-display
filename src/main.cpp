// Сахарок-дисплей — экран сахара из Nightscout для платы Guition JC3248W535
// Только чтение данных. Никакого управления помпой или петлёй.
#include "app.h"
#include <WiFi.h>
#include <WiFiManager.h>
#include <time.h>

static const char *AP_NAME = "Sakharok-Setup";
static WiFiManager wm;
static WiFiManagerParameter *p_url, *p_tok;
static bool s_portal = false;
static bool s_webUp = false;
static uint32_t s_lastAlarmCheck = 0;

static void onSaveParams() {
  String u = p_url->getValue();
  u.trim();
  if (u.length()) g_set.nsUrl = u;
  String t = p_tok->getValue();
  t.trim();
  if (t.length()) g_set.nsToken = t;
  settingsSave();
  nsRequestRefresh();
}

static void startPortal() {
  s_portal = true;
  uiSetPortalInfo(true, AP_NAME);
  wm.startConfigPortal(AP_NAME);
  WiFi.setSleep(false);
}

void setup() {
  Serial.begin(115200);
  settingsLoad();
  nsStart();
  uiBegin();
  audioBegin();

  setenv("TZ", "MSK-3", 1);
  tzset();

  WiFi.mode(WIFI_STA);
  // Без энергосбережения Wi-Fi: на ESP32-S3 с PSRAM пробуждение радио во время записи во флеш роняет плату
  WiFi.setSleep(false);
  WiFi.setHostname("sakharok");
  WiFi.setAutoReconnect(true);

  p_url = new WiFiManagerParameter("nsurl", "Адрес Nightscout (https://...)", g_set.nsUrl.c_str(), 120);
  p_tok = new WiFiManagerParameter("nstok", "Токен только для чтения (если нужен)", "", 100);
  wm.addParameter(p_url);
  wm.addParameter(p_tok);
  wm.setSaveParamsCallback(onSaveParams);
  wm.setConfigPortalBlocking(false);
  wm.setTitle("Сахарок-дисплей");
  wm.setShowInfoUpdate(false);
  wm.setBreakAfterConfig(true);

  if (wm.getWiFiIsSaved()) {
    WiFi.begin();  // сохранённая сеть; переподключаемся бесконечно
  } else {
    startPortal();
  }
  configTzTime("MSK-3", "pool.ntp.org", "time.google.com", "ntp1.vniiftri.ru");
}

void loop() {
  if (s_portal) {
    wm.process();
    if (WiFi.status() == WL_CONNECTED) {
      wm.stopConfigPortal();
      s_portal = false;
      uiSetPortalInfo(false, nullptr);
      WiFi.mode(WIFI_STA);
      WiFi.setSleep(false);
    }
  }
  if (!s_webUp && WiFi.status() == WL_CONNECTED && !s_portal) {
    s_webUp = true;
    webBegin();
    nsRequestRefresh();
  }
  webLoop();
  if (millis() - s_lastAlarmCheck >= 1000) {
    s_lastAlarmCheck = millis();
    alarmsUpdate();
  }
  uiLoop();
  delay(5);
}
