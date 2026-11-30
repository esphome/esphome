#include "relaxed_conn_params.h"

#include <algorithm>

namespace esphome::bluetooth_connection {

bool RelaxedConnParams::use_relaxed(uint64_t address) const {
  int8_t index = this->find_(address);
  return index >= 0 && (this->entries_[index] & RELAXED_FLAG) != 0;
}

RelaxedStep RelaxedConnParams::establish_failed(uint64_t address, bool opened_relaxed) {
  if (opened_relaxed) {
    this->remove_(address);
    return RelaxedStep::RELAXED_STEP_CLEARED;
  }
  int8_t index = this->find_(address);
  if (index >= 0) {
    this->entries_[index] |= RELAXED_FLAG;
    return RelaxedStep::RELAXED_STEP_RELAXED;
  }
  if (this->count_ == MAX_ADDRESSES)
    this->erase_(0);
  this->entries_[this->count_++] = address;
  return RelaxedStep::RELAXED_STEP_STRIKE;
}

void RelaxedConnParams::fast_connected(uint64_t address) {
  int8_t index = this->find_(address);
  if (index >= 0 && (this->entries_[index] & RELAXED_FLAG) == 0)
    this->erase_(index);
}

bool RelaxedConnParams::discovery_ended_early(uint64_t address, bool opened_relaxed) {
  return opened_relaxed && this->remove_(address);
}

bool RelaxedConnParams::remove_(uint64_t address) {
  int8_t index = this->find_(address);
  if (index < 0)
    return false;
  this->erase_(index);
  return true;
}

int8_t RelaxedConnParams::find_(uint64_t address) const {
  for (uint8_t i = 0; i < this->count_; i++) {
    if ((this->entries_[i] & ~RELAXED_FLAG) == address)
      return static_cast<int8_t>(i);
  }
  return -1;
}

void RelaxedConnParams::erase_(uint8_t index) {
  std::copy(this->entries_.begin() + index + 1, this->entries_.begin() + this->count_, this->entries_.begin() + index);
  this->count_--;
}

}  // namespace esphome::bluetooth_connection
