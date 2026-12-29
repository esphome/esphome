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

// Keeps every write and answers reads with zero words, each followed by its CRC.
// A read after Read Device Status answers with device_status, and fails if it asks for more than those two words.
class SensirionBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size >= 2) {
      this->writes.emplace_back(data, data + size);
    }
    const uint16_t cmd = this->writes.empty() ? 0 : this->writes.back()[0] << 8 | this->writes.back()[1];
    const bool status = cmd == 0xD206;
    if (cmd == (out_size == 0 ? this->fail_write : this->fail_read) || (status && out_size > 6))
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    for (size_t i = 0; i + 3 <= out_size; i += 3) {
      const uint16_t word = !status ? 0 : i == 0 ? this->device_status >> 16 : this->device_status & 0xFFFF;
      out[i] = word >> 8;
      out[i + 1] = word & 0xFF;
      out[i + 2] = crc8(&out[i], 2, 0xFF, 0x31, true);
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
  uint32_t device_status{0};
  // Commands whose write, or the read that follows it, is not acknowledged
  uint16_t fail_write{0xFFFF};
  uint16_t fail_read{0xFFFF};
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
    // The bus answers zeros, so the product name is not detected
    this->chip.set_model(Sen5xType::SEN55);
  }

  // setup() runs in two timeouts: 1000 ms, then 0 ms as no data is ready
  void run_setup() {
    this->chip.setup();
    delay(1000);
    App.scheduler.call(millis());
    App.scheduler.call(millis());
  }
};

}  // namespace esphome::sen5x::testing
