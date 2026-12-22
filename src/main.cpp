// Сахарок-дисплей — экран сахара из Nightscout для платы Guition JC3248W535
// Только чтение данных. Никакого управления помпой или петлёй.
#include "app.h"
#include <WiFi.h>
#include <DNSServer.h>
#include <time.h>

static const char *AP_NAME = "Sakharok-Setup";
static DNSServer s_dns;
bool g_portal = false;
static bool s_wasConnected = false;
static uint32_t s_offlineAt = 0;
static uint32_t s_lastAlarmCheck = 0;

// Точка доступа для настройки. Если домашняя сеть задана, плата продолжает к ней подключаться.
static void startPortal() {
  if (g_portal) return;
  Serial.println("[wifi] portal start");
  // Сканирование доступно и в мастере настройки.
  WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);
  if (!WiFi.softAP(AP_NAME, webPassword())) {
    Serial.println("[wifi] portal start failed");
    return;
  }
  g_portal = true;
  delay(100);
  s_dns.start(53, "*", WiFi.softAPIP());
  WiFi.scanNetworks(true);
  // Экран настройки показываем только при первой настройке. Если домашняя сеть уже задана
  // (сеть пропала), дисплей продолжает показывать сахар и тревоги, а точка настройки
  // работает в фоне; её имя и пароль видны на экране «Инфо».
  uiSetPortalInfo(g_set.wifiSsid.length() == 0, AP_NAME);
  webBegin(true);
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
  s_offlineAt = millis();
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
  if (connected && !s_wasConnected) {
    Serial.printf("[wifi] connected, ip %s\n", WiFi.localIP().toString().c_str());
    webBegin(false);
    nsRequestRefresh();
  }
  // Восстановление после потери Wi-Fi и при первом запуске.
  if (!connected && s_wasConnected) s_offlineAt = millis();
  s_wasConnected = connected;
  if (!connected && !g_portal && millis()-s_offlineAt >= 90000) {
    s_offlineAt = millis();
    startPortal();
  }
  if (connected) nsStart(); // повторить запуск в случае нехватки памяти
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
      webBegin(false);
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

