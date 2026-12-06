#pragma once
// crc16/crc16be vectors and timing for esphome#23519 (CRC16 LUTs in PROGMEM on ESP8266).
// Prints "CRCV <input> <v0> ... <v18>" (hex) per input, the expected values come from crc16ref.py.
// Prints "CRCT <func> min=<cycles> med=<cycles> cpb100=<min cycles per byte x100>" over a 4 KB buffer.
#include "esphome/core/helpers.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
namespace crc16test {
using esphome::crc16;
using esphome::crc16be;

static constexpr int NV = 19;
inline uint16_t variant(int v, const uint8_t *d, uint16_t n) {
  switch (v) {
    case 0:
      return crc16(d, n);
    case 1:
      return crc16(d, n, 0x0000);
    case 2:
      return crc16(d, n, 0x1234);
    case 3:
      return crc16(d, n, 0xffff, 0xa001, true, false);
    case 4:
      return crc16(d, n, 0xffff, 0xa001, false, true);
    case 5:
      return crc16(d, n, 0xffff, 0xa001, true, true);
    case 6:
      return crc16(d, n, 0xffff, 0x8408);
    case 7:
      return crc16(d, n, 0x0000, 0x8408);
    case 8:
      return crc16(d, n, 0xffff, 0x8408, true, false);
    case 9:
      return crc16(d, n, 0xffff, 0x8408, false, true);
    case 10:
      return crc16(d, n, 0xffff, 0x8408, true, true);
    case 11:
      return crc16(d, n, 0x1d0f, 0x8408, true, true);
    case 12:
      return crc16be(d, n);
    case 13:
      return crc16be(d, n, 0xffff);
    case 14:
      return crc16be(d, n, 0x1d0f);
    case 15:
      return crc16be(d, n, 0x0000, 0x1021, true, false);
    case 16:
      return crc16be(d, n, 0x0000, 0x1021, false, true);
    case 17:
      return crc16be(d, n, 0x1d0f, 0x1021, true, true);
    default:
      return crc16be(d, n, 0x0000, 0x8005);  // bitwise path, control
  }
}

inline uint8_t *buf() {
  static uint8_t *b = nullptr;
  if (b == nullptr)
    b = static_cast<uint8_t *>(malloc(4100));
  return b;
}

inline void emit(const char *name, const uint8_t *d, uint16_t n) {
  char line[NV * 5 + 1];
  char *p = line;
  for (int v = 0; v < NV; v++)
    p += snprintf(p, 6, "%04X ", (unsigned) variant(v, d, n));
  line[NV * 5 - 1] = 0;
  ESP_LOGI("crc16t", "CRCV %s %s", name, line);
}

inline void vectors() {
  uint8_t *b = buf();
  if (b == nullptr)
    return;
  static const uint8_t IN_ONE[] = {0xA5};
  static const uint8_t IN_FOUR[] = {0xDE, 0xAD, 0xBE, 0xEF};
  emit("empty", IN_ONE, 0);
  emit("b1", IN_ONE, 1);
  emit("b4", IN_FOUR, 4);
  emit("check9", reinterpret_cast<const uint8_t *>("123456789"), 9);
  for (int i = 0; i < 256; i++)
    b[i] = i;
  emit("seq256", b, 256);
  for (int i = 0; i < 1100; i++)
    b[i] = (i * 7 + 3) & 0xFF;
  emit("pat3", b, 3);
  emit("pat7", b, 7);
  emit("pat255", b, 255);
  emit("pat257", b, 257);
  uint32_t x = 0x12345678;
  for (int i = 0; i < 1024; i++) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    b[i] = x & 0xFF;
  }
  emit("rand1k", b, 1024);
  emit("rand1k_off1", b + 1, 1021);
  // chained in two parts must equal one pass for the non-reflected-output variants
  uint16_t c = crc16(b, 500);
  c = crc16(b + 500, 524, c);
  uint16_t c2 = crc16be(b, 333);
  c2 = crc16be(b + 333, 691, c2);
  uint16_t c3 = crc16(b, 77, 0xffff, 0x8408);
  c3 = crc16(b + 77, 947, c3, 0x8408);
  ESP_LOGI("crc16t", "CRCC %04X %04X %04X", c, c2, c3);
}

inline uint32_t ccount() {
  uint32_t c;
  asm volatile("rsr %0, ccount" : "=r"(c));
  return c;
}

inline void timing() {
  uint8_t *b = buf();
  if (b == nullptr)
    return;
  for (int i = 0; i < 4096; i++)
    b[i] = (i * 31 + 7) & 0xFF;
  static const char *const NAMES[] = {"crc16_a001", "crc16_8408", "crc16be_1021", "crc16be_8005_bitwise"};
  static constexpr int ITER = 41;
  for (int f = 0; f < 4; f++) {
    uint32_t t[ITER];
    volatile uint16_t sink = 0;
    for (int i = 0; i < ITER; i++) {
      uint32_t s = ccount();
      switch (f) {
        case 0:
          sink = crc16(b, 4096);
          break;
        case 1:
          sink = crc16(b, 4096, 0xffff, 0x8408);
          break;
        case 2:
          sink = crc16be(b, 4096);
          break;
        default:
          sink = crc16be(b, 4096, 0, 0x8005);
          break;
      }
      t[i] = ccount() - s;
      yield();
    }
    std::sort(t, t + ITER);
    ESP_LOGI("crc16t", "CRCT %s min=%u med=%u cpb100=%u medcpb100=%u sink=%04X", NAMES[f], (unsigned) t[0],
             (unsigned) t[ITER / 2], (unsigned) (t[0] * 100ULL / 4096), (unsigned) (t[ITER / 2] * 100ULL / 4096),
             (unsigned) sink);
  }
}
}  // namespace crc16test
