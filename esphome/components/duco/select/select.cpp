#include "select.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::duco {

ESPHOME_LOG_TAG(TAG, "duco.select");

// Box code of each option, in the order of DUCO_MODE_OPTIONS in __init__.py
static constexpr uint8_t MODE_CODES[] PROGMEM = {
    0x00,  // AUTO
    0x04,  // MAN1
    0x05,  // MAN2
    0x06,  // MAN3
    0x07,  // EMPT
    0x08,  // CNT1
    0x09,  // CNT2
    0x0a,  // CNT3
    0x84,  // MAN1x2
    0x85,  // MAN2x2
    0x86,  // MAN3x2
    0xc4,  // MAN1x3
    0xc5,  // MAN2x3
    0xc6,  // MAN3x3
};

void DucoSelect::update() { this->parent_->send(this, FUNCTION_NODE, {0x02, 0x01}); }

void DucoSelect::receive_response(const DucoMessage &message) {
  if (message.size < 1)
    return;
  for (size_t i = 0; i < sizeof(MODE_CODES); i++) {
    if (progmem_read_byte(&MODE_CODES[i]) == message.data[0]) {
      this->publish_state(i);
      return;
    }
  }
  ESP_LOGV(TAG, "Unknown mode %02X", message.data[0]);
}

void DucoSelect::control(size_t index) {
  // The next update reads the new mode back
  this->parent_->send(nullptr, FUNCTION_NODE, {0x04, 0x01, progmem_read_byte(&MODE_CODES[index])});
}

static constexpr uint8_t BYPASS_ADDRESS = 0x01;
static constexpr uint8_t BYPASS_GROUP = 0x0a;
static constexpr uint8_t BYPASS_PARAMETER = 0x10;
static constexpr uint8_t BYPASS_CODES[] PROGMEM = {0x00, 0x02, 0x01};
static constexpr uint8_t ADAPTIVE_BYPASS_CODES[] PROGMEM = {0x01, 0x00};
static constexpr uint32_t BYPASS_READBACK_DELAY_MS = 1500;
static constexpr uint32_t BYPASS_READBACK_TIMEOUT_ID = 0;

DucoParameterSelect::DucoParameterSelect(uint8_t parameter)
    : codes_(parameter == BYPASS_PARAMETER ? BYPASS_CODES : ADAPTIVE_BYPASS_CODES),
      parameter_(parameter),
      code_count_(parameter == BYPASS_PARAMETER ? sizeof(BYPASS_CODES) : sizeof(ADAPTIVE_BYPASS_CODES)) {}

void DucoParameterSelect::update() {
  this->write_pending_ = false;
  this->parent_->send(this, FUNCTION_PARAMETER, {0x00, this->parameter_, BYPASS_GROUP});
}

void DucoParameterSelect::receive_response(const DucoMessage &message) {
  if (this->write_pending_) {
    ESP_LOGV(TAG, "Parameter %02X write response id %u, scheduling readback", this->parameter_, message.id);
    this->set_timeout(BYPASS_READBACK_TIMEOUT_ID, BYPASS_READBACK_DELAY_MS, [this]() { this->update(); });
    return;
  }
  ESP_LOGV(TAG, "Parameter %02X read response id %u, length %u", this->parameter_, message.id, message.size);
  if (message.size < 4)
    return;
  for (size_t i = 0; i < this->code_count_; i++) {
    if (message.data[3] == progmem_read_byte(&this->codes_[i])) {
      this->publish_state(i);
      return;
    }
  }
}

void DucoParameterSelect::control(size_t index) {
  this->cancel_timeout(BYPASS_READBACK_TIMEOUT_ID);
  this->write_pending_ = true;
  this->parent_->send(this, FUNCTION_PARAMETER,
                      {BYPASS_ADDRESS, this->parameter_, BYPASS_GROUP, progmem_read_byte(&this->codes_[index]), 0, 0, 0});
}

}  // namespace esphome::duco
