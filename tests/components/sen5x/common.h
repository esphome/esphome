#pragma once

#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <vector>

#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/components/sen5x/sen5x.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::sen5x::testing {

static constexpr uint8_t ADDRESS = 0x69;

// Keeps every write and answers reads with CRC-protected words: the product name for 0xD014, zeros otherwise.
class SensirionBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size >= 2) {
      this->writes.emplace_back(data, data + size);
      this->command = (data[0] << 8) | data[1];
    }
    if (out_size > 0) {
      static const char NAME[] = "SEN55";
      for (size_t i = 0; i + 3 <= out_size; i += 3) {
        size_t word = i / 3;
        uint8_t hi = 0, lo = 0;
        if (this->command == 0xD014 && word * 2 < sizeof(NAME)) {
          hi = NAME[word * 2];
          lo = word * 2 + 1 < sizeof(NAME) ? NAME[word * 2 + 1] : 0;
        }
        out[i] = hi;
        out[i + 1] = lo;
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
  uint16_t command{0};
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
  SEN5XComponent chip;

  Fixture() {
    this->chip.set_i2c_bus(&this->bus);
    this->chip.set_i2c_address(ADDRESS);
  }

  // setup() runs in two timeouts, the first one after 1000 ms
  void run_setup() {
    this->chip.setup();
    for (int i = 0; i < 3; i++) {
      delay(1100);
      App.scheduler.call(millis());
    }
  }
};

}  // namespace esphome::sen5x::testing
