#pragma once

#include <array>
#include <cstdint>

#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/core/helpers.h"

namespace esphome::scd4x::testing {

static constexpr uint8_t ADDRESS = 0x62;
static constexpr uint16_t CMD_GET_SERIAL_NUMBER = 0x3682;
static constexpr uint16_t CMD_GET_DATA_READY_STATUS = 0xe4b8;
static constexpr uint16_t CMD_READ_MEASUREMENT = 0xec05;
// Datasheet 3.9.2: the sensor answers 0x8000 when no data is ready; only the low 11 bits carry the status
static constexpr uint16_t STATUS_NOT_READY = 0x8000;
static constexpr uint16_t STATUS_READY = 0x8006;

// An SCD4x that answers get_data_ready_status like the datasheet example and NACKs read_measurement
// when its buffer is empty (datasheet 3.6.2).
class SCD4XBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    if (address != ADDRESS)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (size >= 2) {
      this->command_ = encode_uint16(data[0], data[1]);
      if (this->command_ == CMD_READ_MEASUREMENT)
        this->read_measurement_commands++;
    }
    if (out_size == 0)
      return i2c::ERROR_OK;

    std::array<uint16_t, 3> words{};
    switch (this->command_) {
      case CMD_GET_SERIAL_NUMBER:
        words = {0x1234, 0x5678, 0x9abc};
        break;
      case CMD_GET_DATA_READY_STATUS:
        words[0] = this->data_ready ? STATUS_READY : STATUS_NOT_READY;
        break;
      case CMD_READ_MEASUREMENT:
        if (!this->data_ready)
          return i2c::ERROR_NOT_ACKNOWLEDGED;
        words = this->measurement;
        this->data_ready = false;  // the buffer is emptied upon read-out
        break;
      default:
        return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    for (size_t i = 0; i < out_size / 3 && i < words.size(); i++) {
      out[i * 3] = words[i] >> 8;
      out[i * 3 + 1] = words[i] & 0xFF;
      out[i * 3 + 2] = crc8(&out[i * 3], 2, 0xFF, 0x31, true);
    }
    return i2c::ERROR_OK;
  }

  bool data_ready{false};
  // 800 ppm, 20 °C (-45 + 175 * 24342 / 65536), 50 %RH (100 * 32768 / 65536)
  std::array<uint16_t, 3> measurement{800, 24342, 32768};
  int read_measurement_commands{0};

 protected:
  uint16_t command_{0};
};

}  // namespace esphome::scd4x::testing
