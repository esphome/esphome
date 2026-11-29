#include "ble_client_state.h"

namespace esphome::ble_device_base {

const char *client_state_to_string(ClientState state) {
  switch (state) {
    case ClientState::INIT:
      return "INIT";
    case ClientState::DISCONNECTING:
      return "DISCONNECTING";
    case ClientState::IDLE:
      return "IDLE";
    case ClientState::DISCOVERED:
      return "DISCOVERED";
    case ClientState::CONNECTING:
      return "CONNECTING";
    case ClientState::CONNECTED:
      return "CONNECTED";
    case ClientState::ESTABLISHED:
      return "ESTABLISHED";
    default:
      return "UNKNOWN";
  }
}

bool RelaxedConnParams::establish_failed(uint64_t address) {
  int8_t index = this->find_(address);
  if (index >= 0) {
    this->remove_(index);
    return false;
  }
  uint8_t slot = this->count_ < MAX_ADDRESSES ? this->count_++ : this->next_;
  this->next_ = (slot + 1) % MAX_ADDRESSES;
  this->addresses_[slot] = address;
  return true;
}

void RelaxedConnParams::discovery_dropped(uint64_t address) {
  int8_t index = this->find_(address);
  if (index >= 0)
    this->remove_(index);
}

int8_t RelaxedConnParams::find_(uint64_t address) const {
  for (uint8_t i = 0; i < this->count_; i++) {
    if (this->addresses_[i] == address)
      return static_cast<int8_t>(i);
  }
  return -1;
}

void RelaxedConnParams::remove_(int8_t index) {
  this->count_--;
  this->addresses_[index] = this->addresses_[this->count_];
}

}  // namespace esphome::ble_device_base
