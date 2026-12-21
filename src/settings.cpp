#include "app.h"
#include <Preferences.h>
#include <time.h>

Settings g_set;

void settingsLoad() {
  Preferences p;
  if (!p.begin("cfg", true)) return;  // первый запуск: настроек ещё нет
  g_set.wifiSsid = p.getString("ssid", "");
  g_set.wifiPass = p.getString("wpass", "");
  g_set.nsUrl = p.getString("url", "");
  g_set.nsToken = p.getString("tok", "");
  g_set.useNsThresholds = p.getBool("useNs", true);
  g_set.uLowMg = p.getInt("uLow", 63);
  g_set.lowMg = p.getInt("low", 72);
  g_set.highMg = p.getInt("high", 180);
  g_set.uHighMg = p.getInt("uHigh", 216);
  g_set.enULow = p.getBool("eUL", true);
  g_set.enLow = p.getBool("eL", true);
  g_set.enHigh = p.getBool("eH", true);
  g_set.enUHigh = p.getBool("eUH", true);
  g_set.enStale = p.getBool("eS", true);
  g_set.staleMin = p.getInt("stale", 20);
  g_set.repeatMin = p.getInt("rep", 5);
  g_set.volume = p.getInt("vol", 80);
  g_set.volumeNight = p.getInt("volN", 60);
  g_set.brightDay = p.getInt("brD", 100);
  g_set.brightNight = p.getInt("brN", 8);
  g_set.nightStart = p.getInt("nS", 22);
  g_set.nightEnd = p.getInt("nE", 7);
  g_set.rotation = p.getInt("rot", 1);
  g_set.touchMap = p.getInt("tmap", 0);
  p.end();
}

void settingsSave() {
  Preferences p;
  p.begin("cfg", false);
  p.putString("ssid", g_set.wifiSsid);
  p.putString("wpass", g_set.wifiPass);
  p.putString("url", g_set.nsUrl);
  p.putString("tok", g_set.nsToken);
  p.putBool("useNs", g_set.useNsThresholds);
  p.putInt("uLow", g_set.uLowMg);
  p.putInt("low", g_set.lowMg);
  p.putInt("high", g_set.highMg);
  p.putInt("uHigh", g_set.uHighMg);
  p.putBool("eUL", g_set.enULow);
  p.putBool("eL", g_set.enLow);
  p.putBool("eH", g_set.enHigh);
  p.putBool("eUH", g_set.enUHigh);
  p.putBool("eS", g_set.enStale);
  p.putInt("stale", g_set.staleMin);
  p.putInt("rep", g_set.repeatMin);
  p.putInt("vol", g_set.volume);
  p.putInt("volN", g_set.volumeNight);
  p.putInt("brD", g_set.brightDay);
  p.putInt("brN", g_set.brightNight);
  p.putInt("nS", g_set.nightStart);
  p.putInt("nE", g_set.nightEnd);
  p.putInt("rot", g_set.rotation);
  p.putInt("tmap", g_set.touchMap);
  p.end();
}

bool timeValid() { return time(nullptr) > 1700000000; }
uint32_t nowSec() { return (uint32_t)time(nullptr); }

bool isNight() {
  if (!timeValid()) return false;
  time_t t = time(nullptr);
  struct tm lt;
  localtime_r(&t, &lt);
  int h = lt.tm_hour, s = g_set.nightStart, e = g_set.nightEnd;
  if (s == e) return false;
  if (s < e) return h >= s && h < e;
  return h >= s || h < e;
}

String fmtBg(int mg, bool mmol) {
  char b[12];
  if (mmol) snprintf(b, sizeof b, "%.1f", mg / 18.0f);
  else snprintf(b, sizeof b, "%d", mg);
  return String(b);
}

int dirFromString(const char *s) {
  if (!s) return 0;
  if (!strcmp(s, "DoubleUp")) return 1;
  if (!strcmp(s, "SingleUp")) return 2;
  if (!strcmp(s, "FortyFiveUp")) return 3;
  if (!strcmp(s, "Flat")) return 4;
  if (!strcmp(s, "FortyFiveDown")) return 5;
  if (!strcmp(s, "SingleDown")) return 6;
  if (!strcmp(s, "DoubleDown")) return 7;
  return 0;
}
