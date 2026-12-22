// Опрос Nightscout (только чтение)
#include "app.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>

NsData g_ns;
SemaphoreHandle_t g_nsMutex;
static volatile bool s_refresh = true;
static uint32_t s_lastStatusMs = 0;
static bool s_statusOk = false;
static String s_url, s_token; // неизменяемый снимок настроек на срок работы задачи

void nsRequestRefresh() { s_refresh = true; }

static String baseUrl() {
  String u = s_url;
  u.trim();
  while (u.endsWith("/")) u.remove(u.length() - 1);
  if (u.length() && !u.startsWith("http")) u = "https://" + u;
  return u;
}

static String withToken(String path) {
  if (s_token.length()) {
    path += (path.indexOf('?') >= 0) ? "&token=" : "?token=";
    static const char hex[] = "0123456789ABCDEF";
    for (unsigned char c : s_token) {
      if ((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~') path+=(char)c;
      else { path+='%';path+=hex[c>>4];path+=hex[c&15]; }
    }
  }
  return path;
}

static void setErr(int code, const char *msg) {
  xSemaphoreTake(g_nsMutex, portMAX_DELAY);
  g_ns.lastHttp = code;
  strlcpy(g_ns.err, msg, sizeof g_ns.err);
  xSemaphoreGive(g_nsMutex);
}

// Выполнить GET и разобрать JSON с фильтром
static int getJson(const String &path, JsonDocument &doc, JsonDocument &filter) {
  String url = baseUrl() + withToken(path);
  WiFiClientSecure sec;
  WiFiClient plain;
  HTTPClient http;
  http.setTimeout(15000);
  http.setConnectTimeout(10000);
  // Не пересылать токен на другой сервер по HTTP-редиректу.
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  bool ok;
  if (url.startsWith("https")) {
    sec.setInsecure();
    ok = http.begin(sec, url);
  } else {
    ok = http.begin(plain, url);
  }
  if (!ok) return -100;
  http.addHeader("Accept", "application/json");
  uint32_t t0 = millis();
  int code = http.GET();
  size_t bodyLen = 0;
  if (code == 200) {
    // Читаем ответ целиком (HTTPClient сам разбирает chunked и Content-Length), потом разбираем JSON.
    String body = http.getString();
    bodyLen = body.length();
    DeserializationError e = deserializeJson(doc, body, DeserializationOption::Filter(filter));
    if (e) {
      Serial.printf("[ns] json error: %s (body %u bytes)\n", e.c_str(), (unsigned)bodyLen);
      code = -200;
    }
  }
  Serial.printf("[ns] GET %s -> %d (%u bytes, %u ms, heap %u)\n", path.substring(0, 60).c_str(), code,
                (unsigned)bodyLen, (unsigned)(millis() - t0), (unsigned)ESP.getFreeHeap());
  http.end();
  return code;
}

static int64_t daysFromCivil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int64_t)doe - 719468;
}

// "2026-12-21T08:01:02.123Z" -> unix
static uint32_t parseIso(const char *s) {
  if (!s || strlen(s)<19) return 0;
  int Y, M, D, h, m, sec;
  if (sscanf(s, "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &sec) != 6) return 0;
  if(Y<2020 || Y>2100 || M<1 || M>12 || D<1 || D>31 || h<0 || h>23 || m<0 || m>59 || sec<0 || sec>59) return 0;
  int64_t t = daysFromCivil(Y, M, D) * 86400 + h * 3600 + m * 60 + sec;
  // смещение вида +03:00
  const char *p = strchr(s + 19, '+');
  const char *q = strchr(s + 19, '-');
  const char *z = p ? p : q;
  if (z) {
    int oh = 0, om = 0;
    if (sscanf(z + 1, "%d:%d", &oh, &om) >= 1) {
      int off = oh * 3600 + om * 60;
      t += (z == q) ? off : -off;
    }
  }
  return (uint32_t)t;
}

static void fetchStatus() {
  JsonDocument filter;
  filter["settings"]["units"] = true;
  filter["settings"]["thresholds"] = true;
  JsonDocument doc;
  int code = getJson("/api/v1/status.json", doc, filter);
  if (code != 200) return;
  const char *units = doc["settings"]["units"] | "mmol";
  JsonObject th = doc["settings"]["thresholds"];
  xSemaphoreTake(g_nsMutex, portMAX_DELAY);
  g_ns.mmol = strncmp(units, "mmol", 4) == 0;
  // Nightscout API v1 передаёт пороги в мг/дл, независимо от units.
  int ul=th["bgLow"] | 0, lo=th["bgTargetBottom"] | 0;
  int hi=th["bgTargetTop"] | 0, uh=th["bgHigh"] | 0;
  g_ns.haveStatus = ul>=20 && ul<lo && lo<hi && hi<uh && uh<=600;
  if(g_ns.haveStatus) {
    g_ns.thLow=ul;g_ns.thTargetLow=lo;g_ns.thTargetHigh=hi;g_ns.thHigh=uh;
  }
  xSemaphoreGive(g_nsMutex);
  s_statusOk = true;
}

static bool fetchEntries() {
  String path = "/api/v1/entries/sgv.json?count=";
  if (timeValid()) {
    uint64_t from = (uint64_t)(nowSec() - 3 * 3600 - 600) * 1000ULL;
    path += "350&find%5Bdate%5D%5B%24gte%5D=" + String((unsigned long long)from);
  } else {
    path += "40";
  }
  JsonDocument filter;
  filter[0]["sgv"] = true;
  filter[0]["date"] = true;
  filter[0]["direction"] = true;
  JsonDocument doc;
  int code = getJson(path, doc, filter);
  if (code != 200) {
    char b[80];
    if (code == 401) snprintf(b, sizeof b, "Nightscout: нет доступа (401), проверьте токен");
    else if (code < 0) snprintf(b, sizeof b, "Nightscout недоступен (%d)", code);
    else snprintf(b, sizeof b, "Nightscout: ошибка %d", code);
    setErr(code, b);
    return false;
  }
  static Reading tmp[MAX_READINGS];
  int n = 0;
  for (JsonObject e : doc.as<JsonArray>()) {
    if (n >= MAX_READINGS) break;
    int sgv = e["sgv"] | 0;
    uint64_t d = e["date"] | 0ULL;
    if (sgv < 20 || sgv > 600 || d == 0) continue;
    tmp[n].t = (uint32_t)(d / 1000ULL);
    tmp[n].sgv = sgv;
    tmp[n].dir = dirFromString(e["direction"] | "");
    n++;
  }
  // сортировка по возрастанию времени (NS отдаёт по убыванию)
  std::sort(tmp, tmp + n, [](const Reading &a, const Reading &b) { return a.t < b.t; });
  // убрать дубликаты по времени
  int m = 0;
  for (int i = 0; i < n; i++) {
    if (m && tmp[m - 1].t == tmp[i].t) { tmp[m - 1] = tmp[i]; continue; }
    tmp[m++] = tmp[i];
  }
  if (m > 0)
    Serial.printf("[ns] %d readings, last sgv %d at %u (now %u, age %d s)\n", m, tmp[m - 1].sgv,
                  (unsigned)tmp[m - 1].t, (unsigned)nowSec(), (int)(nowSec() - tmp[m - 1].t));
  else
    Serial.println("[ns] 0 readings");
  xSemaphoreTake(g_nsMutex, portMAX_DELAY);
  if (m > 0) {
    memcpy(g_ns.r, tmp, sizeof(Reading) * m);
  }
  g_ns.n = m;
  g_ns.lastOkT = nowSec();
  g_ns.lastHttp = 200;
  if (m==0) strlcpy(g_ns.err,"Nightscout: нет измерений",sizeof g_ns.err);
  else g_ns.err[0] = 0;
  if(m==0)g_ns.haveDs=false;
  xSemaphoreGive(g_nsMutex);
  return m>0;
}

static void fetchDeviceStatus() {
  JsonDocument filter;
  filter[0]["openaps"]["iob"]["iob"] = true;
  filter[0]["openaps"]["iob"]["time"] = true;
  filter[0]["openaps"]["iob"]["timestamp"] = true;
  filter[0]["openaps"]["suggested"]["COB"] = true;
  filter[0]["openaps"]["suggested"]["timestamp"] = true;
  filter[0]["openaps"]["enacted"]["COB"] = true;
  filter[0]["pump"]["reservoir"] = true;
  filter[0]["pump"]["battery"]["percent"] = true;
  filter[0]["uploaderBattery"] = true;
  filter[0]["uploader"]["battery"] = true;
  filter[0]["created_at"] = true;
  JsonDocument doc;
  int code = getJson("/api/v1/devicestatus.json?count=5", doc, filter);
  if (code != 200) {
    xSemaphoreTake(g_nsMutex,portMAX_DELAY);g_ns.haveDs=false;xSemaphoreGive(g_nsMutex);
    return;
  }
  float iob = NAN, cob = NAN, res = NAN;
  int pb = -1, ub = -1;
  uint32_t lt = 0;
  uint32_t now=nowSec();
  bool hasRecent=false;
  uint32_t latestDs=0;
  for (JsonObject d : doc.as<JsonArray>()) {
    uint32_t stamp=parseIso(d["created_at"] | (const char*)nullptr);
    if(!timeValid() || !stamp || stamp>now || now-stamp>=900)continue;
    hasRecent=true;
    if(stamp>latestDs)latestDs=stamp;
    JsonObject oa = d["openaps"];
    if (!oa.isNull()) {
      if (isnan(iob) && !oa["iob"]["iob"].isNull()) {
        iob = oa["iob"]["iob"].as<float>();
        uint32_t t = parseIso(oa["iob"]["time"] | (const char *)nullptr);
        if (!t) t = parseIso(oa["iob"]["timestamp"] | (const char *)nullptr);
        if (!t) t = parseIso(d["created_at"] | (const char *)nullptr);
        if (t > lt) lt = t;
      }
      if (isnan(cob)) {
        if (!oa["suggested"]["COB"].isNull()) cob = oa["suggested"]["COB"].as<float>();
        else if (!oa["enacted"]["COB"].isNull()) cob = oa["enacted"]["COB"].as<float>();
      }
      uint32_t st = parseIso(oa["suggested"]["timestamp"] | (const char *)nullptr);
      if (st > lt) lt = st;
    }
    if (isnan(res) && !d["pump"]["reservoir"].isNull()) res = d["pump"]["reservoir"].as<float>();
    if (pb < 0 && !d["pump"]["battery"]["percent"].isNull()) pb = d["pump"]["battery"]["percent"].as<int>();
    if (ub < 0) {
      if (!d["uploaderBattery"].isNull()) ub = d["uploaderBattery"].as<int>();
      else if (!d["uploader"]["battery"].isNull()) ub = d["uploader"]["battery"].as<int>();
    }
  }
  xSemaphoreTake(g_nsMutex, portMAX_DELAY);
  g_ns.haveDs = hasRecent;
  g_ns.dsT = latestDs;
  g_ns.iob = iob;
  g_ns.cob = cob;
  g_ns.reservoir = res;
  g_ns.pumpBat = pb;
  g_ns.phoneBat = ub;
  g_ns.loopT = lt && lt<=now ? lt : 0;
  xSemaphoreGive(g_nsMutex);
}

static void nsTask(void *) {
  uint32_t lastFetch = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(500));
    if (WiFi.status() != WL_CONNECTED) continue;
    if (s_url.length() == 0) {
      setErr(0, "Не задан адрес Nightscout");
      continue;
    }
    uint32_t ms = millis();
    // следующее значение ждём через ~5 мин после последнего, но опрашиваем не реже раза в минуту
    bool due = s_refresh || lastFetch == 0 || ms - lastFetch >= 60000;
    if (!due) continue;
    s_refresh = false;
    lastFetch = ms;
    if (!s_statusOk || ms - s_lastStatusMs > 3600000UL) {
      s_lastStatusMs = ms;
      fetchStatus();
    }
    if (fetchEntries()) fetchDeviceStatus();
  }
}

void nsInit() { g_nsMutex = xSemaphoreCreateMutex(); }

void nsStart() {
  static bool started=false;
  static uint32_t attempted=0;
  if(started || (attempted && millis()-attempted<5000))return;
  attempted=millis();
  s_url=g_set.nsUrl;
  s_token=g_set.nsToken;
  started=xTaskCreatePinnedToCore(nsTask,"ns",12288,nullptr,1,nullptr,1)==pdPASS;
  if(!started)setErr(-101,"Не запущена задача Nightscout");
}
