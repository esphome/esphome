#include "vbus_transactions.h"

#ifdef USE_VBUS_TRANSACTIONS
#include "vbus.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include <cinttypes>

namespace esphome::vbus {

ESPHOME_LOG_TAG(TAG, "vbus.transactions");
static constexpr uint32_t FRAME_TIME_MS = 20;

void VBusTransactions::setup() {
  this->receiver_->add_on_datagram_callback(
      [this](uint16_t command, uint16_t source, uint16_t destination, uint16_t value_id, uint32_t value) {
        this->on_datagram_(command, source, destination, value_id, value);
      });
  // An on_boot automation can already be waiting for a grant.
  if (!this->is_busy())
    this->disable_loop();
}

#ifdef USE_VBUS_TRANSACTION_ACTION
void VBusTransactions::enable_standalone() {
  this->transmitter_->add_on_bus_grant_callback([this](uint32_t grant_id) {
    if (this->phase_ != Phase::PHASE_WAIT_GRANT)
      return;
    this->phase_ = Phase::PHASE_IDLE;
    if (!this->start_(grant_id, this->command_, this->value_id_, this->requested_value_)) {
      this->grant_id_ = grant_id;
      this->finish_(TransactionStatus::TRANSACTION_STATUS_BUS_LOST);
    }
  });
}

bool VBusTransactions::request_value(uint16_t command, uint16_t value_id, uint32_t value) {
  if (this->stopped_ || this->is_busy() || !this->transmitter_->request_bus()) {
    ESP_LOGW(TAG, "Transaction rejected: busy or stopped");
    return false;
  }
  this->phase_ = Phase::PHASE_WAIT_GRANT;
  this->grant_id_ = 0;
  this->release_after_result_ = true;
  this->command_ = command;
  this->value_id_ = value_id;
  this->requested_value_ = value;
  this->enable_loop();
  return true;
}
#endif

void VBusTransactions::dump_config() {
  ESP_LOGCONFIG(TAG, "VBus transactions:\n  Response timeout: %" PRIu32 " ms", this->response_timeout_ms_);
}

bool VBusTransactions::write_value(uint32_t grant_id, uint16_t value_id, uint32_t value, uint16_t command) {
  if (command != 0x0200 && command != 0x0400) {
    ESP_LOGW(TAG, "Transaction rejected: unsupported write command");
    return false;
  }
  return this->start_(grant_id, command, value_id, value);
}

bool VBusTransactions::start_(uint32_t grant_id, uint16_t command, uint16_t value_id, uint32_t value) {
  if (this->stopped_ || this->is_busy()) {
    ESP_LOGW(TAG, "Transaction rejected: pending request or stopped");
    return false;
  }
  // Reserve time for the ACK, verification request and reply before the write can change the setting.
  if (command != 0x0300 && !this->transmitter_->has_time(grant_id, this->write_budget())) {
    ESP_LOGW(TAG, "Not enough time to verify write to value ID %u", value_id);
    return false;
  }
  if (!this->transmitter_->send_datagram(grant_id, command, value_id, value))
    return false;
  this->grant_id_ = grant_id;
  this->command_ = command;
  this->value_id_ = value_id;
  this->requested_value_ = value;
  this->phase_at_ = App.get_loop_component_start_time();
  this->phase_ = command == 0x0300 ? Phase::PHASE_READ : Phase::PHASE_WRITE_ACK;
  this->enable_loop();
  return true;
}

void VBusTransactions::finish_(TransactionStatus status, uint32_t value) {
  const bool timed_out = status == TransactionStatus::TRANSACTION_STATUS_TIMEOUT;
  if (timed_out) {
    ESP_LOGW(TAG, "Transaction timeout for command 0x%04x, value ID %u", this->command_, this->value_id_);
  }
  bool release = status != TransactionStatus::TRANSACTION_STATUS_SUCCESS;
#ifdef USE_VBUS_TRANSACTION_ACTION
  release |= this->release_after_result_;
  this->release_after_result_ = false;
#endif
  if (release && this->grant_id_ != 0)
    this->transmitter_->release_bus(this->grant_id_, timed_out);
  this->phase_ = Phase::PHASE_IDLE;
  // Copy the result before a callback can start the next transaction.
  const uint32_t grant_id = this->grant_id_;
  const uint16_t command = this->command_;
  const uint16_t value_id = this->value_id_;
  this->result_callback_.call(grant_id, command, value_id, value, status);
}

void VBusTransactions::on_datagram_(uint16_t command, uint16_t source, uint16_t destination, uint16_t value_id,
                                    uint32_t value) {
  if (!this->is_busy() || this->phase_ == Phase::PHASE_VERIFY_SEND || command != 0x0100 ||
      source != this->transmitter_->get_active_grant_source() || destination != this->transmitter_->get_source() ||
      value_id != this->value_id_ || !this->transmitter_->owns_bus(this->grant_id_))
    return;
  const uint32_t elapsed = App.get_loop_component_start_time() - this->phase_at_;
  if (elapsed >= this->response_timeout_ms_) {
    this->finish_(TransactionStatus::TRANSACTION_STATUS_TIMEOUT);
    return;
  }
  if (elapsed < FRAME_TIME_MS)
    return;
  if (this->phase_ == Phase::PHASE_WRITE_ACK) {
    // Leave RX before sending the readback. The ACK alone does not confirm the value.
    this->phase_ = Phase::PHASE_VERIFY_SEND;
    this->phase_at_ = App.get_loop_component_start_time();
  } else {
    this->finish_(this->phase_ == Phase::PHASE_VERIFY_REPLY && value != this->requested_value_
                      ? TransactionStatus::TRANSACTION_STATUS_VERIFY_MISMATCH
                      : TransactionStatus::TRANSACTION_STATUS_SUCCESS,
                  value);
  }
}

void VBusTransactions::loop() {
  if (!this->is_busy()) {
    this->disable_loop();
    return;
  }
#ifdef USE_VBUS_TRANSACTION_ACTION
  if (this->phase_ == Phase::PHASE_WAIT_GRANT) {
    if (!this->transmitter_->waiting_for_grant())
      this->finish_(TransactionStatus::TRANSACTION_STATUS_BUS_LOST);
    return;
  }
#endif
  if (!this->transmitter_->owns_bus(this->grant_id_)) {
    this->finish_(TransactionStatus::TRANSACTION_STATUS_BUS_LOST);
    return;
  }
  const uint32_t now = App.get_loop_component_start_time();
  const uint32_t timeout =
      this->phase_ == Phase::PHASE_VERIFY_SEND ? this->verify_send_timeout() : this->response_timeout_ms_;
  if (now - this->phase_at_ >= timeout) {
    this->finish_(TransactionStatus::TRANSACTION_STATUS_TIMEOUT);
    return;
  }
  if (this->phase_ == Phase::PHASE_VERIFY_SEND) {
    if (!this->transmitter_->has_bus()) {
      this->finish_(TransactionStatus::TRANSACTION_STATUS_BUS_LOST);
    } else if (this->transmitter_->ready_to_send(this->grant_id_) &&
               this->transmitter_->send_datagram(this->grant_id_, 0x0300, this->value_id_, 0)) {
      this->phase_ = Phase::PHASE_VERIFY_REPLY;
      this->phase_at_ = now;
    }
  }
}

void VBusTransactions::cancel() {
  if (!this->is_busy())
    return;
#ifdef USE_VBUS_TRANSACTION_ACTION
  if (this->phase_ == Phase::PHASE_WAIT_GRANT)
    this->transmitter_->release_bus(0);
#endif
  this->finish_(TransactionStatus::TRANSACTION_STATUS_CANCELLED);
}

void VBusTransactions::on_shutdown() {
  this->stopped_ = true;
  this->phase_ = Phase::PHASE_IDLE;
  this->disable_loop();
}

}  // namespace esphome::vbus
#endif
