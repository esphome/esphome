#include "lr2021_spi_device.h"
#include "esphome/core/hal.h"

namespace esphome::lr2021 {

static constexpr uint32_t BUSY_TIMEOUT_MS = 20;

bool LR2021SpiDevice::wait_busy_(uint32_t timeout_ms) {
  if (this->asleep_) {
    // A NOP wakes the radio; BUSY stays high until it is ready
    this->asleep_ = false;
    Selection selected(this->device_);
    this->device_.transfer_byte(0);
    this->device_.transfer_byte(0);
  }
  const uint32_t start = millis();
  while (this->busy_pin_->digital_read()) {
    if (millis() - start > timeout_ms) {
      return false;
    }
  }
  return true;
}

void LR2021SpiDevice::wait_ready(uint32_t timeout_ms) {
  if (this->ok_ && !this->wait_busy_(timeout_ms)) {
    this->ok_ = false;
  }
}

void LR2021SpiDevice::command(uint16_t opcode, std::span<const uint8_t> params) {
  if (!this->ok_) {
    return;
  }
  if (!this->wait_busy_(BUSY_TIMEOUT_MS)) {
    this->ok_ = false;
    return;
  }
  Selection selected(this->device_);
  this->device_.transfer_byte(opcode >> 8);
  this->device_.transfer_byte(opcode & 0xFF);
  for (auto byte : params) {
    this->device_.transfer_byte(byte);
  }
}

void LR2021SpiDevice::read(uint16_t opcode, std::span<const uint8_t> params, std::span<uint8_t> reply,
                           uint8_t *status) {
  this->command(opcode, params);
  if (!this->ok_ || !this->wait_busy_(BUSY_TIMEOUT_MS)) {
    this->ok_ = false;
    return;
  }
  Selection selected(this->device_);
  const uint8_t stat1 = this->device_.transfer_byte(0);
  const uint8_t stat2 = this->device_.transfer_byte(0);
  if (status != nullptr) {
    status[0] = stat1;
    status[1] = stat2;
  }
  for (auto &byte : reply) {
    byte = this->device_.transfer_byte(0);
  }
}

void LR2021SpiDevice::read_status(std::span<uint8_t, 6> status) {
  if (!this->ok_) {
    return;
  }
  if (!this->wait_busy_(BUSY_TIMEOUT_MS)) {
    this->ok_ = false;
    return;
  }
  // Zero bytes are a NOP command, which clocks out the status
  Selection selected(this->device_);
  for (auto &byte : status) {
    byte = this->device_.transfer_byte(0);
  }
}

void LR2021SpiDevice::read_fifo(std::span<uint8_t> data) {
  if (!this->ok_) {
    return;
  }
  if (!this->wait_busy_(BUSY_TIMEOUT_MS)) {
    this->ok_ = false;
    return;
  }
  Selection selected(this->device_);
  this->device_.transfer_byte(CMD_READ_RX_FIFO >> 8);
  this->device_.transfer_byte(CMD_READ_RX_FIFO & 0xFF);
  for (auto &byte : data) {
    byte = this->device_.transfer_byte(0);
  }
}

}  // namespace esphome::lr2021
