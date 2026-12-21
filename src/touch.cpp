// Сенсор AXS15231B: I2C 0x3B, SDA=4, SCL=8
#include "app.h"
#include <Wire.h>

#define TP_ADDR 0x3B
#define TP_SDA 4
#define TP_SCL 8

static bool s_ok = false;
uint8_t g_touchRaw[8];
uint32_t g_touchReads = 0, g_touchHits = 0;

bool touchBegin() {
  Wire.begin(TP_SDA, TP_SCL, 400000);
  Wire.beginTransmission(TP_ADDR);
  s_ok = Wire.endTransmission() == 0;
  return s_ok;
}

// Сырые координаты в «родной» портретной ориентации 320x480
static bool readRaw(int &x, int &y) {
  static const uint8_t cmd[11] = {0xb5, 0xab, 0xa5, 0x5a, 0x0, 0x0, 0x0, 0x8, 0x0, 0x0, 0x0};
  uint8_t d[8] = {0};
  Wire.beginTransmission(TP_ADDR);
  Wire.write(cmd, sizeof cmd);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom(TP_ADDR, 8) != 8) return false;
  for (int i = 0; i < 8; i++) d[i] = Wire.read();
  g_touchReads++;
  int num = d[1];
  if (num) { memcpy(g_touchRaw, d, 8); g_touchHits++; }
  if (num == 0 || num > 2) return false;
  x = ((d[2] & 0x0F) << 8) | d[3];
  y = ((d[4] & 0x0F) << 8) | d[5];
  if (x >= 320 || y >= 480) return false;
  return true;
}

bool touchRead(int &sx, int &sy) {
  int x, y;
  if (!readRaw(x, y)) return false;
  // Пересчёт в экранные координаты 480x320.
  // Базовый вариант для поворота 1; touchMap позволяет подобрать, если касания «зеркалят».
  int lx, ly;
  switch (g_set.touchMap & 3) {
    case 0: lx = y; ly = 319 - x; break;
    case 1: lx = 479 - y; ly = x; break;
    case 2: lx = y; ly = x; break;
    default: lx = 479 - y; ly = 319 - x; break;
  }
  if (g_set.rotation == 3) { lx = 479 - lx; ly = 319 - ly; }
  sx = lx;
  sy = ly;
  return true;
}
