#include "pd_pioneer_ir.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::pd_pioneer_ir {

ESPHOME_LOG_TAG(TAG, "pd_pioneer_ir");

// The even burst follows its odd burst within about 200 ms; an older odd burst lost its even burst
static constexpr uint32_t ODD_BURST_MAX_AGE_MS = 500;

void PDPioneerIR::setup() {
#ifdef USE_SWITCH
  // Read before the climate publishes its restored state, which an on_state automation may transmit from, and publish
  // after it, so the switch's own automations see a set up climate. Nothing is sent at boot.
  if (this->display_switch_ != nullptr)
    this->display_on_ = this->display_switch_->get_initial_write_state().value_or(true);
#endif
  climate_ir::ClimateIR::setup();
#ifdef USE_SWITCH
  PUBLISH_STATE(this->display_switch_, this->display_on_);
#endif
  this->publish_state();
}

void PDPioneerIR::control(const climate::ClimateCall &call) {
  // The base class only knows about the standard fan modes
  if (call.has_custom_fan_mode()) {
    this->set_custom_fan_mode_(call.get_custom_fan_mode());
  } else if (call.get_fan_mode().has_value()) {
    this->clear_custom_fan_mode_();
  }
  climate_ir::ClimateIR::control(call);
}

FanStep PDPioneerIR::current_fan_step_() const {
  // The base class only stores custom fan mode pointers taken from FAN_STEP_NAMES, so the lookup always finds it
  if (this->has_custom_fan_mode())
    return *ControlData::fan_step_from_name(this->get_custom_fan_mode().c_str());
  return ControlData::fan_step_for(this->fan_mode.value_or(climate::CLIMATE_FAN_AUTO));
}

void PDPioneerIR::show_fan_step_(FanStep step) {
  // Keep the name the entity already shows for this step, so "Low" does not flip to "Speed 1"
  if (this->current_fan_step_() == step && (this->fan_mode.has_value() || this->has_custom_fan_mode()))
    return;
  if (auto mode = ControlData::fan_mode_for(step)) {
    this->set_fan_mode_(*mode);
  } else {
    this->set_custom_fan_mode_(ControlData::fan_step_name(step));
  }
}

void PDPioneerIR::transmit_state() {
  ControlData data;
  data.set_mode(this->mode);
  if (this->mode != climate::CLIMATE_MODE_OFF && this->mode != climate::CLIMATE_MODE_FAN_ONLY)
    data.set_temp(this->target_temperature);
  data.set_fan_step(this->current_fan_step_());
  data.set_swing_mode(this->swing_mode);
  // ECO shares the power byte, so it must not undo an off command
  data.set_eco(this->mode != climate::CLIMATE_MODE_OFF && this->preset == climate::CLIMATE_PRESET_ECO);
  data.set_display(this->display_on_);
  data.finalize();
  // The remote sends the two bursts as separate transmissions
  this->transmit_<remote_base::PDPioneerProtocol>(data.odd());
  this->transmit_<remote_base::PDPioneerProtocol>(data.even());
}

void PDPioneerIR::set_display_on(bool on) {
  this->display_on_ = on;
  // An off command carries no display flag, and the display is dark while the unit is off
  if (this->mode != climate::CLIMATE_MODE_OFF)
    this->transmit_state();
}

bool PDPioneerIR::on_receive(remote_base::RemoteReceiveData data) {
  auto frame = remote_base::PDPioneerProtocol().decode(data);
  if (!frame.has_value())
    return false;
  const uint32_t now = App.get_loop_component_start_time();
  if (frame->is_odd_burst()) {
    this->rx_odd_time_ = now;
    this->rx_fan_step_ = ControlData::get_odd_fan_step(*frame);
    this->rx_horizontal_swing_ = ControlData::get_horizontal_swing(*frame);
    return false;
  }
  // decode() only returns odd or even bursts; a mode byte this remote never sends is another device's frame
  const optional<climate::ClimateMode> decoded = ControlData::get_mode(*frame);
  if (!decoded.has_value())
    return false;
  // An older odd burst lost its even burst, so it does not belong to this one
  const bool fresh = now - this->rx_odd_time_ <= ODD_BURST_MAX_AGE_MS;
  // An auto-mode frame from the remote must not publish HEAT_COOL when the traits leave it out
  if (this->get_traits().supports_mode(*decoded)) {
    this->mode = *decoded;
  } else {
    ESP_LOGD(TAG, "Received mode %s is not enabled, keeping the current mode",
             LOG_STR_ARG(climate::climate_mode_to_string(*decoded)));
  }
  // Off and fan-only bursts carry no target temperature
  if (*decoded != climate::CLIMATE_MODE_OFF && *decoded != climate::CLIMATE_MODE_FAN_ONLY)
    this->target_temperature = ControlData::get_temp(*frame);
  this->show_fan_step_(ControlData::get_fan_step(*frame, fresh ? this->rx_fan_step_ : nullopt));
  this->swing_mode = ControlData::get_swing_mode(*frame, fresh && this->rx_horizontal_swing_);
  // A missed odd burst must not carry this command's fan step or horizontal swing into the next one
  this->rx_fan_step_.reset();
  this->rx_horizontal_swing_ = false;
  this->preset = ControlData::get_eco(*frame) ? climate::CLIMATE_PRESET_ECO : climate::CLIMATE_PRESET_NONE;
  if (*decoded != climate::CLIMATE_MODE_OFF) {
    this->display_on_ = ControlData::get_display(*frame);
#ifdef USE_SWITCH
    PUBLISH_STATE(this->display_switch_, this->display_on_);
#endif
  }
  this->publish_state();
  return true;
}

}  // namespace esphome::pd_pioneer_ir
