// Экран 480x320 (AXS15231B по QSPI) и обработка касаний
#include "app.h"
#include <Arduino_GFX_Library.h>
#include <WiFi.h>
#include <time.h>
#include <U8g2lib.h>

#define PIN_BL 1

static Arduino_DataBus *bus = new Arduino_ESP32QSPI(45 /*CS*/, 47 /*SCK*/, 21 /*D0*/, 48 /*D1*/, 40 /*D2*/, 39 /*D3*/);
static Arduino_GFX *panel = new Arduino_AXS15231B(bus, GFX_NOT_DEFINED, 0, false, 320, 480);
static Arduino_Canvas *gfx = nullptr;

#define C565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
static const uint16_t COL_BG = C565(0, 0, 0);
static const uint16_t COL_TEXT = C565(235, 235, 235);
static const uint16_t COL_DIM = C565(130, 130, 130);
static const uint16_t COL_GRID = C565(45, 45, 45);
static const uint16_t COL_BAND = C565(10, 45, 20);
static const uint16_t COL_OK = C565(60, 220, 90);
static const uint16_t COL_HIGH = C565(255, 210, 40);
static const uint16_t COL_UHIGH = C565(255, 140, 30);
static const uint16_t COL_LOW = C565(255, 70, 60);
static const uint16_t COL_ULOW = C565(255, 30, 30);
static const uint16_t COL_ALARM = C565(150, 0, 0);
static const uint16_t COL_BTN = C565(40, 40, 40);

enum Page { PG_MAIN, PG_INFO };
static Page s_page = PG_MAIN;
static uint32_t s_pageAt = 0;
static uint32_t s_wakeUntil = 0;
static bool s_portal = false;
static char s_apName[32] = "";
static bool s_touchWas = false;
static uint32_t s_lastDraw = 0;
static int s_curBright = -1;
static bool s_touchOk = false;
static uint32_t s_testUntil = 0;

void uiSetPortalInfo(bool active, const char *apName) {
  s_portal = active;
  if (apName) strlcpy(s_apName, apName, sizeof s_apName);
}
void uiWake() { s_wakeUntil = millis() + 30000; }

static void setBright(int pct) {
  pct = constrain(pct, 1, 100);
  if (pct == s_curBright) return;
  s_curBright = pct;
  ledcWrite(PIN_BL, pct * 255 / 100);
}

void uiBegin() {
  gfx = new Arduino_Canvas(320, 480, panel, 0, 0, g_set.rotation == 3 ? 3 : 1);
  ledcAttach(PIN_BL, 5000, 8);
  ledcWrite(PIN_BL, 0);
  if (!gfx->begin()) Serial.println("[ui] gfx begin FAILED");
  gfx->setUTF8Print(true);
  gfx->fillScreen(COL_BG);
  gfx->flush();
  setBright(80);
  s_touchOk = touchBegin();
}

// ---------- вспомогательные функции рисования ----------
static int textW(const char *s) {
  int16_t x1, y1;
  uint16_t w, h;
  gfx->getTextBounds(s, 0, 100, &x1, &y1, &w, &h);
  return w;
}
static void textAt(int x, int y, const char *s, uint16_t c) {
  gfx->setTextColor(c);
  gfx->setCursor(x, y);
  gfx->print(s);
}
static void textC(int cx, int y, const char *s, uint16_t c) { textAt(cx - textW(s) / 2, y, s, c); }
static void textR(int rx, int y, const char *s, uint16_t c) { textAt(rx - textW(s), y, s, c); }

static void thickLine(float x0, float y0, float x1, float y1, float w, uint16_t c) {
  float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
  if (l < 0.5f) return;
  float nx = -dy / l * w / 2, ny = dx / l * w / 2;
  gfx->fillTriangle(x0 + nx, y0 + ny, x0 - nx, y0 - ny, x1 + nx, y1 + ny, c);
  gfx->fillTriangle(x0 - nx, y0 - ny, x1 - nx, y1 - ny, x1 + nx, y1 + ny, c);
}

// стрелка с центром (cx,cy), угол в градусах (0 = вправо, -90 = вверх)
static void arrow(int cx, int cy, float deg, int len, uint16_t c) {
  float a = deg * PI / 180.0f, ca = cosf(a), sa = sinf(a);
  float tx = cx + ca * len / 2, ty = cy + sa * len / 2;
  float bx = cx - ca * len / 2, by = cy - sa * len / 2;
  float hl = len * 0.45f, hw = len * 0.38f;
  float hx = tx - ca * hl, hy = ty - sa * hl;
  thickLine(bx, by, hx, hy, len * 0.17f, c);
  gfx->fillTriangle(tx, ty, hx - sa * hw, hy + ca * hw, hx + sa * hw, hy - ca * hw, c);
}

static void drawTrend(int cx, int cy, int dir, uint16_t c) {
  switch (dir) {
    case 1: arrow(cx - 18, cy, -90, 70, c); arrow(cx + 18, cy, -90, 70, c); break;
    case 2: arrow(cx, cy, -90, 76, c); break;
    case 3: arrow(cx, cy, -45, 76, c); break;
    case 4: arrow(cx, cy, 0, 76, c); break;
    case 5: arrow(cx, cy, 45, 76, c); break;
    case 6: arrow(cx, cy, 90, 76, c); break;
    case 7: arrow(cx - 18, cy, 90, 70, c); arrow(cx + 18, cy, 90, 70, c); break;
    default: break;
  }
}

static uint16_t bgColor(int sgv, int uLow, int low, int high, int uHigh) {
  if (sgv <= uLow) return COL_ULOW;
  if (sgv <= low) return COL_LOW;
  if (sgv >= uHigh) return COL_UHIGH;
  if (sgv >= high) return COL_HIGH;
  return COL_OK;
}

static void button(int x, int y, int w, int h, const char *label, uint16_t bg, uint16_t fg) {
  gfx->fillRoundRect(x, y, w, h, 14, bg);
  gfx->drawRoundRect(x, y, w, h, 14, COL_DIM);
  gfx->setFont(u8g2_font_inr24_t_cyrillic);
  textC(x + w / 2, y + h / 2 + 12, label, fg);
}

// снимок данных для отрисовки
struct Snap {
  int n;
  Reading last;
  int deltaMg;  // INT16_MIN если нет
  bool haveDs;
  float iob, cob, res;
  int pumpBat, phoneBat;
  uint32_t loopT, lastOkT;
  bool mmol;
  char err[80];
};
static Reading s_graph[MAX_READINGS];

static void snapshot(Snap &s) {
  xSemaphoreTake(g_nsMutex, portMAX_DELAY);
  s.n = g_ns.n;
  memcpy(s_graph, g_ns.r, sizeof(Reading) * g_ns.n);
  s.haveDs = g_ns.haveDs;
  s.iob = g_ns.iob;
  s.cob = g_ns.cob;
  s.res = g_ns.reservoir;
  s.pumpBat = g_ns.pumpBat;
  s.phoneBat = g_ns.phoneBat;
  s.loopT = g_ns.loopT;
  s.lastOkT = g_ns.lastOkT;
  s.mmol = g_ns.mmol;
  strlcpy(s.err, g_ns.err, sizeof s.err);
  xSemaphoreGive(g_nsMutex);
  s.deltaMg = INT16_MIN;
  if (s.n) {
    s.last = s_graph[s.n - 1];
    // значение примерно 5 минут назад
    for (int i = s.n - 2; i >= 0; i--) {
      uint32_t dt = s.last.t - s_graph[i].t;
      if (dt >= 240 && dt <= 420) {
        s.deltaMg = (int)((s.last.sgv - s_graph[i].sgv) * 300.0f / dt);
        break;
      }
      if (dt > 420) break;
    }
  }
}

static String fmtDelta(int d, bool mmol) {
  char b[16];
  if (mmol) snprintf(b, sizeof b, "%+.1f", d / 18.0f);
  else snprintf(b, sizeof b, "%+d", d);
  if (!strcmp(b, "-0.0") || !strcmp(b, "+0.0")) strcpy(b, "±0.0");
  return String(b);
}

static void drawTopBar(const Snap &s, uint32_t now) {
  gfx->setFont(u8g2_font_10x20_t_cyrillic);
  char b[48];
  if (timeValid()) {
    time_t t = now;
    struct tm lt;
    localtime_r(&t, &lt);
    snprintf(b, sizeof b, "%02d:%02d", lt.tm_hour, lt.tm_min);
    textAt(8, 22, b, COL_TEXT);
  }
  if (WiFi.status() != WL_CONNECTED) {
    textR(472, 22, "нет Wi-Fi", COL_LOW);
  } else if (!timeValid() || (s.n && s.last.t > now)) {
    textR(472, 22, "проверьте время", COL_LOW);
  } else if (s.n) {
    int age = (int)((now - s.last.t) / 60);
    if (age < 1) strcpy(b, "только что");
    else snprintf(b, sizeof b, "%d мин назад", age);
    textR(472, 22, b, age < 6 ? COL_DIM : (age < 15 ? COL_HIGH : COL_LOW));
  } else if (s.err[0]) {
    textR(472, 22, "ошибка", COL_LOW);
  }
  if (g_alarm.snoozed && g_alarm.kind != AK_NONE) {
    uint32_t tick = alarmSeconds();
    uint32_t left = g_alarm.snoozeUntil > tick ? g_alarm.snoozeUntil - tick : 0;
    snprintf(b, sizeof b, "пауза %u мин", (unsigned)((left + 59) / 60));
    textC(240, 22, b, COL_HIGH);
  }
}

static void drawGraph(const Snap &s, uint32_t now, int y0, int h, int uLow, int low, int high, int uHigh) {
  const int MIN_MG = 40, MAX_MG = 300;
  auto Y = [&](int mg) {
    mg = constrain(mg, MIN_MG, MAX_MG);
    return y0 + h - 1 - (mg - MIN_MG) * (h - 1) / (MAX_MG - MIN_MG);
  };
  uint32_t span = 3 * 3600, start = now - span;
  gfx->fillRect(0, Y(high), 480, Y(low) - Y(high), COL_BAND);
  for (int x = 0; x < 480; x += 8) {
    gfx->drawFastHLine(x, Y(uLow), 4, C565(110, 30, 30));
    gfx->drawFastHLine(x, Y(uHigh), 4, C565(110, 80, 20));
  }
  // часовые отметки
  if (timeValid()) {
    uint32_t hr = (start / 3600 + 1) * 3600;
    for (; hr < now; hr += 3600) {
      int x = (int)((hr - start) * 479ULL / span);
      gfx->drawFastVLine(x, y0, h, COL_GRID);
    }
  }
  for (int i = 0; i < s.n; i++) {
    const Reading &r = s_graph[i];
    if (r.t < start || r.t > now + 60) continue;
    int x = (int)((r.t - start) * 479ULL / span);
    gfx->fillCircle(x, Y(r.sgv), 2, bgColor(r.sgv, uLow, low, high, uHigh));
  }
}

static void drawInfoRow(const Snap &s, uint32_t now, int y) {
  gfx->setFont(u8g2_font_10x20_t_cyrillic);
  char b[64];
  int x = 8;
  if (s.haveDs) {
    if (!isnan(s.iob)) { snprintf(b, sizeof b, "Инсулин %.2f ЕД", s.iob); textAt(x, y, b, COL_TEXT); x += textW(b) + 22; }
    if (!isnan(s.cob)) { snprintf(b, sizeof b, "Угл %.0f г", s.cob); textAt(x, y, b, COL_TEXT); x += textW(b) + 22; }
    if (!isnan(s.res)) { snprintf(b, sizeof b, "Помпа %.0f ЕД", s.res); textAt(x, y, b, COL_TEXT); }
    x = 8;
    y += 24;
    if (s.loopT && timeValid()) {
      int age = (int)((now - s.loopT) / 60);
      if (age < 0) age = 0;
      snprintf(b, sizeof b, "Петля %d мин", age);
      textAt(x, y, b, age < 10 ? COL_DIM : COL_HIGH);
      x += textW(b) + 22;
    }
    if (s.phoneBat >= 0) {
      snprintf(b, sizeof b, "Телефон %d%%", s.phoneBat);
      textAt(x, y, b, s.phoneBat > 20 ? COL_DIM : COL_LOW);
      x += textW(b) + 22;
    }
    if (s.pumpBat >= 0) {
      snprintf(b, sizeof b, "Бат. помпы %d%%", s.pumpBat);
      textAt(x, y, b, s.pumpBat > 20 ? COL_DIM : COL_LOW);
    }
  } else if (s.err[0]) {
    textAt(x, y, s.err, COL_LOW);
  }
}

static void drawBigBg(const Snap &s, uint32_t now, int cx, int baseY, uint16_t col, bool stale) {
  String v = fmtBg(s.last.sgv, s.mmol);
  gfx->setFont(u8g2_font_logisoso92_tn);
  int w = textW(v.c_str());
  textAt(cx - w / 2, baseY, v.c_str(), col);
  if (stale) thickLine(cx - w / 2 - 6, baseY - 46, cx + w / 2 + 6, baseY - 46, 6, COL_DIM);
}

static void drawMain(const Snap &s, uint32_t now) {
  int uLow, low, high, uHigh;
  alarmThresholds(uLow, low, high, uHigh);
  drawTopBar(s, now);
  if (!s.n) {
    gfx->setFont(u8g2_font_inr24_t_cyrillic);
    if (g_set.nsUrl.length() == 0) {
      textC(240, 120, "Нужна настройка", COL_TEXT);
      gfx->setFont(u8g2_font_10x20_t_cyrillic);
      String ip = "http://" + WiFi.localIP().toString();
      textC(240, 165, "Откройте в браузере телефона:", COL_DIM);
      textC(240, 195, "http://sakharok.local", COL_TEXT);
      textC(240, 222, ip.c_str(), COL_TEXT);
    } else {
      textC(240, 130, s.err[0] ? "Нет данных" : "Загрузка…", COL_TEXT);
      if (s.err[0]) {
        gfx->setFont(u8g2_font_10x20_t_cyrillic);
        textC(240, 175, s.err, COL_LOW);
      }
    }
    return;
  }
  if (!timeValid() || s.last.t > now) {
    gfx->setFont(u8g2_font_10x20_t_cyrillic);
    textC(240, 130, "Время измерения не подтверждено", COL_LOW);
    textC(240, 165, "Проверьте данные на телефоне", COL_TEXT);
    return;
  }
  bool stale = !readingFresh(now, s.last.t);
  uint16_t col = stale ? COL_DIM : bgColor(s.last.sgv, uLow, low, high, uHigh);
  drawBigBg(s, now, 175, 140, col, stale);
  if (!stale) {
    drawTrend(390, 78, s.last.dir, col);
    if (s.deltaMg != INT16_MIN) {
      gfx->setFont(u8g2_font_inr24_t_cyrillic);
      textC(390, 150, fmtDelta(s.deltaMg, s.mmol).c_str(), COL_TEXT);
    }
  }
  drawInfoRow(s, now, 182);
  drawGraph(s, now, 222, 98, uLow, low, high, uHigh);
}

static void drawAlarm(const Snap &s, uint32_t now) {
  bool flash = g_alarm.ringing && ((millis() / 500) % 2 == 0);
  gfx->fillScreen(flash ? COL_ULOW : COL_ALARM);
  gfx->setFont(u8g2_font_inr38_t_cyrillic);
  textC(240, 58, alarmTitle(g_alarm.kind), C565(255, 255, 255));
  if (g_alarm.kind == AK_STALE) {
    gfx->setFont(u8g2_font_inr24_t_cyrillic);
    char b[48];
    if (!timeValid() || (s.n && s.last.t > now)) strcpy(b, "Проверьте время");
    else if (s.n) snprintf(b, sizeof b, "Замер %d мин назад", (int)((now - s.last.t) / 60));
    else strcpy(b, "Данные не приходят");
    textC(240, 125, b, C565(255, 255, 255));
    if (WiFi.status() != WL_CONNECTED) textC(240, 165, "Нет Wi-Fi", C565(255, 255, 0));
    else if (s.err[0]) {
      gfx->setFont(u8g2_font_10x20_t_cyrillic);
      textC(240, 165, s.err, C565(255, 255, 0));
    }
  } else if (s.n && readingFresh(now, s.last.t)) {
    String v = fmtBg(s.last.sgv, s.mmol);
    gfx->setFont(u8g2_font_logisoso92_tn);
    int w = textW(v.c_str());
    textAt(200 - w / 2, 175, v.c_str(), C565(255, 255, 255));
    drawTrend(400, 128, s.last.dir, C565(255, 255, 255));
  }
  gfx->setFont(u8g2_font_10x20_t_cyrillic);
  textC(240, 214, "Отложить тревогу:", C565(255, 220, 220));
  button(10, 230, 146, 80, "15 мин", COL_BTN, COL_TEXT);
  button(167, 230, 146, 80, "30 мин", COL_BTN, COL_TEXT);
  button(324, 230, 146, 80, "1 час", COL_BTN, COL_TEXT);
}

static void drawInfo(const Snap &s, uint32_t now) {
  gfx->setFont(u8g2_font_inr24_t_cyrillic);
  textAt(12, 36, "Сахарок-дисплей", COL_TEXT);
  gfx->setFont(u8g2_font_10x20_t_cyrillic);
  char b[96];
  int y = 70;
  snprintf(b, sizeof b, "Версия %s", FW_VERSION);
  textAt(12, y, b, COL_DIM); y += 26;
  if (WiFi.status() == WL_CONNECTED) {
    snprintf(b, sizeof b, "Wi-Fi: %s (%d дБм)", WiFi.SSID().c_str(), WiFi.RSSI());
    textAt(12, y, b, COL_TEXT); y += 26;
    snprintf(b, sizeof b, "Настройки: http://%s", WiFi.localIP().toString().c_str());
    textAt(12, y, b, COL_TEXT); y += 26;
    textAt(12, y, "или http://sakharok.local", COL_TEXT); y += 26;
  } else {
    textAt(12, y, "Wi-Fi не подключён", COL_LOW); y += 26;
  }
  String u = g_set.nsUrl.length() ? g_set.nsUrl : String("(не задан)");
  if (u.length() > 40) u = u.substring(0, 40) + "…";
  snprintf(b, sizeof b, "Nightscout: %s", u.c_str());
  textAt(12, y, b, COL_DIM); y += 26;
  if (s.err[0]) { textAt(12, y, s.err, COL_LOW); y += 26; }
  if (!s_touchOk) { textAt(12, y, "Сенсор не найден", COL_LOW); y += 26; }
  button(10, 240, 225, 70, millis() < s_testUntil ? "Стоп" : "Тест звука", COL_BTN, COL_TEXT);
  button(245, 240, 225, 70, "Назад", COL_BTN, COL_TEXT);
}

static void drawPortal() {
  gfx->setFont(u8g2_font_inr24_t_cyrillic);
  textC(240, 50, "Настройка Wi-Fi", COL_TEXT);
  gfx->setFont(u8g2_font_10x20_t_cyrillic);
  textC(240, 100, "1. На телефоне подключитесь к Wi-Fi:", COL_DIM);
  gfx->setFont(u8g2_font_inr24_t_cyrillic);
  textC(240, 140, s_apName, COL_OK);
  gfx->setFont(u8g2_font_10x20_t_cyrillic);
  textC(240, 185, "2. Должна открыться страница настройки.", COL_DIM);
  textC(240, 210, "Если не открылась — зайдите на", COL_DIM);
  textC(240, 240, "http://192.168.4.1", COL_TEXT);
  textC(240, 280, "Впишите домашний Wi-Fi 2,4 ГГц", COL_DIM);
  textC(240, 304, "и адрес Nightscout, нажмите «Сохранить»", COL_DIM);
}

static void handleTouch(uint32_t now) {
  int x, y;
  bool t = s_touchOk && touchRead(x, y);
  bool tap = t && !s_touchWas;
  s_touchWas = t;
  if (!tap) return;
  bool wasDark = s_curBright < 30 && millis() > s_wakeUntil && isNight();
  uiWake();
  bool alarmShown = g_alarm.kind != AK_NONE && !g_alarm.snoozed;
  if (alarmShown) {
    if (y >= 225) {
      if (x < 160) alarmsSnooze(15);
      else if (x < 320) alarmsSnooze(30);
      else alarmsSnooze(60);
    } else {
      alarmsSilence();
    }
    return;
  }
  if (wasDark) return;  // первое касание ночью только включает подсветку
  if (s_page == PG_MAIN) {
    s_page = PG_INFO;
    s_pageAt = millis();
  } else {
    if (y >= 235 && x < 240) {
      if (millis() < s_testUntil) { audioStop(); s_testUntil = 0; }
      else { audioPlay(AK_LOW, 4000); s_testUntil = millis() + 4000; }
      s_pageAt = millis();
    } else {
      s_page = PG_MAIN;
    }
  }
}

void uiLoop() {
  uint32_t now = nowSec();
  handleTouch(now);
  if (s_page == PG_INFO && millis() - s_pageAt > 30000) s_page = PG_MAIN;

  bool alarmShown = g_alarm.kind != AK_NONE && !g_alarm.snoozed;
  // яркость
  if (alarmShown || millis() < s_wakeUntil || s_portal) setBright(alarmShown ? 100 : max(g_set.brightDay, 40));
  else setBright(isNight() ? g_set.brightNight : g_set.brightDay);

  uint32_t interval = (alarmShown && g_alarm.ringing) ? 250 : 1000;
  if (millis() - s_lastDraw < interval && !s_touchWas) return;
  s_lastDraw = millis();

  Snap s;
  snapshot(s);
  gfx->fillScreen(COL_BG);
  if (alarmShown) drawAlarm(s, now);
  else if (s_portal) drawPortal();
  else if (s_page == PG_INFO) drawInfo(s, now);
  else drawMain(s, now);
  gfx->flush();
}
