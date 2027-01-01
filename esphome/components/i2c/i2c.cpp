#include "i2c.h"

#include <span>

#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cstring>

namespace esphome::i2c {

ESPHOME_LOG_TAG(TAG, "i2c");

// Addresses 0x08 to 0x77; the others are reserved
static constexpr uint8_t SCAN_FIRST_ADDRESS = 0x08;
static constexpr uint8_t SCAN_END_ADDRESS = 0x78;
static constexpr uint8_t SCAN_RESULT_ERROR = 0x80;

void I2CBus::i2c_scan_() {
  uint8_t results[SCAN_END_ADDRESS - SCAN_FIRST_ADDRESS];
  size_t count = 0;
  for (uint8_t address = SCAN_FIRST_ADDRESS; address != SCAN_END_ADDRESS; address++) {
    auto err = this->write_readv(address, nullptr, 0, nullptr, 0);
    if (err == ERROR_OK) {
      results[count++] = address;
    } else if (err == ERROR_UNKNOWN) {
      results[count++] = address | SCAN_RESULT_ERROR;
    }
    // it takes 16sec to scan on nrf52. It prevents board reset.
    arch_feed_wdt();
  }
  this->scan_results_.set(results, count);
}

void I2CBus::dump_scan_results_() {
  if (!this->scan_)
    return;
  ESP_LOGCONFIG(TAG, "Results from bus scan:");
  if (this->scan_results_.empty()) {
    ESP_LOGCONFIG(TAG, "Found no devices");
    return;
  }
  for (uint8_t result : std::span<const uint8_t>(this->scan_results_)) {
    if (result & SCAN_RESULT_ERROR) {
      ESP_LOGE(TAG, "Unknown error at address 0x%02X", result & ~SCAN_RESULT_ERROR);
    } else {
      ESP_LOGCONFIG(TAG, "Found device at address 0x%02X", result);
    }
  }
}

void log_wrong_chip_id(uint8_t id, uint8_t expected) {
  ESP_LOGE(TAG, "Wrong chip ID 0x%02X, expected 0x%02X", id, expected);
}

ErrorCode I2CDevice::read_register(uint8_t a_register, uint8_t *data, size_t len) {
  return bus_->write_readv(this->address_, &a_register, 1, data, len);
}

ErrorCode I2CDevice::read_register16(uint16_t a_register, uint8_t *data, size_t len) {
  a_register = convert_big_endian(a_register);
  return bus_->write_readv(this->address_, reinterpret_cast<const uint8_t *>(&a_register), 2, data, len);
}

ErrorCode I2CBus::write_prefixed(uint8_t address, const uint8_t *prefix, size_t prefix_len, const uint8_t *data,
                                 size_t len) {
  SmallBufferWithHeapFallback<20> buffer_alloc(prefix_len + len);
  uint8_t *buffer = buffer_alloc.get();
  // memcpy needs valid pointers even for a zero length
  if (prefix_len != 0)
    std::memcpy(buffer, prefix, prefix_len);
  if (len != 0)
    std::memcpy(buffer + prefix_len, data, len);
  return this->write_readv(address, buffer, prefix_len + len, nullptr, 0);
}

ErrorCode I2CDevice::write_register(uint8_t a_register, const uint8_t *data, size_t len) const {
  return this->bus_->write_prefixed(this->address_, &a_register, 1, data, len);
}

ErrorCode I2CDevice::write_register16(uint16_t a_register, const uint8_t *data, size_t len) const {
  uint8_t reg[2];
  put_be16(reg, a_register);
  return this->bus_->write_prefixed(this->address_, reg, sizeof(reg), data, len);
}

bool I2CDevice::write_registers(const I2CRegValue *table, size_t count) const {
  for (size_t i = 0; i < count; i++) {
    // A RAM copy, not a reference into flash: the bus may DMA from it (nRF52 TWIM cannot read flash)
    const I2CRegValue entry = progmem_load(&table[i]);
    if (this->bus_->write_readv(this->address_, reinterpret_cast<const uint8_t *>(&entry), sizeof(entry), nullptr, 0) !=
        ERROR_OK) {
      ESP_LOGW(TAG, "Writing register 0x%02X (table entry %u) to 0x%02X failed", entry.reg, static_cast<unsigned>(i),
               this->address_);
      return false;
    }
  }
  return true;
}

bool I2CDevice::read_bytes_16(uint8_t a_register, uint16_t *data, uint8_t len) {
  if (read_register(a_register, reinterpret_cast<uint8_t *>(data), len * 2) != ERROR_OK)
    return false;
  for (size_t i = 0; i < len; i++)
    data[i] = i2ctohs(data[i]);
  return true;
}

bool I2CDevice::update_register(uint8_t a_register, uint8_t mask, uint8_t value) {
  uint8_t data;
  if (!this->read_byte(a_register, &data))
    return false;
  const uint8_t updated = (data & ~mask) | (value & mask);
  ESP_LOGV(TAG, "Register 0x%02X: 0x%02X -> 0x%02X", a_register, data, updated);
  return this->write_byte(a_register, updated);
}

bool I2CDevice::update_register16(uint16_t a_register, uint8_t mask, uint8_t value) {
  uint8_t data;
  if (!this->read_byte_reg16(a_register, &data))
    return false;
  const uint8_t updated = (data & ~mask) | (value & mask);
  ESP_LOGV(TAG, "Register 0x%04X: 0x%02X -> 0x%02X", a_register, data, updated);
  return this->write_byte_reg16(a_register, updated);
}

bool I2CDevice::write_bytes_16(uint8_t a_register, const uint16_t *data, uint8_t len) const {
  const size_t size = 1 + len * 2;
  SmallBufferWithHeapFallback<17> buffer_alloc(size);  // Register plus up to 8 words
  uint8_t *buffer = buffer_alloc.get();

  buffer[0] = a_register;
  for (size_t i = 0; i < len; i++) {
    put_be16(buffer + 1 + i * 2, data[i]);
  }
  return this->bus_->write_readv(this->address_, buffer, size, nullptr, 0) == ERROR_OK;
}

bool I2CDevice::write_byte_16(uint8_t a_register, uint16_t data) const {
  const uint8_t buffer[3] = {a_register, static_cast<uint8_t>(data >> 8), static_cast<uint8_t>(data)};
  return this->bus_->write_readv(this->address_, buffer, sizeof(buffer), nullptr, 0) == ERROR_OK;
}

bool I2CDevice::write_byte_16_le(uint8_t a_register, uint16_t data) const {
  const uint8_t buffer[3] = {a_register, static_cast<uint8_t>(data), static_cast<uint8_t>(data >> 8)};
  return this->bus_->write_readv(this->address_, buffer, sizeof(buffer), nullptr, 0) == ERROR_OK;
}

I2CRegister &I2CRegister::operator=(uint8_t value) {
  this->parent_->write_register(this->register_, &value, 1);
  return *this;
}
I2CRegister &I2CRegister::operator&=(uint8_t value) {
  value &= get();
  this->parent_->write_register(this->register_, &value, 1);
  return *this;
}
I2CRegister &I2CRegister::operator|=(uint8_t value) {
  value |= get();
  this->parent_->write_register(this->register_, &value, 1);
  return *this;
}

uint8_t I2CRegister::get() const {
  uint8_t value = 0x00;
  this->parent_->read_register(this->register_, &value, 1);
  return value;
}

I2CRegister16 &I2CRegister16::operator=(uint8_t value) {
  this->parent_->write_register16(this->register_, &value, 1);
  return *this;
}
I2CRegister16 &I2CRegister16::operator&=(uint8_t value) {
  value &= get();
  this->parent_->write_register16(this->register_, &value, 1);
  return *this;
}
I2CRegister16 &I2CRegister16::operator|=(uint8_t value) {
  value |= get();
  this->parent_->write_register16(this->register_, &value, 1);
  return *this;
}

uint8_t I2CRegister16::get() const {
  uint8_t value = 0x00;
  this->parent_->read_register16(this->register_, &value, 1);
  return value;
}

}  // namespace esphome::i2c
