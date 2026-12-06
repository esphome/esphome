#include "opentherm_boiler.h"
#include "esphome/core/application.h"

namespace esphome::opentherm_boiler {

ESPHOME_LOG_TAG(TAG, "opentherm_boiler");

void OpenthermBoilerHub::setup() {
  // Unlike a thermostat waiting for a reply, a boiler has no deadline of its own to wait for the
  // next request, so a negative device_timeout tells the engine's listen() to never time out.
  this->opentherm_ = std::make_unique<OpenTherm>(this->in_pin_, this->out_pin_, -1);
  if (!this->opentherm_->initialize()) {
    this->mark_failed(LOG_STR("Failed to initialize OpenTherm bus"));
    return;
  }
  this->opentherm_->listen();

#ifdef USE_NUMBER
  if (this->modulation_level_number_ != nullptr) {
    this->modulation_level_pref_ = this->modulation_level_number_->make_entity_preference<float>();
    float restored;
    if (this->modulation_level_pref_.load(&restored)) {
      this->modulation_level_ = restored;
      this->modulation_level_number_->publish_state(restored);
    }
  }
#endif
}

void OpenthermBoilerHub::set_modulation_level(float level) {
  this->modulation_level_ = level;
#ifdef USE_NUMBER
  if (this->modulation_level_number_ != nullptr) {
    this->modulation_level_pref_.save(&level);
  }
#endif
}

void OpenthermBoilerHub::loop() {
  if (!this->pending_ && this->opentherm_->has_message()) {
    OpenthermData data;
    this->opentherm_->get_message(data);
    ESP_LOGD(TAG, "Received %s for id %u (HB: %u, LB: %u)",
             this->opentherm_->message_type_to_str((MessageType) data.type), data.id, data.valueHB, data.valueLB);
    this->build_response_(data);
    this->pending_data_ = data;
    this->received_at_ = App.get_loop_component_start_time();
    this->pending_ = true;
  } else if (this->opentherm_->is_error()) {
    if (this->opentherm_->is_timer_error()) {
      this->handle_timer_error_();
      return;
    }
    ESP_LOGW(TAG, "OpenTherm bus error: %s", this->opentherm_->operation_mode_to_str(this->opentherm_->get_mode()));
    this->opentherm_->listen();
  } else if (this->opentherm_->is_sent()) {
    this->opentherm_->listen();
  }

  // Wait out the protocol's minimum turnaround so the initiator (still listening from its own loop())
  // has re-armed reception before the reply's start bit arrives.
  if (this->pending_ && App.get_loop_component_start_time() - this->received_at_ >= REPLY_DELAY_MS) {
    this->opentherm_->send(this->pending_data_);
    this->pending_ = false;
  }
}

namespace {

// Clears the value fields of a response that is being turned into an error reply.
void invalidate_response(OpenthermData &data, MessageType type) {
  data.type = type;
  data.valueHB = 0;
  data.valueLB = 0;
}

}  // namespace

void OpenthermBoilerHub::build_response_(OpenthermData &data) {
  switch (data.id) {
    case MessageId::STATUS:
      if (data.type != MessageType::READ_DATA) {
        invalidate_response(data, MessageType::DATA_INVALID);
        break;
      }
      // Echo the initiator's status flags (HB) back together with this boiler's own flags (LB), like a
      // real boiler would.
      data.type = MessageType::READ_ACK;
      data.valueLB = (this->fault_ ? 0x01 : 0) | (this->ch_active_ ? 0x02 : 0) | (this->dhw_active_ ? 0x04 : 0) |
                     (this->flame_active_ ? 0x08 : 0);
      break;
    case MessageId::CH_SETPOINT: {
      if (data.type != MessageType::WRITE_DATA) {
        invalidate_response(data, MessageType::DATA_INVALID);
        break;
      }
      float const setpoint = data.get_f88();
      data.type = MessageType::WRITE_ACK;  // echoes the value the thermostat wrote
#ifdef USE_SENSOR
      PUBLISH_STATE(this->ch_setpoint_sensor_, setpoint);
#endif
      break;
    }
    case MessageId::MODULATION_LEVEL:
      if (data.type != MessageType::READ_DATA) {
        invalidate_response(data, MessageType::DATA_INVALID);
        break;
      }
      data.type = MessageType::READ_ACK;
      data.set_f88(this->modulation_level_);
      break;
    default:
      invalidate_response(data, MessageType::UNKNOWN_DATAID);
      break;
  }
}

void OpenthermBoilerHub::handle_timer_error_() {
  this->opentherm_->report_and_reset_timer_error();
  this->opentherm_->stop();
  this->mark_failed(LOG_STR("OpenTherm timer error"));
}

void OpenthermBoilerHub::on_shutdown() { this->opentherm_->stop(); }

void OpenthermBoilerHub::dump_config() {
  ESP_LOGCONFIG(TAG, "OpenTherm Boiler:");
  LOG_PIN("  In Pin: ", this->in_pin_);
  LOG_PIN("  Out Pin: ", this->out_pin_);
}

}  // namespace esphome::opentherm_boiler
