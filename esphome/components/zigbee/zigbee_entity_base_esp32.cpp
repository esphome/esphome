#include "zigbee_entity_base_esp32.h"
#include "esphome/core/log.h"
#include "esphome/core/defines.h"
#ifdef USE_ESP32
#ifdef USE_ZIGBEE

namespace esphome::zigbee {

ESPHOME_LOG_TAG(TAG, "zigbee.entity_base");

void ZigbeeEntityBase::set_report(ZigbeeReportT report) {
  if (report == ZigbeeReportT::ZIGBEE_REPORT_DEFAULT || report == ZigbeeReportT::ZIGBEE_REPORT_COORDINATOR) {
    return;
  }
  if (report == ZigbeeReportT::ZIGBEE_REPORT_FORCE) {
    this->force_report_ = true;
  }
  if (this->report_enabled) {
    return;
  }
#if ZIGBEE_MAX_REPORTS
  this->zb_->report_list_.push_back(this);
#endif
  this->report_enabled = true;
  this->zb_->add_on_join_callback([this](bool) {
    if (this->report_requested_) {
      this->enable_loop();
    }
  });
}

void ZigbeeEntityBase::report() {
  if (!this->report_enabled) {
    return;
  }
  this->report_requested_ = true;
  this->enable_loop();
}

void ZigbeeEntityBase::loop() {
  bool can_disable = this->loop_internal();

  if (this->set_attr_requested_) {
    this->set_attr_internal();
  }

  if (this->report_requested_ && this->zb_->is_joined()) {
    this->report_internal(false);
  }

  if ((!this->report_requested_ || !this->zb_->is_joined()) && !this->set_attr_requested_ && can_disable) {
    this->disable_loop();
  }
}

}  // namespace esphome::zigbee

#endif
#endif
