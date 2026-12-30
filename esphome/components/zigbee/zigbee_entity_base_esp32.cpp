#include "zigbee_entity_base_esp32.h"
#include "esphome/core/log.h"
#include "esphome/core/defines.h"
#ifdef USE_ESP32
#ifdef USE_ZIGBEE

namespace esphome::zigbee {

ESPHOME_LOG_TAG(TAG, "zigbee.entity_base");

void ZigbeeEntityBase::set_report(ZigbeeReportT report) {
  if (report == ZigbeeReportT::ZIGBEE_REPORT_FORCE) {
    this->force_report_ = true;
  }
  if (this->report_enabled) {
    return;
  }
#ifdef ZIGBEE_MAX_REPORTS
  this->zb_->add_report_entity(this);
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

void ZigbeeEntityBase::send_report_(uint16_t cluster_id, uint16_t attr_id) {
  ezb_zcl_report_attr_cmd_t cmd = {};
  cmd.cmd_ctrl.fc.direction = EZB_ZCL_CMD_DIRECTION_TO_CLI;
  cmd.cmd_ctrl.fc.dis_default_rsp = 1;
  cmd.cmd_ctrl.fc.manuf_specific = 0;
  cmd.cmd_ctrl.dst_addr.addr_mode = EZB_ADDR_MODE_SHORT;
  cmd.cmd_ctrl.dst_addr.u.short_addr = 0x0000;
  cmd.cmd_ctrl.dst_ep = 1;
  cmd.cmd_ctrl.src_ep = this->endpoint_id_;
  cmd.cmd_ctrl.cluster_id = cluster_id;
  cmd.payload.attr_id = attr_id;
  ezb_err_t ret = ezb_zcl_report_attr_cmd_req(&cmd);
  if (ret != EZB_ERR_NONE) {
    ESP_LOGV(TAG, "Report of attribute 0x%04X in cluster 0x%04X failed (error %d)", attr_id, cluster_id, ret);
  }
}

void ZigbeeEntityBase::process_pending_() {
  if (this->set_attr_requested_) {
    this->set_attr_internal();
  }

  if (this->report_requested_ && this->zb_->is_joined()) {
    this->report_internal(false);
  }
}

void ZigbeeEntityBase::loop() {
  this->process_pending_();

  if ((!this->report_requested_ || !this->zb_->is_joined()) && !this->set_attr_requested_) {
    this->disable_loop();
  }
}

}  // namespace esphome::zigbee

#endif
#endif
