// LengthFrameReader A/B harness (esphome#23337). Plays frcases.h step by step into the components' virtual_uarts
// (one step per read: the next step waits until the component has read the last one), and runs two device models
// on on_tx: a Tuya MCU (handshake answers, held while a tuya case runs) and a CN105 heat pump whose answers cycle
// through byte-level mangling modes. Every step and answer is logged, so serial logs diff between builds.
#pragma once
#include <array>
#include <cstring>
#include <deque>
#include <span>
#include <vector>
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/components/virtual_uart/virtual_uart.h"

namespace fr {
static const char *const TAG = "frsim";
using VU = esphome::virtual_uart::VirtualUART<512>;
using Bytes = std::vector<uint8_t>;
struct Q {
  Bytes b;
  uint32_t wait;
};

inline void log_hex(const char *what, const uint8_t *d, size_t n) {
  char hex[3 * 48 + 8];
  esphome::format_hex_pretty_to(hex, sizeof(hex), d, n > 48 ? 48 : n, ' ');
  ESP_LOGI(TAG, "%s (%u)%s %s", what, (unsigned) n, n > 48 ? " ..." : "", hex);
}

// ---------------- Tuya MCU ----------------
inline std::deque<Q> tuya_q;
inline Bytes tuya_rx;
inline bool tuya_hb_sent = false;
inline uint32_t tuya_hub_frames = 0;
inline void tuya_send(uint8_t cmd, const Bytes &p) {
  Bytes out{0x55, 0xAA, 0x03, cmd, uint8_t(p.size() >> 8), uint8_t(p.size())};
  out.insert(out.end(), p.begin(), p.end());
  uint8_t s = 0;
  for (auto x : out)
    s += x;
  out.push_back(s);
  tuya_q.push_back({out, 30});
}
inline void tuya_handle(uint8_t cmd, const uint8_t *d, size_t n) {
  tuya_hub_frames++;
  if (cmd != 0x00)
    ESP_LOGI(TAG, "TUYA HUB cmd %02X len %u", cmd, (unsigned) n);
  switch (cmd) {
    case 0x00:
      tuya_send(0x00, {uint8_t(tuya_hb_sent ? 1 : 0)});
      tuya_hb_sent = true;
      break;
    case 0x01: {
      const char *p = R"({"p":"frsim","v":"1.0.0","m":0})";
      tuya_send(0x01, Bytes(p, p + strlen(p)));
      break;
    }
    case 0x02:
    case 0x03:
      tuya_send(cmd, {});
      break;
    case 0x08:
      tuya_send(0x07, {101, 2, 0, 4, 0, 0, 0, 2});
      break;
    default:
      break;
  }
}
inline void tuya_tx(std::span<const uint8_t> data) {
  for (uint8_t c : data) {
    if (tuya_rx.empty() && c != 0x55)
      continue;
    tuya_rx.push_back(c);
    if (tuya_rx.size() == 2 && c != 0xAA) {
      tuya_rx.clear();
      continue;
    }
    if (tuya_rx.size() >= 6) {
      size_t len = (tuya_rx[4] << 8) | tuya_rx[5];
      if (tuya_rx.size() == 7 + len) {
        tuya_handle(tuya_rx[3], tuya_rx.data() + 6, len);
        tuya_rx.clear();
      }
    }
  }
}

// ---------------- CN105 heat pump ----------------
inline std::deque<Q> cn_q;
inline Bytes cn_rx;
inline uint32_t cn_answers = 0;  // status answers, picks the mangling mode
inline uint8_t cn_connects = 0;
static const char *const CN_MODES[] = {"plain",
                                       "bytewise",
                                       "split@5 (length known, check)",
                                       "split@4",
                                       "split before ck",
                                       "garbage+answer",
                                       "false header FC xx 02 30 + answer",
                                       "check fails + answer",
                                       "bad checksum + answer",
                                       "answer twice",
                                       "long length + answer",
                                       "FC right before answer",
                                       "split@1",
                                       "bad checksum only (timeout)",
                                       "split@3"};
static constexpr size_t CN_MODE_COUNT = sizeof(CN_MODES) / sizeof(CN_MODES[0]);

inline Bytes cn_frame(uint8_t type, const Bytes &p, uint8_t h1 = 0x01, uint8_t h2 = 0x30) {
  Bytes f{0xFC, type, h1, h2, uint8_t(p.size())};
  f.insert(f.end(), p.begin(), p.end());
  uint8_t s = 0;
  for (auto x : f)
    s += x;
  f.push_back(uint8_t(0xFC - s));
  return f;
}
inline void cn_push_mangled(const Bytes &a) {
  const uint32_t n = cn_answers++;
  const size_t mode = n % CN_MODE_COUNT;
  ESP_LOGI(TAG, "CN ANSWER #%u mode %s", (unsigned) n, CN_MODES[mode]);
  const Bytes garbage{0x11, 0x22, 0x01, 0x30, 0x44};
  Bytes bad = a;
  bad.back() ^= 0x5A;
  auto cat = [](std::initializer_list<Bytes> parts) {
    Bytes o;
    for (auto &p : parts)
      o.insert(o.end(), p.begin(), p.end());
    return o;
  };
  auto split = [&](size_t k) {
    cn_q.push_back({Bytes(a.begin(), a.begin() + k), 40});
    cn_q.push_back({Bytes(a.begin() + k, a.end()), 40});
  };
  switch (mode) {
    case 0:
      cn_q.push_back({a, 40});
      break;
    case 1:
      for (auto c : a)
        cn_q.push_back({{c}, 20});
      break;
    case 2:
      split(5);
      break;
    case 3:
      split(4);
      break;
    case 4:
      split(a.size() - 1);
      break;
    case 5:
      cn_q.push_back({cat({garbage, a}), 40});
      break;
    case 6:
      cn_q.push_back({cat({Bytes{0xFC, 0x62, 0x02, 0x30, 0x10, 0x00}, a}), 40});
      break;
    case 7:
      cn_q.push_back({cat({cn_frame(0x62, Bytes(a.begin() + 5, a.end() - 1), 0x01, 0x31), a}), 40});
      break;
    case 8:
      cn_q.push_back({cat({bad, a}), 40});
      break;
    case 9:
      cn_q.push_back({cat({a, a}), 40});
      break;
    case 10:
      cn_q.push_back({cat({Bytes{0xFC, 0x62, 0x01, 0x30, 0xF0, 0x00, 0x01}, a}), 40});
      break;
    case 11:
      cn_q.push_back({cat({Bytes{0xFC}, a}), 40});
      break;
    case 12:
      split(1);
      break;
    case 13:
      cn_q.push_back({bad, 40});
      break;
    case 14:
      split(3);
      break;
  }
}
inline void cn_handle(const Bytes &req) {
  const uint8_t type = req[1];
  Bytes p(16, 0);
  if (type == 0x5A) {
    ESP_LOGI(TAG, "CN REQ connect #%u", (unsigned) cn_connects);
    cn_connects++;
    cn_q.push_back({cn_frame(0x7A, {0x00}), 40});
    return;
  }
  if (type == 0x42) {
    const uint8_t msg = req[5];
    p[0] = msg;
    // a value that moves with every answer, written where either payload offset reads it
    const uint8_t t = uint8_t(128 + 2 * (40 + (cn_answers % 7)));
    if (msg == 0x02) {
      p[3] = 0x01;  // power on
      p[4] = 0x01;  // heat
      p[11] = p[10] = uint8_t(128 + 2 * (18 + (cn_answers % 5)));
    } else if (msg == 0x03) {
      p[6] = p[5] = t;
    }
    ESP_LOGI(TAG, "CN REQ status %02X", msg);
    cn_push_mangled(cn_frame(0x62, p));
    return;
  }
  if (type == 0x41) {
    ESP_LOGI(TAG, "CN REQ write");
    cn_q.push_back({cn_frame(0x61, p), 40});
  }
}
inline void cn_tx(std::span<const uint8_t> data) {
  for (uint8_t c : data) {
    if (cn_rx.empty() && c != 0xFC)
      continue;
    cn_rx.push_back(c);
    if (cn_rx.size() >= 5 && cn_rx.size() == 6u + cn_rx[4]) {
      cn_handle(cn_rx);
      cn_rx.clear();
    }
  }
}

// ---------------- runner ----------------
inline size_t si = 0;
inline uint32_t next_ms = 0, tuya_next = 0, cn_next = 0;
inline bool done = false;
inline int cur_case = -1;
inline uint8_t cur_uart = 0xFF;

inline bool drain(std::deque<Q> &q, VU *u, uint32_t now, uint32_t &next, const char *what) {
  if (q.empty() || (int32_t) (now - next) < 0 || u->available() != 0)
    return false;
  Q s = q.front();
  q.pop_front();
  log_hex(what, s.b.data(), s.b.size());
  u->inject(s.b.data(), s.b.size());
  next = now + s.wait;
  return true;
}

inline void tick(std::array<VU *, 5> us, VU *cn) {
  const uint32_t now = millis();
  drain(cn_q, cn, now, cn_next, "CN INJ");
  // The MCU's answers wait while a tuya case is in progress
  if (cur_uart != 4 || done)
    drain(tuya_q, us[4], now, tuya_next, "TUYA MCU INJ");
  if (done || now < 20000 || (int32_t) (now - next_ms) < 0)
    return;
  if (si >= sizeof(frc::STEPS) / sizeof(frc::STEPS[0])) {
    ESP_LOGI(TAG, "ALL CASES DONE (%u)", (unsigned) frc::NCASES);
    done = true;
    cur_uart = 0xFF;
    return;
  }
  frc::S s;
  esphome::progmem_memcpy(&s, &frc::STEPS[si], sizeof(s));
  if (s.c != 0xFFFF) {
    cur_uart = 0xFF;
    // let the MCU's queued answers in before a tuya case starts
    if (s.u == 4 && !tuya_q.empty())
      return;
  }
  VU *u = us[s.u];
  if (u->available() != 0)
    return;
  if (s.c != 0xFFFF) {
    cur_case = s.c;
    cur_uart = s.u;
    uint16_t off;
    esphome::progmem_memcpy(&off, &frc::CASEOFF[s.c], sizeof(off));
    char name[64];
    size_t i = 0;
    while (i < sizeof(name) - 1 &&
           (name[i] = esphome::progmem_read_byte((const uint8_t *) frc::CASENAMES + off + i)) != 0)
      i++;
    name[i] = 0;
    ESP_LOGI(TAG, "CASE %u %s", (unsigned) s.c, name);
  }
  uint8_t head[48];  // log_hex prints at most 48 bytes
  esphome::progmem_memcpy(head, frc::BLOB + s.off, s.len < sizeof(head) ? s.len : sizeof(head));
  log_hex("INJ", head, s.len);
  u->inject_progmem(frc::BLOB + s.off, s.len);
  next_ms = now + s.wait;
  si++;
}
}  // namespace fr
