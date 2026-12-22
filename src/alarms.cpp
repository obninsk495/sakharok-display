// Тревоги по сахару и по отсутствию данных
#include "app.h"
#include <esp_timer.h>

// Повторы и отсрочки не зависят от синхронизации NTP.
uint32_t alarmSeconds() {
  return (uint32_t)(esp_timer_get_time() / 1000000LL);
}

bool readingFresh(uint32_t now, uint32_t t) {
  if (!timeValid() || !t || t > now) return false;
  uint32_t age = now - t;
  return age < 900 && (!g_set.enStale || age < (uint32_t)g_set.staleMin * 60);
}

AlarmState g_alarm;

static const int HYST_MG = 5;      // гистерезис, мг/дл
static const uint32_t RING_SEC = 60;
static int s_lowLevel = 0, s_highLevel = 0;  // 0/1/2
static uint32_t s_nextRing = 0, s_ringUntil = 0;
static AlarmKind s_snoozeKind = AK_NONE;
static AlarmKind s_lastKind = AK_NONE;

static int severity(AlarmKind k) {
  switch (k) {
    case AK_ULOW: return 5;
    case AK_LOW: return 4;
    case AK_UHIGH: return 3;
    case AK_HIGH: return 2;
    case AK_STALE: return 1;
    default: return 0;
  }
}

static bool sameFamily(AlarmKind a, AlarmKind b) {
  if (a == AK_LOW || a == AK_ULOW) return b == AK_LOW || b == AK_ULOW;
  if (a == AK_HIGH || a == AK_UHIGH) return b == AK_HIGH || b == AK_UHIGH;
  return a == b;
}

const char *alarmTitle(AlarmKind k) {
  switch (k) {
    case AK_ULOW: return "СРОЧНО НИЗКИЙ";
    case AK_LOW: return "НИЗКИЙ САХАР";
    case AK_UHIGH: return "СРОЧНО ВЫСОКИЙ";
    case AK_HIGH: return "ВЫСОКИЙ САХАР";
    case AK_STALE: return "НЕТ ДАННЫХ";
    default: return "";
  }
}

void alarmThresholds(int &uLow, int &low, int &high, int &uHigh) {
  bool fromNs = false;
  if (g_set.useNsThresholds) {
    xSemaphoreTake(g_nsMutex, portMAX_DELAY);
    if (g_ns.haveStatus) {
      uLow = g_ns.thLow; low = g_ns.thTargetLow; high = g_ns.thTargetHigh; uHigh = g_ns.thHigh;
      fromNs = true;
    }
    xSemaphoreGive(g_nsMutex);
  }
  if (!fromNs) {
    uLow = g_set.uLowMg; low = g_set.lowMg; high = g_set.highMg; uHigh = g_set.uHighMg;
  }
}

void alarmsSnooze(int minutes) {
  uint32_t now = alarmSeconds();
  g_alarm.snoozeUntil = now + minutes * 60;
  s_snoozeKind = g_alarm.kind;
  g_alarm.snoozed = true;
  g_alarm.ringing = false;
  s_ringUntil = 0;
  s_nextRing = g_alarm.snoozeUntil;
  audioStop();
}

void alarmsSilence() {
  g_alarm.ringing = false;
  s_ringUntil = 0;
  audioStop();
}

void alarmsUpdate() {
  uint32_t wall = nowSec();
  uint32_t now = alarmSeconds();

  int sgv = 0;
  uint32_t t = 0;
  xSemaphoreTake(g_nsMutex, portMAX_DELAY);
  if (g_ns.n > 0) {
    sgv = g_ns.r[g_ns.n - 1].sgv;
    t = g_ns.r[g_ns.n - 1].t;
  }
  xSemaphoreGive(g_nsMutex);

  int uLow, low, high, uHigh;
  alarmThresholds(uLow, low, high, uHigh);

  AlarmKind k = AK_NONE;
  bool fresh = readingFresh(wall, t);
  if (!fresh) {
    s_lowLevel = s_highLevel = 0;
    // Сохраняем 10 минут на первичное подключение. При потере
    // активной тревоги сразу сообщаем об отсутствии свежих данных.
    bool knownAge = timeValid() && t && t <= wall;
    bool stale = s_lastKind != AK_NONE ||
        (knownAge ? wall - t >= (uint32_t)g_set.staleMin * 60 : now >= 600);
    if (g_set.enStale && stale && g_set.wifiSsid.length() && g_set.nsUrl.length()) k = AK_STALE;
  } else {
    // низкий: с гистерезисом держим текущий уровень
    int lvl = 0;
    if (g_set.enULow && (sgv <= uLow || (s_lowLevel >= 2 && sgv < uLow + HYST_MG))) lvl = 2;
    else if (g_set.enLow && (sgv <= low || (s_lowLevel >= 1 && sgv < low + HYST_MG))) lvl = 1;
    s_lowLevel = lvl;
    int hl = 0;
    if (g_set.enUHigh && (sgv >= uHigh || (s_highLevel >= 2 && sgv > uHigh - HYST_MG))) hl = 2;
    else if (g_set.enHigh && (sgv >= high || (s_highLevel >= 1 && sgv > high - HYST_MG))) hl = 1;
    s_highLevel = hl;
    if (lvl == 2) k = AK_ULOW;
    else if (lvl == 1) k = AK_LOW;
    else if (hl == 2) k = AK_UHIGH;
    else if (hl == 1) k = AK_HIGH;
  }

  g_alarm.kind = k;
  g_alarm.sgv = sgv;

  if (k == AK_NONE) {
    // тревога ушла — сбрасываем отложенность
    g_alarm.snoozed = false;
    s_snoozeKind = AK_NONE;
    g_alarm.ringing = false;
    s_nextRing = 0;
    if (s_lastKind != AK_NONE) audioStop();
    s_lastKind = AK_NONE;
    return;
  }

  // отложено?
  bool snoozed = g_alarm.snoozed && now < g_alarm.snoozeUntil &&
      severity(k) <= severity(s_snoozeKind) &&
      sameFamily(k, s_snoozeKind);
  if (g_alarm.snoozed && !snoozed) {
    g_alarm.snoozed = false;
    s_nextRing = 0;  // отложенность кончилась или стало хуже — звонить сразу
  }
  if (snoozed) {
    g_alarm.ringing = false;
    s_lastKind = k;
    return;
  }

  bool escalated = !sameFamily(k, s_lastKind) || severity(k) > severity(s_lastKind);
  s_lastKind = k;
  if (escalated || s_nextRing == 0 || now >= s_nextRing) {
    uint32_t rep = (uint32_t)g_set.repeatMin * 60;
    if (k == AK_STALE) rep *= 3;
    s_nextRing = now + rep;
    s_ringUntil = now + RING_SEC;
    g_alarm.ringing = true;
    uiWake();
    audioPlay(k, RING_SEC * 1000);
  }
  if (g_alarm.ringing && (now >= s_ringUntil || !audioBusy())) {
    g_alarm.ringing = false;
  }
}
