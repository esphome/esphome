#pragma once
// Fake touch/keypad hubs on an in-firmware I2C bus plus an RDM6300 frame source (esphome#22634).
// Register-file chips with an auto-increment pointer: MPR121 (0x5A, 0x5B, idle 0x5C), CAP1188 (0x29, idle 0x28),
// SX1509 keypad (0x3E), TTP229-LSF (0x57, raw 2-byte read). tick() walks a scripted press/release list and checks
// every tracked binary sensor's state and its state-change count after each step; lines: STEP, CHECK, SUMMARY, DONE.
#include <algorithm>
#include <cstdarg>
#include <cstring>
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace touchfake {
static const char *const TAG = "touchfake";
using esphome::i2c::ErrorCode;

enum Kind : uint8_t { K_MPR, K_CAP, K_SX, K_TTP };

struct Dev {
  uint8_t addr;
  Kind kind;
  uint8_t regs[256];
  uint8_t ptr{0};
  uint16_t ttp_raw{0};  // TTP229-LSF: big-endian bit-reversed touch word
  uint32_t reads_at[256];
  uint32_t writes_at[256];
  uint32_t xfers{0};
};

inline Dev devs[] = {
    {0x5A, K_MPR}, {0x5B, K_MPR}, {0x5C, K_MPR}, {0x29, K_CAP}, {0x28, K_CAP}, {0x3E, K_SX}, {0x57, K_TTP},
};
enum DevIdx { MA, MB, MC, CA, CB, SX, TT };

// snprintf append that never moves k past the end of buf, so a long diagnostic is cut, not overrun.
inline void appendf(char *buf, size_t size, size_t &k, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
inline void appendf(char *buf, size_t size, size_t &k, const char *fmt, ...) {
  if (k + 1 >= size)
    return;
  va_list ap;
  va_start(ap, fmt);
  int r = vsnprintf(buf + k, size - k, fmt, ap);
  va_end(ap);
  if (r > 0)
    k = std::min(k + (size_t) r, size - 1);
}

inline void reset_dev(Dev &d) {
  memset(d.regs, 0, sizeof(d.regs));
  memset(d.reads_at, 0, sizeof(d.reads_at));
  memset(d.writes_at, 0, sizeof(d.writes_at));
  if (d.kind == K_CAP) {
    d.regs[0xFD] = 0x50;
    d.regs[0xFE] = 0x5D;
    d.regs[0xFF] = 0x83;
  } else if (d.kind == K_SX) {
    d.regs[0x0E] = 0xFF;  // RegDirB
    d.regs[0x0F] = 0xFF;  // RegDirA
    d.regs[0x12] = 0xFF;  // RegInterruptMaskB
    d.regs[0x13] = 0xFF;  // RegInterruptMaskA
    d.regs[0x27] = 0xFF;  // RegKeyData1 (column), active low
    d.regs[0x28] = 0xFF;  // RegKeyData2 (row)
  }
}

struct Bus final : public esphome::i2c::I2CBus {
  Dev *find(uint8_t a) {
    for (auto &d : devs)
      if (d.addr == a)
        return &d;
    return nullptr;
  }
  ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out, size_t out_size) override {
    Dev *d = this->find(address);
    if (d == nullptr)
      return esphome::i2c::ERROR_NOT_ACKNOWLEDGED;
    d->xfers++;
    if (d->kind == K_TTP) {
      for (size_t i = 0; i < out_size; i++)
        out[i] = i == 0 ? d->ttp_raw >> 8 : (i == 1 ? d->ttp_raw & 0xFF : 0);
      return esphome::i2c::ERROR_OK;
    }
    if (size >= 1) {
      d->ptr = data[0];
      for (size_t i = 1; i < size; i++) {
        d->writes_at[d->ptr]++;
        d->regs[d->ptr++] = data[i];
      }
    }
    for (size_t i = 0; i < out_size; i++) {
      d->reads_at[d->ptr]++;
      out[i] = d->regs[d->ptr++];
    }
    return esphome::i2c::ERROR_OK;
  }
};
inline Bus bus;

// ---- tracked entities ----
enum Ent { E_MA0, E_MA3, E_MB1, E_C0, E_C7, E_K00, E_K11, E_T0, E_T9, E_RA, E_RB, E_N };
static const char *const ENT_NAMES[E_N] = {"mprA.ch0", "mprA.ch3", "mprB.ch1", "cap.ch0",   "cap.ch7",  "sx.r0c0",
                                           "sx.r1c1",  "ttp.ch0",  "ttp.ch9",  "rdm.cardA", "rdm.cardB"};
inline esphome::binary_sensor::BinarySensor *ents[E_N];
inline uint32_t changes[E_N], base_changes[E_N];
inline uint32_t keys_seen[256];
inline uint32_t tags_seen{0}, tag_a{0}, tag_b{0}, tag_other{0};
inline uint32_t checks_ok{0}, checks_bad{0};

inline void on_state(int e, bool x) {
  changes[e]++;
  ESP_LOGD(TAG, "STATE %s %s", ENT_NAMES[e], x ? "ON" : "OFF");
}
inline void on_key(uint8_t k) {
  keys_seen[k]++;
  ESP_LOGI(TAG, "ON_KEY '%c'", k);
}
inline void on_tag(uint32_t t) {
  tags_seen++;
  if (t == 7616525)
    tag_a++;
  else if (t == 4294967295UL)
    tag_b++;
  else
    tag_other++;
  ESP_LOGI(TAG, "ON_TAG %u", (unsigned) t);
}

inline void check(bool ok, const char *what) {
  if (ok)
    checks_ok++;
  else
    checks_bad++;
  ESP_LOGI(TAG, "CHECK %s %s", ok ? "OK " : "BAD", what);
}

// ---- inputs ----
inline uint16_t mpr_a{0}, mpr_b{0};
inline uint8_t cap{0};
inline int sx_row{-1}, sx_col{-1};
inline uint16_t ttp{0};

inline void apply() {
  devs[MA].regs[0] = mpr_a & 0xFF;
  devs[MA].regs[1] = mpr_a >> 8;
  devs[MB].regs[0] = mpr_b & 0xFF;
  devs[MB].regs[1] = mpr_b >> 8;
  devs[CA].regs[0x03] = cap;
  devs[SX].regs[0x27] = sx_col < 0 ? 0xFF : (uint8_t) ~(1 << sx_col);
  devs[SX].regs[0x28] = sx_row < 0 ? 0xFF : (uint8_t) ~(1 << sx_row);
  devs[TT].ttp_raw = esphome::reverse_bits(ttp);
}

// RDM6300 frame: STX, 10 ASCII hex (version + 4 id bytes), 2 ASCII hex XOR checksum, ETX
inline void frame(uint8_t *f, uint32_t id) {
  static const char HEX_CHARS[] = "0123456789ABCDEF";
  uint8_t b[6] = {0x01, (uint8_t) (id >> 24), (uint8_t) (id >> 16), (uint8_t) (id >> 8), (uint8_t) id, 0};
  b[5] = b[0] ^ b[1] ^ b[2] ^ b[3] ^ b[4];
  f[0] = 0x02;
  for (int i = 0; i < 6; i++) {
    f[1 + 2 * i] = HEX_CHARS[b[i] >> 4];
    f[2 + 2 * i] = HEX_CHARS[b[i] & 0xF];
  }
  f[13] = 0x03;
}

struct Step {
  const char *name;
  uint16_t ma, mb;
  uint8_t cap;
  int8_t row, col;
  uint16_t ttp;
  uint32_t rdm_tag;  // 0: none
  uint8_t rdm_n;
  uint16_t on_mask;     // entities expected ON after the step
  uint16_t delta_mask;  // entities expected to change exactly once (rdm: 2 per frame)
  uint8_t key;          // on_key expected once (0: none)
};
// clang-format off
static const Step STEPS[] = {
  {"idle",            0, 0, 0, -1, -1, 0, 0, 0, 0, 0, 0},
  {"mprA ch0 press",  1 << 0, 0, 0, -1, -1, 0, 0, 0, 1 << E_MA0, 1 << E_MA0, 0},
  {"mprA ch0 release",0, 0, 0, -1, -1, 0, 0, 0, 0, 1 << E_MA0, 0},
  {"mprA ch3 press",  1 << 3, 0, 0, -1, -1, 0, 0, 0, 1 << E_MA3, 1 << E_MA3, 0},
  {"mprA ch3 release",0, 0, 0, -1, -1, 0, 0, 0, 0, 1 << E_MA3, 0},
  {"mprB ch1 press",  0, 1 << 1, 0, -1, -1, 0, 0, 0, 1 << E_MB1, 1 << E_MB1, 0},
  {"mprB ch1 release",0, 0, 0, -1, -1, 0, 0, 0, 0, 1 << E_MB1, 0},
  {"cap ch0 press",   0, 0, 1 << 0, -1, -1, 0, 0, 0, 1 << E_C0, 1 << E_C0, 0},
  {"cap ch0 release", 0, 0, 0, -1, -1, 0, 0, 0, 0, 1 << E_C0, 0},
  {"cap ch7 press",   0, 0, 1 << 7, -1, -1, 0, 0, 0, 1 << E_C7, 1 << E_C7, 0},
  {"cap ch7 release", 0, 0, 0, -1, -1, 0, 0, 0, 0, 1 << E_C7, 0},
  {"sx r0c0 press",   0, 0, 0, 0, 0, 0, 0, 0, 1 << E_K00, 1 << E_K00, 'a'},
  {"sx r0c0 release", 0, 0, 0, -1, -1, 0, 0, 0, 0, 1 << E_K00, 0},
  {"sx r1c1 press",   0, 0, 0, 1, 1, 0, 0, 0, 1 << E_K11, 1 << E_K11, 'd'},
  {"sx r1c1 release", 0, 0, 0, -1, -1, 0, 0, 0, 0, 1 << E_K11, 0},
  {"ttp ch0 press",   0, 0, 0, -1, -1, 1 << 0, 0, 0, 1 << E_T0, 1 << E_T0, 0},
  {"ttp ch0 release", 0, 0, 0, -1, -1, 0, 0, 0, 0, 1 << E_T0, 0},
  {"ttp ch9 press",   0, 0, 0, -1, -1, 1 << 9, 0, 0, 1 << E_T9, 1 << E_T9, 0},
  {"ttp ch9 release", 0, 0, 0, -1, -1, 0, 0, 0, 0, 1 << E_T9, 0},
  // untracked channels and the other key: nothing tracked may move
  {"distractors",     (1 << 1) | (1 << 5) | (1 << 11), (1 << 0) | (1 << 3), (1 << 3) | (1 << 6), 0, 1, (1 << 1) | (1 << 15), 0, 0, 0, 0, 'b'},
  {"distractors off", 0, 0, 0, -1, -1, 0, 0, 0, 0, 0, 0},
  // several channels at once on every hub
  {"multi press",     (1 << 0) | (1 << 3), 1 << 1, (1 << 0) | (1 << 7), -1, -1, (1 << 0) | (1 << 9), 0, 0,
   (1 << E_MA0) | (1 << E_MA3) | (1 << E_MB1) | (1 << E_C0) | (1 << E_C7) | (1 << E_T0) | (1 << E_T9),
   (1 << E_MA0) | (1 << E_MA3) | (1 << E_MB1) | (1 << E_C0) | (1 << E_C7) | (1 << E_T0) | (1 << E_T9), 0},
  {"multi release",   0, 0, 0, -1, -1, 0, 0, 0, 0,
   (1 << E_MA0) | (1 << E_MA3) | (1 << E_MB1) | (1 << E_C0) | (1 << E_C7) | (1 << E_T0) | (1 << E_T9), 0},
  {"rdm cardA x3",    0, 0, 0, -1, -1, 0, 7616525, 3, 0, 1 << E_RA, 0},
  {"rdm unknown x2",  0, 0, 0, -1, -1, 0, 0x00ABCDEF, 2, 0, 0, 0},
  {"rdm cardB x1",    0, 0, 0, -1, -1, 0, 4294967295UL, 1, 0, 1 << E_RB, 0},
  {"rdm stopped",     0, 0, 0, -1, -1, 0, 0, 0, 0, 0, 0},
};
// clang-format on
static constexpr size_t N_STEPS = sizeof(STEPS) / sizeof(STEPS[0]);

inline int step_idx{-1};
inline uint32_t step_at{0};
inline bool done{false};
inline uint32_t keys_before[256];
inline uint32_t tags_before{0};
inline esphome::Component *hubs[7];
inline esphome::Component *rdm_idle{nullptr};
inline void (*inject_fn)(const uint8_t *, size_t){nullptr};

inline void boot_snapshot() {
  char buf[200];
  size_t k = 0;
  for (int e = 0; e < E_N; e++)
    appendf(buf, sizeof(buf), k, "%s=%s ", ENT_NAMES[e],
            !ents[e]->has_state() ? "none" : (ents[e]->state ? "ON" : "OFF"));
  ESP_LOGI(TAG, "BOOT %s", buf);
}

inline void dump_thresholds() {
  for (int i : {MA, MB, MC}) {
    Dev &d = devs[i];
    char buf[160];
    size_t k = 0;
    for (int ch = 0; ch < 12; ch++) {
      uint8_t t = 0x41 + 2 * ch, r = 0x42 + 2 * ch;
      if (d.writes_at[t] || d.writes_at[r])
        appendf(buf, sizeof(buf), k, "ch%d=%02X/%02X(w%u) ", ch, d.regs[t], d.regs[r],
                (unsigned) (d.writes_at[t] + d.writes_at[r]));
    }
    buf[k] = 0;
    ESP_LOGI(TAG, "THRESH %02X %s| ECR=%02X status_reads=%u gpio_reads=%u xfers=%u", d.addr, k ? buf : "none ",
             d.regs[0x5E], (unsigned) d.reads_at[0x00], (unsigned) d.reads_at[0x75], (unsigned) d.xfers);
  }
  auto has = [](int i, int ch, uint8_t t, uint8_t r) {
    Dev &d = devs[i];
    return d.writes_at[0x41 + 2 * ch] == 1 && d.writes_at[0x42 + 2 * ch] == 1 && d.regs[0x41 + 2 * ch] == t &&
           d.regs[0x42 + 2 * ch] == r;
  };
  auto count = [](int i) {
    int n = 0;
    for (int r = 0x41; r <= 0x58; r++)
      n += devs[i].writes_at[r] ? 1 : 0;
    return n;
  };
  check(has(MA, 0, 0x10, 0x08), "mprA ch0 thresholds 10/08 (inherited)");
  check(has(MA, 3, 0x20, 0x08), "mprA ch3 thresholds 20/08 (touch overridden, release inherited)");
  check(count(MA) == 4, "mprA only ch0+ch3 threshold registers written");
  check(has(MB, 1, 0x20, 0x10), "mprB ch1 thresholds 20/10 (inherited from mprB)");
  check(count(MB) == 2, "mprB only ch1 threshold registers written");
  check(count(MC) == 0, "mprC (no channels) no threshold registers written");
}

inline void begin_step() {
  const Step &s = STEPS[step_idx];
  mpr_a = s.ma;
  mpr_b = s.mb;
  cap = s.cap;
  sx_row = s.row;
  sx_col = s.col;
  ttp = s.ttp;
  memcpy(base_changes, changes, sizeof(changes));
  memcpy(keys_before, keys_seen, sizeof(keys_seen));
  tags_before = tags_seen;
  apply();
  ESP_LOGI(TAG, "STEP %d %s", step_idx, s.name);
  if (s.rdm_n && inject_fn != nullptr) {
    uint8_t f[14];
    frame(f, s.rdm_tag);
    for (int i = 0; i < s.rdm_n; i++)
      inject_fn(f, sizeof(f));
  }
}

inline void end_step() {
  const Step &s = STEPS[step_idx];
  bool ok = true;
  char buf[220];
  size_t k = 0;
  for (int e = 0; e < E_N; e++) {
    bool want_on = s.on_mask & (1 << e);
    uint32_t want_delta = (s.delta_mask & (1 << e)) ? ((e == E_RA || e == E_RB) ? 2u * s.rdm_n : 1u) : 0u;
    uint32_t delta = changes[e] - base_changes[e];
    bool st = ents[e]->has_state() && ents[e]->state;
    if (st != want_on || delta != want_delta) {
      ok = false;
      appendf(buf, sizeof(buf), k, "%s:%s/d%u(want %s/d%u) ", ENT_NAMES[e], st ? "ON" : "OFF", (unsigned) delta,
              want_on ? "ON" : "OFF", (unsigned) want_delta);
    }
  }
  for (int c = 1; c < 256; c++) {
    uint32_t d = keys_seen[c] - keys_before[c];
    if (d != (c == s.key ? 1u : 0u)) {
      ok = false;
      appendf(buf, sizeof(buf), k, "key'%c' d%u ", c, (unsigned) d);
    }
  }
  if (s.rdm_n && tags_seen - tags_before != s.rdm_n) {
    ok = false;
    appendf(buf, sizeof(buf), k, "on_tag d%u want %u ", (unsigned) (tags_seen - tags_before), s.rdm_n);
  }
  buf[k] = 0;
  char what[64];
  snprintf(what, sizeof(what), "step %d %s", step_idx, s.name);
  check(ok, what);
  if (!ok)
    ESP_LOGW(TAG, "  mismatch: %s", buf);
}

inline void tick(uint32_t now) {
  if (done || now < 4000)
    return;
  if (step_idx < 0) {
    boot_snapshot();
    dump_thresholds();
    for (int i = 0; i < 7; i++)
      if (hubs[i] != nullptr)
        check(!hubs[i]->is_failed(), "hub not failed");
    if (rdm_idle != nullptr)
      check(!rdm_idle->is_failed(), "idle rdm6300 not failed");
    step_idx = 0;
    step_at = now;
    begin_step();
    return;
  }
  if (now - step_at < 400)
    return;
  end_step();
  step_idx++;
  if ((size_t) step_idx >= N_STEPS) {
    done = true;
    for (int i : {MC, CB})
      ESP_LOGI(TAG, "IDLE %02X xfers=%u", devs[i].addr, (unsigned) devs[i].xfers);
    for (int i = 0; i < 7; i++)
      if (hubs[i] != nullptr)
        check(!hubs[i]->is_failed(), "hub not failed at end");
    ESP_LOGI(TAG, "SUMMARY ok=%u bad=%u tags=%u (A=%u B=%u other=%u)", (unsigned) checks_ok, (unsigned) checks_bad,
             (unsigned) tags_seen, (unsigned) tag_a, (unsigned) tag_b, (unsigned) tag_other);
    ESP_LOGI(TAG, "DONE");
    return;
  }
  step_at = now;
  begin_step();
}

inline void init() {
  for (auto &d : devs)
    reset_dev(d);
  apply();
}

}  // namespace touchfake
