#include "as3935_spi.h"
#include "esphome/core/log.h"

namespace esphome::as3935_spi {

ESPHOME_LOG_TAG(TAG, "as3935_spi");

void SPIAS3935Component::setup() {
  this->spi_setup();
  AS3935Component::setup();
}

void SPIAS3935Component::dump_config() {
  AS3935Component::dump_config();
  LOG_PIN("  CS Pin: ", this->cs_);
}

void SPIAS3935Component::write_register(uint8_t reg, uint8_t mask, uint8_t bits, uint8_t start_pos) {
  uint8_t write_reg = this->read_register(reg);

  write_reg &= (~mask);
  write_reg |= (bits << start_pos);

  // This class's own read_register/write_register hide the SPIDevice helpers
  SPIDevice::write_register(reg, write_reg);
}

uint8_t SPIAS3935Component::read_register(uint8_t reg) {
  uint8_t value = 0;
  this->enable();
  this->write_byte(reg | SPI_READ_M);
  value = this->read_byte();
  // According to datsheet, the chip select must be written HIGH, LOW, HIGH
  // to correctly end the READ command.
  pulse_pin(this->cs_, true);
  this->disable();
  ESP_LOGV(TAG, "read_register_: %d", value);
  return value;
}

}  // namespace esphome::as3935_spi
