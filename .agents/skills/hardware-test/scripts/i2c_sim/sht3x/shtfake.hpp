#pragma once
// Fake SHT3x sensors on an in-firmware I2C bus (esphome#23298).
// Models: soft reset busy window (NACK or ACK-and-drop), heater on/off, single-shot 0x2400 with a 15 ms
// conversion, serial/status reads with CRC8, 100 kHz wire time, disconnects (NACK all; a reconnect is a power
// cycle), heater-enable NACK. A scripted timeline then a random soak run from tick().
#include <cmath>
#include <cstring>
#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace shtfake {
static const char *const TAG = "shtfake";
using esphome::i2c::ErrorCode;

enum Pending : uint8_t { P_NONE, P_MEAS, P_SERIAL, P_STATUS };

struct Dev {
  uint8_t addr;
  bool heater_cfg;  // what the component is configured with
  esphome::Component *comp{nullptr};
  bool connected{true}, heater{false}, heater_fail{false}, nacked_down{false};
  uint32_t unseen{0};  // outages that no transaction saw: treated as a bus glitch, sensor state kept
  uint32_t reset_end_us{0};
  bool reset_valid{false};
  Pending pending{P_NONE};
  uint32_t meas_us{0};
  bool meas_heater{false};
  uint32_t last_reset_start_us{0};
  bool reset_seen{false};
  // stats
  uint32_t resets{0}, busy_hits{0}, meas_cmds{0}, meas_reads{0}, meas_heater_off{0}, pub{0}, pub_heater_off{0};
  uint32_t heater_on_cmds{0}, heater_nacks{0}, warn_sets{0}, warn_clears{0};
  bool warn{false};
  uint32_t warn_since{0}, max_warn_ms{0};
  int32_t min_gap_us{-1}, max_gap_us{-1};
  // since the last scripted (re)connect
  uint32_t reconnect_ms{0};
  int32_t recover_ms{-1};
  uint32_t phase_pub{0}, phase_pub_heater_off{0}, phase_resets{0};
};

struct Bus final : public esphome::i2c::I2CBus {
  Dev devs[2] = {{0x44, false}, {0x45, true}};
  uint32_t reset_us{1500};
  bool drop_mode{false};  // false: NACK during the reset window, true: ACK and lose the command
  bool verbose{true};

  Dev *find(uint8_t a) {
    for (auto &d : this->devs)
      if (d.addr == a)
        return &d;
    return nullptr;
  }
  static void wire(size_t bytes) { esphome::delayMicroseconds(bytes * 90 + 20); }
  static uint8_t crc(const uint8_t *p) { return esphome::crc8(p, 2, 0xFF, 0x31, true); }
  static void put_word(uint8_t *o, uint16_t w) {
    o[0] = w >> 8;
    o[1] = w & 0xFF;
    o[2] = crc(o);
  }

  ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out, size_t out_size) override {
    uint32_t start = esphome::micros();
    Dev *d = this->find(address);
    if (d == nullptr || !d->connected) {
      if (d != nullptr)
        d->nacked_down = true;
      wire(1);
      return esphome::i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    bool busy = d->reset_valid && (int32_t) (start - d->reset_end_us) < 0;
    if (size >= 2) {
      uint16_t cmd = (data[0] << 8) | data[1];
      if (d->reset_seen && cmd != 0x30A2) {
        int32_t gap = start - d->last_reset_start_us;
        d->reset_seen = false;
        if (d->min_gap_us < 0 || gap < d->min_gap_us)
          d->min_gap_us = gap;
        if (gap > d->max_gap_us)
          d->max_gap_us = gap;
        if (this->verbose)
          ESP_LOGI(TAG, "[%02X] reset -> %04X after %ld us%s", d->addr, cmd, (long) gap,
                   busy ? (this->drop_mode ? " BUSY(ACK, lost)" : " BUSY(NACK)") : "");
      }
      if (busy) {
        d->busy_hits++;
        if (!this->drop_mode) {
          wire(1);
          return esphome::i2c::ERROR_NOT_ACKNOWLEDGED;
        }
        wire(size);
        return esphome::i2c::ERROR_OK;  // ACKed, command ignored
      }
      if (cmd == 0x306D && d->heater_fail) {
        d->heater_nacks++;
        wire(2);
        if (this->verbose)
          ESP_LOGI(TAG, "[%02X] heater enable NACK (fault)", d->addr);
        return esphome::i2c::ERROR_NOT_ACKNOWLEDGED;
      }
      wire(size);
      switch (cmd) {
        case 0x30A2:
          d->resets++;
          d->phase_resets++;
          d->heater = false;
          d->pending = P_NONE;
          d->reset_valid = true;
          d->reset_end_us = esphome::micros() + this->reset_us;
          d->last_reset_start_us = esphome::micros();
          d->reset_seen = true;
          break;
        case 0x306D:
          d->heater = true;
          d->heater_on_cmds++;
          break;
        case 0x3066:
          d->heater = false;
          break;
        case 0x2400:
          d->pending = P_MEAS;
          d->meas_us = esphome::micros();
          d->meas_heater = d->heater;
          d->meas_cmds++;
          break;
        case 0x3780:
        case 0x3682:
          d->pending = P_SERIAL;
          break;
        case 0xF32D:
          d->pending = P_STATUS;
          break;
        default:
          break;
      }
      if (out_size == 0)
        return esphome::i2c::ERROR_OK;
    }
    // read phase
    if (busy) {
      wire(1);
      return esphome::i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    Pending p = d->pending;
    if (p == P_NONE || (p == P_MEAS && esphome::micros() - d->meas_us < 15000)) {
      wire(1);
      return esphome::i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    d->pending = P_NONE;
    wire(1 + out_size);
    uint8_t buf[6];
    if (p == P_MEAS) {
      float t = d->meas_heater ? 27.5f : 22.5f, h = d->meas_heater ? 40.0f : 45.0f;
      put_word(buf, (uint16_t) lroundf((t + 45.0f) / 175.0f * 65535.0f));
      put_word(buf + 3, (uint16_t) lroundf(h / 100.0f * 65535.0f));
      d->meas_reads++;
      if (d->heater_cfg && !d->meas_heater)
        d->meas_heater_off++;
    } else if (p == P_SERIAL) {
      put_word(buf, 0x1234);
      put_word(buf + 3, 0x5600 | d->addr);
    } else {
      put_word(buf, d->heater ? 0x2000 : 0x0000);
      put_word(buf + 3, 0);
    }
    memcpy(out, buf, out_size < 6 ? out_size : 6);
    return esphome::i2c::ERROR_OK;
  }
};
inline Bus bus;

inline void on_temp(int i, float t) {
  Dev &d = bus.devs[i];
  d.pub++;
  d.phase_pub++;
  bool hot = t > 25.0f;
  if (d.heater_cfg && !hot) {
    d.pub_heater_off++;
    d.phase_pub_heater_off++;
  }
  if (bus.verbose)
    ESP_LOGI(TAG, "[%02X] published %.2f%s", d.addr, t, (d.heater_cfg && !hot) ? " HEATER-OFF" : "");
}

inline void set_connected(Dev &d, bool c, uint32_t now) {
  if (c && !d.connected) {
    if (d.nacked_down) {
      d.heater = false;  // a reconnect the driver saw is a power cycle
      d.pending = P_NONE;
      d.reset_valid = false;
    } else {
      d.unseen++;
    }
    d.reconnect_ms = now;
    d.recover_ms = -1;
  }
  if (!c && d.connected)
    d.nacked_down = false;
  d.connected = c;
}

inline void phase_report(const char *name) {
  for (auto &d : bus.devs) {
    ESP_LOGI(TAG,
             "PHASE %s [%02X heater_cfg=%d] warn=%d recover_ms=%ld pub=%u pub_heater_off=%u resets=%u gap_us=%ld..%ld",
             name, d.addr, d.heater_cfg, d.warn, (long) d.recover_ms, d.phase_pub, d.phase_pub_heater_off,
             d.phase_resets, (long) d.min_gap_us, (long) d.max_gap_us);
    d.phase_pub = d.phase_pub_heater_off = d.phase_resets = 0;
    d.min_gap_us = d.max_gap_us = -1;
  }
}

inline void soak_report(uint32_t now, uint32_t episodes, uint32_t stuck) {
  for (auto &d : bus.devs) {
    // a warning still active counts toward the maximum
    const uint32_t max_warn = d.warn && now - d.warn_since > d.max_warn_ms ? now - d.warn_since : d.max_warn_ms;
    ESP_LOGI(TAG,
             "SOAK t=%us [%02X heater_cfg=%d] episodes=%u resets=%u busy=%u heater_nacks=%u meas_reads=%u "
             "meas_heater_off=%u pub=%u pub_heater_off=%u warn_sets=%u warn_clears=%u max_warn_ms=%u warn=%d stuck=%u "
             "unseen=%u",
             now / 1000, d.addr, d.heater_cfg, episodes, d.resets, d.busy_hits, d.heater_nacks, d.meas_reads,
             d.meas_heater_off, d.pub, d.pub_heater_off, d.warn_sets, d.warn_clears, max_warn, d.warn, stuck, d.unseen);
  }
}

// Scripted timeline, update_interval 2 s. Times in ms since boot.
struct Step {
  uint32_t at;
  int8_t conn;         // -1 keep, 0 disconnect, 1 connect
  int8_t hfail;        // -1 keep, 0/1 heater fault on 0x45
  int16_t reset_us;    // -1 keep
  int8_t drop;         // -1 keep
  const char *report;  // phase name to report before applying
};
static const Step STEPS[] = {
    {14000, 0, -1, 1500, 0, "A_normal"},      {20000, 1, -1, -1, -1, nullptr},
    {36000, 0, -1, -1, 1, "B_disc_nack1500"}, {42000, 1, -1, -1, -1, nullptr},
    {58000, 0, -1, -1, 0, "C_disc_drop1500"}, {60500, 1, 1, -1, -1, nullptr},
    {76000, -1, 0, -1, -1, "D_heaterfail"},   {92000, 0, -1, 1000, -1, "E_heater_ok_again"},
    {94500, 1, -1, -1, -1, nullptr},          {104000, 0, -1, 1900, -1, "W_1000"},
    {106500, 1, -1, -1, -1, nullptr},         {116000, 0, -1, 2500, -1, "W_1900"},
    {118500, 1, -1, -1, -1, nullptr},         {128000, 0, -1, 4000, -1, "W_2500"},
    {130500, 1, -1, -1, -1, nullptr},         {140000, -1, -1, 1500, -1, "W_4000"},
};
static constexpr uint32_t SOAK_START = 140000, SOAK_END = 140000 + 600000;

inline void tick(uint32_t now) {
  static size_t next = 0;
  static uint32_t soak_next = SOAK_START, soak_report_at = SOAK_START + 60000, episodes = 0, stuck = 0;
  static uint32_t disc_until = 0, hfail_until = 0;
  static bool soak_done = false;
  // warning tracking
  for (auto &d : bus.devs) {
    if (d.comp == nullptr)
      continue;
    bool w = d.comp->status_has_warning();
    if (w && !d.warn) {
      d.warn_sets++;
      d.warn_since = now;
    } else if (!w && d.warn) {
      d.warn_clears++;
      uint32_t dur = now - d.warn_since;
      if (dur > d.max_warn_ms)
        d.max_warn_ms = dur;
      if (d.recover_ms < 0)
        d.recover_ms = now - d.reconnect_ms;
    }
    d.warn = w;
  }
  while (next < sizeof(STEPS) / sizeof(STEPS[0]) && now >= STEPS[next].at) {
    const Step &s = STEPS[next++];
    if (s.report != nullptr)
      phase_report(s.report);
    if (s.reset_us >= 0)
      bus.reset_us = s.reset_us;
#ifdef SHTFAKE_RESET_US
    bus.reset_us = SHTFAKE_RESET_US;  // fixed window for every phase
#endif
    if (s.drop >= 0)
      bus.drop_mode = s.drop;
    if (s.hfail >= 0)
      bus.devs[1].heater_fail = s.hfail;
    if (s.conn >= 0)
      for (auto &d : bus.devs)
        set_connected(d, s.conn, now);
    ESP_LOGI(TAG, "STEP t=%u conn=%d hfail=%d reset_us=%u drop=%d", now, bus.devs[0].connected, bus.devs[1].heater_fail,
             bus.reset_us, bus.drop_mode);
  }
  if (now < SOAK_START || soak_done)
    return;
  if (now >= SOAK_END) {
    for (auto &d : bus.devs)
      set_connected(d, true, now);
    bus.devs[1].heater_fail = false;
    if (now >= SOAK_END + 20000) {
      soak_report(now, episodes, stuck);
      ESP_LOGI(TAG, "SOAK DONE");
      soak_done = true;
    }
    return;
  }
  if (bus.verbose) {
    bus.verbose = false;
    ESP_LOGI(TAG, "SOAK START");
  }
  if (disc_until && now >= disc_until) {
    disc_until = 0;
    for (auto &d : bus.devs)
      set_connected(d, true, now);
  }
  if (hfail_until && now >= hfail_until) {
    hfail_until = 0;
    bus.devs[1].heater_fail = false;
  }
  if (now >= soak_next && !disc_until && !hfail_until) {
    // A device still warning 12 s after its last fault cleared counts as stuck.
    for (auto &d : bus.devs)
      if (d.warn && now - d.reconnect_ms > 12000 && now - d.warn_since > 12000)
        stuck++;
    static uint32_t x = 0x2329823u;  // fixed seed: PR and dev get the same episodes
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    uint32_t r = x;
    episodes++;
    bus.drop_mode = r & 1;
    uint32_t len = 1000 + (r >> 8) % 7000;  // 1 to 8 s, up to 4 updates
    disc_until = now + len;
    for (auto &d : bus.devs)
      set_connected(d, false, now);
    if (((r >> 4) & 3) == 0) {
      bus.devs[1].heater_fail = true;
      hfail_until = disc_until + 1000 + (r >> 20) % 6000;
    }
    soak_next = now + 15000 + (r >> 12) % 25000;  // next episode 15 to 40 s later
  }
  if (now >= soak_report_at) {
    soak_report_at += 60000;
    soak_report(now, episodes, stuck);
  }
}
}  // namespace shtfake
