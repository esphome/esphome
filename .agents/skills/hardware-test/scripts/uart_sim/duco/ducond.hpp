#pragma once
// A Duco box with several nodes on a virtual_uart (esphome#23397 per-node mode/time_remaining, esphome#23399 per-node
// flow_level/flow_level_request). Node status (function 0C sub 02 node) answers {mode, _, flow, _, _, request, ...,
// time lo, time hi at 12} per node; mode writes (0C sub 04 node code) change only that node. Frames as in the PR's
// uart_mock fixture: ack (function + 1), answer (function + 2), AA stuffed as AA 01, CRC16 low byte first.
// Nodes: 1 BOX, 2 UCRH, 3 VLVCO2, 4 UC (all take a mode), 5 CO2 sensor (no mode: status mode byte FF, writes
// answered {00} and ignored), any other address absent (ack only, no answer).
// Time remaining counts down once a second; a timed manual mode returns to AUTO at 0. The request level of each node
// steps every 30 s; a node's flow follows its mode (MAN1/2/3 = 33/66/100, CNTx = 33/66/100, EMPT 10, AUTO = request).
#include <span>
#include <vector>
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace ducond {

inline std::vector<uint8_t> rx, tx;
struct Node {
  uint8_t type;
  bool has_mode;
  uint8_t mode;
  uint16_t time;
  uint8_t req_base;
};
// index = address; 0 unused
inline Node nodes[6] = {{0, false, 0, 0, 0},     {17, true, 0x04, 21930, 0}, {10, true, 0x05, 600, 10},
                        {16, true, 0x06, 0, 20}, {9, true, 0x00, 3600, 40},  {2, false, 0xFF, 0, 55}};
inline uint32_t requests = 0, mode_writes = 0, status_reads[10] = {0}, absent = 0, last_tick = 0;
inline uint32_t fn_count[256] = {0};

inline uint8_t request_level(uint8_t a) {
  // steps 0..100 in 10s, one step every 30 s, offset per node
  const uint32_t step = esphome::App.get_loop_component_start_time() / 30000;
  return (nodes[a].req_base + 10 * step) % 110;
}
inline uint8_t flow_level(uint8_t a) {
  switch (nodes[a].mode & 0x0f) {
    case 0x04:
    case 0x08:
      return 33;
    case 0x05:
    case 0x09:
      return 66;
    case 0x06:
    case 0x0a:
      return 100;
    case 0x07:
      return 10;
    default:
      return nodes[a].has_mode ? request_level(a) : 0;
  }
}
inline uint16_t timer_for(uint8_t code) {
  if (code >= 0x04 && code <= 0x06)
    return 900;
  if (code >= 0x84 && code <= 0x86)
    return 1800;
  if (code >= 0xc4 && code <= 0xc6)
    return 2700;
  return 0;
}

inline void summary(const char *what) {
  ESP_LOGI("box",
           "BOX %s | n1 %02X t%u | n2 %02X t%u | n3 %02X t%u | n4 %02X t%u | n5 %02X | writes %u | reads %u %u %u "
           "%u %u %u | absent %u | all %u",
           what, nodes[1].mode, nodes[1].time, nodes[2].mode, nodes[2].time, nodes[3].mode, nodes[3].time,
           nodes[4].mode, nodes[4].time, nodes[5].mode, (unsigned) mode_writes, (unsigned) status_reads[1],
           (unsigned) status_reads[2], (unsigned) status_reads[3], (unsigned) status_reads[4],
           (unsigned) status_reads[5], (unsigned) status_reads[9], (unsigned) absent, (unsigned) requests);
}

inline void feed(std::span<const uint8_t> data) { rx.insert(rx.end(), data.begin(), data.end()); }

inline void reply(uint8_t fn, uint8_t message_id, const std::vector<uint8_t> &payload) {
  std::vector<uint8_t> body{static_cast<uint8_t>(payload.size() + 2), fn, message_id};
  body.insert(body.end(), payload.begin(), payload.end());
  const uint16_t crc = esphome::crc16(body.data(), body.size());
  body.push_back(crc & 0xFF);
  body.push_back(crc >> 8);
  tx.push_back(0xAA);
  tx.push_back(0x55);
  for (uint8_t b : body) {
    tx.push_back(b);
    if (b == 0xAA)
      tx.push_back(0x01);
  }
}

inline void tick() {
  const uint32_t now = esphome::App.get_loop_component_start_time();
  if (last_tick == 0)
    last_tick = now;
  while (now - last_tick >= 1000) {
    last_tick += 1000;
    for (auto &n : nodes) {
      if (n.time == 0)
        continue;
      if (--n.time == 0 && timer_for(n.mode) != 0)
        n.mode = 0x00;
    }
  }
}

inline void handle(std::vector<uint8_t> frame, const std::vector<uint8_t> &wire) {
  const uint16_t crc = esphome::crc16(frame.data(), frame.size() - 2);
  if ((crc & 0xFF) != frame[frame.size() - 2] || (crc >> 8) != frame[frame.size() - 1])
    ESP_LOGW("box", "RX request with a bad CRC");
  const size_t n = frame.size() - 5;
  const uint8_t function = frame[1], message_id = frame[2];
  ESP_LOGD("box", "BOX REQ fn %02X %s", function, esphome::format_hex_pretty(frame.data() + 3, n).c_str());
  if (frame.size() < 12)
    frame.resize(12, 0);
  const uint8_t *d = frame.data() + 3;
  requests++;
  fn_count[function]++;
  const uint8_t a = d[1];
  const bool present = function == 0x0c && a >= 1 && a <= 5;

  if (function == 0x0c && !present && (d[0] == 0x02 || d[0] == 0x04 || d[0] == 0x01)) {
    absent++;
    if (d[0] == 0x02)
      status_reads[9]++;
    reply(0x0d, message_id, {});
    ESP_LOGI("box", "BOX ABSENT node %u sub %02X -> ack only", a, d[0]);
    return;
  }
  reply(function + 1, message_id, {});
  if (function == 0x0c && d[0] == 0x01) {
    reply(0x0e, message_id, {nodes[a].type, 0, 0, 0, 0, 0, 0});
  } else if (function == 0x0c && d[0] == 0x02) {
    status_reads[a]++;
    std::vector<uint8_t> status(20, 0);
    const uint8_t flow = flow_level(a), req = request_level(a);
    status[0] = nodes[a].mode;
    status[2] = flow;
    status[5] = nodes[a].has_mode || a == 5 ? req : 0;
    status[12] = nodes[a].time & 0xFF;
    status[13] = nodes[a].time >> 8;
    ESP_LOGI("box", "BOX ANS node %u mode %02X flow %u req %u time %u", a, nodes[a].mode, flow, status[5],
             nodes[a].time);
    reply(0x0e, message_id, status);
  } else if (function == 0x0c && d[0] == 0x04) {
    mode_writes++;
    if (!nodes[a].has_mode) {
      ESP_LOGI("box", "BOX MODEWR node %u code %02X refused (node has no mode)", a, d[2]);
      reply(0x0e, message_id, {0x00});
      return;
    }
    nodes[a].mode = d[2];
    nodes[a].time = timer_for(d[2]);
    ESP_LOGI("box", "BOX MODEWR node %u code %02X time %u", a, d[2], nodes[a].time);
    summary("WR");
    reply(0x0e, message_id, {0x01});
  } else if (function == 0x24 && d[0] == 0x00) {
    reply(0x26, message_id, {0x01, d[1], d[2], 120, 0, 0, 0});
  } else {
    ESP_LOGW("box", "RX request fn %02X sub %02X has no model answer, sent only the ack", function, d[0]);
  }
}

template<typename V> void poll(V *vu) {
  tick();
  if (!tx.empty()) {
    vu->inject(tx.data(), tx.size());
    tx.clear();
    return;
  }
  while (rx.size() >= 3) {
    if (rx[0] != 0xAA || rx[1] != 0x55) {
      rx.erase(rx.begin());
      continue;
    }
    const size_t total = 2 + rx[2] + 3;
    if (rx.size() < total)
      return;
    std::vector<uint8_t> wire(rx.begin(), rx.begin() + total);
    std::vector<uint8_t> frame(rx.begin() + 2, rx.begin() + total);
    rx.erase(rx.begin(), rx.begin() + total);
    handle(frame, wire);
    return;
  }
}

}  // namespace ducond
