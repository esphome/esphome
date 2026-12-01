#pragma once
// A Duco box on a virtual_uart: the hub's writes arrive through on_tx (feed), answers are injected back (poll).
// Frame format from tests/integration/fixtures/uart_mock_duco.yaml: AA 55, length, function, message id, payload,
// CRC16 low byte first, AA stuffed as AA 01. Every request gets an empty ack (function + 1) and then the answer.
// Modelled: node info (function 0C sub 01, answers by node address from NODES below) and box parameters
// (function 24: sub 00 read, sub 01 write) with comfort temperatures 0x12, 0x13 and 0x14 in group 0A, each its own
// value in tenths of a degree, as in the fixture of esphome#22847. Writes store the byte and echo it back.
#include <span>
#include <vector>
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/components/duco/duco.h"

namespace ducovu {

struct Node {
  uint8_t address;
  uint8_t type;
  uint8_t network;  // 3 = BS network
};

// 1..49 report type = address (every id in the PR table), then edge cases
static constexpr Node EXTRA[] = {
    {50, 50, 0},    // first id past the table
    {51, 0x7F, 0},  // highest code without the BS bit
    {52, 10, 3},    // UCRH on network 3: BSRH
    {53, 12, 3},    // UCCO2 on network 3: BSCO2
    {54, 17, 3},    // BOX on network 3
    {55, 8, 3},     // UCBAT on network 3
    {56, 0xFF, 0},  // all bits set
    {57, 0x8A, 0},  // BS bit in the type byte itself
    {58, 35, 3},    // BSRH code on network 3
};

inline std::vector<uint8_t> rx, tx;
inline uint32_t requests = 0, node_queries = 0, param_reads = 0, param_writes = 0;

// Comfort temperature parameters in tenths, index = address - 0x12 (0x12 single zone, 0x13 zone 1, 0x14 zone 2)
static constexpr uint8_t GROUP_COMFORT = 0x0a;
inline uint8_t comfort[3] = {210, 211, 212};
inline uint32_t comfort_reads[3] = {0, 0, 0}, comfort_writes[3] = {0, 0, 0};
inline bool is_comfort(uint8_t param, uint8_t group) {
  return group == GROUP_COMFORT && param >= 0x12 && param <= 0x14;
}
inline void log_comfort(const char *what) {
  ESP_LOGI("box", "BOX %s | P12=%u P13=%u P14=%u | reads %u/%u/%u writes %u/%u/%u", what, comfort[0], comfort[1],
           comfort[2], (unsigned) comfort_reads[0], (unsigned) comfort_reads[1], (unsigned) comfort_reads[2],
           (unsigned) comfort_writes[0], (unsigned) comfort_writes[1], (unsigned) comfort_writes[2]);
}

inline void feed(std::span<const uint8_t> data) { rx.insert(rx.end(), data.begin(), data.end()); }

inline void reply(uint8_t fn, uint8_t message_id, std::initializer_list<uint8_t> payload) {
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

inline void node_info(uint8_t address, uint8_t &type, uint8_t &network) {
  type = 0;
  network = 0;
  if (address >= 1 && address <= 49) {
    type = address;
    return;
  }
  for (const auto &n : EXTRA) {
    if (n.address == address) {
      type = n.type;
      network = n.network;
    }
  }
}

inline void handle(const std::vector<uint8_t> &frame) {
  const uint16_t crc = esphome::crc16(frame.data(), frame.size() - 2);
  if ((crc & 0xFF) != frame[frame.size() - 2] || (crc >> 8) != frame[frame.size() - 1])
    ESP_LOGW("box", "RX request with a bad CRC");
  const uint8_t function = frame[1], message_id = frame[2];
  const uint8_t *d = frame.data() + 3;
  const size_t n = frame.size() - 5;
  requests++;
  if (function == 0x24)  // the request bytes after the message id, to diff frames between builds
    ESP_LOGI("box", "BOX REQ fn 24 %s", esphome::format_hex_pretty(d, n).c_str());
  reply(function + 1, message_id, {});
  if (function == 0x0c && n >= 2 && d[0] == 0x01) {
    node_queries++;
    uint8_t type, network;
    node_info(d[1], type, network);
    reply(0x0e, message_id, {type, network, 0, 0, 0, 0, 0});
  } else if (function == 0x24 && n >= 3 && d[0] == 0x00) {
    // parameter read: answer 01 param group value_lo value_hi 00 00
    param_reads++;
    uint16_t value = 0;
    if (is_comfort(d[1], d[2])) {
      comfort_reads[d[1] - 0x12]++;
      value = comfort[d[1] - 0x12];
    }
    ESP_LOGI("box", "BOX RD param %02X group %02X -> %u", d[1], d[2], value);
    reply(0x26, message_id, {0x01, d[1], d[2], uint8_t(value & 0xFF), uint8_t(value >> 8), 0, 0});
  } else if (function == 0x24 && n >= 4 && d[0] == 0x01) {
    // parameter write: store the byte, echo it back
    param_writes++;
    char what[48];
    if (is_comfort(d[1], d[2])) {
      comfort_writes[d[1] - 0x12]++;
      comfort[d[1] - 0x12] = d[3];
      snprintf(what, sizeof(what), "WR param %02X = %u", d[1], d[3]);
    } else {
      snprintf(what, sizeof(what), "WR unknown param %02X group %02X = %u", d[1], d[2], d[3]);
    }
    log_comfort(what);
    reply(0x26, message_id, {0x01, d[1], d[2], d[3], 0, 0, 0});
  } else {
    ESP_LOGW("box", "RX request fn %02X has no model answer, sent only the ack", function);
  }
}

template<typename V> void poll(V *vu) {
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
    // the hub stuffs AA as AA 01 too; unstuff while collecting
    std::vector<uint8_t> frame;
    size_t i = 2;
    while (i < rx.size()) {
      frame.push_back(rx[i]);
      if (rx[i] == 0xAA && i + 1 < rx.size() && rx[i + 1] == 0x01)
        i++;
      i++;
      if (frame.size() >= 1 && frame.size() == static_cast<size_t>(frame[0]) + 3)
        break;
    }
    if (frame.empty() || frame.size() < static_cast<size_t>(frame[0]) + 3)
      return;  // incomplete
    rx.erase(rx.begin(), rx.begin() + i);
    handle(frame);
    return;
  }
}

// Every node type byte straight through node_type_name(), four per call; returns false when done.
inline uint16_t sweep_next = 0;
inline bool sweep_step() {
  if (sweep_next > 255)
    return false;
  char line[160];
  size_t pos = 0;
  for (int k = 0; k < 8 && sweep_next <= 255; k++, sweep_next++) {
    char name[16];
    const char *src = LOG_STR_ARG(esphome::duco::node_type_name(static_cast<uint8_t>(sweep_next), 0));
#ifdef USE_ESP8266
    strncpy_P(name, src, sizeof(name) - 1);  // flash string: byte reads only
#else
    strncpy(name, src, sizeof(name) - 1);
#endif
    name[sizeof(name) - 1] = 0;
    pos += snprintf(line + pos, sizeof(line) - pos, " %u=%s", (unsigned) sweep_next, name);
  }
  ESP_LOGI("sweep", "SWEEP%s", line);
  return true;
}

}  // namespace ducovu
