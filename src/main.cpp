// Сахарок-дисплей — экран сахара из Nightscout для платы Guition JC3248W535
// Только чтение данных. Никакого управления помпой или петлёй.
#include "app.h"
#include <WiFi.h>
#include <DNSServer.h>
#include <time.h>

static const char *AP_NAME = "Sakharok-Setup";
static DNSServer s_dns;
bool g_portal = false;
static bool s_webUp = false;
static bool s_everConnected = false;
static uint32_t s_lastAlarmCheck = 0;

// Точка доступа для настройки. Если домашняя сеть задана, плата продолжает к ней подключаться.
static void startPortal() {
  if (g_portal) return;
  g_portal = true;
  Serial.println("[wifi] portal start");
  WiFi.mode(g_set.wifiSsid.length() ? WIFI_AP_STA : WIFI_AP);
  WiFi.setSleep(false);
  WiFi.softAP(AP_NAME);
  delay(100);
  s_dns.start(53, "*", WiFi.softAPIP());
  WiFi.scanNetworks(true);
  uiSetPortalInfo(true, AP_NAME);
  webBegin(true);
  s_webUp = true;
}

void setup() {
  Serial.begin(115200);
  delay(1500);  // дать USB-консоли подключиться
  Serial.println("[boot] " FW_VERSION);
  nsInit();
  settingsLoad();
  uiBegin();
  audioBegin();
  Serial.println("[boot] ui+audio ok");

  setenv("TZ", "MSK-3", 1);
  tzset();

  WiFi.persistent(false);
  WiFi.setHostname("sakharok");
  if (g_set.wifiSsid.length() == 0) {
    startPortal();
  } else {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    WiFi.begin(g_set.wifiSsid.c_str(), g_set.wifiPass.c_str());
    Serial.printf("[wifi] connecting to %s\n", g_set.wifiSsid.c_str());
  }
  configTzTime("MSK-3", "pool.ntp.org", "time.google.com", "ntp1.vniiftri.ru");
  Serial.println("[boot] setup done");
}

void loop() {
  if (g_portal) s_dns.processNextRequest();

  bool connected = WiFi.status() == WL_CONNECTED;
  if (connected && !s_everConnected) {
    s_everConnected = true;
    Serial.printf("[wifi] connected, ip %s\n", WiFi.localIP().toString().c_str());
    if (!s_webUp) {
      webBegin(false);
      s_webUp = true;
    }
    nsStart();
    nsRequestRefresh();
  }
  // не удаётся подключиться 3 минуты после включения — открываем точку настройки (подключение продолжается)
  if (!s_everConnected && !g_portal && millis() > 180000) startPortal();
  // подключились, пока была открыта точка настройки — закрываем её через минуту
  static uint32_t connectedAt = 0;
  if (g_portal && connected && g_set.wifiSsid.length()) {
    if (!connectedAt) connectedAt = millis();
    if (millis() - connectedAt > 60000) {
      Serial.println("[wifi] portal stop");
      s_dns.stop();
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_STA);
      WiFi.setSleep(false);
      g_portal = false;
      uiSetPortalInfo(false, nullptr);
    }
  } else {
    connectedAt = 0;
  }

  webLoop();
  if (millis() - s_lastAlarmCheck >= 1000) {
    s_lastAlarmCheck = millis();
    alarmsUpdate();
  }
  uiLoop();
  delay(5);
}
