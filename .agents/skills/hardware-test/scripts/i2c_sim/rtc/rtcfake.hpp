#pragma once
// Fake BCD RTC chips on an in-firmware I2C bus (esphome#23379): DS1307, PCF8563, PCF85063(A), BM8563.
// Register file with auto-increment and wrap, frozen clock (no ticking), so reads return what was preloaded or
// written. tick() runs a scripted timeline that calls the real driver's read_time()/write_time() and prints
// CHECK <chip> <case> PASS|FAIL lines plus a SUMMARY. Bind each driver with rtcfake::bind() from on_boot.
#include <sys/time.h>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <ctime>
#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace rtcfake {
static const char *const TAG = "rtcfake";
using esphome::i2c::ErrorCode;

enum Kind : uint8_t { DS1307, PCF8563, PCF85063, BM8563 };
static const char *const KIND_NAMES[] = {"ds1307", "pcf8563", "pcf85063", "bm8563"};

struct Chip {
  Kind kind;
  uint8_t addr;
  uint8_t size;  // register file length, the address pointer wraps here
  uint8_t cal;   // first calendar register
  uint8_t regs[64]{};
  uint8_t ptr{0};
  uint64_t written{0};  // registers written since clear
  uint32_t txn{0};
  void (*read)(){nullptr};
  void (*write)(){nullptr};
  uint8_t pass{0}, fail{0};
};

struct Cal {
  uint16_t y;
  uint8_t mo, d, h, mi, s, dow;  // dow 1 = Sunday
  uint32_t epoch;
};
static constexpr Cal E0{2025, 6, 18, 8, 30, 45, 4, 1750235445};
static constexpr Cal E1{2026, 11, 28, 15, 42, 7, 7, 1795880527};
static constexpr Cal ES{2026, 11, 29, 10, 11, 12, 1, 1795947072};
static constexpr Cal E12{2026, 11, 28, 15, 20, 30, 7, 1795879230};
static constexpr Cal E12A{2026, 11, 28, 0, 20, 30, 7, 1795825230};
static constexpr Cal ECEN{2026, 3, 14, 9, 26, 53, 7, 1773480413};

inline uint8_t bcd(uint8_t v) { return ((v / 10) << 4) | (v % 10); }

struct Bus final : public esphome::i2c::I2CBus {
  Chip chips[4] = {
      {DS1307, 0x68, 64, 0x00}, {PCF8563, 0x51, 16, 0x02}, {PCF85063, 0x52, 18, 0x04}, {BM8563, 0x53, 16, 0x02}};
  bool verbose{true};
  Chip *find(uint8_t a) {
    for (auto &c : this->chips)
      if (c.addr == a)
        return &c;
    return nullptr;
  }
  ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out, size_t out_size) override {
    Chip *c = this->find(address);
    if (c == nullptr)
      return esphome::i2c::ERROR_NOT_ACKNOWLEDGED;
    c->txn++;
    char line[160];
    int n = 0;
    if (size >= 1) {
      c->ptr = data[0] % c->size;
      n += snprintf(line + n, sizeof(line) - n, "W@%02X", c->ptr);
      for (size_t i = 1; i < size; i++) {
        c->regs[c->ptr] = data[i];
        c->written |= 1ULL << c->ptr;
        if (n < 140)
          n += snprintf(line + n, sizeof(line) - n, " %02X", data[i]);
        c->ptr = (c->ptr + 1) % c->size;
      }
    }
    if (out_size > 0) {
      n += snprintf(line + n, sizeof(line) - n, "%sR@%02X x%u", n ? " " : "", c->ptr, (unsigned) out_size);
      for (size_t i = 0; i < out_size; i++) {
        out[i] = c->regs[c->ptr];
        c->ptr = (c->ptr + 1) % c->size;
      }
    }
    if (this->verbose)
      ESP_LOGD(TAG, "[%s] %s", KIND_NAMES[c->kind], line);
    return esphome::i2c::ERROR_OK;
  }
};
inline Bus bus;

struct Clock final : public esphome::time::RealTimeClock {
  void update() override {}
  void set(uint32_t epoch) { this->synchronize_epoch_(epoch); }
};
inline Clock clk;

inline void clear_clock() {
  struct timeval tv{.tv_sec = 0, .tv_usec = 0};
  settimeofday(&tv, nullptr);
}
inline uint32_t sys_now() { return (uint32_t) ::time(nullptr); }
inline const char *fmt(uint32_t e, char *buf) {
  time_t t = e;
  struct tm tm;
  gmtime_r(&t, &tm);
  strftime(buf, 24, "%Y-%m-%d %H:%M:%S", &tm);
  return buf;
}

inline void bind(int i, void (*read)(), void (*write)()) {
  bus.chips[i].read = read;
  bus.chips[i].write = write;
}

// The 7 calendar bytes in the chip's layout, 24-hour mode.
inline void encode(const Chip &c, const Cal &t, uint8_t *raw) {
  raw[0] = bcd(t.s);
  raw[1] = bcd(t.mi);
  raw[2] = bcd(t.h);
  if (c.kind == DS1307) {
    raw[3] = t.dow;  // 1-7, Sunday 1
    raw[4] = bcd(t.d);
  } else {
    raw[3] = bcd(t.d);
    raw[4] = t.dow - 1;  // 0-6, Sunday 0
  }
  raw[5] = bcd(t.mo);
  raw[6] = bcd(t.y % 100);
}
inline void preload(Chip &c, const Cal &t) { encode(c, t, &c.regs[c.cal]); }

inline void check(Chip &c, const char *name, bool ok, const char *detail) {
  if (ok)
    c.pass++;
  else
    c.fail++;
  ESP_LOGI(TAG, "CHECK %s %s %s %s", KIND_NAMES[c.kind], name, ok ? "PASS" : "FAIL", detail);
}

// Read with an invalid system clock, then check the clock was set to want (or stayed invalid when want is 0).
inline void read_expect(Chip &c, const char *name, uint32_t want) {
  clear_clock();
  c.read();
  uint32_t got = sys_now();
  char a[24], b[24], d[80];
  bool synced = got >= 1546300800;  // 2019
  bool ok = want == 0 ? !synced : (synced && got - want <= 1);
  snprintf(d, sizeof(d), "want %s got %s", want ? fmt(want, a) : "no sync", synced ? fmt(got, b) : "no sync");
  check(c, name, ok, d);
}

inline void dump(Chip &c, const char *what) {
  char line[200];
  int n = 0;
  for (int i = 0; i < c.size && n < 190; i++)
    n += snprintf(line + n, sizeof(line) - n, "%02X ", c.regs[i]);
  char w[80];
  int m = 0;
  for (int i = 0; i < c.size && m < 70; i++)
    if (c.written & (1ULL << i))
      m += snprintf(w + m, sizeof(w) - m, "%02X,", i);
  ESP_LOGI(TAG, "REGS %s %s: %s| written: %s", KIND_NAMES[c.kind], what, line, m ? w : "none");
}

// write_time() at E1, then compare the calendar bytes with mask applied to the chip's flag bits.
inline void write_expect(Chip &c, const char *name, const Cal &t) {
  clk.set(t.epoch);
  c.written = 0;
  c.write();
  uint8_t want[7];
  encode(c, t, want);
  char d[96];
  bool ok = memcmp(want, &c.regs[c.cal], 7) == 0;
  int n = snprintf(d, sizeof(d), "cal");
  for (int i = 0; i < 7; i++)
    n += snprintf(d + n, sizeof(d) - n, " %02X", c.regs[c.cal + i]);
  n += snprintf(d + n, sizeof(d) - n, " want");
  for (int i = 0; i < 7; i++)
    n += snprintf(d + n, sizeof(d) - n, " %02X", want[i]);
  check(c, name, ok, d);
  dump(c, name);
}

inline void reg_expect(Chip &c, const char *name, uint8_t reg, uint8_t want) {
  char d[48];
  snprintf(d, sizeof(d), "reg %02X = %02X want %02X", reg, c.regs[reg], want);
  check(c, name, c.regs[reg] == want, d);
}

// Control and alarm registers each chip should keep across write_time.
struct Keep {
  uint8_t reg, val;
};
static constexpr Keep DS_KEEP[] = {{0x07, 0x93}, {0x08, 0xA5}, {0x20, 0x5A}, {0x3F, 0xC3}};
static constexpr Keep PCF_KEEP[] = {{0x01, 0x12}, {0x09, 0x95}, {0x0A, 0x87}, {0x0B, 0x81},
                                    {0x0C, 0x83}, {0x0D, 0x83}, {0x0E, 0x82}, {0x0F, 0x3C}};
static constexpr Keep P63_KEEP[] = {{0x01, 0x07}, {0x02, 0x05}, {0x03, 0xA5}, {0x0B, 0x95}, {0x0C, 0x87},
                                    {0x0D, 0x81}, {0x0E, 0x83}, {0x0F, 0x86}, {0x10, 0x3C}, {0x11, 0x1B}};

inline void keep_list(const Chip &c, const Keep *&k, size_t &n) {
  switch (c.kind) {
    case DS1307:
      k = DS_KEEP;
      n = sizeof(DS_KEEP) / sizeof(Keep);
      break;
    case PCF85063:
      k = P63_KEEP;
      n = sizeof(P63_KEEP) / sizeof(Keep);
      break;
    default:
      k = PCF_KEEP;
      n = sizeof(PCF_KEEP) / sizeof(Keep);
      break;
  }
}

inline void run_chip(Chip &c) {
  ESP_LOGI(TAG, "==== %s at 0x%02X ====", KIND_NAMES[c.kind], c.addr);
  // Case 2: RTC as the time source at boot (system clock invalid).
  preload(c, E0);
  read_expect(c, "boot_sync", E0.epoch);
  // Case 1: write_time then read_time round trip.
  write_expect(c, "write_bcd", E1);
  clk.set(E1.epoch + 5000);
  c.read();
  {
    char a[24], b[24], d[64];
    uint32_t got = sys_now();
    snprintf(d, sizeof(d), "want %s got %s", fmt(E1.epoch, a), fmt(got, b));
    check(c, "read_back", got - E1.epoch <= 1, d);
  }
  // Case 3: Sunday.
  preload(c, ES);
  read_expect(c, "sunday", ES.epoch);
  // Case 4: chip specific.
  if (c.kind == DS1307) {
    preload(c, E12);
    c.regs[2] = 0x63;  // 12h | PM | 3
    read_expect(c, "h12_pm_0x63", E12.epoch);
    preload(c, E12A);
    c.regs[2] = 0x52;  // 12h | AM | 12
    read_expect(c, "h12_am_0x52", E12A.epoch);
    write_expect(c, "h12_write", E1);
    reg_expect(c, "h12_cleared", 0x02, 0x15);
  } else if (c.kind == PCF85063) {
    c.regs[0x00] = 0x03;  // 12_24 | CAP_SEL
    preload(c, E12);
    c.regs[0x06] = 0x23;  // PM | 3
    read_expect(c, "h12_pm_0x23", E12.epoch);
    preload(c, E12A);
    c.regs[0x06] = 0x12;  // AM | 12
    read_expect(c, "h12_am_0x12", E12A.epoch);
    write_expect(c, "h12_write", E1);
    reg_expect(c, "h12_ctrl1", 0x00, 0x01);
  } else {
    preload(c, ECEN);
    c.regs[0x07] |= 0x80;  // century bit
    clear_clock();
    c.read();
    char a[24], d[64];
    uint32_t got = sys_now();
    snprintf(d, sizeof(d), "century bit set, year 26: got %s", got >= 1546300800 ? fmt(got, a) : "no sync");
    ESP_LOGI(TAG, "INFO %s century %s", KIND_NAMES[c.kind], d);
  }
  // Case 5: halt/VL flags block the sync and are cleared by the write; control registers survive.
  const Keep *k;
  size_t nk;
  keep_list(c, k, nk);
  for (size_t i = 0; i < nk; i++)
    c.regs[k[i].reg] = k[i].val;
  preload(c, E0);
  if (c.kind == DS1307) {
    c.regs[0x00] |= 0x80;  // CH
    read_expect(c, "ch_blocks_sync", 0);
  } else if (c.kind == PCF85063) {
    c.regs[0x00] = 0x01;
    c.regs[0x04] |= 0x80;  // OS
    read_expect(c, "os_blocks_sync", 0);
  } else if (c.kind == PCF8563) {
    c.regs[0x00] = 0x28;  // STOP | TESTC
    read_expect(c, "stop_blocks_sync", 0);
    c.regs[0x00] = 0x08;
    c.regs[0x02] |= 0x80;  // VL
    read_expect(c, "vl_blocks_sync", 0);
    c.regs[0x00] = 0x28;
  } else {
    c.regs[0x02] |= 0x80;  // VL; the bm8563 driver has no VL check
    clear_clock();
    c.read();
    char a[24];
    uint32_t got = sys_now();
    ESP_LOGI(TAG, "INFO bm8563 vl_set read: %s", got >= 1546300800 ? fmt(got, a) : "no sync");
  }
  write_expect(c, "flag_write", E1);
  if (c.kind == DS1307) {
    reg_expect(c, "ch_cleared", 0x00, bcd(E1.s));
  } else if (c.kind == PCF85063) {
    reg_expect(c, "os_cleared", 0x04, bcd(E1.s));
    reg_expect(c, "ctrl1_kept", 0x00, 0x01);
  } else {
    reg_expect(c, "vl_cleared", 0x02, bcd(E1.s));
    if (c.kind == PCF8563)
      reg_expect(c, "stop_cleared_testc_kept", 0x00, 0x08);
  }
  for (size_t i = 0; i < nk; i++) {
    char name[24];
    snprintf(name, sizeof(name), "keep_%02X", k[i].reg);
    reg_expect(c, name, k[i].reg, k[i].val);
  }
  // Stale snapshot: a register changes after the last read (alarm flag set by the chip, or user code).
  preload(c, E0);
  clear_clock();
  c.read();
  uint8_t reg, val;
  if (c.kind == DS1307) {
    reg = 0x07;
    val = 0x10;  // user code switched SQW to 1 Hz
  } else if (c.kind == PCF85063) {
    reg = 0x01;
    val = c.regs[0x01] | 0x40;  // AF
  } else {
    reg = 0x01;
    val = c.regs[0x01] | 0x08;  // AF
  }
  c.regs[reg] = val;
  write_expect(c, "stale_write", E1);
  reg_expect(c, "stale_kept", reg, val);
  ESP_LOGI(TAG, "SUMMARY %s pass=%u fail=%u txn=%" PRIu32, KIND_NAMES[c.kind], c.pass, c.fail, c.txn);
}

inline uint32_t start_ms{0};
inline int next{0};
inline void tick(uint32_t now) {
  if (start_ms == 0)
    start_ms = now;
  if (next >= 4 || now - start_ms < 6000 + next * 1500)
    return;
  Chip &c = bus.chips[next++];
  if (c.read == nullptr) {
    ESP_LOGW(TAG, "%s not bound", KIND_NAMES[c.kind]);
    return;
  }
  run_chip(c);
  if (next == 4) {
    uint32_t p = 0, f = 0;
    for (auto &x : bus.chips) {
      p += x.pass;
      f += x.fail;
    }
    ESP_LOGI(TAG, "DONE pass=%" PRIu32 " fail=%" PRIu32, p, f);
  }
}
}  // namespace rtcfake
