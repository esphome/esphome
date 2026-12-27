#include "st25r_i2c.h"
#include "esphome/core/log.h"
#include <cstring>

namespace esphome::st25r_i2c {

ESPHOME_LOG_TAG(TAG, "st25r_i2c");

static constexpr uint8_t SPACE_B_PREFIX = 0xFB;
static constexpr uint8_t MODE_READ_REGISTER = 0x40;
static constexpr uint8_t MODE_LOAD_FIFO = 0x80;
static constexpr uint8_t MODE_READ_FIFO = 0x9F;

void ST25RI2C::dump_config() {
  st25r::ST25R::dump_config();
  LOG_I2C_DEVICE(this);
}

// This class's own read_register/write_register hide the I2CDevice helpers
uint8_t ST25RI2C::read_register(uint8_t reg) {
  const uint8_t header[2] = {SPACE_B_PREFIX, static_cast<uint8_t>(MODE_READ_REGISTER | (reg & 0x3F))};
  const size_t skip = (reg & 0x40) ? 0 : 1;
  uint8_t value;
  const i2c::ErrorCode err = this->write_read(header + skip, sizeof(header) - skip, &value, 1);
  // 0 reads as "no interrupt" and "FIFO empty", so a failed transfer ends the scan through its timeout
  return this->status_comm_result(err == i2c::ERROR_OK) ? value : 0;
}

void ST25RI2C::write_register(uint8_t reg, uint8_t value) {
  const uint8_t data[3] = {SPACE_B_PREFIX, static_cast<uint8_t>(reg & 0x3F), value};
  const size_t skip = (reg & 0x40) ? 0 : 1;
  this->status_comm_result(this->write(data + skip, sizeof(data) - skip) == i2c::ERROR_OK);
}

void ST25RI2C::write_command(uint8_t command) { this->status_comm_result(this->write(&command, 1) == i2c::ERROR_OK); }

void ST25RI2C::write_fifo(const uint8_t *data, size_t len) {
  this->status_comm_result(I2CDevice::write_register(MODE_LOAD_FIFO, data, len) == i2c::ERROR_OK);
}

void ST25RI2C::read_fifo(uint8_t *data, size_t len) {
  if (!this->status_comm_result(I2CDevice::read_register(MODE_READ_FIFO, data, len) == i2c::ERROR_OK))
    memset(data, 0, len);
}

}  // namespace esphome::st25r_i2c
