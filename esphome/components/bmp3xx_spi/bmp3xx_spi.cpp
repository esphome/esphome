#include "bmp3xx_spi.h"
#include <cinttypes>

namespace esphome::bmp3xx_spi {

ESPHOME_LOG_TAG(TAG, "bmp3xx_spi.sensor");

uint8_t set_bit(uint8_t num, int position) {
  int mask = 1 << position;
  return num | mask;
}

uint8_t clear_bit(uint8_t num, int position) {
  int mask = 1 << position;
  return num & ~mask;
}

void BMP3XXSPIComponent::setup() {
  this->spi_setup();
  BMP3XXComponent::setup();
}

bool BMP3XXSPIComponent::read_byte(uint8_t a_register, uint8_t *data) {
  // The sensor sends one dummy byte before the data on an SPI read
  const uint8_t header[]{set_bit(a_register, 7), 0x00};
  *data = this->read_register(header);
  return true;
}

bool BMP3XXSPIComponent::write_byte(uint8_t a_register, uint8_t data) {
  this->write_register(clear_bit(a_register, 7), data);
  return true;
}

bool BMP3XXSPIComponent::read_bytes(uint8_t a_register, uint8_t *data, size_t len) {
  const uint8_t header[]{set_bit(a_register, 7), 0x00};
  this->read_registers(header, data, len);
  return true;
}

bool BMP3XXSPIComponent::write_bytes(uint8_t a_register, uint8_t *data, size_t len) {
  this->write_registers(clear_bit(a_register, 7), data, len);
  return true;
}

}  // namespace esphome::bmp3xx_spi
