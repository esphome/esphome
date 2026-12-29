#include "opentherm_boiler.h"
#include "esphome/core/application.h"

namespace esphome::opentherm_boiler {

ESPHOME_LOG_TAG(TAG, "opentherm_boiler");

void OpenthermBoilerHub::setup() {
#ifdef USE_SWITCH
  for (auto *sw :
       {this->fault_switch_, this->ch_active_switch_, this->dhw_active_switch_, this->flame_active_switch_}) {
    if (sw != nullptr)
      sw->restore();
  }
#endif
#ifdef USE_NUMBER
  PUBLISH_STATE(this->relative_modulation_level_number_, this->modulation_level_);
  PUBLISH_STATE(this->boiler_temperature_number_, this->boiler_temperature_);
#endif

  // Unlike a thermostat waiting for a reply, a boiler has no deadline of its own to wait for the
  // next request, so a negative device_timeout tells the engine's listen() to never time out.
  this->opentherm_ = std::make_unique<OpenTherm>(this->in_pin_, this->out_pin_, -1);
  if (!this->opentherm_->initialize()) {
    this->mark_failed(LOG_STR("Failed to initialize OpenTherm bus"));
    return;
  }
  this->opentherm_->listen();
}

void OpenthermBoilerHub::set_fault(bool fault) {
  this->fault_ = fault;
#ifdef USE_SWITCH
  PUBLISH_STATE(this->fault_switch_, fault);
#endif
}

void OpenthermBoilerHub::set_ch_active(bool active) {
  this->ch_active_ = active;
#ifdef USE_SWITCH
  PUBLISH_STATE(this->ch_active_switch_, active);
#endif
}

void OpenthermBoilerHub::set_dhw_active(bool active) {
  this->dhw_active_ = active;
#ifdef USE_SWITCH
  PUBLISH_STATE(this->dhw_active_switch_, active);
#endif
}

void OpenthermBoilerHub::set_flame_active(bool active) {
  this->flame_active_ = active;
#ifdef USE_SWITCH
  PUBLISH_STATE(this->flame_active_switch_, active);
#endif
}

void OpenthermBoilerHub::set_modulation_level(float level) {
  this->modulation_level_ = level;
#ifdef USE_NUMBER
  PUBLISH_STATE(this->relative_modulation_level_number_, level);
#endif
}

void OpenthermBoilerHub::set_boiler_temperature(float temperature) {
  this->boiler_temperature_ = temperature;
#ifdef USE_NUMBER
  PUBLISH_STATE(this->boiler_temperature_number_, temperature);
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
    // A stuck or unplugged bus fails again on every loop.
    if (this->bus_error_log_.allow(App.get_loop_component_start_time())) {
      ESP_LOGW(TAG, "OpenTherm bus error: %s",
               this->opentherm_->protocol_error_to_str(this->opentherm_->get_protocol_error()));
    }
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

// Turns a request for a read-only Data-ID into its READ_ACK; anything else is DATA_INVALID.
bool accept_read(OpenthermData &data) {
  if (data.type != MessageType::READ_DATA) {
    invalidate_response(data, MessageType::DATA_INVALID);
    return false;
  }
  data.type = MessageType::READ_ACK;
  return true;
}

// Turns a request for a write-only Data-ID into its WRITE_ACK, echoing the value written; anything
// else is DATA_INVALID.
bool accept_write(OpenthermData &data) {
  if (data.type != MessageType::WRITE_DATA) {
    invalidate_response(data, MessageType::DATA_INVALID);
    return false;
  }
  data.type = MessageType::WRITE_ACK;
  return true;
}

}  // namespace

void OpenthermBoilerHub::build_response_(OpenthermData &data) {
  switch (data.id) {
    case MessageId::STATUS:
      // Echo the initiator's status flags (HB) back together with this boiler's own flags (LB), like a
      // real boiler would.
      if (accept_read(data)) {
        data.valueLB = (this->fault_ ? 0x01 : 0) | (this->ch_active_ ? 0x02 : 0) | (this->dhw_active_ ? 0x04 : 0) |
                       (this->flame_active_ ? 0x08 : 0);
      }
      break;
    case MessageId::CH_SETPOINT:
      if (accept_write(data)) {
#ifdef USE_SENSOR
        PUBLISH_STATE(this->ch_setpoint_sensor_, data.get_f88());
#endif
      }
      break;
    case MessageId::MODULATION_LEVEL:
      if (accept_read(data)) {
        data.set_f88(this->modulation_level_);
      }
      break;
    case MessageId::THERMOSTAT_CONFIG:
      // HB: master configuration flags, LB: master MemberID code. Nothing to configure here.
      accept_write(data);
      break;
    case MessageId::BOILER_CONFIG:
      // HB flags: bit0 DHW present, bit1 control type (0 = modulating), bit2 cooling, bit3 DHW
      // configuration (0 = instantaneous), bit4 master low-off & pump control (0 = allowed), bit5 CH2.
      if (accept_read(data)) {
        data.valueHB = this->dhw_present_ ? 0x01 : 0;
        data.valueLB = this->member_id_;
      }
      break;
    case MessageId::MAX_MODULATION_LEVEL:
      if (accept_write(data)) {
#ifdef USE_SENSOR
        PUBLISH_STATE(this->max_modulation_level_sensor_, data.get_f88());
#endif
      }
      break;
    case MessageId::BOILER_TEMP:
      if (accept_read(data)) {
        data.set_f88(this->boiler_temperature_);
      }
      break;
    case MessageId::THERMOSTAT_OT_VERSION:
    case MessageId::THERMOSTAT_PRODUCT_VERSION:
      // The thermostat announcing its own versions: acknowledged, nothing to store.
      accept_write(data);
      break;
    case MessageId::BOILER_OT_VERSION:
      if (accept_read(data)) {
        data.set_f88(OPENTHERM_VERSION);
      }
      break;
    case MessageId::BOILER_PRODUCT_VERSION:
      // HB: product type, LB: product version. Both are manufacturer specific; 0 means "not set".
      if (accept_read(data)) {
        data.valueHB = 0;
        data.valueLB = 0;
      }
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
  ESP_LOGCONFIG(TAG,
                "  DHW present: %s\n"
                "  MemberID: %u",
                YESNO(this->dhw_present_), static_cast<unsigned>(this->member_id_));
#ifdef USE_SWITCH
  LOG_SWITCH("  ", "Fault", this->fault_switch_);
  LOG_SWITCH("  ", "CH active", this->ch_active_switch_);
  LOG_SWITCH("  ", "DHW active", this->dhw_active_switch_);
  LOG_SWITCH("  ", "Flame active", this->flame_active_switch_);
#endif
#ifdef USE_NUMBER
  LOG_NUMBER("  ", "Relative modulation level", this->relative_modulation_level_number_);
  LOG_NUMBER("  ", "Boiler temperature", this->boiler_temperature_number_);
#endif
}

}  // namespace esphome::opentherm_boiler
