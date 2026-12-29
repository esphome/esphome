#include "ble_descriptor.h"
#include "ble_characteristic.h"
#include "ble_service.h"
#include "esphome/core/log.h"

#include <cstring>

#ifdef USE_ESP32

namespace esphome::esp32_ble_server {

ESPHOME_LOG_TAG(TAG, "esp32_ble_server.descriptor");

static RAMAllocator<uint8_t> descriptor_allocator{};  // NOLINT

BLEDescriptor::BLEDescriptor(ESPBTUUID uuid, uint16_t max_len, bool read, bool write)
    : BLEDescriptor(uuid, max_len,
                    static_cast<esp_gatt_perm_t>((read ? ESP_GATT_PERM_READ : 0) | (write ? ESP_GATT_PERM_WRITE : 0))) {
}

BLEDescriptor::BLEDescriptor(ESPBTUUID uuid, uint16_t max_len, esp_gatt_perm_t permissions)
    : uuid_(uuid), permissions_(permissions) {
  this->value_.attr_len = 0;
  this->value_.attr_max_len = max_len;
  this->value_.attr_value = descriptor_allocator.allocate(max_len);
}

BLEDescriptor::~BLEDescriptor() {
  this->on_write_callback_.free_if_boxed();
  free(this->value_.attr_value);  // NOLINT
}

void BLEDescriptor::do_create(BLECharacteristic *characteristic) {
  this->characteristic_ = characteristic;
  esp_attr_control_t control;
  control.auto_rsp = ESP_GATT_AUTO_RSP;

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  char uuid_buf[esp32_ble::UUID_STR_LEN];
  this->uuid_.to_str(uuid_buf);
  ESP_LOGV(TAG, "Creating descriptor - %s", uuid_buf);
#endif
  esp_bt_uuid_t uuid = this->uuid_.get_uuid();
  esp_err_t err = esp_ble_gatts_add_char_descr(this->characteristic_->get_service()->get_handle(), &uuid,
                                               this->permissions_, &this->value_, &control);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_ble_gatts_add_char_descr failed: %d", err);
    this->state_ = FAILED;
    return;
  }
  this->state_ = CREATING;
}

void BLEDescriptor::set_value(std::vector<uint8_t> &&buffer) { this->set_value(buffer.data(), buffer.size()); }

void BLEDescriptor::set_value(std::initializer_list<uint8_t> data) { this->set_value(data.begin(), data.size()); }

void BLEDescriptor::set_value(const uint8_t *data, size_t length) {
  if (length > this->value_.attr_max_len) {
    ESP_LOGE(TAG, "Size %d too large, must be no bigger than %d", length, this->value_.attr_max_len);
    return;
  }
  this->value_.attr_len = length;
  if (length != 0)  // An empty constant is a nullptr table
    memcpy(this->value_.attr_value, data, length);
  if (this->state_ == CREATED) {
    this->publish_value_();
  } else if (this->state_ == CREATING) {
    this->state_ = CREATING_CHANGED;
  }
}

void BLEDescriptor::publish_value_() {
#ifdef USE_ESP32_BLE_SERVER_DESCRIPTOR_SET_VALUE_ACTION
  if (this->value_.attr_len == 0) {
    ESP_LOGW(TAG, "The Bluetooth stack cannot change a value to empty; clients keep the old one");
    return;
  }
  esp_err_t err = esp_ble_gatts_set_attr_value(this->handle_, this->value_.attr_len, this->value_.attr_value);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "esp_ble_gatts_set_attr_value failed: %d", err);
  }
#endif
}

void BLEDescriptor::gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                                        esp_ble_gatts_cb_param_t *param) {
  switch (event) {
    case ESP_GATTS_ADD_CHAR_DESCR_EVT: {
      if (this->is_creating() && this->characteristic_ != nullptr &&
          this->uuid_ == ESPBTUUID::from_uuid(param->add_char_descr.descr_uuid) &&
          this->characteristic_->get_service()->get_handle() == param->add_char_descr.service_handle &&
          this->characteristic_ == this->characteristic_->get_service()->get_last_created_characteristic()) {
        this->handle_ = param->add_char_descr.attr_handle;
        const bool changed = this->state_ == CREATING_CHANGED;
        this->state_ = CREATED;
        if (changed)
          this->publish_value_();
      }
      break;
    }
    case ESP_GATTS_WRITE_EVT: {
      if (this->handle_ != param->write.handle)
        break;
      if (param->write.len > this->value_.attr_max_len) {
        ESP_LOGE(TAG, "Size %d too large, must be no bigger than %d", param->write.len, this->value_.attr_max_len);
        break;
      }
      this->value_.attr_len = param->write.len;
      memcpy(this->value_.attr_value, param->write.value, param->write.len);
      if (this->on_write_callback_.fn_ != nullptr) {
        this->on_write_callback_.call(std::span<const uint8_t>(param->write.value, param->write.len),
                                      param->write.conn_id);
      }
      break;
    }
    default:
      break;
  }
}

}  // namespace esphome::esp32_ble_server

#endif
