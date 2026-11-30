#include "canopen_pdo_test.h"

#include "esphome/core/log.h"

namespace esphome::canopen_pdo_test {

ESPHOME_LOG_TAG(TAG, "canopen_pdo_test");

canopen::OdResult Command::od_write(canopen::OdStream stream, const void *buf, size_t count, size_t *done) {
  auto ret = stream.write_original(buf, count, done);
  if (ret == canopen::OdResult::OD_RESULT_OK) {
    ESP_LOGD(TAG, "command %u", *static_cast<const uint8_t *>(stream.data()));
  }
  return ret;
}

void CANopenPdoTest::setup() {
  auto &od = this->hub_->get_od();
  od.add_var(0x2100, canopen::OD_READ | canopen::OD_TPDO, &this->state_, sizeof(this->state_));
  // the default access only: request_tpdo(index, sub) needs a handler
  od.set_object(0x2100, &this->state_handler_);
  od.add_var(0x2101, canopen::OD_READ_WRITE | canopen::OD_RPDO, &this->command_, sizeof(this->command_));
  od.set_object(0x2101, &this->command_handler_);
  if (!this->hub_->configure_tpdo(0, 0x1A0, {{0x2100, 0, 16}}, 1000) ||
      !this->hub_->configure_rpdo(0, 0x220, {{0x2101, 0, 8}})) {
    this->mark_failed();
    return;
  }
  this->set_interval(5000, [this]() {
    this->state_++;
    if (!this->hub_->request_tpdo(0x2100, 0)) {
      ESP_LOGW(TAG, "TPDO request refused");
    }
  });
}

}  // namespace esphome::canopen_pdo_test
