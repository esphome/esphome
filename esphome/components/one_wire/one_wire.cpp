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
    if (this->index_ >= devices.size())
      return false;
    this->address_ = devices[this->index_];
    return true;
  }
  if (devices.size() != 1)
    return false;
  this->address_ = devices[0];
  return true;
}

bool OneWireDevice::check_address_or_index_() {
  if (this->address_ != 0 || this->select_address_())
    return true;

  const size_t count = this->bus_->get_devices().size();
  if (this->index_ != INDEX_NOT_SET) {
    ESP_LOGE(TAG, "Index %d out of range, only %zu devices found", this->index_, count);
    this->bus_->reserve_devices(this->index_ + 1);
  } else if (count == 0) {
    ESP_LOGE(TAG, "No devices, can't auto-select address");
    this->bus_->reserve_devices(2);  // Room for a second device, to notice that the choice is not clear
  } else {
    ESP_LOGE(TAG, "More than one device, can't auto-select address");
  }
  return false;
}

bool OneWireDevice::find_late_address_() {
  // The search of another device on this bus may have found it already
  if (this->select_address_())
    return true;
  // With several devices and no index, another search cannot make the choice clear
  if (this->index_ == INDEX_NOT_SET && !this->bus_->get_devices().empty())
    return false;
  this->bus_->search_again(App.get_loop_component_start_time());
  if (this->select_address_())
    return true;
  if (this->index_ == INDEX_NOT_SET && !this->bus_->get_devices().empty()) {
    ESP_LOGE(TAG, "More than one device, can't auto-select address");
  }
  return false;
}

}  // namespace esphome::one_wire
