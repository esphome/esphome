#pragma once

#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <vector>

#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/components/sps30/sps30.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::sps30::testing {

static constexpr uint8_t ADDRESS = 0x69;

// Keeps every write and answers reads with zero words, each followed by its CRC.
class SensirionBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size >= 2) {
      this->writes.emplace_back(data, data + size);
    }
    if (out_size > 0) {
      for (size_t i = 0; i + 3 <= out_size; i += 3) {
        out[i] = 0;
        out[i + 1] = 0;
        out[i + 2] = crc8(&out[i], 2, 0xFF, 0x31, true);
      }
    }
    return i2c::ERROR_OK;
  }

  // The last write that starts with the given command
  std::vector<uint8_t> last_write(uint16_t cmd) const {
    for (auto it = this->writes.rbegin(); it != this->writes.rend(); ++it) {
      if (((*it)[0] << 8 | (*it)[1]) == cmd)
        return *it;
    }
    return {};
  }

  std::vector<std::vector<uint8_t>> writes;
};

// A command followed by its data words, each with its CRC, as the chip expects it on the bus
inline std::vector<uint8_t> frame(uint16_t cmd, std::initializer_list<uint16_t> words) {
  std::vector<uint8_t> out{static_cast<uint8_t>(cmd >> 8), static_cast<uint8_t>(cmd)};
  for (uint16_t word : words) {
    const uint8_t bytes[2] = {static_cast<uint8_t>(word >> 8), static_cast<uint8_t>(word)};
    out.insert(out.end(), bytes, bytes + 2);
    out.push_back(crc8(bytes, 2, 0xFF, 0x31, true));
  }
  return out;
}

struct Fixture {
  SensirionBus bus;
  SPS30Component chip;

  Fixture() {
    this->chip.set_i2c_bus(&this->bus);
    this->chip.set_i2c_address(ADDRESS);
  }

  // setup() runs in two timeouts, the first one after 500 ms
  void run_setup() {
    this->chip.setup();
    for (int i = 0; i < 3; i++) {
      delay(600);
      App.scheduler.call(millis());
    }
  }
};

}  // namespace esphome::sps30::testing
