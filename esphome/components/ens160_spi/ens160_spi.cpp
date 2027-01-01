#include <cstdint>
#include <cstddef>

#include "ens160_spi.h"
#include <esphome/components/ens160_base/ens160_base.h>

namespace esphome::ens160_spi {

ESPHOME_LOG_TAG(TAG, "ens160_spi.sensor");

inline uint8_t reg_read(uint8_t reg) { return (reg << 1) | 0x01; }

inline uint8_t reg_write(uint8_t reg) { return (reg << 1) & 0xFE; }

void ENS160SPIComponent::setup() {
  this->spi_setup();
  ENS160Component::setup();
};

void ENS160SPIComponent::dump_config() {
  ENS160Component::dump_config();
  LOG_PIN("  CS Pin: ", this->cs_);
}

bool ENS160SPIComponent::read_byte(uint8_t a_register, uint8_t *data) {
  *data = this->read_register(reg_read(a_register));
  return true;
}

bool ENS160SPIComponent::write_byte(uint8_t a_register, uint8_t data) {
  this->write_register(reg_write(a_register), data);
  return true;
}

bool ENS160SPIComponent::read_bytes(uint8_t a_register, uint8_t *data, size_t len) {
  this->read_registers(reg_read(a_register), data, len);
  return true;
}

bool ENS160SPIComponent::write_bytes(uint8_t a_register, uint8_t *data, size_t len) {
  this->write_registers(reg_write(a_register), data, len);
  return true;
}

}  // namespace esphome::ens160_spi
