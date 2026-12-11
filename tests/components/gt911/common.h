#pragma once

#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "esphome/core/application.h"
#include "esphome/core/gpio.h"
#include "esphome/components/gt911/touchscreen/gt911_touchscreen.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::gt911::testing {

struct EventLog {
  std::vector<std::pair<std::string, uint32_t>> events;
  void add(const std::string &name) { this->events.emplace_back(name, millis()); }
};

// A pin that records its level, how often it was raised and, with a log, its mode changes and writes.
class FakePin final : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {
    if (this->log != nullptr)
      this->log->add(this->name + ((flags & gpio::FLAG_OUTPUT) ? " output" : " input"));
  }
  gpio::Flags get_flags() const override { return gpio::FLAG_OUTPUT; }
  bool digital_read() override { return this->level; }
  void digital_write(bool value) override {
    if (value && !this->level)
      this->rising_edges++;
    this->level = value;
    if (this->log != nullptr)
      this->log->add(this->name + (value ? " high" : " low"));
  }
  bool level{false};
  uint32_t rising_edges{0};
  std::string name{"pin"};
  EventLog *log{nullptr};
};

// A 2-byte write selects a register that the next plain read returns; longer writes are ignored.
class RegisterBus final : public i2c::I2CBus {
 public:
  std::map<uint16_t, std::vector<uint8_t>> registers;
  std::map<uint16_t, uint32_t> reads;
  uint16_t pointer{0};
  bool fail{false};
  uint8_t only_address{0};
  EventLog *log{nullptr};

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (this->fail || (this->only_address != 0 && address != this->only_address))
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (size == 2)
      this->pointer = encode_uint16(data[0], data[1]);
    if (out_size != 0) {
      this->reads[this->pointer]++;
      if (this->log != nullptr && this->pointer == 0x8047)
        this->log->add("config read");
      auto &value = this->registers[this->pointer];
      value.resize(std::max(value.size(), out_size));
      std::memcpy(out, value.data(), out_size);
    }
    return i2c::ERROR_OK;
  }

  // A ready report with no touch points and the given key bits
  void set_keys(uint8_t keys) {
    this->registers[0x814E] = {0x80};
    this->registers[0x814F] = {keys};
  }
};

template<typename F> void run_until(F done, uint32_t max_ms) {
  const uint32_t start = millis();
  while (true) {
    App.scheduler.call(millis());
    if (done() || millis() - start >= max_ms)
      return;
    delay(5);
  }
}

inline void run_until_idle(uint32_t max_ms) {
  run_until([] { return !App.scheduler.next_schedule_in(millis()).has_value(); }, max_ms);
}

}  // namespace esphome::gt911::testing
