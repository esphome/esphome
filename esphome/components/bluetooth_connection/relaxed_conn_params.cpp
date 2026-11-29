#include "relaxed_conn_params.h"

namespace esphome::bluetooth_connection {

bool RelaxedConnParams::use_relaxed(uint64_t address) const {
  int8_t index = this->find_(address);
  return index >= 0 && this->relaxed_[index];
}

RelaxedStep RelaxedConnParams::establish_failed(uint64_t address) {
  int8_t index = this->find_(address);
  if (index >= 0) {
    if (this->relaxed_[index]) {
      this->erase_(index);
      return RelaxedStep::RELAXED_STEP_CLEARED;
    }
    this->relaxed_[index] = true;
    return RelaxedStep::RELAXED_STEP_RELAXED;
  }
  if (this->count_ == MAX_ADDRESSES)
    this->erase_(0);
  this->addresses_[this->count_] = address;
  this->relaxed_[this->count_++] = false;
  return RelaxedStep::RELAXED_STEP_STRIKE;
}

void RelaxedConnParams::fast_connected(uint64_t address) {
  int8_t index = this->find_(address);
  if (index >= 0 && !this->relaxed_[index])
    this->erase_(index);
}

bool RelaxedConnParams::remove(uint64_t address) {
  int8_t index = this->find_(address);
  if (index < 0)
    return false;
  this->erase_(index);
  return true;
}

int8_t RelaxedConnParams::find_(uint64_t address) const {
  for (uint8_t i = 0; i < this->count_; i++) {
    if (this->addresses_[i] == address)
      return static_cast<int8_t>(i);
  }
  return -1;
}

void RelaxedConnParams::erase_(uint8_t index) {
  this->count_--;
  for (uint8_t i = index; i < this->count_; i++) {
    this->addresses_[i] = this->addresses_[i + 1];
    this->relaxed_[i] = this->relaxed_[i + 1];
  }
}

}  // namespace esphome::bluetooth_connection
