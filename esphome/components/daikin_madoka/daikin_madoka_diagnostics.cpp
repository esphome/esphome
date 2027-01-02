#include "daikin_madoka.h"

#if defined(USE_ESP32) && defined(USE_DAIKIN_MADOKA_DIAGNOSTICS)

#include <algorithm>

namespace esphome::daikin_madoka {

// These are read requests only. The API accepts a section name, never a command or payload.
namespace {
struct DiagnosticRead {
  const char *section;
  uint16_t cmd;
  std::array<uint8_t, MAX_CHUNK_PAYLOAD - MESSAGE_HEADER_SIZE> args;
  uint8_t size;
};
constexpr DiagnosticRead READS[] = {
    {"general", 0x0000, {}, 2},
    {"status", 0x0100, {}, 2},
    {"maintenance", 0x0130, {}, 2},
    {"model", 0x0130, {0x02, 1, 0, 0x41, 1, 0}, 6},
    {"mode", 0x0030, {}, 2},
    {"ventilation", 0x0031, {}, 2},
    {"hours_group", 0x0112, {2, 1, 0, 0x40, 0, 0x41, 0, 0x42, 0}, 9},
    {"hours_all", 0x0112, {2, 1, 0, 0x40, 1, 0, 0x41, 1, 0, 0x42, 1, 0}, 12},
    {"display", 0x0302, {}, 2},
    {"ring", 0x0302, {0x33, 1, 0}, 3},
    {"hours_unit", 0x0112, {2, 1, 0}, 3},
    {"hours_indoor", 0x0112, {2, 1, 0, 0x40, 0}, 5},
    {"hours_fan", 0x0112, {2, 1, 0, 0x41, 0}, 5},
    {"hours_power", 0x0112, {2, 1, 0, 0x42, 0}, 5},
    {"indoor_hours", 0x0112, {0x02, 1, 0, 0x40, 1, 0}, 6},
    {"fan_hours", 0x0112, {0x02, 1, 0, 0x41, 1, 0}, 6},
    {"power_hours", 0x0112, {0x02, 1, 0, 0x42, 1, 0}, 6},
    {"outdoor_hours", 0x0112, {0x02, 1, 0, 0x43, 1, 0}, 6},
    {"outdoor_fan_hours", 0x0112, {0x02, 1, 0, 0x44, 1, 0}, 6},
    {"compressor_hours", 0x0112, {0x02, 1, 0, 0x46, 1, 0}, 6},
    {"compressor_2_hours", 0x0112, {0x02, 1, 0, 0x47, 1, 0}, 6},
    {"outdoor_fan_2_hours", 0x0112, {0x02, 1, 0, 0x45, 1, 0}, 6},
    {"energy_today", 0x0120, {0x40, 1, 0}, 3},
    // Each period can have a large reply. Query a single zero-length field per request.
    {"energy_day", 0x0120, {0x40, 0}, 2},
    {"energy_yesterday", 0x0120, {0x41, 0}, 2},
    {"energy_week", 0x0120, {0x42, 0}, 2},
    {"energy_last_week", 0x0120, {0x43, 0}, 2},
    {"energy_year", 0x0120, {0x44, 0}, 2},
    {"energy_last_year", 0x0120, {0x45, 0}, 2},
};
static_assert([] {
  for (const auto &read : READS) {
    if (read.cmd >= 0x400 || read.size > read.args.size() || read.size > MAX_CHUNK_PAYLOAD - MESSAGE_HEADER_SIZE) {
      return false;
    }
  }
  return true;
}());
constexpr uint32_t DIAGNOSTIC_TIMEOUT = 0x40000;
constexpr uint16_t CLIMATE_READ = 0xFFFF;  // Local marker for the existing poll. Never sent over BLE.

void append_hex_byte(auto &out, uint8_t b) {
  constexpr char hex_digits[] = "0123456789ABCDEF";
  out += hex_digits[b >> 4];
  out += hex_digits[b & 15];
}
}  // namespace

bool DaikinMadoka::begin_diagnostics(const std::string &section) {
  if (!this->diagnostics_enabled_ || this->reading_diagnostics_ || !this->parent_->connected() || !this->wwr_handle_ ||
      this->poll_pending_ || this->node_state != espbt::ClientState::ESTABLISHED || this->query_cooldown_ ||
      !this->query_queue_.empty()) {
    return false;
  }

  if (section == "climate") {
    this->diagnostic_cmd_ = CLIMATE_READ;
  } else {
    const auto *const it = std::find_if(std::begin(READS), std::end(READS),
                                        [&section](const auto &read) { return read.section == section; });
    if (it == std::end(READS)) {
      return false;
    }
    this->diagnostic_cmd_ = it->cmd;
    if (it->cmd == 0x0120) {
      this->diagnostic_energy_tag_ = it->args[0];
    }
    // A one-shot diagnostic must never leave a failed request in the climate queue.
    if (!this->write_frame_(it->cmd, {it->args.data(), it->size}))
      return false;
    this->get_in_flight_ = true;
    this->query_cooldown_ = true;
    this->set_timeout(QUERY_TIMEOUT_ID, 100, [this]() { this->send_next_query_(); });
  }
  this->diagnostic_result_.size = 0;
  this->diagnostic_result_.overflow = false;
  this->diagnostics_interrupted_ = false;
  this->reading_diagnostics_ = true;
  // Release the slot even when an automation stops before calling end_diagnostics().
  this->set_timeout(DIAGNOSTIC_TIMEOUT, 10000, [this]() {
    this->reading_diagnostics_ = false;
    this->diagnostics_interrupted_ = true;
  });
  if (this->diagnostic_cmd_ == CLIMATE_READ)
    this->update();
  return true;
}

void DaikinMadoka::interrupt_diagnostics_() {
  if (this->reading_diagnostics_)
    this->diagnostics_interrupted_ = true;
}

std::string DaikinMadoka::end_diagnostics() {
  if (!this->reading_diagnostics_)
    return "no_reply";
  this->cancel_timeout(DIAGNOSTIC_TIMEOUT);
  this->reading_diagnostics_ = false;
  if (this->diagnostics_interrupted_ || this->node_state != espbt::ClientState::ESTABLISHED ||
      !this->parent_->connected())
    return "disconnected";
  const auto &result = this->diagnostic_result_;
  if (result.overflow)
    return "overflow";
  if (result.size == 0)
    return "no_reply";
  return {result.bytes.data(), result.size};
}

void DaikinMadoka::collect_diagnostics_(std::span<const uint8_t> msg) {
  const uint16_t cmd = message_function_id(msg);
  if (this->diagnostic_cmd_ == CLIMATE_READ) {
    if (std::find(POLL_CMDS.begin(), POLL_CMDS.end(), cmd) == POLL_CMDS.end()) {
      return;
    }
  } else if (cmd != this->diagnostic_cmd_) {
    return;
  }

  // Return only selected fields. Do not copy serial numbers, addresses or entire frames.
  auto &out = this->diagnostic_result_;
  if (out.overflow) {
    return;
  }
  append_hex_byte(out, cmd >> 8);
  append_hex_byte(out, cmd & 0xFF);
  const auto fields = [&](std::initializer_list<uint8_t> ids, size_t limit = 4) {
    for (auto id : ids) {
      auto value = find_arg(msg, id);
      if (value.empty()) {
        continue;
      }
      out += ',';
      append_hex_byte(out, id);
      out += '=';
      for (uint8_t b : value.first(std::min(limit, value.size()))) {
        append_hex_byte(out, b);
      }
    }
  };
  switch (cmd) {
    case 0x0000:
      fields({0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x40});
      break;
    case CMD_GET_SETTING_STATUS:
      fields({0x20});
      break;
    case CMD_GET_OPERATION_MODE:
      fields({0x1F, 0x20});
      break;
    case CMD_GET_SETPOINT:
      fields({0x20, 0x21, 0x30, 0x31, 0x32, 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5});
      break;
    case CMD_GET_FAN_SPEED:
      fields({0x12, 0x13, 0x20, 0x21});
      break;
    case 0x0100:
      fields({0x40, 0x41, 0x42, 0x50, 0x61, 0x62, 0x90, 0x91});
      break;
    case CMD_GET_SENSOR_INFORMATION:
      fields({0x40, 0x41});
      break;
    case 0x0112: {
      // Distinguish an empty field from an absent reply. Restrict results
      // to the unit number and one four-byte total for each counter.
      size_t pos = 4;
      bool found = false;
      while (pos + 2 <= msg.size()) {
        const uint8_t tag = msg[pos++], len = msg[pos++];
        const size_t size = len == 0xFF ? 0 : len;
        const size_t available = msg.size() - pos;
        if (tag == 2 || (tag >= 0x40 && tag <= 0x47)) {
          found = true;
          out += ',';
          append_hex_byte(out, tag);
          out += '=';
          if (size == 0) {
            out += len == 0xFF ? "lenFF" : "empty";
          } else if (size > available || size != (tag == 2 ? 1U : 4U)) {
            out += "invalid";
          } else {
            for (uint8_t b : msg.subspan(pos, size)) {
              append_hex_byte(out, b);
            }
          }
        }
        if (size > available) {
          break;
        }
        pos += size;
      }
      if (!found) {
        out += ",missing";
      }
      break;
    }
    case 0x0120: {
      // A Madoka can omit the trailing time slots while declaring their full
      // length. Only expose the first complete total, never an inferred zero.
      size_t pos = 4;
      bool found = false;
      while (pos + 2 <= msg.size()) {
        const uint8_t tag = msg[pos++], len = msg[pos++];
        const size_t size = len == 0xFF ? 0 : len;
        const size_t available = msg.size() - pos;
        if (tag == this->diagnostic_energy_tag_) {
          found = true;
          out += ',';
          append_hex_byte(out, tag);
          out += '=';
          if (!size) {
            out += "empty";
          } else if (std::min(size, available) < 4) {
            out += "short";
          } else {
            for (uint8_t b : msg.subspan(pos, 4)) {
              append_hex_byte(out, b);
            }
          }
        }
        if (size > available) {
          break;
        }
        pos += size;
      }
      if (!found) {
        out += ",missing";
      }
      break;
    }
    case 0x0130:
      fields({0x41}, 48);
      fields({0x45, 0x46});
      break;
    case 0x0031:
      fields({0x12, 0x20, 0x21}, 1);
      break;
    case 0x0302:
      fields({0x31, 0x32, 0x33});
      // Display setting discovery: only scalar fields in the settings range.
      for (uint8_t id = 0x30; id < 0x50; id++) {
        if ((id < 0x31 || id > 0x33) && find_arg(msg, id).size() == 1) {
          fields({id}, 1);
        }
      }
      break;
    default:
      break;
  }
  out += ';';
}

}  // namespace esphome::daikin_madoka
#endif
