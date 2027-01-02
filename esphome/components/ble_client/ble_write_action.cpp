#include "ble_write_action.h"

#ifdef USE_BLE_CLIENT_GATT_NODES

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::ble_client {

ESPHOME_LOG_TAG(TAG, "ble_client.automation");

// Maximum bytes to log in hex format for BLE writes (many logging buffers are 256 chars)
static constexpr size_t BLE_WRITE_MAX_LOG_BYTES = 64;

bool BLEClientWriteNode::write(const uint8_t *data, size_t len) {
  if (!this->parent()->connected()) {
    ESP_LOGW(TAG, "Cannot write to BLE characteristic - not connected");
    return false;
  }
  if (this->char_handle_ == 0) {
    ESP_LOGW(TAG, "Cannot write to BLE characteristic - characteristic was not resolved");
    return false;
  }
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERY_VERBOSE
  char hex_buf[format_hex_pretty_size(BLE_WRITE_MAX_LOG_BYTES)];
  ESP_LOGVV(TAG, "Will write %d bytes: %s", len, format_hex_pretty_to(hex_buf, data, len));
#endif
  int err = this->parent()->write_characteristic(this->char_handle_, data, len, this->write_response_, this);
  if (err != 0) {
    ESP_LOGE(TAG, "Error writing to characteristic: %d!", err);
    return false;
  }
  return true;
}

void BLEClientWriteNode::on_connected() {
  // A re-discovery must not keep a stale handle
  this->char_handle_ = 0;
  const auto chr = this->parent()->find_gatt_characteristic(this->service_uuid_, this->char_uuid_);
  char char_buf[ble_device_base::UUID_STR_LEN];
  this->char_uuid_.to_str(char_buf);
  if (chr.handle == 0) {
    char service_buf[ble_device_base::UUID_STR_LEN];
    ESP_LOGW(TAG, "Characteristic %s was not found in service %s", char_buf, this->service_uuid_.to_str(service_buf));
    return;
  }
  if ((chr.properties & (ble_device_base::GATT_CHAR_PROP_WRITE | ble_device_base::GATT_CHAR_PROP_WRITE_NO_RSP)) == 0) {
    ESP_LOGE(TAG, "Characteristic %s does not allow writing", char_buf);
    return;
  }
  this->write_response_ = (chr.properties & ble_device_base::GATT_CHAR_PROP_WRITE) != 0;
  this->char_handle_ = chr.handle;
  ESP_LOGD(TAG, "Found characteristic %s on device %s", char_buf, this->parent()->address_str());
}

bool BLEClientWriteNode::take_write_result_(uint16_t handle, int error) {
  if (handle != this->char_handle_) {
    // A parked chain waiting on a completion that never matches would
    // otherwise stall silently until disconnect.
    ESP_LOGD(TAG, "Write result for handle 0x%04x ignored, waiting on 0x%04x", handle, this->char_handle_);
    return false;
  }
  if (!this->parent()->is_result_for(this))
    return false;  // another action's write to the same characteristic
  if (error != 0) {
    // Continue the chain (legacy parity) but leave a breadcrumb.
    ESP_LOGW(TAG, "Write completed with status %d", error);
  }
  return true;
}

}  // namespace esphome::ble_client

#endif  // USE_BLE_CLIENT_GATT_NODES
