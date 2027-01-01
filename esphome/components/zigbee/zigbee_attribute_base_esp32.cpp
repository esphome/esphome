#include "zigbee_attribute_esp32.h"
#include "esphome/core/log.h"
#include "esphome/core/defines.h"
#ifdef USE_ESP32
#ifdef USE_ZIGBEE

namespace esphome::zigbee {

ESPHOME_LOG_TAG(TAG, "zigbee.attribute");

void ZigbeeAttributeBase::set_attr_internal() {
  if (!this->zb_->is_started()) {
    return;
  }
  if (esp_zigbee_lock_acquire(10 / portTICK_PERIOD_MS)) {
    ezb_zcl_status_t state = ezb_zcl_set_attr_value(this->endpoint_id_, this->cluster_id_, this->role_, this->attr_id_,
                                                    EZB_ZCL_STD_MANUF_CODE, this->value_p_, false);
    this->set_attr_requested_ = false;
    if (this->force_report_) {
      this->report_internal(true);
    }
    esp_zigbee_lock_release();
    // Check for error
    if (state != EZB_ZCL_STATUS_SUCCESS) {
      ESP_LOGE(TAG, "Setting attribute 0x%04X on cluster 0x%04X failed, ZCL status: %u", this->attr_id_,
               this->cluster_id_, static_cast<unsigned>(state));
      this->status_set_error();
    } else {
      this->status_clear_error();
    }
  }
}

void ZigbeeAttributeBase::report_internal(bool has_lock) {
  if (!this->report_enabled) {
    return;
  }
  if (!this->zb_->is_joined()) {
    this->report_requested_ = true;
    return;
  }
  if (has_lock || esp_zigbee_lock_acquire(10 / portTICK_PERIOD_MS)) {
    this->send_report_(this->cluster_id_, this->attr_id_);
    this->report_requested_ = false;
    if (!has_lock) {
      esp_zigbee_lock_release();
    }
  }
}

}  // namespace esphome::zigbee

#endif
#endif
