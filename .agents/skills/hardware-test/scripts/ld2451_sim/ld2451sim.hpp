// Simulated HLK-LD2451 for esphome#23330: builds data and ACK frames, injects them into the hub's virtual_uart,
// checks the published states per case, then runs an idle-frame soak. Driven from a 20 ms interval (sim::tick()).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/components/sensor/sensor.h"
#ifdef USE_ESP32
#include <esp_heap_caps.h>
#endif
#ifdef USE_ESP8266
#include <Esp.h>
#endif

namespace sim {
static const char *const TAG = "ldsim";
using Bytes = std::vector<uint8_t>;

struct T {
  int8_t angle;
  uint8_t dist;
  bool approaching;  // direction byte 0x01, per the PR's captures
  uint8_t speed;
  uint8_t snr;
};

// header F4F3F2F1, LE length, count, alarm, 5 B per target, footer F8F7F6F5
inline Bytes data_frame(const std::vector<T> &ts, bool alarm = false) {
  uint16_t len = 2 + ts.size() * 5;
  Bytes f = {0xF4, 0xF3, 0xF2, 0xF1, (uint8_t) len, (uint8_t) (len >> 8), (uint8_t) ts.size(), (uint8_t) alarm};
  for (auto &t : ts)
    f.insert(f.end(), {(uint8_t) (t.angle + 0x80), t.dist, (uint8_t) (t.approaching ? 1 : 0), t.speed, t.snr});
  f.insert(f.end(), {0xF8, 0xF7, 0xF6, 0xF5});
  return f;
}
inline Bytes idle_frame() { return {0xF4, 0xF3, 0xF2, 0xF1, 0x00, 0x00, 0xF8, 0xF7, 0xF6, 0xF5}; }
// ACK frames, header FDFCFBFA, footer 04030201
inline Bytes ack(std::initializer_list<uint8_t> payload) {
  Bytes f = {0xFD, 0xFC, 0xFB, 0xFA, (uint8_t) payload.size(), 0x00};
  f.insert(f.end(), payload);
  f.insert(f.end(), {0x04, 0x03, 0x02, 0x01});
  return f;
}
inline Bytes ack_enable() { return ack({0xFF, 0x01, 0x00, 0x00, 0x01, 0x00, 0x40, 0x00}); }
inline Bytes ack_end() { return ack({0xFE, 0x01, 0x00, 0x00}); }
inline Bytes ack_read_params() { return ack({0x12, 0x01, 0x00, 0x00, 0x64, 0x00, 0x01, 0x05}); }
// PR captures: datasheet V1.03 example (3 targets) and a car approaching at 28 m
inline Bytes datasheet_frame() {
  return {0xF4, 0xF3, 0xF2, 0xF1, 0x11, 0x00, 0x03, 0x01, 0x8A, 0x28, 0x00, 0x3C, 0x15, 0x8A,
          0x1E, 0x01, 0x3C, 0x0F, 0x76, 0x5F, 0x00, 0x3C, 0x0F, 0xF8, 0xF7, 0xF6, 0xF5};
}
inline Bytes car_frame() {
  return {0xF4, 0xF3, 0xF2, 0xF1, 0x07, 0x00, 0x01, 0x01, 0x7F, 0x1C, 0x01, 0x1E, 0xFF, 0xF8, 0xF7, 0xF6, 0xF5};
}
inline Bytes cat(std::initializer_list<Bytes> parts) {
  Bytes out;
  for (auto &p : parts)
    out.insert(out.end(), p.begin(), p.end());
  return out;
}
inline Bytes slice(const Bytes &b, size_t from, size_t to) { return Bytes(b.begin() + from, b.begin() + to); }

struct Step {
  Bytes bytes;
  uint32_t wait_ms;  // before the next step
};
struct Case {
  const char *name;
  std::vector<Step> steps;
  int count;  // expected target count state, -1 = NaN (never published)
  std::vector<T> targets;
  uint32_t warns;
  uint32_t frames;  // expected "Frame:" lines (handled frames with a good footer, data and ACK)
  int dist1_pubs;   // expected target 1 distance publishes during the case, -1 = not checked
};

struct Ctx {
  esphome::sensor::Sensor *count = nullptr;
  esphome::sensor::Sensor *s[5][4] = {};  // angle, distance, speed, snr
};
inline Ctx ctx;
inline uint32_t warns = 0, frame_lines = 0, rejected_lines = 0, other_warn = 0;
inline uint32_t dist1_pubs = 0, count_pubs = 0, any_pubs = 0;
inline uint32_t pass = 0, fail = 0;

inline void on_log(uint8_t level, const char *tag, const char *msg) {
  if (strcmp(tag, "ld2451") == 0) {
    if (level <= ESPHOME_LOG_LEVEL_WARN)
      warns++;
    else if (strstr(msg, "Frame: ") != nullptr)
      frame_lines++;
    else if (strstr(msg, "Rejected: ") != nullptr)
      rejected_lines++;
  } else if (level <= ESPHOME_LOG_LEVEL_WARN && strcmp(tag, "ldsim") != 0) {
    other_warn++;
  }
}
inline void on_pub(int slot, int field) {
  any_pubs++;
  if (slot == -1)
    count_pubs++;
  if (slot == 0 && field == 1)
    dist1_pubs++;
}

template<typename U> struct Runner {
  U *uart;
  std::vector<Case> cases;
  size_t ci = 0, si = 0;
  uint32_t next = 0;
  bool checking = false, done = false;
  uint32_t w0 = 0, f0 = 0, d0 = 0;
  // soak
  bool soak = false;
  uint32_t soak_start = 0, soak_next = 0, soak_sent = 0, soak_idle = 0, soak_tgt = 0, soak_f0 = 0, soak_w0 = 0,
           soak_c0 = 0, soak_d0 = 0, soak_report = 0;
  uint32_t soak_ms = 300000;
  uint32_t heap_min = UINT32_MAX, heap_max = 0;

  void inject(const Bytes &b) { this->uart->inject(b.data(), b.size()); }

  static bool eq(esphome::sensor::Sensor *s, float v) {
    if (s == nullptr)
      return true;
    if (std::isnan(v))
      return std::isnan(s->state);
    return s->state == v;
  }

  bool check(const Case &c, char *why, size_t n) {
    bool ok = true;
    size_t k = 0;
    float cv = c.count < 0 ? NAN : (float) c.count;
    if (!eq(ctx.count, cv)) {
      ok = false;
      k = std::min(n - 1, k + snprintf(why + k, n - k, " count=%.0f", ctx.count->state));
    }
    for (int i = 0; i < 5; i++) {
      float e[4] = {NAN, NAN, NAN, NAN};
      if (i < (int) c.targets.size()) {
        const T &t = c.targets[i];
        e[0] = t.angle;
        e[1] = t.dist;
        e[2] = t.approaching ? -(float) t.speed : (float) t.speed;
        e[3] = t.snr;
      }
      for (int f = 0; f < 4; f++) {
        if (!eq(ctx.s[i][f], e[f])) {
          ok = false;
          if (k < n - 24)
            k = std::min(n - 1, k + snprintf(why + k, n - k, " t%d.%d=%.0f/%.0f", i + 1, f, ctx.s[i][f]->state, e[f]));
        }
      }
    }
    uint32_t w = warns - w0, fr = frame_lines - f0, d = dist1_pubs - d0;
    if (w != c.warns) {
      ok = false;
      k = std::min(n - 1, k + snprintf(why + k, n - k, " warns=%u/%u", (unsigned) w, (unsigned) c.warns));
    }
    if (fr != c.frames) {
      ok = false;
      k = std::min(n - 1, k + snprintf(why + k, n - k, " frames=%u/%u", (unsigned) fr, (unsigned) c.frames));
    }
    if (c.dist1_pubs >= 0 && (int) d != c.dist1_pubs) {
      ok = false;
      k = std::min(n - 1, k + snprintf(why + k, n - k, " d1pubs=%u/%d", (unsigned) d, c.dist1_pubs));
    }
    return ok;
  }

  static uint32_t heap() {
#ifdef USE_ESP8266
    return ESP.getFreeHeap();
#else
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
#endif
  }

  void tick() {
    const uint32_t now = millis();
    if (this->soak) {
      this->soak_tick(now);
      return;
    }
    if (this->done || (int32_t) (now - this->next) < 0)
      return;
    if (this->ci >= this->cases.size()) {
      ESP_LOGI(TAG, "CASES DONE pass=%u fail=%u other_warn=%u", (unsigned) pass, (unsigned) fail,
               (unsigned) other_warn);
      this->done = true;
      this->soak = true;
      this->soak_start = now;
      this->soak_next = now;
      this->soak_report = now + 10000;
      this->soak_f0 = frame_lines;
      this->soak_w0 = warns;
      this->soak_c0 = count_pubs;
      this->soak_d0 = dist1_pubs;
      ESP_LOGI(TAG, "SOAK START %u ms, idle frame every 1400 ms, 1 target frame every 5th", (unsigned) this->soak_ms);
      return;
    }
    const Case &c = this->cases[this->ci];
    if (this->checking) {
      char why[200] = {0};
      bool ok = this->check(c, why, sizeof(why));
      (ok ? pass : fail)++;
      ESP_LOGI(TAG, "CASE %-22s %s warns=%u frames=%u d1pubs=%u%s", c.name, ok ? "PASS" : "FAIL",
               (unsigned) (warns - w0), (unsigned) (frame_lines - f0), (unsigned) (dist1_pubs - d0), why);
      this->checking = false;
      this->ci++;
      this->si = 0;
      this->next = now + 200;
      return;
    }
    if (this->si == 0) {
      this->w0 = warns;
      this->f0 = frame_lines;
      this->d0 = dist1_pubs;
    }
    const Step &s = c.steps[this->si++];
    if (!s.bytes.empty())
      this->inject(s.bytes);
    if (this->si >= c.steps.size()) {
      this->checking = true;
      this->next = now + 400;  // a few loop passes, and past the 250 ms flush gap
    } else {
      this->next = now + s.wait_ms;
    }
  }

  void soak_tick(uint32_t now) {
    if (now - this->soak_start < this->soak_ms && (int32_t) (now - this->soak_next) >= 0) {
      this->soak_next += 1400;
      this->soak_sent++;
      if (this->soak_sent % 5 == 0) {
        uint8_t d = 1 + (this->soak_tgt % 100);
        this->inject(data_frame({{(int8_t) ((this->soak_tgt % 41) - 20), d, (this->soak_tgt & 1) != 0, 40, 50}}, true));
        this->soak_tgt++;
      } else {
        this->inject(idle_frame());
        this->soak_idle++;
      }
    }
    uint32_t h = heap();
    if (now - this->soak_start > 5000) {
      if (h < this->heap_min)
        this->heap_min = h;
      if (h > this->heap_max)
        this->heap_max = h;
    }
    if ((int32_t) (now - this->soak_report) >= 0) {
      this->soak_report += 10000;
      bool end = now - this->soak_start >= this->soak_ms + 2000;
      ESP_LOGI(TAG,
               "SOAK%s t=%us sent=%u idle=%u tgt=%u frames=%u warns=%u count_pubs=%u d1pubs=%u heap=%u min=%u max=%u "
               "other_warn=%u",
               end ? " END" : "", (unsigned) ((now - this->soak_start) / 1000), (unsigned) this->soak_sent,
               (unsigned) this->soak_idle, (unsigned) this->soak_tgt, (unsigned) (frame_lines - this->soak_f0),
               (unsigned) (warns - this->soak_w0), (unsigned) (count_pubs - this->soak_c0),
               (unsigned) (dist1_pubs - this->soak_d0), (unsigned) h, (unsigned) this->heap_min,
               (unsigned) this->heap_max, (unsigned) other_warn);
      if (end)
        this->soak_report = UINT32_MAX / 2 + now;  // stop reporting
    }
  }
};

inline std::vector<Case> build_cases() {
  std::vector<Case> cs;
  const T car = {-1, 28, true, 30, 255};
  const std::vector<T> ds = {{10, 40, false, 60, 21}, {10, 30, true, 60, 15}, {-10, 95, false, 60, 15}};
  const std::vector<T> two = {{-20, 1, true, 120, 255}, {20, 100, false, 120, 0}};
  const std::vector<T> five = {
      {1, 11, true, 10, 1}, {-2, 22, true, 20, 2}, {3, 33, false, 30, 3}, {-4, 44, true, 0, 4}, {5, 55, false, 50, 5}};
  std::vector<T> six = five;
  six.push_back({6, 66, true, 60, 6});
  const std::vector<T> one_b = {{0, 50, true, 30, 100}};

  // 1: idle after a target
  cs.push_back({"idle_clears", {{data_frame({car}), 100}, {idle_frame(), 0}}, 0, {}, 0, 2, 2});
  // 2: one target (captured car), two, five, datasheet example
  cs.push_back({"one_car_capture", {{car_frame(), 0}}, 1, {car}, 0, 1, 1});
  cs.push_back({"two_targets", {{data_frame(two), 0}}, 2, two, 0, 1, 1});
  cs.push_back({"five_targets", {{data_frame(five), 0}}, 5, five, 0, 1, 1});
  cs.push_back({"datasheet_3", {{datasheet_frame(), 0}}, 3, ds, 0, 1, 1});
  cs.push_back({"zero_count_frame", {{data_frame({}), 0}}, 0, {}, 0, 1, 1});
  // 3: six targets skipped, state kept; then two targets clear slots 3 to 5
  cs.push_back({"five_then_six_skipped", {{data_frame(five), 100}, {data_frame(six), 0}}, 5, five, 1, 1, 1});
  cs.push_back({"two_after_six", {{data_frame(two), 0}}, 2, two, 0, 1, 1});
  // 4: count disagrees with length (2 claimed, 1 carried), and a 1 byte payload: rejected, state kept
  {
    Bytes bad = data_frame({{7, 77, true, 7, 7}});
    bad[6] = 2;
    Bytes three_claim_two = data_frame({{8, 88, true, 8, 8}, {9, 99, true, 9, 9}});
    three_claim_two[6] = 3;
    Bytes onebyte = {0xF4, 0xF3, 0xF2, 0xF1, 0x01, 0x00, 0x00, 0xF8, 0xF7, 0xF6, 0xF5};
    cs.push_back({"count_mismatch",
                  {{data_frame(one_b), 100}, {bad, 100}, {three_claim_two, 100}, {onebyte, 0}},
                  1,
                  one_b,
                  3,
                  4,
                  1});
  }
  // 5: ACK frames around data frames, in one write and in separate writes
  cs.push_back({"acks_one_write",
                {{cat({ack_enable(), data_frame({car}), ack_read_params(), data_frame(two), ack_end()}), 0}},
                2,
                two,
                0,
                5,
                2});
  cs.push_back(
      {"acks_separate",
       {{ack_enable(), 50}, {data_frame(five), 50}, {ack_read_params(), 50}, {ack_end(), 50}, {car_frame(), 0}},
       1,
       {car},
       0,
       5,
       2});
  // 6: framing robustness
  cs.push_back(
      {"garbage_before_header",
       {{cat({{0x00, 0x55, 0xF4, 0xF3, 0x00, 0xF4, 0xF3, 0xF2, 0x13, 0xF8, 0xF7, 0xF6, 0xF5, 0xFD, 0xFC, 0x11, 0xF4},
              data_frame(two)}),
         0}},
       2,
       two,
       0,
       1,
       1});
  {
    Bytes f = data_frame(five);
    cs.push_back(
        {"split_3_6_rest", {{slice(f, 0, 3), 30}, {slice(f, 3, 9), 30}, {slice(f, 9, f.size()), 0}}, 5, five, 0, 1, 1});
    std::vector<Step> bytewise;
    Bytes g = car_frame();
    for (uint8_t b : g)
      bytewise.push_back({{b}, 20});
    cs.push_back({"split_bytewise_20ms", bytewise, 1, {car}, 0, 1, 1});
    Bytes h = data_frame(two);
    cs.push_back({"split_400ms_gap", {{slice(h, 0, 10), 400}, {slice(h, 10, h.size()), 0}}, 2, two, 0, 1, 1});
  }
  cs.push_back({"back_to_back_3",
                {{cat({data_frame({{1, 10, true, 10, 1}}), data_frame({{2, 20, false, 20, 2}}),
                       data_frame({{3, 30, true, 30, 3}})}),
                  0}},
                1,
                {{3, 30, true, 30, 3}},
                0,
                3,
                3});
  cs.push_back({"back_to_back_idle_mix",
                {{cat({idle_frame(), car_frame(), idle_frame(), data_frame(two)}), 0}},
                2,
                two,
                0,
                4,
                4});
  {
    Bytes cut = slice(data_frame(five), 0, 12);
    // the cut frame's length swallows the next frames until its own end, then fails its footer
    cs.push_back({"truncated_then_good", {{cat({cut, data_frame(two), car_frame()}), 0}}, 1, {car}, 1, 2, -1});
    // the stalled cut frame is searched by the idle flush, which finds the good frame inside it
    cs.push_back({"truncated_gap_then_good", {{cut, 400}, {car_frame(), 0}}, 1, {car}, 0, 1, -1});
    Bytes cut_idle = slice(idle_frame(), 0, 7);
    cs.push_back({"truncated_idle_then_good", {{cat({cut_idle, data_frame(five)}), 0}}, 5, five, 1, 1, -1});
  }
  return cs;
}

// One runner per virtual UART; built on first use
template<typename U> Runner<U> &runner(U *u) {
  static Runner<U> r{u, build_cases()};
  return r;
}

}  // namespace sim
