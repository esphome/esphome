#include "one_wire.h"
#include "esphome/core/application.h"

namespace esphome::one_wire {

ESPHOME_LOG_TAG(TAG, "one_wire");

bool OneWireDevice::send_command_(uint8_t cmd) {
  if (!this->bus_->select(this->address_))
    return false;
  this->bus_->write8(cmd);
  return true;
}

bool OneWireDevice::select_address_() {
  const auto &devices = this->bus_->get_devices();
  if (this->index_ != INDEX_NOT_SET) {
    if (this->index_ >= this->bus_->get_device_count())
      return false;
    this->address_ = devices[this->index_];
    return true;
  }
  if (this->bus_->get_device_count() != 1)
    return false;
  this->address_ = devices[0];
  return true;
}

bool OneWireDevice::check_address_or_index_(bool find_late) {
  if (this->address_ != 0 || this->select_address_())
    return true;

  const size_t count = this->bus_->get_device_count();
  uint8_t expected = 0;
  if (this->index_ != INDEX_NOT_SET) {
    ESP_LOGE(TAG, "Index %d out of range, only %zu devices found", this->index_, count);
    expected = this->index_ + 1;
  } else if (count == 0) {
    ESP_LOGE(TAG, "No devices, can't auto-select address");
    expected = 2;  // A second device shows that the choice is not clear
  } else {
    this->report_ambiguous_();
  }
  if (find_late)
    this->bus_->expect_devices(expected);
  return false;
}

bool OneWireDevice::find_late_address_() {
  // Already set, or found by an earlier search, maybe one that another device started
  if (this->address_ != 0 || this->select_address_())
    return true;
  if (this->index_ == INDEX_NOT_SET && this->bus_->get_device_count() != 0) {
    // Another search cannot make the choice clear
    this->report_ambiguous_();
  } else {
    this->bus_->search_again(App.get_loop_component_start_time());
  }
  return false;
}

void OneWireDevice::report_ambiguous_() {
  if (this->ambiguous_reported_)
    return;
  this->ambiguous_reported_ = true;
  ESP_LOGE(TAG, "More than one device, can't auto-select address");
}

}  // namespace esphome::one_wire
