// Звук тревог через усилитель NS4168 (I2S): BCLK=42, LRCLK=2, DATA=41
#include "app.h"
#include <ESP_I2S.h>

#define PIN_BCLK 42
#define PIN_WS 2
#define PIN_DOUT 41
#define SR 16000

static I2SClass s_i2s;
static volatile AlarmKind s_kind = AK_NONE;
static volatile uint32_t s_until = 0;
static volatile bool s_busy = false;
static volatile bool s_stop = false;
static TaskHandle_t s_task;

struct Note { uint16_t hz; uint16_t ms; };  // hz=0 — пауза

// Узоры звука для разных тревог (повторяются по кругу)
static const Note P_ULOW[] = {{1400, 120}, {0, 40}, {1900, 120}, {0, 40}, {1400, 120}, {0, 40}, {1900, 120}, {0, 400}};
static const Note P_LOW[] = {{1200, 200}, {0, 120}, {1200, 200}, {0, 700}};
static const Note P_UHIGH[] = {{700, 300}, {0, 100}, {900, 300}, {0, 600}};
static const Note P_HIGH[] = {{800, 250}, {0, 1200}};
static const Note P_STALE[] = {{1000, 120}, {0, 120}, {700, 160}, {0, 2500}};

static void pattern(AlarmKind k, const Note *&p, int &n) {
  switch (k) {
    case AK_ULOW: p = P_ULOW; n = sizeof P_ULOW / sizeof(Note); break;
    case AK_LOW: p = P_LOW; n = sizeof P_LOW / sizeof(Note); break;
    case AK_UHIGH: p = P_UHIGH; n = sizeof P_UHIGH / sizeof(Note); break;
    case AK_HIGH: p = P_HIGH; n = sizeof P_HIGH / sizeof(Note); break;
    default: p = P_STALE; n = sizeof P_STALE / sizeof(Note); break;
  }
}

static void writeTone(uint16_t hz, uint16_t ms, int vol) {
  static int16_t buf[256];
  int total = (int)((uint32_t)SR * ms / 1000);
  float amp = 32000.0f * vol / 100.0f;
  float ph = 0, step = hz ? 2.0f * PI * hz / SR : 0;
  int done = 0;
  while (done < total && !s_stop) {
    int cnt = min(256, total - done);
    for (int i = 0; i < cnt; i++) {
      if (!hz) { buf[i] = 0; continue; }
      // мягкая «квадратная» волна — громче синуса, но не режет
      float s = sinf(ph);
      s = s * 1.6f;
      if (s > 1) s = 1;
      if (s < -1) s = -1;
      // плавное начало/конец ноты, чтобы не щёлкало
      int pos = done + i;
      float env = 1.0f;
      int ramp = SR / 200;
      if (pos < ramp) env = (float)pos / ramp;
      else if (total - pos < ramp) env = (float)(total - pos) / ramp;
      buf[i] = (int16_t)(s * amp * env);
      ph += step;
      if (ph > 2 * PI) ph -= 2 * PI;
    }
    s_i2s.write((uint8_t *)buf, cnt * 2);
    done += cnt;
  }
}

static void audioTask(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    s_stop = false;
    s_busy = true;
    if (!s_i2s.begin(I2S_MODE_STD, SR, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) {
      s_busy = false;
      continue;
    }
    const Note *p;
    int n;
    pattern(s_kind, p, n);
    int vol = isNight() ? g_set.volumeNight : g_set.volume;
    while (!s_stop && (int32_t)(s_until - millis()) > 0) {
      for (int i = 0; i < n && !s_stop; i++) writeTone(p[i].hz, p[i].ms, vol);
    }
    writeTone(0, 50, 0);
    s_i2s.end();
    s_busy = false;
  }
}

void audioBegin() {
  s_i2s.setPins(PIN_BCLK, PIN_WS, PIN_DOUT);
  xTaskCreatePinnedToCore(audioTask, "audio", 4096, nullptr, 3, &s_task, 1);
}

void audioPlay(AlarmKind k, uint32_t maxMs) {
  if (!s_task) return;
  if (s_busy) {
    s_stop = true;
    for (int i = 0; i < 50 && s_busy; i++) delay(10);
  }
  s_kind = k;
  s_until = millis() + maxMs;
  s_busy = true;
  xTaskNotifyGive(s_task);
}

void audioStop() { s_stop = true; }
bool audioBusy() { return s_busy; }
