#include "ade7953_spi.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::ade7953_spi {

ESPHOME_LOG_TAG(TAG, "ade7953");

// Datasheet requires at least 1.2µs after clearing CONFIG LOCK_BIT before raising CS
constexpr uint8_t CONFIG_LOCK_SETTLE_US = 2;

void AdE7953Spi::setup() {
  this->spi_setup();
  ade7953_base::ADE7953::setup();
}

void AdE7953Spi::dump_config() {
  ESP_LOGCONFIG(TAG, "ADE7953_spi:");
  LOG_PIN("  CS Pin: ", this->cs_);
  ade7953_base::ADE7953::dump_config();
}

static constexpr uint8_t ADE_SPI_READ = 0x80;
static constexpr uint8_t ADE_SPI_WRITE = 0x00;

bool AdE7953Spi::ade_write_8(uint16_t reg, uint8_t value) {
  const uint8_t header[]{static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg), ADE_SPI_WRITE};
  this->write_register(header, value);
  return false;
}

bool AdE7953Spi::ade_write_16(uint16_t reg, uint16_t value) {
  this->enable();
  this->write_byte16(reg);
  this->transfer_byte(0);
  this->write_byte16(value);
  if (reg == ade7953_base::CONFIG_16) {
    delayMicroseconds(CONFIG_LOCK_SETTLE_US);
  }
  this->disable();
  return false;
}

bool AdE7953Spi::ade_write_32(uint16_t reg, uint32_t value) {
  const uint8_t header[]{static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg), ADE_SPI_WRITE};
  uint8_t data[4];
  put_be32(data, value);
  this->write_registers(header, data, sizeof(data));
  return false;
}

bool AdE7953Spi::ade_read_8(uint16_t reg, uint8_t *value) {
  const uint8_t header[]{static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg), ADE_SPI_READ};
  *value = this->read_register(header);
  return false;
}

bool AdE7953Spi::ade_read_16(uint16_t reg, uint16_t *value) {
  const uint8_t header[]{static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg), ADE_SPI_READ};
  uint8_t recv[2];
  this->read_registers(header, recv, sizeof(recv));
  *value = encode_uint16(recv[0], recv[1]);
  return false;
}

bool AdE7953Spi::ade_read_32(uint16_t reg, uint32_t *value) {
  const uint8_t header[]{static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg), ADE_SPI_READ};
  uint8_t recv[4];
  this->read_registers(header, recv, sizeof(recv));
  *value = encode_uint32(recv[0], recv[1], recv[2], recv[3]);
  return false;
}

}  // namespace esphome::ade7953_spi
