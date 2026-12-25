#pragma once
// Fake SY6970 / TI BQ25896 battery chargers on an in-firmware I2C bus (esphome#23499).
// Register file REG00..REG14 (21 bytes) with an auto-increment pointer, read-only status/ADC registers
// (REG0B..REG13; writes are logged and dropped), self-clearing WD_RST (REG03 bit 6), REG14 part/rev.
// Every transaction is logged as "[name@addr] W@reg bytes" / "R@reg xN". tick() runs a scripted timeline that
// programs ADC codes, calls the hub's update() and prints the entity states as STATE lines.
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace syfake {
static const char *const TAG = "syfake";
using esphome::i2c::ErrorCode;

static constexpr uint8_t NREG = 0x15;
static constexpr uint8_t RO_FIRST = 0x0B, RO_LAST = 0x13;  // status + ADC registers, chip-owned

struct Chip {
  const char *name;
  uint8_t addr;
  uint8_t regs[NREG];
  uint8_t ptr{0};
  uint32_t reads{0}, writes{0}, ro_writes{0};
};

// Power-on defaults close to the datasheets; REG14 = REG_RST|ICO|PN[5:3]|TS|REV[1:0].
inline void defaults(Chip &c, uint8_t reg14) {
  static constexpr uint8_t D[NREG] = {0x08, 0x06, 0x1D, 0x3A, 0x20, 0x11, 0x5E, 0x9D, 0x03, 0x44, 0x93,
                                      0x00, 0x00, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  memcpy(c.regs, D, NREG);
  c.regs[0x14] = reg14;
}

struct Bus final : public esphome::i2c::I2CBus {
  // 0x6A SY6970 rev 00, 0x6B BQ25896 (PN 000, rev 10), 0x6C SY6970 rev 01 (dev's bits 1:0 check), 0x6D unknown PN 111
  Chip chips[4] = {{"sy6970", 0x6A}, {"bq25896", 0x6B}, {"sy6970r1", 0x6C}, {"pn111", 0x6D}};
  bool verbose{true};
  Bus() {
    defaults(chips[0], 0x08);  // PN 001, rev 00
    defaults(chips[1], 0x02);  // PN 000, rev 10
    defaults(chips[2], 0x09);  // PN 001, rev 01
    defaults(chips[3], 0x38);  // PN 111, rev 00
  }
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
    char line[200];
    int n = 0;
    if (size >= 1) {
      c->ptr = data[0] % NREG;
      n += snprintf(line + n, sizeof(line) - n, "W@%02X", c->ptr);
      for (size_t i = 1; i < size; i++) {
        uint8_t r = c->ptr;
        bool ro = r >= RO_FIRST && r <= RO_LAST;
        if (n < 170)
          n += snprintf(line + n, sizeof(line) - n, " %02X%s", data[i], ro ? "(ro)" : "");
        if (ro) {
          c->ro_writes++;
        } else if (r == 0x03) {
          c->regs[r] = data[i] & ~0x40;  // WD_RST self-clears
        } else if (r == 0x14) {
          c->regs[r] = (c->regs[r] & 0x7F) | (data[i] & 0x80);
        } else {
          c->regs[r] = data[i];
        }
        c->writes++;
        c->ptr = (c->ptr + 1) % NREG;
      }
    }
    if (out_size > 0) {
      n += snprintf(line + n, sizeof(line) - n, "%sR@%02X x%u", n ? " " : "", c->ptr, (unsigned) out_size);
      for (size_t i = 0; i < out_size; i++) {
        out[i] = c->regs[c->ptr];
        c->ptr = (c->ptr + 1) % NREG;
      }
      c->reads++;
    }
    if (this->verbose)
      ESP_LOGD(TAG, "[%s@%02X] %s", c->name, c->addr, line);
    return esphome::i2c::ERROR_OK;
  }
};
inline Bus bus;

inline void dump(const Chip &c, const char *what) {
  char line[100];
  int n = 0;
  for (int i = 0; i < NREG; i++)
    n += snprintf(line + n, sizeof(line) - n, "%02X ", c.regs[i]);
  ESP_LOGI(TAG, "REGS %s %s: %s", c.name, what, line);
}

// Datasheet decodes, for the expected values in the STEP lines.
inline float sysv_v(uint8_t r) { return (2304 + (r & 0x7F) * 20) / 1000.0f; }    // REG0F: 2.304 V + 20 mV
inline float vbusv_v(uint8_t r) { return (2600 + (r & 0x7F) * 100) / 1000.0f; }  // REG11: 2.6 V + 100 mV
inline float batv_v(uint8_t r) { return (2304 + (r & 0x7F) * 20) / 1000.0f; }    // REG0E: 2.304 V + 20 mV

struct Step {
  const char *label;
  uint8_t r0b, r0c, r0d, r0e, r0f, r11, r12;
};
// REG0B: VBUS_STAT[7:5] CHRG_STAT[4:3]; REG0C NTC[2:0]; REG0D VINDPM (FORCE bit 7, 2.6 V + 100 mV);
// REG0E BATV; REG0F SYSV; REG11 VBUS_GD bit 7 + VBUSV; REG12 ICHGR (50 mA)
static constexpr Step STEPS[] = {
    {"no_input", 0x00, 0x00, 0x12, 0x5A, 0x5C, 0x00, 0x00},             // VBUS_GD clear, VBUSV 0
    {"no_input_stale_code", 0x00, 0x00, 0x12, 0x5A, 0x5C, 0x0E, 0x00},  // VBUS_GD clear, stale code 14
    {"usb_sdp_charging", 0x30, 0x00, 0x12, 0x5A, 0x60, 0x9A, 0x0A},     // SDP, fast charge, 5.2 V
    {"dcp_precharge_warm", 0x68, 0x02, 0x92, 0x30, 0x40, 0x9B, 0x02},
    {"hvdcp_done_cold", 0x98, 0x05, 0x12, 0x69, 0x6A, 0xC6, 0x00},  // 9.0 V
    {"sysv_min_code", 0x30, 0x00, 0x12, 0x00, 0x00, 0x80, 0x00},    // SYSV 0x00 -> 2.304 V, VBUS 2.6 V with GD
    {"sysv_max_code", 0x30, 0x00, 0x12, 0x7F, 0x7F, 0xFF, 0x7F},    // SYSV 0x7F -> 4.844 V, VBUS 15.3 V
    {"sysv_bit7_set", 0x30, 0x00, 0x7F, 0x5A, 0xD0, 0x9A, 0x0A},    // reserved bit 7 set, code 0x50 -> 3.904 V
    {"otg_bus_gd_toggle_on", 0xE0, 0x06, 0x12, 0x5A, 0x5C, 0x9A, 0x00},
    {"bus_gd_toggle_off", 0x00, 0x00, 0x12, 0x5A, 0x5C, 0x1A, 0x00},  // same code, GD cleared
    {"bus_gd_toggle_on", 0x50, 0x00, 0x12, 0x5A, 0x5C, 0x9A, 0x00},
    {"sysv_ramp_1", 0x00, 0x00, 0x12, 0x5A, 0x50, 0x00, 0x00},
    {"sysv_ramp_2", 0x00, 0x00, 0x12, 0x5A, 0x55, 0x00, 0x00},
    {"sysv_ramp_3", 0x00, 0x00, 0x12, 0x5A, 0x5A, 0x00, 0x00},
    {"ntc_unknown_7", 0x30, 0x07, 0x12, 0x5A, 0x5C, 0x9A, 0x0A},
};
static constexpr int NSTEPS = sizeof(STEPS) / sizeof(Step);

inline void (*do_update)(){nullptr};
inline void (*do_report)(const char *label){nullptr};

inline void apply(Chip &c, const Step &s) {
  c.regs[0x0B] = s.r0b;
  c.regs[0x0C] = s.r0c;
  c.regs[0x0D] = s.r0d;
  c.regs[0x0E] = s.r0e;
  c.regs[0x0F] = s.r0f;
  c.regs[0x11] = s.r11;
  c.regs[0x12] = s.r12;
}

inline uint32_t start_ms{0};
inline int next{-1};
inline void tick(uint32_t now) {
  if (start_ms == 0) {
    start_ms = now;
    for (auto &c : bus.chips)
      dump(c, "after_setup");
  }
  if (next >= NSTEPS || now - start_ms < 4000 + (next + 1) * 700)
    return;
  if (next < 0) {
    next = 0;
    return;
  }
  const Step &s = STEPS[next++];
  for (auto &c : bus.chips)
    apply(c, s);
  ESP_LOGI(TAG,
           "STEP %s regs 0B=%02X 0C=%02X 0D=%02X 0E=%02X 0F=%02X 11=%02X 12=%02X | want sys=%.3f vbus=%.3f "
           "bat=%.3f",
           s.label, s.r0b, s.r0c, s.r0d, s.r0e, s.r0f, s.r11, s.r12, sysv_v(s.r0f),
           (s.r11 & 0x80) ? vbusv_v(s.r11) : 0.0f, batv_v(s.r0e));
  do_update();
  do_report(s.label);
  if (next == NSTEPS) {
    for (auto &c : bus.chips) {
      dump(c, "end");
      ESP_LOGI(TAG, "COUNT %s reads=%" PRIu32 " writes=%" PRIu32 " ro_writes=%" PRIu32, c.name, c.reads, c.writes,
               c.ro_writes);
    }
    ESP_LOGI(TAG, "DONE steps=%d", NSTEPS);
  }
}
}  // namespace syfake
