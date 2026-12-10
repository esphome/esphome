#include "lr2021_spi_device.h"
#include "esphome/core/hal.h"

namespace esphome::lr2021 {

static constexpr uint32_t BUSY_TIMEOUT_MS = 20;

bool LR2021SpiDevice::wait_busy_(uint32_t timeout_ms) {
  if (this->asleep_) {
    // A NOP wakes the radio; BUSY stays high until it is ready
    this->asleep_ = false;
    const uint8_t nop[2]{};
    Selection selected(this->device_);
    this->device_.write_array(nop, sizeof(nop));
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
  const uint8_t header[]{uint8_t(opcode >> 8), uint8_t(opcode & 0xFF)};
  this->device_.write_registers(header, params.data(), params.size());
}

void LR2021SpiDevice::read(uint16_t opcode, std::span<const uint8_t> params, std::span<uint8_t> reply,
                           uint8_t *status) {
  this->command(opcode, params);
  if (!this->ok_ || !this->wait_busy_(BUSY_TIMEOUT_MS)) {
    this->ok_ = false;
    return;
  }
  uint8_t stat[2];
  Selection selected(this->device_);
  this->device_.read_array(stat, sizeof(stat));
  this->device_.read_array(reply.data(), reply.size());
  if (status != nullptr) {
    status[0] = stat[0];
    status[1] = stat[1];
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
  this->device_.read_array(status.data(), status.size());
}

void LR2021SpiDevice::read_fifo(std::span<uint8_t> data) {
  if (!this->ok_) {
    return;
  }
  if (!this->wait_busy_(BUSY_TIMEOUT_MS)) {
    this->ok_ = false;
    return;
  }
  const uint8_t header[]{CMD_READ_RX_FIFO >> 8, CMD_READ_RX_FIFO & 0xFF};
  this->device_.read_registers(header, data.data(), data.size());
}

}  // namespace esphome::lr2021
