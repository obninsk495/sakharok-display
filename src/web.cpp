// Локальная панель Сахарка. Сеть и настройки сохраняются отдельными формами.
#include "app.h"
#include <WebServer.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <stdlib.h>
#include <errno.h>

static WebServer s_srv(80);
static bool s_started = false;
static char s_pin[9] = "";
static char s_csrf[33] = "";
static String s_auth;
static bool s_scanRequested = false;

const char *webPassword() {
  if (!s_pin[0]) {
    snprintf(s_pin, sizeof s_pin, "%08lu", (unsigned long)(esp_random() % 100000000UL));
    for (int i=0; i<4; ++i) snprintf(s_csrf+8*i, 9, "%08lx", (unsigned long)esp_random());
    String raw = String("admin:") + s_pin;
    unsigned char encoded[48] = {};
    size_t written = 0;
    if (mbedtls_base64_encode(encoded, sizeof encoded, &written, (const unsigned char*)raw.c_str(), raw.length()) == 0)
      s_auth = String("Basic ") + (const char*)encoded;
  }
  return s_pin;
}

static String esc(const String &s) {
  String o;
  for (char c : s) {
    if (c == '<') o += "&lt;";
    else if (c == '>') o += "&gt;";
    else if (c == '"') o += "&quot;";
    else if (c == '\'') o += "&#39;";
    else if (c == '&') o += "&amp;";
    else o += c;
  }
  return o;
}

static void headers() {
  s_srv.sendHeader("Cache-Control", "no-store");
  s_srv.sendHeader("X-Frame-Options", "DENY");
  s_srv.sendHeader("X-Content-Type-Options", "nosniff");
  s_srv.sendHeader("Referrer-Policy", "no-referrer");
}

static bool authorized(bool write = false) {
  webPassword();
  // Проверяем именно заголовок Basic, включая пароль. Старые версии
  // Arduino WebServer имеют известный обход встроенного authenticate().
  String got = s_srv.header("Authorization");
  unsigned diff = got.length() ^ s_auth.length();
  for (unsigned i=0; i<s_auth.length(); ++i)
    diff |= (unsigned char)s_auth[i] ^ (i<got.length() ? (unsigned char)got[i] : 0);
  headers();
  if (s_auth.length() == 0 || diff != 0) {
    s_srv.requestAuthentication(BASIC_AUTH, "Sakharok", "Open display info for the access code.");
    return false;
  }
  if (write && s_srv.arg("csrf") != s_csrf) {
    s_srv.send(403,"text/plain; charset=utf-8","Страница устарела. Откройте настройки заново.");
    return false;
  }
  return true;
}

static String csrf() { return String("<input type=hidden name=csrf value='") + s_csrf + "'>"; }
static String beginForm(const char* path) {
  return String("<form method=post action='") + path + "'>" + csrf();
}
static String action(const char* path, const char* label, const char* confirm = nullptr) {
  String b = beginForm(path);
  b += "<button type=submit";
  if (confirm) b += String(" onclick=\"return confirm('") + confirm + "')\"";
  return b + ">" + label + "</button></form>";
}

static String mmolStr(int mg) {
  char b[12];
  snprintf(b, sizeof b, "%.1f", mg / 18.0f);
  return b;
}

static bool intArg(const char* name, int lo, int hi, int &out) {
  if (!s_srv.hasArg(name)) return false;
  String v = s_srv.arg(name);
  if (!v.length()) return false;
  char *end;
  errno = 0;
  long n = strtol(v.c_str(), &end, 10);
  if (errno || *end || n<lo || n>hi) return false;
  out = (int)n;
  return true;
}
static bool mgArg(const char* name, int lo, int hi, int &out) {
  if (!s_srv.hasArg(name)) return false;
  String v=s_srv.arg(name); v.replace(",", ".");
  if (!v.length()) return false;
  char *end; errno=0;
  float f=strtof(v.c_str(), &end);
  if (errno || *end || !isfinite(f) || f<2 || f>23) return false;
  int mg=(int)lroundf(f*18.0f);
  if (mg<lo || mg>hi) return false;
  out=mg; return true;
}
static const char HEAD[] = R"HTML(<!doctype html><html lang="ru"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Сахарок · Настройки</title><style>
:root{color-scheme:dark;--bg:#08131f;--panel:#122334;--line:#294052;--txt:#e8f1f8;--dim:#a4b9cb;--mint:#73e8b8;--warn:#ffd17b;--red:#ff8989}
*{box-sizing:border-box}body{margin:0 auto;max-width:760px;padding:20px 16px 40px;background:var(--bg);color:var(--txt);font:16px/1.45 system-ui,sans-serif}
h1{font-size:28px;letter-spacing:-.7px;margin:0}h2{font-size:20px;margin:0 0 14px}p{margin:8px 0}.muted{color:var(--dim);font-size:14px}.warn{color:var(--warn)}.bad{color:var(--red)}
header{display:flex;justify-content:space-between;align-items:center;margin-bottom:16px;gap:12px}.ver{font-size:12px;color:var(--dim)}.card{background:var(--panel);border:1px solid var(--line);border-radius:18px;padding:17px;margin:12px 0}
.hero{font-size:56px;letter-spacing:-2px;line-height:1.15;font-weight:750;color:var(--mint);font-variant-numeric:tabular-nums}.hero.bad{color:var(--red);font-size:26px;letter-spacing:0}.hero.warn{color:var(--warn)}
.row{display:flex;align-items:center;flex-wrap:wrap;gap:8px}.grid{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:10px 12px}.grid>div{min-width:0}
label{display:block;color:var(--dim);font-size:14px;margin:10px 0 4px}input,select,button{font:inherit}input:not([type=checkbox]),select{width:100%;padding:11px 12px;border:1px solid var(--line);background:#091724;color:var(--txt);border-radius:10px;min-height:44px}
button,.btn{border:1px solid var(--line);border-radius:11px;background:#1a3549;color:var(--txt);min-height:44px;padding:10px 14px;text-decoration:none;cursor:pointer}button:disabled{opacity:.5;cursor:default}.primary{background:var(--mint);color:#08231e;font-weight:700;border-color:transparent}.save{width:100%;margin-top:16px}.danger{color:var(--red)}
.ck{display:flex;align-items:center;gap:9px;margin:8px 0}.ck input{width:22px;height:22px;accent-color:var(--mint);flex:none}.ck label{margin:0;color:var(--txt)}details summary{cursor:pointer;font-size:18px;font-weight:650}details[open] summary{margin-bottom:14px}
nav{display:flex;gap:8px;flex-wrap:wrap;margin-bottom:10px}nav a{font-size:14px;color:var(--mint)}.status{font-size:14px;border-top:1px solid var(--line);padding-top:10px;margin-top:12px;overflow-wrap:anywhere}
.password{display:flex;gap:8px}.password input{min-width:0}.password button{flex:none}.sub{padding:10px 0}.sub+.sub{border-top:1px solid var(--line)}.actions form{margin:0}
@media(max-width:350px){.grid{grid-template-columns:1fr}}
</style></head><body>)HTML";

static const char JS[] = R"HTML(<script>
(function(){
const $=id=>document.getElementById(id);
const token=$('scanToken').value;
let scanning=false;
function networkOptions(data){
 const sel=$('ssid'), old=sel.value, current=$('currentSSID').value;
 const options=[new Option('Введите вручную / скрытая сеть','manual')];
 const seen=new Set();
 if(current){options.unshift(new Option('Сохранённая: '+current,'s:'+current));seen.add(current);}
 for(const n of (data.networks||[]).sort((a,b)=>b.rssi-a.rssi)){
  if(!n.ssid||seen.has(n.ssid))continue;seen.add(n.ssid);
  const bars=n.rssi>=-60?'▂▄▆█':n.rssi>=-75?'▂▄▆':'▂▄';
  options.push(new Option(n.ssid+'  ·  '+bars+'  '+n.rssi+' dBm'+(n.open?' · открытая':''),'s:'+n.ssid));
 }
 sel.replaceChildren(...options);
 if(old==='manual' && !current && !$('manual').value && options.length>1)sel.value=options[1].value;
 else if(Array.from(sel.options).some(o=>o.value===old))sel.value=old;
 sel.dispatchEvent(new Event('change'));
}
function updateManual(){
 const manual=$('ssid').value==='manual';$('manualArea').hidden=!manual;$('manual').required=manual;
}
$('ssid').addEventListener('change',updateManual);updateManual();
async function request(path,opts){const r=await fetch(path,{cache:'no-store',...opts});if(!r.ok)throw Error('HTTP '+r.status);return r.json();}
async function poll(){
 if(scanning)return;scanning=true;$('scan').disabled=true;
 try{
  for(let i=0;i<30;i++){
   const d=await request('/networks');
   if(d.state==='done'){networkOptions(d);$('scanStatus').textContent=d.networks.length?'Найдено сетей: '+d.networks.length:'Сети не найдены. Проверьте 2,4 ГГц или введите имя вручную.';return;}
   if(d.state==='idle'||d.state==='error'){$('scanStatus').textContent='Нажмите «Найти сети» или введите имя вручную.';return;}
   $('scanStatus').textContent='Сканирование…';await new Promise(r=>setTimeout(r,700));
  }
  $('scanStatus').textContent='Поиск занял слишком много времени. Повторите.';
 }catch(e){$('scanStatus').textContent='Связь с дисплеем потеряна. Проверьте Wi-Fi.';}
 finally{scanning=false;$('scan').disabled=false;}
}
$('scan').onclick=async()=>{
 if(scanning)return;$('scan').disabled=true;
 try{await request('/scan',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({csrf:token})});await poll();}
 catch(e){$('scanStatus').textContent='Не удалось запустить поиск. Повторите.';$('scan').disabled=false;}
};
document.querySelectorAll('[data-show]').forEach(b=>b.onclick=()=>{const p=$(b.dataset.show);p.type=p.type==='password'?'text':'password';b.textContent=p.type==='password'?'Показать':'Скрыть';});
async function updateStatus(){
 try{
  const d=await request('/status');
  $('bg').textContent=d.bg||'Нет свежих данных';$('bg').className='hero '+d.level;
  $('age').textContent=d.age;$('net').textContent=d.network;$('ns').textContent=d.nightscout;$('clock').textContent=d.clock;
  $('alarm').textContent=d.alarm||'Нет активной тревоги';$('alarm').className=d.alarm?'warn':'muted';
  $('statusError').textContent='';
 }catch(e){$('bg').textContent='Связь потеряна';$('bg').className='hero bad';$('age').textContent='Данные не обновляются';$('net').textContent='Нет связи с дисплеем';$('ns').textContent='Nightscout: статус неизвестен';$('clock').textContent='Время: неизвестно';$('alarm').textContent='Тревоги: статус неизвестен';$('statusError').textContent='Проверьте телефон и соединение с дисплеем.';}
}
poll();updateStatus();setInterval(()=>{if(!document.hidden)updateStatus();},10000);
})();
</script>)HTML";

static void sendPage(const String &body, int code=200) {
  String p = HEAD; p += body; p += "</body></html>";
  s_srv.send(code, "text/html; charset=utf-8", p);
}
static void reply(const char *msg, int code=200) {
  sendPage(String("<div class=card><h2>Сахарок</h2><p>")+msg+"</p><p><a class=btn href='/'>Вернуться в настройки</a></p></div>",code);
}
static void rebootReply() {
  sendPage("<div class=card><h2>Сохранено. Перезапуск</h2><p>Подключитесь к домашней сети и откройте IP с экрана «Инфо». Код входа будет новым.</p><p>Если сеть не подключится, через 90 секунд появится Sakharok-Setup с новым паролем на дисплее.</p></div>");
  delay(250);
  ESP.restart();
}
static String ck(const char *name,const char *label,bool v) {
  return String("<div class=ck><input type=checkbox id='")+name+"' name='"+name+"'"+(v?" checked":"")+
         "><label for='"+name+"'>"+label+"</label></div>";
}
static String num(const char *name,const char *label,const String &v,const char *lo,const char *hi,const char *step="1") {
  return String("<div><label for='")+name+"'>"+label+"</label><input required type=number inputmode=decimal id='"+name+"' name='"+name+
         "' min='"+lo+"' max='"+hi+"' step='"+step+"' value='"+v+"'></div>";
}
static String password(const char* name,const char* label) {
  return String("<label for='")+name+"'>"+label+"</label><div class=password><input id='"+name+
    "' type=password name='"+name+"' autocomplete=off><button type=button data-show='"+name+"'>Показать</button></div>";
}
static bool startScan() {
  if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) return true;
  WiFi.scanDelete();
  s_scanRequested = true;
  int result=WiFi.scanNetworks(true);
  return result==WIFI_SCAN_RUNNING || result>=0;
}
static void jsonReply(JsonDocument &doc) {
  String out; serializeJson(doc,out);
  s_srv.send(200,"application/json; charset=utf-8",out);
}
static void handleNetworks() {
  if (!authorized()) return;
  JsonDocument doc;
  int n=WiFi.scanComplete();
  doc["state"]=n==WIFI_SCAN_RUNNING?"running":n>=0?"done":s_scanRequested?"error":"idle";
  JsonArray nets=doc["networks"].to<JsonArray>();
  for (int i=0; i<n && i<40; ++i) {
    String ssid=WiFi.SSID(i);
    if (!ssid.length()) continue;
    JsonObject item=nets.add<JsonObject>();
    item["ssid"]=ssid; item["rssi"]=WiFi.RSSI(i); item["open"]=WiFi.encryptionType(i)==WIFI_AUTH_OPEN;
  }
  jsonReply(doc);
}
static void handleStatus() {
  if (!authorized()) return;
  Reading last{0,0,0}; bool mmol=true; int count=0, http=0; String err;
  xSemaphoreTake(g_nsMutex,portMAX_DELAY);
  count=g_ns.n;
  if(count)last=g_ns.r[count-1];
  mmol=g_ns.mmol; http=g_ns.lastHttp; err=g_ns.err;
  xSemaphoreGive(g_nsMutex);
  uint32_t now=nowSec();
  bool fresh=count && readingFresh(now,last.t);
  int ul,lo,hi,uh; alarmThresholds(ul,lo,hi,uh);
  JsonDocument doc;
  doc["bg"]=fresh ? fmtBg(last.sgv,mmol)+(mmol?" ммоль/л":" мг/дл") : String("");
  doc["level"]=!fresh||last.sgv<=lo?"bad":last.sgv>=hi?"warn":"";
  String age = !timeValid() ? String("Время не синхронизировано") : !count ? String("Ожидание данных") : last.t>now ? String("Некорректное время замера") : String((now-last.t)/60)+" мин назад";
  doc["age"]=age;
  doc["network"]=WiFi.status()==WL_CONNECTED?String("Wi-Fi: ")+WiFi.SSID()+" · "+String(WiFi.RSSI())+" dBm":"Wi-Fi не подключён";
  doc["clock"]=timeValid()?"Часы синхронизированы":"Ожидание NTP";
  doc["nightscout"]=err.length()?err:http==200?String("Nightscout: HTTP 200"):String("Nightscout: ожидание ответа");
  String alarm;
  if(g_alarm.kind!=AK_NONE) {
    alarm=alarmTitle(g_alarm.kind);
    if(g_alarm.snoozed)alarm+=" (отложена)";
  }
  doc["alarm"]=alarm;
  jsonReply(doc);
}

static void handleRoot() {
  if (!authorized()) return;
  String b; b.reserve(15000);
  b += "<header><div><h1>Сахарок</h1><p class=muted>Управление дисплеем</p></div><div class=ver>v" FW_VERSION "</div></header>";
  b += "<nav><a href='#network'>Подключение</a><a href='#alerts'>Тревоги</a><a href='#screen'>Экран и звук</a></nav>";
  b += "<section class=card><div id=bg class='hero bad'>Загрузка…</div><div class=muted id=age></div><div class=status><div id=net></div><div id=ns></div><div id=clock></div><div id=alarm></div><div class=bad id=statusError></div></div><div class='row actions'>";
  b += action("/refresh","Обновить Nightscout");
  b += action("/test","Тест звука");
  b += "</div><p class=muted>Отложить текущую тревогу можно на самом дисплее. Основные тревоги остаются на телефоне.</p></section>";

  b += "<section class=card id=network><h2>Подключение</h2>";
  b += beginForm("/connection");
  b += "<input type=hidden id=scanToken value='"+String(s_csrf)+"'><input type=hidden id=currentSSID value='"+esc(g_set.wifiSsid)+"'>";
  b += "<label for=ssid>Домашний Wi-Fi · 2,4 ГГц</label><select id=ssid name=ssid required>";
  if (g_set.wifiSsid.length()) b+= "<option value='s:"+esc(g_set.wifiSsid)+"'>Сохранённая: "+esc(g_set.wifiSsid)+"</option>";
  int n=WiFi.scanComplete();
  for(int i=0;i<n&&i<40;++i) {
    String ssid=WiFi.SSID(i);
    if (!ssid.length() || ssid==g_set.wifiSsid) continue;
    b += "<option value='s:"+esc(ssid)+"'>"+esc(ssid)+" · "+String(WiFi.RSSI(i))+" dBm</option>";
  }
  b += "<option value=manual>Введите вручную / скрытая сеть</option></select>";
  b += "<div id=manualArea><label for=manual>Имя скрытой сети</label><input id=manual name=manual maxlength=32 autocomplete=off autocapitalize=off></div>";
  b += "<div class='row sub'><button type=button id=scan>Найти сети</button><span id=scanStatus class=muted></span></div>";
  b += password("wpass","Пароль Wi-Fi");
  b += ck("open","Сеть без пароля (очистить пароль)",false);
  b += "<p class=muted>Для сохранённой сети пустое поле сохраняет пароль. Для новой защищённой сети введите её пароль. Для открытой сети включите переключатель.</p>";
  b += "<div class=sub><label for=url>Адрес Nightscout</label><input id=url name=url required autocapitalize=off autocomplete=off placeholder='https://...' maxlength=240 value='"+esc(g_set.nsUrl)+"'>";
  b += password("tok",g_set.nsToken.length()?"Токен задан · пустое поле сохранит его при прежнем адресе":"Токен только для чтения (если нужен)");
  b += ck("clrtok","Удалить сохранённый токен",false);
  b += "</div><p class=muted>Изменения подключения требуют перезапуска. В случае ошибки сеть настройки появится снова.</p><button class='primary save'>Сохранить подключение</button></form></section>";

  b += "<details class=card id=alerts><summary>Тревоги и пороги</summary>";
  b += beginForm("/alerts");
  b += ck("useNs","Брать пороги из Nightscout",g_set.useNsThresholds);
  b += "<p class=muted>При недоступности корректных порогов Nightscout используются локальные. Все пороги в ммоль/л.</p><div class=grid>";
  b += num("uLow","Срочно низкий",mmolStr(g_set.uLowMg),"2","6.7","0.1");
  b += num("low","Низкий",mmolStr(g_set.lowMg),"2.5","8.3","0.1");
  b += num("high","Высокий",mmolStr(g_set.highMg),"6.1","19.4","0.1");
  b += num("uHigh","Срочно высокий",mmolStr(g_set.uHighMg),"7.2","22.2","0.1");
  b += "</div>";
  b += ck("eUL","Срочно низкий",g_set.enULow);
  b += ck("eL","Низкий",g_set.enLow);
  b += ck("eH","Высокий",g_set.enHigh);
  b += ck("eUH","Срочно высокий",g_set.enUHigh);
  b += ck("eS","Нет данных",g_set.enStale);
  b += "<div class=grid>";
  b += num("stale","Нет данных, мин",String(g_set.staleMin),"10","120");
  b += num("rep","Повтор, мин",String(g_set.repeatMin),"1","60");
  b += "</div><p class=warn>Меняйте пороги и отключайте тревоги только осознанно. Проверьте настройки на основном устройстве CGM.</p><button class='primary save' onclick=\"return confirm('Сохранить настройки тревог?')\">Сохранить тревоги</button></form></details>";

  b += "<details class=card id=screen><summary>Экран и звук</summary>";
  b += beginForm("/display");
  b += "<div class=grid>";
  b += num("vol","Громкость днём, %",String(g_set.volume),"0","100");
  b += num("volN","Громкость ночью, %",String(g_set.volumeNight),"0","100");
  b += num("brD","Яркость днём, %",String(g_set.brightDay),"5","100");
  b += num("brN","Яркость ночью, %",String(g_set.brightNight),"1","100");
  b += num("nS","Ночной режим с (час)",String(g_set.nightStart),"0","23");
  b += num("nE","Ночной режим до (час)",String(g_set.nightEnd),"0","23");
  b += "</div>";
  b += ck("flip","Перевернуть экран",g_set.rotation==3);
  b += num("tmap","Калибровка касаний (0–3)",String(g_set.touchMap),"0","3");
  b += "<button class='primary save' onclick=\"return confirm('Сохранить экран и звук?')\">Сохранить экран</button></form></details>";
  b += "<details class=card><summary>Обслуживание</summary><div class='row actions'>";
  b += action("/reboot","Перезагрузить","Перезагрузить дисплей?");
  b += action("/wifi","Сбросить Wi-Fi","Сбросить Wi-Fi и перезагрузить?");
  b += "</div><p class=muted>Код входа admin отображается на экране «Инфо» и меняется при перезапуске. Настройки доступны только в доверенной локальной сети. Не открывайте порт 80 в Интернет.</p></details>";
  b += "<p class=muted>Это вспомогательный дисплей. Основные тревоги — на телефоне.</p>";
  b += JS; sendPage(b);
}

static void handleConnection() {
  if (!authorized(true)) return;
  String selected=s_srv.arg("ssid");
  String ssid=selected=="manual"?s_srv.arg("manual"):selected.startsWith("s:")?selected.substring(2):String("");
  String wp=s_srv.arg("wpass");
  bool changed=ssid!=g_set.wifiSsid;
  if (!ssid.length() || ssid.length()>32) { reply("Выберите сеть или введите её имя (1–32 байта).",400);return; }
  if (s_srv.hasArg("open")) wp="";
  else if (!wp.length() && !changed) wp=g_set.wifiPass;
  else if (!wp.length()) { reply("Введите пароль новой сети или отметьте «Сеть без пароля».",400);return; }
  if (wp.length() && (wp.length()<8 || wp.length()>63)) { reply("Пароль WPA должен содержать 8–63 байта.",400);return; }
  String u=s_srv.arg("url");u.trim();
  // Схему приводим к нижнему регистру (iPhone любит писать «Https://»).
  int sch=u.indexOf("://");
  if (sch>0 && sch<=5) { String scheme=u.substring(0,sch); scheme.toLowerCase(); u=scheme+u.substring(sch); }
  if (!u.startsWith("http://") && !u.startsWith("https://")) u="https://"+u;
  while(u.endsWith("/"))u.remove(u.length()-1);
  int scheme=u.indexOf("://");
  String host=scheme>=0?u.substring(scheme+3):String("");
  int slash=host.indexOf('/'); if(slash>=0)host=host.substring(0,slash);
  bool valid=host.length() && u.length()<=240;
  for(char c:u) if ((unsigned char)c<=32 || c=='?' || c=='#' || c=='@' || c=='\\') valid=false;
  if (!valid){reply("Введите базовый адрес Nightscout без логина, токена, пробелов или параметров.",400);return;}
  String tok=s_srv.arg("tok");tok.trim();
  if(tok.length()>240){reply("Токен слишком длинный.",400);return;}
  if (s_srv.hasArg("clrtok"))tok="";
  else if(!tok.length() && u==g_set.nsUrl)tok=g_set.nsToken;
  // Не переносим токен автоматически на другой адрес.
  if (!changed && wp==g_set.wifiPass && u==g_set.nsUrl && tok==g_set.nsToken) { reply("Подключение не изменилось.");return; }
  g_set.wifiSsid=ssid;g_set.wifiPass=wp;g_set.nsUrl=u;g_set.nsToken=tok;
  settingsSave();rebootReply();
}
static void handleAlerts() {
  if (!authorized(true)) return;
  int ul,lo,hi,uh,stale,rep;
  if (!mgArg("uLow",36,121,ul)||!mgArg("low",45,150,lo)||!mgArg("high",109,350,hi)||!mgArg("uHigh",129,400,uh)||
      !(ul<lo&&lo<hi&&hi<uh)||!intArg("stale",10,120,stale)||!intArg("rep",1,60,rep)) {
    reply("Проверьте значения. Пороги должны строго возрастать, интервалы — быть в указанных пределах.",400);return;
  }
  g_set.useNsThresholds=s_srv.hasArg("useNs");
  g_set.uLowMg=ul;g_set.lowMg=lo;g_set.highMg=hi;g_set.uHighMg=uh;
  g_set.enULow=s_srv.hasArg("eUL");g_set.enLow=s_srv.hasArg("eL");g_set.enHigh=s_srv.hasArg("eH");g_set.enUHigh=s_srv.hasArg("eUH");g_set.enStale=s_srv.hasArg("eS");
  g_set.staleMin=stale;g_set.repeatMin=rep;
  settingsSave();reply("Настройки тревог сохранены.");
}
static void handleDisplay() {
  if (!authorized(true)) return;
  int v,vn,bd,bn,ns,ne,tm;
  if (!intArg("vol",0,100,v)||!intArg("volN",0,100,vn)||!intArg("brD",5,100,bd)||!intArg("brN",1,100,bn)||
      !intArg("nS",0,23,ns)||!intArg("nE",0,23,ne)||!intArg("tmap",0,3,tm)) {
    reply("Проверьте диапазоны чисел.",400);return;
  }
  int rotation=s_srv.hasArg("flip")?3:1;
  bool restart=rotation!=g_set.rotation;
  g_set.volume=v;g_set.volumeNight=vn;g_set.brightDay=bd;g_set.brightNight=bn;g_set.nightStart=ns;g_set.nightEnd=ne;g_set.touchMap=tm;g_set.rotation=rotation;
  settingsSave();
  if(restart){rebootReply();return;}
  reply("Настройки экрана сохранены.");
}

void webBegin(bool portal) {
  webPassword();
  if (!portal) {
    MDNS.end();
    if(MDNS.begin("sakharok")) MDNS.addService("http","tcp",80);
  }
  if (s_started) return;
  s_started=true;
  const char *names[]={"Authorization"};
  s_srv.collectHeaders(names,1);
  s_srv.on("/",HTTP_GET,handleRoot);
  s_srv.on("/status",HTTP_GET,handleStatus);
  s_srv.on("/networks",HTTP_GET,handleNetworks);
  s_srv.on("/scan",HTTP_POST,[](){
    if(!authorized(true))return;
    if(g_alarm.kind!=AK_NONE&&!g_portal) {s_srv.send(409,"application/json","{}");return;}
    bool ok=startScan();s_srv.send(ok?200:503,"application/json",ok?"{\"ok\":true}":"{\"ok\":false}");
  });
  s_srv.on("/connection",HTTP_POST,handleConnection);
  s_srv.on("/alerts",HTTP_POST,handleAlerts);
  s_srv.on("/display",HTTP_POST,handleDisplay);
  s_srv.on("/test",HTTP_POST,[](){
    if(!authorized(true))return;
    if(g_alarm.kind!=AK_NONE){reply("Тест недоступен во время тревоги.",409);return;}
    audioPlay(AK_LOW,4000);reply("Тест звука запущен на 4 секунды.");
  });
  s_srv.on("/refresh",HTTP_POST,[](){if(!authorized(true))return;nsRequestRefresh();reply("Запрошено обновление Nightscout.");});
  s_srv.on("/reboot",HTTP_POST,[](){if(!authorized(true))return;rebootReply();});
  s_srv.on("/wifi",HTTP_POST,[](){
    if(!authorized(true))return;
    g_set.wifiSsid="";g_set.wifiPass="";
    settingsSave();rebootReply();
  });
  // Только запросы обнаружения портала перенаправляем. Остальные неизвестные URL не выполняют действий.
  s_srv.onNotFound([](){
    if(g_portal && s_srv.method()==HTTP_GET && (s_srv.uri()=="/generate_204" || s_srv.uri()=="/hotspot-detect.html" || s_srv.uri()=="/connecttest.txt")){
      s_srv.sendHeader("Location","http://192.168.4.1/");
      s_srv.send(302,"text/plain","");
    } else s_srv.send(404,"text/plain","404");
  });
  s_srv.begin();
}
void webLoop(){if(s_started)s_srv.handleClient();}

