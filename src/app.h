// Сахарок-дисплей: общие типы и состояние
#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#define FW_VERSION "0.2.1-rc2"

// ---------- Настройки (хранятся в NVS) ----------
struct Settings {
  String wifiSsid, wifiPass;  // домашний Wi-Fi
  String nsUrl;          // https://xxx.nightscout-...ru
  String nsToken;        // токен только для чтения (необязательно)
  bool useNsThresholds = true;  // брать пороги из Nightscout
  int uLowMg = 63, lowMg = 72, highMg = 180, uHighMg = 216;  // свои пороги, мг/дл
  bool enULow = true, enLow = true, enHigh = true, enUHigh = true, enStale = true;
  int staleMin = 20;     // через сколько минут без данных тревога
  int repeatMin = 5;     // повтор тревоги, мин
  int volume = 80;       // громкость днём, %
  int volumeNight = 60;  // громкость ночью, %
  int brightDay = 100, brightNight = 8;  // яркость, %
  int nightStart = 22, nightEnd = 7;     // часы ночного режима
  int rotation = 1;      // 1 или 3 (перевернуть экран)
  int touchMap = 0;      // 0..7 вариант пересчёта касаний
};
extern Settings g_set;
void settingsLoad();
void settingsSave();

// ---------- Данные Nightscout ----------
struct Reading {
  uint32_t t;    // unix, сек
  uint16_t sgv;  // мг/дл
  int8_t dir;    // 0..8, см. dirFromString
};
#define MAX_READINGS 400

struct NsData {
  Reading r[MAX_READINGS];
  int n = 0;                 // по возрастанию времени
  bool haveDs = false;
  uint32_t dsT = 0; // newest valid device status timestamp
  float iob = NAN, cob = NAN, reservoir = NAN;
  int pumpBat = -1, phoneBat = -1;
  uint32_t loopT = 0;        // время последней работы петли
  bool mmol = true;
  bool haveStatus = false;
  int thLow = 63, thTargetLow = 72, thTargetHigh = 180, thHigh = 216;  // из status.json, мг/дл
  uint32_t lastOkT = 0;      // последнее удачное обращение
  int lastHttp = 0;          // последний код ответа
  char err[80] = "";
};
extern NsData g_ns;
extern SemaphoreHandle_t g_nsMutex;
void nsInit();                // создать мьютекс (до всего остального)
void nsStart();               // запуск фоновой задачи опроса (после подключения Wi-Fi) (после старта Wi-Fi)
void nsRequestRefresh();      // обновить сейчас

// ---------- Время ----------
bool timeValid();
uint32_t nowSec();

// ---------- Тревоги ----------
enum AlarmKind : uint8_t { AK_NONE = 0, AK_STALE, AK_HIGH, AK_UHIGH, AK_LOW, AK_ULOW };
struct AlarmState {
  AlarmKind kind = AK_NONE;   // текущая (не учитывая отложенность)
  bool snoozed = false;
  uint32_t snoozeUntil = 0;
  bool ringing = false;
  uint16_t sgv = 0;
};
extern AlarmState g_alarm;
bool readingFresh(uint32_t now, uint32_t t);
uint32_t alarmSeconds();
void alarmsUpdate();
void alarmsSnooze(int minutes);
void alarmsSilence();         // заглушить текущий звонок без отложения
void alarmThresholds(int &uLow, int &low, int &high, int &uHigh);
const char *alarmTitle(AlarmKind k);

// ---------- Звук ----------
void audioBegin();
void audioPlay(AlarmKind k, uint32_t maxMs);
void audioStop();
bool audioBusy();

// ---------- Касания ----------
bool touchBegin();
bool touchRead(int &x, int &y);   // в координатах экрана (с учётом поворота)

// ---------- Экран ----------
void uiBegin();
void uiLoop();
void uiSetPortalInfo(bool active, const char *apName);
void uiWake();

// ---------- Веб ----------
const char *webPassword();  // пароль точки настройки и локального входа
void webBegin(bool portal);
void webLoop();
extern bool g_portal;

// ---------- Утилиты ----------
String fmtBg(int mg, bool mmol);
int dirFromString(const char *s);
bool isNight();

