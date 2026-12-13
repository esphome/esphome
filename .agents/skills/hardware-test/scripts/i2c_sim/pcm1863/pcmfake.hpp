#pragma once
// Fake TI PCM1863 audio ADC (page 0 register file) on an in-firmware I2C bus (esphome#23622).
// Every transaction goes into a journal {seq, t_us, kind, reg, bytes, result} that journal() prints on demand, and is
// also logged live as "PCMF #seq t=..us W@reg val". Writing 0xFE to REG 0x00 resets the file to the datasheet defaults.
// A scenario kept in RTC no-init memory survives esp_restart(): plain boot, pre-setup changes, or NACK transaction N.
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include "esp_attr.h"
#include "esp_system.h"
#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace pcmfake {
static const char *const TAG = "pcmf";
using esphome::i2c::ErrorCode;

static constexpr uint8_t ADDR = 0x4A;
static constexpr uint32_t MAGIC = 0x50434D31;

// Scenario: 0 plain, 1 pre-setup changes, 2 NACK transaction nack_at (1-based, counted from boot)
struct Noinit {
  uint32_t magic;
  uint32_t scenario;
  uint32_t nack_at;
};
RTC_NOINIT_ATTR inline Noinit ni;

inline uint32_t scenario() { return ni.magic == MAGIC ? ni.scenario : 0; }
inline uint32_t nack_at() { return ni.magic == MAGIC && ni.scenario == 2 ? ni.nack_at : 0; }
inline void reboot_into(uint32_t s, uint32_t n) {
  ni.magic = MAGIC;
  ni.scenario = s;
  ni.nack_at = n;
  ESP_LOGI(TAG, "REBOOT scenario=%" PRIu32 " nack_at=%" PRIu32, s, n);
  esphome::delay(200);
  esp_restart();
}

struct Entry {
  uint32_t seq, t_us;
  uint8_t reg, nbytes, nread, result;
  uint8_t bytes[4];
};
static constexpr size_t JMAX = 128;

struct Bus final : public esphome::i2c::I2CBus {
  uint8_t regs[256];
  uint8_t ptr{0};
  uint32_t seq{0}, writes{0}, reads{0}, nacks{0};
  Entry journal[JMAX];
  size_t jn{0};
  Bus() { this->reset(); }
  void reset() {
    // page 0 power-on defaults (SLAS831D): PGA 0 dB, input VIN1 + reserved bit 6, 24 bit I2S, power ctrl 0x70
    memset(this->regs, 0, sizeof(this->regs));
    this->regs[0x06] = 0x41;
    this->regs[0x07] = 0x41;
    this->regs[0x0B] = 0x44;
    this->regs[0x70] = 0x70;
  }
  ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out, size_t out_size) override {
    if (address != ADDR)
      return esphome::i2c::ERROR_NOT_ACKNOWLEDGED;
    const uint32_t s = ++this->seq;
    Entry e{};
    e.seq = s;
    e.t_us = esphome::micros();
    e.reg = size >= 1 ? data[0] : this->ptr;
    e.nbytes = size > 1 ? size - 1 : 0;
    e.nread = out_size;
    for (size_t i = 1; i < size && i <= 4; i++)
      e.bytes[i - 1] = data[i];
    ErrorCode rc = esphome::i2c::ERROR_OK;
    if (s == nack_at()) {
      rc = esphome::i2c::ERROR_NOT_ACKNOWLEDGED;
      this->nacks++;
    } else {
      if (size >= 1) {
        this->ptr = data[0];
        for (size_t i = 1; i < size; i++) {
          if (this->ptr == 0x00 && data[i] == 0xFE) {
            this->reset();
          } else {
            this->regs[this->ptr] = data[i];
          }
          this->writes++;
          this->ptr++;
        }
      }
      for (size_t i = 0; i < out_size; i++)
        out[i] = this->regs[this->ptr++];
      if (out_size)
        this->reads++;
    }
    e.result = rc;
    if (this->jn < JMAX)
      this->journal[this->jn++] = e;
    print(e);
    return rc;
  }
  static void print(const Entry &e) {
    char b[24] = "";
    int n = 0;
    for (int i = 0; i < e.nbytes && i < 4; i++)
      n += snprintf(b + n, sizeof(b) - n, " %02X", e.bytes[i]);
    ESP_LOGI(TAG, "PCMF #%" PRIu32 " t=%" PRIu32 "us %c@%02X%s%s%s", e.seq, e.t_us, e.nbytes ? 'W' : 'R', e.reg, b,
             e.nread ? " +read" : "", e.result ? " NACK" : "");
  }
};
inline Bus bus;

inline void dump(const char *label) {
  ESP_LOGI(TAG,
           "REGS %s 00=%02X 01=%02X 02=%02X 06=%02X 07=%02X 0B=%02X 70=%02X seq=%" PRIu32 " writes=%" PRIu32
           " reads=%" PRIu32 " nacks=%" PRIu32,
           label, bus.regs[0x00], bus.regs[0x01], bus.regs[0x02], bus.regs[0x06], bus.regs[0x07], bus.regs[0x0B],
           bus.regs[0x70], bus.seq, bus.writes, bus.reads, bus.nacks);
}

// Replays the journal (boot transactions included) for an API log subscriber
inline void journal() {
  ESP_LOGI(TAG, "JOURNAL begin n=%u scenario=%" PRIu32 " nack_at=%" PRIu32, (unsigned) bus.jn, scenario(), nack_at());
  for (size_t i = 0; i < bus.jn; i++) {
    Bus::print(bus.journal[i]);
    esphome::delay(2);
  }
  ESP_LOGI(TAG, "JOURNAL end");
}
}  // namespace pcmfake
