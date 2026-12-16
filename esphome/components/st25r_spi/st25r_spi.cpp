#include "st25r_spi.h"
#include "esphome/core/log.h"

namespace esphome::st25r_spi {

ESPHOME_LOG_TAG(TAG, "st25r_spi");

void ST25RSpi::setup() {
  this->spi_setup();
  st25r::ST25R::setup();
}

void ST25RSpi::dump_config() {
  st25r::ST25R::dump_config();
  LOG_PIN("  CS Pin: ", this->cs_);
}

static constexpr uint8_t SPACE_B_PREFIX = 0xFB;

// This class's own read_register/write_register hide the SPIDevice helpers
uint8_t ST25RSpi::read_register(uint8_t reg) {
  const uint8_t address = 0x40 | (reg & 0x3F);
  if (reg & 0x40) {
    return SPIDevice::read_register({SPACE_B_PREFIX, address});
  }
  return SPIDevice::read_register(address);
}

void ST25RSpi::write_register(uint8_t reg, uint8_t value) {
  const uint8_t address = reg & 0x3F;
  if (reg & 0x40) {
    SPIDevice::write_register({SPACE_B_PREFIX, address}, value);
  } else {
    SPIDevice::write_register(address, value);
  }
}

void ST25RSpi::write_command(uint8_t command) {
  this->enable();
  this->write_byte(command);
  this->disable();
}

void ST25RSpi::write_fifo(const uint8_t *data, size_t len) { this->write_registers(0x80, data, len); }

void ST25RSpi::read_fifo(uint8_t *data, size_t len) { this->read_registers(0x9F, data, len); }

}  // namespace esphome::st25r_spi
