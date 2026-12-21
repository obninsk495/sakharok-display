// Страница настроек на самой плате: http://sakharok.local
#include "app.h"
#include <WebServer.h>
#include <WiFi.h>
#include <ESPmDNS.h>

static WebServer s_srv(80);
static bool s_started = false;

static String esc(const String &s) {
  String o;
  for (char c : s) {
    if (c == '<') o += "&lt;";
    else if (c == '>') o += "&gt;";
    else if (c == '"') o += "&quot;";
    else if (c == '&') o += "&amp;";
    else o += c;
  }
  return o;
}

static String mmolStr(int mg) {
  char b[12];
  snprintf(b, sizeof b, "%.1f", mg / 18.0f);
  return b;
}
static int mgFromArg(const String &v, int def) {
  String s = v;
  s.replace(",", ".");
  float f = s.toFloat();
  if (f <= 0) return def;
  return (int)lroundf(f < 40 ? f * 18.0f : f);
}

static const char *HEAD =
    "<!doctype html><html lang=ru><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Сахарок-дисплей</title><style>"
    "body{font-family:-apple-system,sans-serif;background:#111;color:#eee;margin:0;padding:16px;max-width:560px}"
    "h1{font-size:22px}h2{font-size:17px;margin-top:26px;color:#9cf}"
    ".bg{font-size:56px;font-weight:600}.row{display:flex;gap:8px;flex-wrap:wrap;margin:8px 0}"
    "button,.btn{background:#333;color:#fff;border:1px solid #555;border-radius:10px;padding:12px 16px;font-size:16px;text-decoration:none}"
    ".pri{background:#1a6;border-color:#1a6}label{display:block;margin:10px 0 4px;color:#bbb}"
    "input[type=text],input[type=number],input[type=password]{width:100%;box-sizing:border-box;padding:10px;font-size:16px;"
    "background:#222;color:#fff;border:1px solid #444;border-radius:8px}"
    ".ck{display:flex;align-items:center;gap:8px;margin:8px 0}.ck input{width:22px;height:22px}"
    ".grid{display:grid;grid-template-columns:1fr 1fr;gap:0 12px}.muted{color:#888;font-size:14px}"
    "</style></head><body>";

static void sendPage(const String &body) {
  String p = HEAD;
  p += body;
  p += "</body></html>";
  s_srv.send(200, "text/html; charset=utf-8", p);
}

static String ck(const char *name, const char *label, bool v) {
  return String("<div class=ck><input type=checkbox id=") + name + " name=" + name + (v ? " checked" : "") +
         "><label style='margin:0' for=" + name + ">" + label + "</label></div>";
}
static String num(const char *name, const char *label, const String &v, const char *step = "1") {
  return String("<div><label>") + label + "</label><input type=number inputmode=decimal step=" + step + " name=" + name +
         " value='" + v + "'></div>";
}

static void handleRoot() {
  String b = "<h1>Сахарок-дисплей</h1>";
  xSemaphoreTake(g_nsMutex, portMAX_DELAY);
  int n = g_ns.n;
  Reading last = n ? g_ns.r[n - 1] : Reading{0, 0, 0};
  bool mmol = g_ns.mmol;
  String err = g_ns.err;
  xSemaphoreGive(g_nsMutex);
  if (n) {
    int age = timeValid() ? (int)((nowSec() - last.t) / 60) : -1;
    b += "<div class=bg>" + fmtBg(last.sgv, mmol) + "</div><div class=muted>" +
         (age >= 0 ? String(age) + " мин назад" : String("")) + "</div>";
  } else {
    b += "<p>Данных пока нет</p>";
  }
  if (err.length()) b += "<p style='color:#f66'>" + esc(err) + "</p>";
  if (g_alarm.kind != AK_NONE) {
    b += "<p style='color:#fc4'>Тревога: " + String(alarmTitle(g_alarm.kind));
    if (g_alarm.snoozed) b += " (отложена)";
    b += "</p>";
  }
  b += "<div class=row><a class=btn href='/snooze?m=15'>Отложить 15 мин</a><a class=btn href='/snooze?m=30'>30 мин</a>"
       "<a class=btn href='/snooze?m=60'>1 час</a></div>";
  b += "<div class=row><a class=btn href='/test'>Тест звука</a><a class=btn href='/refresh'>Обновить сейчас</a></div>";

  b += "<form method=post action='/save'>";
  b += "<h2>Домашний Wi-Fi (2,4 ГГц)</h2>";
  b += "<label>Сеть</label><input type=text name=ssid list=nets autocapitalize=off autocorrect=off value='" + esc(g_set.wifiSsid) + "'>";
  b += "<datalist id=nets>";
  int nn = WiFi.scanComplete();
  if (nn > 0) {
    for (int i = 0; i < nn && i < 30; i++) b += "<option value='" + esc(WiFi.SSID(i)) + "'>";
  }
  b += "</datalist>";
  if (nn > 0) {
    b += "<div class=muted>Найдено: ";
    for (int i = 0; i < nn && i < 12; i++) { if (i) b += ", "; b += esc(WiFi.SSID(i)); }
    b += "</div>";
  } else if (g_portal) {
    b += "<div class=muted>Поиск сетей… обновите страницу через пару секунд</div>";
  }
  b += "<label>Пароль " + String(g_set.wifiPass.length() ? "(задан, оставьте пустым чтобы не менять)" : "") +
       "</label><input type=password name=wpass autocomplete=off value=''>";
  b += "<h2>Nightscout</h2>";
  b += "<label>Адрес сайта</label><input type=text name=url autocapitalize=off autocorrect=off placeholder='https://...' value='" +
       esc(g_set.nsUrl) + "'>";
  b += "<label>Токен только для чтения " + String(g_set.nsToken.length() ? "(задан, оставьте пустым чтобы не менять)" : "(если нужен)") +
       "</label><input type=password name=tok autocomplete=off value=''>";
  b += ck("clrtok", "Удалить токен", false);

  b += "<h2>Пороги тревог, ммоль/л</h2>";
  b += ck("useNs", "Брать пороги из Nightscout", g_set.useNsThresholds);
  b += "<div class=muted>Если включено, свои значения ниже не используются</div><div class=grid>";
  b += num("uLow", "Срочно низкий", mmolStr(g_set.uLowMg), "0.1");
  b += num("low", "Низкий", mmolStr(g_set.lowMg), "0.1");
  b += num("high", "Высокий", mmolStr(g_set.highMg), "0.1");
  b += num("uHigh", "Срочно высокий", mmolStr(g_set.uHighMg), "0.1");
  b += "</div>";
  b += ck("eUL", "Тревога «срочно низкий»", g_set.enULow);
  b += ck("eL", "Тревога «низкий»", g_set.enLow);
  b += ck("eH", "Тревога «высокий»", g_set.enHigh);
  b += ck("eUH", "Тревога «срочно высокий»", g_set.enUHigh);
  b += ck("eS", "Тревога «нет данных»", g_set.enStale);
  b += "<div class=grid>";
  b += num("stale", "Нет данных дольше, мин", String(g_set.staleMin));
  b += num("rep", "Повтор тревоги, мин", String(g_set.repeatMin));
  b += "</div>";

  b += "<h2>Звук и экран</h2><div class=grid>";
  b += num("vol", "Громкость днём, %", String(g_set.volume));
  b += num("volN", "Громкость ночью, %", String(g_set.volumeNight));
  b += num("brD", "Яркость днём, %", String(g_set.brightDay));
  b += num("brN", "Яркость ночью, %", String(g_set.brightNight));
  b += num("nS", "Ночь с (час)", String(g_set.nightStart));
  b += num("nE", "Ночь до (час)", String(g_set.nightEnd));
  b += "</div>";
  b += ck("flip", "Перевернуть экран", g_set.rotation == 3);
  b += num("tmap", "Калибровка касаний (0–3, если кнопки срабатывают не там)", String(g_set.touchMap));
  b += "<p><button class=pri type=submit>Сохранить</button></p></form>";

  b += "<h2>Прочее</h2><div class=row><a class=btn href='/wifi' onclick=\"return confirm('Сбросить Wi-Fi? "
       "Плата перезапустится в режим настройки.')\">Сменить Wi-Fi</a><a class=btn href='/reboot'>Перезагрузить</a></div>";
  b += "<p class=muted>Версия " FW_VERSION ". Это вспомогательный экран, основные тревоги — на телефоне.</p>";
  sendPage(b);
}

static void redirectHome(const char *msg) {
  String b = "<meta http-equiv=refresh content='1;url=/'><p>";
  b += msg;
  b += "</p>";
  sendPage(b);
}

static int argInt(const char *n, int def, int lo, int hi) {
  if (!s_srv.hasArg(n)) return def;
  return constrain(s_srv.arg(n).toInt(), lo, hi);
}

static void handleSave() {
  String ssid = s_srv.arg("ssid");
  ssid.trim();
  String wp = s_srv.arg("wpass");
  bool wifiChanged = false;
  if (ssid.length() && ssid != g_set.wifiSsid) { g_set.wifiSsid = ssid; wifiChanged = true; }
  if (wp.length()) { g_set.wifiPass = wp; wifiChanged = true; }
  String u = s_srv.arg("url");
  u.trim();
  g_set.nsUrl = u;
  String t = s_srv.arg("tok");
  t.trim();
  if (t.length()) g_set.nsToken = t;
  if (s_srv.hasArg("clrtok")) g_set.nsToken = "";
  g_set.useNsThresholds = s_srv.hasArg("useNs");
  g_set.uLowMg = constrain(mgFromArg(s_srv.arg("uLow"), g_set.uLowMg), 36, 120);
  g_set.lowMg = constrain(mgFromArg(s_srv.arg("low"), g_set.lowMg), 45, 150);
  g_set.highMg = constrain(mgFromArg(s_srv.arg("high"), g_set.highMg), 110, 350);
  g_set.uHighMg = constrain(mgFromArg(s_srv.arg("uHigh"), g_set.uHighMg), 130, 400);
  g_set.enULow = s_srv.hasArg("eUL");
  g_set.enLow = s_srv.hasArg("eL");
  g_set.enHigh = s_srv.hasArg("eH");
  g_set.enUHigh = s_srv.hasArg("eUH");
  g_set.enStale = s_srv.hasArg("eS");
  g_set.staleMin = argInt("stale", g_set.staleMin, 10, 120);
  g_set.repeatMin = argInt("rep", g_set.repeatMin, 1, 60);
  g_set.volume = argInt("vol", g_set.volume, 0, 100);
  g_set.volumeNight = argInt("volN", g_set.volumeNight, 0, 100);
  g_set.brightDay = argInt("brD", g_set.brightDay, 5, 100);
  g_set.brightNight = argInt("brN", g_set.brightNight, 1, 100);
  g_set.nightStart = argInt("nS", g_set.nightStart, 0, 23);
  g_set.nightEnd = argInt("nE", g_set.nightEnd, 0, 23);
  int rot = s_srv.hasArg("flip") ? 3 : 1;
  bool rotChanged = rot != g_set.rotation;
  g_set.rotation = rot;
  g_set.touchMap = argInt("tmap", g_set.touchMap, 0, 3);
  settingsSave();
  nsRequestRefresh();
  if (rotChanged || wifiChanged) {
    redirectHome("Сохранено, перезапуск…");
    delay(500);
    ESP.restart();
  }
  redirectHome("Сохранено");
}

void webBegin(bool portal) {
  if (s_started) return;
  s_started = true;
  if (!portal) {
    MDNS.begin("sakharok");
    MDNS.addService("http", "tcp", 80);
  }
  s_srv.on("/", HTTP_GET, handleRoot);
  s_srv.on("/save", HTTP_POST, handleSave);
  s_srv.on("/snooze", HTTP_GET, []() {
    int m = constrain(s_srv.arg("m").toInt(), 5, 240);
    if (g_alarm.kind != AK_NONE) alarmsSnooze(m);
    redirectHome("Готово");
  });
  s_srv.on("/test", HTTP_GET, []() {
    audioPlay(AK_LOW, 4000);
    redirectHome("Играет тестовый звук");
  });
  s_srv.on("/refresh", HTTP_GET, []() {
    nsRequestRefresh();
    redirectHome("Обновляю");
  });
  s_srv.on("/reboot", HTTP_GET, []() {
    redirectHome("Перезагрузка…");
    delay(500);
    ESP.restart();
  });
  s_srv.on("/wifi", HTTP_GET, []() {
    redirectHome("Wi-Fi сброшен, подключитесь к сети Sakharok-Setup");
    delay(500);
    g_set.wifiSsid = "";
    g_set.wifiPass = "";
    settingsSave();
    ESP.restart();
  });
  s_srv.onNotFound([]() {
    // в режиме настройки любые адреса ведут на страницу настройки (captive portal)
    if (g_portal) {
      s_srv.sendHeader("Location", "http://192.168.4.1/", true);
      s_srv.send(302, "text/plain", "");
    } else {
      s_srv.send(404, "text/plain", "404");
    }
  });
  s_srv.begin();
}

void webLoop() {
  if (s_started) s_srv.handleClient();
}
