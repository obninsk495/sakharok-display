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
static const uint16_t COL_DIM = C565(156, 179, 198);
static const uint16_t COL_GRID = C565(37, 61, 77);
static const uint16_t COL_BAND = C565(9, 54, 53);
static const uint16_t COL_OK = C565(74, 241, 175);
static const uint16_t COL_HIGH = C565(255, 210, 40);
static const uint16_t COL_UHIGH = C565(255, 140, 30);
static const uint16_t COL_LOW = C565(255, 70, 60);
static const uint16_t COL_ULOW = C565(255, 30, 30);
static const uint16_t COL_ALARM = C565(150, 0, 0);
static const uint16_t COL_BTN = C565(40, 40, 40);

enum Page { PG_MAIN, PG_INFO };
static int s_view = -1; // -1: по расписанию, 0: день, 1: ночь, 2: график
static uint32_t s_viewAt = 0;
static bool s_redraw = true;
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
  uint32_t now=nowSec();
  s.haveDs = g_ns.haveDs && timeValid() && g_ns.dsT && g_ns.dsT<=now && now-g_ns.dsT<900;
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

// Три представления одного снимка. Координаты в пикселях 480 x 320.
static const uint16_t UI_INK = C565(5, 14, 26), UI_TILE = C565(14, 33, 50);
static const uint16_t UI_ICE = C565(91, 214, 242), UI_GOLD = C565(255, 169, 72);

static int viewIndex() {
  return s_view < 0 ? (isNight() ? 1 : 0) : s_view;
}

static void smallFont() { gfx->setFont(u8g2_font_10x20_t_cyrillic); }

static void headerBar(const Snap &s, uint32_t now, int view) {
  smallFont();
  char b[48];
  uint16_t accent = view == 1 ? UI_GOLD : UI_ICE;
  time_t t = now;
  struct tm lt;
  localtime_r(&t, &lt);
  snprintf(b, sizeof b, "%02d:%02d", lt.tm_hour, lt.tm_min);
  textAt(14, 23, timeValid() ? b : "--:--", view == 1 ? UI_GOLD : COL_TEXT);
  if (WiFi.status() != WL_CONNECTED) textAt(77, 23, "нет сети", COL_LOW);
  else {
    int bars = WiFi.RSSI() > -62 ? 3 : (WiFi.RSSI() > -78 ? 2 : 1);
    for (int i = 0; i < 3; i++)
      gfx->fillRoundRect(79 + 7*i, 17 - i*5, 5, 6 + i*5, 2, i < bars ? accent : COL_GRID);
  }
  if (g_alarm.snoozed && g_alarm.kind != AK_NONE) {
    uint32_t tick = alarmSeconds();
    uint32_t left = g_alarm.snoozeUntil > tick ? g_alarm.snoozeUntil - tick : 0;
    snprintf(b, sizeof b, "Пауза %u м", (unsigned)((left + 59) / 60));
    textC(216, 23, b, COL_HIGH);
  } else {
    for (int i = 0; i < 3; i++) {
      int x = 219 + i*20;
      if (view == i) gfx->fillRoundRect(x-7, 12, 15, 6, 3, accent);
      else gfx->fillCircle(x, 15, 3, COL_DIM);
    }
  }
  if (!timeValid() || (s.n && s.last.t > now)) textR(465, 23, "Сбой времени", COL_LOW);
  else if (s.n) {
    unsigned age = (now - s.last.t) / 60;
    snprintf(b, sizeof b, "%u мин назад", age);
    textR(465, 23, age ? b : "только что", !readingFresh(now, s.last.t) ? COL_LOW : age >= 6 ? COL_HIGH : accent);
  }
}

static void plot(const Snap &s, uint32_t now, bool full, int ul, int lo, int hi, int uh) {
  const int left = full ? 68 : 14, right = 465;
  const int top = full ? 111 : 228, bottom = full ? 251 : 276;
  const uint32_t start = now - 10800;
  int floorMg = min(40, ul), ceilMg = max(240, uh);
  for (int i = 0; i < s.n; ++i) {
    const Reading &r = s_graph[i];
    if (r.t < start || r.t > now) continue;
    if (r.sgv < floorMg) floorMg = r.sgv;
    if (r.sgv > ceilMg) ceilMg = r.sgv;
  }
  auto Y = [&](int mg) { return bottom - (mg-floorMg)*(bottom-top)/(ceilMg-floorMg); };
  auto X = [&](uint32_t t) { return left + int((t-start)*(right-left)/10800); };
  if (hi > lo) gfx->fillRect(left, Y(hi), right-left+1, max(1, Y(lo)-Y(hi)), COL_BAND);
  smallFont();
  for (int j=0; j<2; ++j) {
    int limit = j ? hi : lo;
    int y = Y(limit);
    for (int x = left; x < right-4; x += 9) gfx->drawFastHLine(x, y, 4, C565(58,135,125));
    if (full && Y(lo)-Y(hi) >= 21) textR(left-8, y+6, fmtBg(limit,s.mmol).c_str(), COL_DIM);
  }
  for (uint32_t tick = (start/3600+1)*3600; tick < now; tick += 3600) {
    int x = X(tick);
    gfx->drawFastVLine(x, top, bottom-top+1, COL_GRID);
    if (full) {
      time_t t = tick;
      struct tm lt;
      localtime_r(&t, &lt);
      char label[12];
      snprintf(label, sizeof label, "%02d:00", lt.tm_hour);
      textC(min(x,450), 278, label, COL_DIM);
    }
  }
  const Reading *prev = nullptr;
  for (int i=0; i<s.n; ++i) {
    const Reading &r = s_graph[i];
    if (r.t < start || r.t > now) continue;
    int x = X(r.t), y = Y(r.sgv);
    uint16_t c = bgColor(r.sgv, ul, lo, hi, uh);
    // Не соединяем точки через пропущенный пятиминутный замер.
    if (prev && r.t > prev->t && r.t-prev->t <= 420)
      thickLine(X(prev->t), Y(prev->sgv), x, y, full ? 3 : 2, c);
    if (i == s.n-1) gfx->fillCircle(x, y, 6, COL_TEXT);
    gfx->fillCircle(x, y, i == s.n-1 ? 4 : full ? 3 : 2, c);
    prev = &r;
  }
}

static void telemetry(const Snap &s, uint32_t now) {
  smallFont();
  char b[48];
  if (s.haveDs && s.loopT && s.loopT <= now) {
    unsigned age = (now-s.loopT)/60;
    snprintf(b,sizeof b,"Петля %u м",age);
    textAt(12,307,b,age < 10 ? COL_DIM : COL_HIGH);
  } else textAt(12,307,"Петля --",COL_DIM);
  if (s.haveDs && s.phoneBat >= 0) {
    snprintf(b,sizeof b,"Телефон %d%%",s.phoneBat);
    textC(241,307,b,s.phoneBat <= 20 ? COL_LOW : COL_DIM);
  }
  if (s.haveDs && s.pumpBat >= 0) {
    snprintf(b,sizeof b,"Помпа %d%%",s.pumpBat);
    textR(465,307,b,s.pumpBat <= 20 ? COL_LOW : COL_DIM);
  }
}

static void metric(int i, const char *label, float value, const char *format) {
  int x = 12 + 154*i;
  gfx->fillRoundRect(x,163,148,55,10,UI_TILE);
  smallFont();
  textC(x+74,184,label,UI_ICE);
  char b[40];
  snprintf(b,sizeof b,format,value);
  textC(x+74,208,!isfinite(value) || textW(b)>138 ? "--" : b,COL_TEXT);
}

// Крупные сегменты без дополнительного шрифта и буфера кадра.
static void bedside(const String &v, uint16_t c) {
  static const uint8_t mask[] = {63,6,91,79,102,109,125,7,127,111};
  int digits = v.length() - (v.indexOf('.') >= 0 ? 1 : 0);
  int step = digits == 2 ? 132 : 98;
  int x = (338 - step*digits - (v.indexOf('.') >= 0 ? 24 : 0))/2;
  for (unsigned i=0; i<v.length(); ++i) {
    if (v[i]=='.') { gfx->fillCircle(x+12,228,10,c); x+=24; continue; }
    if (v[i]<'0' || v[i]>'9') continue;
    uint8_t m = mask[v[i]-'0'];
    auto h = [&](int y){ gfx->fillRoundRect(x+14,y,step-28,19,9,c); };
    auto vert = [&](int dx,int y){ gfx->fillRoundRect(x+dx,y,19,78,9,c); };
    if (m&1) h(54);
    if (m&2) vert(step-24,65);
    if (m&4) vert(step-24,151);
    if (m&8) h(221);
    if (m&16) vert(5,151);
    if (m&32) vert(5,65);
    if (m&64) h(138);
    x+=step;
  }
}

static void drawMain(const Snap &s, uint32_t now) {
  int uLow, low, high, uHigh;
  alarmThresholds(uLow, low, high, uHigh);
  int view = viewIndex();
  if (view != 1) gfx->fillScreen(UI_INK);
  headerBar(s, now, view);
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
  if (!readingFresh(now, s.last.t)) {
    gfx->setFont(u8g2_font_inr24_t_cyrillic);
    textC(240,130,"Нет свежих данных",COL_LOW);
    smallFont();
    textC(240,177,"Проверьте данные на телефоне",COL_TEXT);
    return;
  }
  String v = fmtBg(s.last.sgv,s.mmol);
  const char *unit = s.mmol ? "ммоль/л" : "мг/дл";
  uint16_t c = bgColor(s.last.sgv,uLow,low,high,uHigh);
  uint16_t accent = view == 1 && c == COL_OK ? UI_GOLD : c;
  String d = s.deltaMg == INT16_MIN ? String("--") : fmtDelta(s.deltaMg,s.mmol);
  if (view == 2) {
    gfx->setFont(u8g2_font_inr38_t_cyrillic);
    textC(80,87,v.c_str(),c);
    smallFont();
    textAt(158,82,unit,COL_DIM);
    textR(465,82,"3 ч",UI_ICE);
    textC(355,82,d.c_str(),COL_TEXT);
    if (s.last.dir >= 1 && s.last.dir <= 7) {
      int dir = s.last.dir;
      if (dir == 1 || dir == 7) {
        arrow(255,70,dir == 1 ? -90 : 90,24,c);
        arrow(278,70,dir == 1 ? -90 : 90,24,c);
      } else arrow(267,70,(dir-4)*45,34,c);
    }
    plot(s,now,true,uLow,low,high,uHigh);
    telemetry(s,now);
    return;
  }
  bool night = view == 1;
  if (night) bedside(v,accent);
  else {
    gfx->setFont(u8g2_font_logisoso92_tn);
    textC(157,130,v.c_str(),accent);
  }
  smallFont();
  textC(night ? 169 : 157,night ? 278 : 153,unit,night ? UI_GOLD : COL_DIM);
  int cy = night ? 112 : 76;
  if (s.last.dir >= 1 && s.last.dir <= 7) drawTrend(399,cy,s.last.dir,accent);
  else textC(399,cy+6,"--",COL_DIM);
  gfx->setFont(u8g2_font_inr24_t_cyrillic);
  if (textW(d.c_str()) > 144) smallFont();
  textC(399,night ? 213 : 151,d.c_str(),night ? UI_GOLD : COL_TEXT);
  if (night) {
    smallFont();
    textC(399,278,c==COL_OK ? "Ночь" : (s.last.sgv<=low ? "Низкий" : "Высокий"),accent);
    return;
  }
  metric(0,"Инсулин",s.haveDs ? s.iob : NAN,"%.2f ЕД");
  metric(1,"Углеводы",s.haveDs ? s.cob : NAN,"%.0f г");
  metric(2,"Резервуар",s.haveDs ? s.res : NAN,"%.0f ЕД");
  plot(s,now,false,uLow,low,high,uHigh);
  telemetry(s,now);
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
  snprintf(b, sizeof b, "Вход admin: %s", webPassword());
  textAt(12, y, b, COL_TEXT); y += 26;
  if (g_portal) {
    textAt(12, y, "Открыта сеть Sakharok-Setup, пароль тот же", COL_HIGH); y += 26;
  }
  String u = g_set.nsUrl.length() ? g_set.nsUrl : String("(не задан)");
  if (u.length() > 40) u = u.substring(0, 40) + "…";
  snprintf(b, sizeof b, "Nightscout: %s", u.c_str());
  textAt(12, y, b, COL_DIM); y += 26;
  if (s.err[0] && y <= 223) { textAt(12, y, s.err, COL_LOW); y += 26; }
  if (!s_touchOk && y <= 223) { textAt(12, y, "Сенсор не найден", COL_LOW); y += 26; }
  button(10, 240, 150, 70, millis() < s_testUntil ? "Стоп" : "Звук", COL_BTN, COL_TEXT);
  button(165, 240, 150, 70, "Поворот", COL_BTN, COL_TEXT);
  button(320, 240, 150, 70, "Назад", COL_BTN, COL_TEXT);
}

static void drawPortal() {
  gfx->setFont(u8g2_font_inr24_t_cyrillic);
  textC(240,42,"Настройка Wi-Fi",COL_TEXT);
  gfx->setFont(u8g2_font_10x20_t_cyrillic);
  textC(240,83,"Подключите телефон к сети",COL_DIM);
  gfx->setFont(u8g2_font_inr24_t_cyrillic);
  textC(240,115,s_apName,COL_OK);
  gfx->setFont(u8g2_font_10x20_t_cyrillic);
  textC(240,145,"Пароль Wi-Fi и входа:",COL_TEXT);
  gfx->setFont(u8g2_font_inr24_t_cyrillic);
  textC(240,178,webPassword(),COL_OK);
  gfx->setFont(u8g2_font_10x20_t_cyrillic);
  textC(240,210,"Откройте в браузере телефона:",COL_DIM);
  textC(240,235,"http://192.168.4.1",COL_TEXT);
  textC(240,265,"Логин admin, пароль выше",COL_TEXT);
  textC(240,297,"Выберите домашнюю сеть 2,4 ГГц",COL_DIM);
}

extern uint8_t g_touchRaw[8];
extern uint32_t g_touchReads, g_touchHits;
static uint32_t s_ignoreTouchUntil = 0;

static void handleTouch(uint32_t now) {
  int x, y;
  bool t = s_touchOk && touchRead(x, y);
  // после нажатия кнопки тревоги не принимаем касания, пока палец не уберут и не пройдёт 0,8 с
  if (millis() < s_ignoreTouchUntil) {
    if (t) s_ignoreTouchUntil = millis() + 300;
    s_touchWas = t;
    return;
  }
  bool tap = t && !s_touchWas;
  s_touchWas = t;
  static int startX, startY, endX, endY;
  static bool tracking = false;
  if (g_alarm.kind != AK_NONE) s_testUntil=0;
  bool active = g_alarm.kind != AK_NONE && !g_alarm.snoozed;
  if (s_portal || active) tracking = false;
  static uint32_t lastSeen = 0, startReads = 0, startHits = 0, moves = 0;
  if (tracking && t) {
    if (x != endX || y != endY) moves++;
    endX = x; endY = y; lastSeen = millis();
    return;
  }
  // сенсор иногда пропускает опросы посреди движения пальца — ждём 300 мс без касания
  if (tracking && !t && millis() - lastSeen < 300) { s_touchWas = true; return; }
  if (tracking && !t) {
    tracking = false;
    int dx = endX-startX, dy = endY-startY;
    Serial.printf("[touch] gesture dx=%d dy=%d moves=%u reads=%u hits=%u raw=%02x %02x %02x %02x %02x %02x %02x %02x\n",
                  dx, dy, (unsigned)moves, (unsigned)(g_touchReads - startReads), (unsigned)(g_touchHits - startHits),
                  g_touchRaw[0], g_touchRaw[1], g_touchRaw[2], g_touchRaw[3], g_touchRaw[4], g_touchRaw[5],
                  g_touchRaw[6], g_touchRaw[7]);
    // листаем и по горизонтали, и по вертикали: на случай, если оси сенсора повёрнуты
    int main = abs(dx) >= abs(dy) ? dx : dy;
    if (abs(main) >= 54) {
      s_view = (viewIndex() + (main < 0 ? 1 : 2)) % 3;
      s_viewAt = millis();
    } else if (abs(dx) < 20 && abs(dy) < 20) {
      s_page = PG_INFO;
      s_pageAt = millis();
    }
    s_redraw = true;
    return;
  }
  if (!tap) return;
  s_redraw = true;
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
    s_ignoreTouchUntil = millis() + 800;
    return;
  }
  if (wasDark || s_portal) return;  // первое касание ночью только включает подсветку
  if (s_page == PG_MAIN) {
    startX = endX = x;
    startY = endY = y;
    lastSeen = millis();
    startReads = g_touchReads;
    startHits = g_touchHits;
    moves = 0;
    tracking = true;
    Serial.printf("[touch] down x=%d y=%d\n", x, y);
    s_redraw = false;
  } else {
    if (y >= 235 && x < 162) {
      if (millis() < s_testUntil) { audioStop(); s_testUntil = 0; }
      else if (g_alarm.kind == AK_NONE) { audioPlay(AK_LOW, 4000); s_testUntil = millis() + 4000; }
      s_pageAt = millis();
    } else if (y >= 235 && x < 318) {
      // перевернуть экран на 180° и перезапуститься
      g_set.rotation = g_set.rotation == 3 ? 1 : 3;
      settingsSave();
      Serial.printf("[ui] rotation -> %d, restart\n", g_set.rotation);
      gfx->fillScreen(COL_BG);
      gfx->flush();
      delay(300);
      ESP.restart();
    } else {
      s_page = PG_MAIN;
    }
  }
}

void uiLoop() {
  uint32_t now = nowSec();
  if (s_view >= 0 && millis()-s_viewAt >= 60000) {
    s_view = -1;
    s_redraw = true;
  }
  handleTouch(now);
  if (s_page == PG_INFO && millis() - s_pageAt > 30000) s_page = PG_MAIN;

  bool alarmShown = g_alarm.kind != AK_NONE && !g_alarm.snoozed;
  // яркость
  if (alarmShown || millis() < s_wakeUntil || s_portal) setBright(alarmShown ? 100 : max(g_set.brightDay, 40));
  else setBright(isNight() ? g_set.brightNight : g_set.brightDay);

  uint32_t interval = (alarmShown && g_alarm.ringing) ? 250 : 1000;
  if (!s_redraw && millis() - s_lastDraw < interval) return;
  s_redraw = false;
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

