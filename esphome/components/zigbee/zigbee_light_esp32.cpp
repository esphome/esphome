#include "zigbee_light_esp32.h"
// add_light() enables caller ids, so this is left out when every light is internal
#if defined(USE_ESP32) && defined(USE_ZIGBEE) && defined(USE_LIGHT_CALLER_ID)
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "zigbee_converters.h"

namespace esphome::zigbee {

static constexpr uint32_t RECOVER_LEVEL_RETRY_TIMEOUT_ID = 0;
ESPHOME_LOG_TAG(TAG, "zigbee.light");

#ifdef USE_LIGHT_BRIGHTNESS
static float white_scale(const light::LightColorValues &values) {
  return std::max(values.get_warm_white(), values.get_cold_white());
}

// What the channels scale the brightness by: the color brightness in RGB mode, the stronger white channel in cold/warm
// white mode; NAN in the other modes, whose brightness is already the whole level
static float channel_scale(const light::LightColorValues &values) {
  if (values.get_color_mode() == light::ColorMode::RGB)
    return values.get_color_brightness();
  if (values.get_color_mode() == light::ColorMode::COLD_WARM_WHITE)
    return white_scale(values);
  return NAN;
}

static uint8_t level_from_values(const light::LightColorValues &values) {
  const float scale = channel_scale(values);
  return brightness_to_level(std::isnan(scale) ? values.get_brightness() : values.get_brightness() * scale);
}
#endif

static ezb_zcl_cluster_cmd_ctrl_t local_cmd_ctrl(uint8_t endpoint_id) {
  ezb_zcl_cluster_cmd_ctrl_t cmd_ctrl = {};
  cmd_ctrl.src_ep = endpoint_id;
  cmd_ctrl.dst_ep = endpoint_id;
  cmd_ctrl.dst_addr.addr_mode = EZB_ADDR_MODE_SHORT;
  cmd_ctrl.dst_addr.u.short_addr = ezb_get_short_address();
  cmd_ctrl.dis_default_rsp = true;
  return cmd_ctrl;
}

#ifdef USE_LIGHT_BRIGHTNESS
void ZigbeeLight::handle_mode_change(ezb_zcl_color_control_color_mode_change_message_t *message) {
  // only lights with color temperature register this handler (find_light())
  if (message->in.old_mode == ZB_COLOR_MODE_XY && message->in.new_mode == ZB_COLOR_MODE_COLOR_TEMPERATURE) {
    uint16_t x, y, ct_min, ct_max;
    if (this->read_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_X_ID, x) &&
        this->read_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_Y_ID, y) &&
        this->read_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMP_PHYSICAL_MIN_MIREDS_ID,
                         ct_min) &&
        this->read_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMP_PHYSICAL_MAX_MIREDS_ID,
                         ct_max)) {
      message->out.color.mode = ZB_COLOR_MODE_COLOR_TEMPERATURE;
      message->out.color.color_temperature = xy_to_ct(x, y, ct_min, ct_max);
      message->out.result = EZB_ZCL_STATUS_SUCCESS;
    }
    // workaround for https://github.com/espressif/esp-zigbee-sdk/issues/966, remove once fixed
    // The Stop is handled after the new command has started and stops it too, so send it only while the old X/Y
    // fade still runs: the mode change comes before the new command, so the remaining time is still the old fade's
    uint16_t remaining_time;
    if (this->read_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_REMAINING_TIME_ID,
                         remaining_time) &&
        remaining_time > 0) {
      ezb_zcl_color_control_stop_move_step_cmd_t cmd_req = {};
      cmd_req.cmd_ctrl = local_cmd_ctrl(this->endpoint_id_);
      ezb_zcl_color_control_stop_move_step_cmd_req(&cmd_req);
    }
  }
}
#endif

void ZigbeeLight::on_remote_values_() {
  if (this->light_state_->get_caller_id() == light::LightCallerId::LIGHT_CALLER_ID_ZIGBEE) {
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
    this->samples_.zigbee_publish();
#endif
#ifdef USE_LIGHT_BRIGHTNESS
    // the light can pick another mode than the one Zigbee set, e.g. white without a saved state
    this->sync_color_mode_();
#endif
    if (this->force_report_) {
      this->report();
    }
    return;
  }
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  // a step of a local transition leaves the stack and pending Zigbee values alone
  if (this->samples_.is_sample(*this->light_state_)) {
    // a pending local change or write-back writes these values too
    if (this->sync_state_ == ZigbeeSyncState::ZIGBEE_SYNC_STATE_IDLE)
      this->sync_state_ = ZigbeeSyncState::ZIGBEE_SYNC_STATE_WRITE_REPORTED;
    this->set_attr_internal();
    return;
  }
#endif
  this->sync_state_ = ZigbeeSyncState::ZIGBEE_SYNC_STATE_LOCAL_CHANGE;
  this->call_pending_ = false;
  this->next_call_ = this->light_state_->make_call();
  this->clear_zigbee_values_();
  this->cancel_timeout(RECOVER_LEVEL_RETRY_TIMEOUT_ID);
  this->set_attr_internal();
}

void ZigbeeLight::setup() {
  const auto &values = this->light_state_->remote_values;
  uint16_t device_id = EZB_ZHA_ON_OFF_LIGHT_DEVICE_ID;
#ifdef USE_LIGHT_BRIGHTNESS
  light::LightTraits traits = this->light_state_->get_traits();
  this->has_level_ = traits.supports_color_capability(light::ColorCapability::BRIGHTNESS);
  this->has_xy_ = traits.supports_color_mode(light::ColorMode::RGB);
  this->has_ct_ = traits.supports_color_mode(light::ColorMode::COLOR_TEMPERATURE) ||
                  (traits.supports_color_mode(light::ColorMode::COLD_WARM_WHITE) && traits.get_min_mireds() > 0 &&
                   traits.get_max_mireds() > 0);
  if (!this->has_xy_ && traits.supports_color_capability(light::ColorCapability::RGB)) {
    ESP_LOGW(TAG, "color / warm/cold white not exposed over Zigbee; set color_interlock: true");
  }
  if (this->has_level_) {
    device_id =
        this->has_xy_ || this->has_ct_ ? EZB_ZHA_COLOR_DIMMABLE_LIGHT_DEVICE_ID : EZB_ZHA_DIMMABLE_LIGHT_DEVICE_ID;
  }
#endif
  this->zb_->update_device_id(this->endpoint_id_, device_id);

  this->light_state_->add_remote_values_callback(bind_method<&ZigbeeLight::on_remote_values_>(this));

  this->zb_->add_attr(this, this->endpoint_id_, EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_CLUSTER_SERVER,
                      EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID, 0, EZB_ZCL_ATTR_TYPE_BOOL, 0, values.is_on());

#ifdef USE_LIGHT_BRIGHTNESS
  if (this->has_level_) {
    this->zb_->add_cluster(this->endpoint_id_, EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_CLUSTER_SERVER);
    this->zb_->add_attr(this, this->endpoint_id_, EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_CLUSTER_SERVER,
                        EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID, 0, EZB_ZCL_ATTR_TYPE_UINT8, 0, level_from_values(values));
    uint16_t transition_time = (uint16_t) (this->light_state_->get_default_transition_length() / 100);  // in 1/10s
    this->zb_->add_attr(this->endpoint_id_, EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_CLUSTER_SERVER,
                        EZB_ZCL_ATTR_LEVEL_ON_OFF_TRANSITION_TIME_ID, 0, EZB_ZCL_ATTR_TYPE_UINT16, 0, transition_time);
    this->add_transition_attrs_(EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_OPTIONS_ID,
                                EZB_ZCL_ATTR_LEVEL_REMAINING_TIME_ID);
  }
  if (this->has_xy_ || this->has_ct_) {
    this->zb_->add_cluster(this->endpoint_id_, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_CLUSTER_SERVER);
    this->add_transition_attrs_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_OPTIONS_ID,
                                EZB_ZCL_ATTR_COLOR_CONTROL_REMAINING_TIME_ID);
    uint8_t mode = get_color_mode(values.get_color_mode(), this->has_xy_, this->has_ct_);
    this->zb_->add_attr(this->endpoint_id_, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_CLUSTER_SERVER,
                        EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_MODE_ID, 0, EZB_ZCL_ATTR_TYPE_ENUM8,
                        EZB_ZCL_ATTR_ACCESS_READ | EZB_ZCL_ATTR_ACCESS_REPORTING, mode);
    // EnhancedColorMode uses the same values for XY and color temperature
    this->zb_->add_attr(this->endpoint_id_, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_CLUSTER_SERVER,
                        EZB_ZCL_ATTR_COLOR_CONTROL_ENHANCED_COLOR_MODE_ID, 0, EZB_ZCL_ATTR_TYPE_ENUM8, 0, mode);
    uint16_t capabilities = (this->has_xy_ ? EZB_ZCL_COLOR_CONTROL_COLOR_CAPABILITIES_XY_SUPPORTED : 0) |
                            (this->has_ct_ ? EZB_ZCL_COLOR_CONTROL_COLOR_CAPABILITIES_COLOR_TEMPERATURE_SUPPORTED : 0);
    this->zb_->add_attr(this->endpoint_id_, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_CLUSTER_SERVER,
                        EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_CAPABILITIES_ID, 0, EZB_ZCL_ATTR_TYPE_MAP16, 0, capabilities);

    if (this->has_xy_) {
      rgb_to_xy(values.get_red(), values.get_green(), values.get_blue(), this->x_, this->y_);
      this->zb_->add_attr(this, this->endpoint_id_, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_CLUSTER_SERVER,
                          EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_X_ID, 0, EZB_ZCL_ATTR_TYPE_UINT16, 0, this->x_);
      this->zb_->add_attr(this, this->endpoint_id_, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_CLUSTER_SERVER,
                          EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_Y_ID, 0, EZB_ZCL_ATTR_TYPE_UINT16, 0, this->y_);
    }

    if (this->has_ct_) {
      this->zb_->add_attr(this, this->endpoint_id_, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_CLUSTER_SERVER,
                          EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_MIREDS_ID, 0, EZB_ZCL_ATTR_TYPE_UINT16, 0,
                          this->ct_from_values_(values));
      this->zb_->add_attr(this->endpoint_id_, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_CLUSTER_SERVER,
                          EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMP_PHYSICAL_MIN_MIREDS_ID, 0, EZB_ZCL_ATTR_TYPE_UINT16, 0,
                          convert_color_temp(traits.get_min_mireds()));
      this->zb_->add_attr(this->endpoint_id_, EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_CLUSTER_SERVER,
                          EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMP_PHYSICAL_MAX_MIREDS_ID, 0, EZB_ZCL_ATTR_TYPE_UINT16, 0,
                          convert_color_temp(traits.get_max_mireds()));
    }
  }
#endif
  if (this->force_report_) {
    this->report();
  }
}

void ZigbeeLight::on_value(ezb_zcl_attribute_t attribute) {
  const void *value = attribute.data.value;
  if (value == nullptr) {
    return;
  }
  if (queued_before_write(this->zb_->event_order().current(), this->write_events_)) {
    ESP_LOGV(TAG, "Dropped a Zigbee value older than the last local change");
    return;
  }
  // OnOff and CurrentLevel are both attribute 0 of their cluster
  if (attribute.id == EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID && attribute.data.type == EZB_ZCL_ATTR_TYPE_BOOL) {
    this->apply_on_off_(*static_cast<const bool *>(value));
    return;
  }
#ifdef USE_LIGHT_BRIGHTNESS
  if (attribute.id == EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID && attribute.data.type == EZB_ZCL_ATTR_TYPE_UINT8) {
    this->apply_level_(*static_cast<const uint8_t *>(value));
    return;
  }
  if (attribute.data.type != EZB_ZCL_ATTR_TYPE_UINT16) {
    return;
  }
  const uint16_t value16 = *static_cast<const uint16_t *>(value);
  switch (attribute.id) {
    case EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_X_ID:
      this->apply_x_(value16);
      break;
    case EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_Y_ID:
      this->apply_y_(value16);
      break;
    case EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_MIREDS_ID:
      this->apply_ct_(value16);
      break;
    default:
      break;
  }
#endif
}

void ZigbeeLight::loop() {
  if (this->call_pending_) {
    this->make_call_();
  }
  ZigbeeEntityBase::loop();
}

void ZigbeeLight::schedule_call_() {
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  if (!this->call_pending_)
    this->call_event_ = this->zb_->event_order().current();
#endif
  this->call_pending_ = true;
  this->enable_loop();
}

void ZigbeeLight::clear_zigbee_values_() {
#if defined(USE_LIGHT_TRANSITION_PUBLISH_INTERVAL) && defined(USE_LIGHT_BRIGHTNESS)
  this->zigbee_level_set_ = false;
  this->zigbee_xy_set_ = false;
  this->zigbee_ct_set_ = false;
#endif
}

void ZigbeeLight::make_call_() {
  this->call_pending_ = false;
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  // before the call, which ends a local transition; a write still pending is replaced by the write-back
  const bool write_back = this->sync_state_ == ZigbeeSyncState::ZIGBEE_SYNC_STATE_WRITE_REPORTED ||
                          this->sync_state_ == ZigbeeSyncState::ZIGBEE_SYNC_STATE_WRITE_BACK ||
                          this->samples_.needs_write_back(*this->light_state_, this->call_event_);
#endif
#ifdef USE_LIGHT_BRIGHTNESS
  this->next_call_.set_transition_length_if_supported(100);  // Zigbee sends a new state every 100 ms
  const auto &values = this->light_state_->get_reported_values();
  if (values.get_color_mode() == light::ColorMode::COLD_WARM_WHITE && !this->next_call_.has_cold_white() &&
      !this->next_call_.has_warm_white() && !this->next_call_.has_color_temperature() &&
      this->next_call_.has_brightness()) {
    auto white = white_scale(values);
    if (white > 0) {
      this->next_call_.set_warm_white_if_supported(values.get_warm_white() / white);
      this->next_call_.set_cold_white_if_supported(values.get_cold_white() / white);
    }
  }
#endif
  this->next_call_.set_caller_id(light::LightCallerId::LIGHT_CALLER_ID_ZIGBEE);
  this->next_call_.perform();
  this->next_call_ = this->light_state_->make_call();
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  // a local change made by the call's publish wrote the attributes itself
  if (write_back && this->sync_state_ != ZigbeeSyncState::ZIGBEE_SYNC_STATE_LOCAL_CHANGE) {
    this->sync_state_ = ZigbeeSyncState::ZIGBEE_SYNC_STATE_WRITE_BACK;
    this->set_attr_internal();
    return;
  }
#endif
  this->clear_zigbee_values_();
}

void ZigbeeLight::start_hold_(bool after_timer) {
  const uint32_t now = App.get_loop_component_start_time();
  // a timed off replaces a fade hold, whose 100 ms is too short for the late events of its off or on
  if (this->holding_(now) && (this->hold_after_timer_ || !after_timer))
    return;
  this->hold_start_ = now;
  this->hold_active_ = true;
  this->hold_after_timer_ = after_timer;
}

bool ZigbeeLight::held_() {
  if (!this->holding_(App.get_loop_component_start_time())) {
    // a hold that is over can not come back when the time wraps
    this->hold_active_ = false;
    return false;
  }
  // a late event of the light's own stop: write the local state again over it
  this->set_attr_requested_ = true;
  this->sync_state_ = ZigbeeSyncState::ZIGBEE_SYNC_STATE_LOCAL_CHANGE;
  this->enable_loop();
  return true;
}

void ZigbeeLight::apply_on_off_(bool on) {
  if (this->held_()) {
    return;
  }
  this->next_call_.set_state(on);
#ifdef USE_LIGHT_BRIGHTNESS
  if (!on) {
    // the zigbee sdk always sets brightness to the minimum while turning off (fade out).
    // Afterwards the attribute restores the previous level, but the application is not notified.
    if (!esp_zigbee_lock_acquire(10 / portTICK_PERIOD_MS)) {
      // in case lock fails (unlikely), retry in 50 ms
      this->set_timeout(RECOVER_LEVEL_RETRY_TIMEOUT_ID, 50, [this]() { this->apply_on_off_(false); });
      return;
    }
    uint8_t level;
    if (this->read_attr_(EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID, level)) {
      this->next_call_.set_brightness(level_to_brightness(level));
      if (this->has_xy_)
        this->next_call_.set_color_brightness_if_supported(1.0f);
    }
    esp_zigbee_lock_release();
  }
  this->cancel_timeout(RECOVER_LEVEL_RETRY_TIMEOUT_ID);
#endif
  this->schedule_call_();
}

#ifdef USE_LIGHT_BRIGHTNESS
void ZigbeeLight::add_transition_attrs_(uint16_t cluster_id, uint16_t options_id, uint16_t remaining_time_id) {
  this->zb_->add_attr(this->endpoint_id_, cluster_id, EZB_ZCL_CLUSTER_SERVER, options_id, 0, EZB_ZCL_ATTR_TYPE_MAP8, 0,
                      (uint8_t) (1 << EZB_ZCL_LEVEL_OPTIONS_EXECUTE_IF_OFF));
  this->zb_->add_attr(this->endpoint_id_, cluster_id, EZB_ZCL_CLUSTER_SERVER, remaining_time_id, 0,
                      EZB_ZCL_ATTR_TYPE_UINT16, 0, (uint16_t) 0);
}

uint16_t ZigbeeLight::ct_from_values_(const light::LightColorValues &values) {
  light::LightTraits traits = this->light_state_->get_traits();
  const auto mode = values.get_color_mode();
  // without a white mode yet (no saved state), a light with only cold/warm white channels starts from them
  if (!(mode & light::ColorCapability::COLD_WARM_WHITE) && !(mode & light::ColorCapability::COLOR_TEMPERATURE) &&
      !traits.supports_color_capability(light::ColorCapability::COLOR_TEMPERATURE)) {
    light::LightColorValues white = values;
    white.set_color_mode(light::ColorMode::COLD_WARM_WHITE);
    return convert_color_temp(
        this->light_state_->get_shown_color_temperature(white, traits.get_min_mireds(), traits.get_max_mireds()));
  }
  return convert_color_temp(
      this->light_state_->get_shown_color_temperature(values, traits.get_min_mireds(), traits.get_max_mireds()));
}

void ZigbeeLight::sync_color_mode_() {
  if (!(this->has_xy_ || this->has_ct_) || !this->zb_->is_started()) {
    return;
  }
  uint8_t mode =
      get_color_mode(this->light_state_->get_reported_values().get_color_mode(), this->has_xy_, this->has_ct_);
  // skipped if the lock is busy; the next change writes it
  if (!esp_zigbee_lock_acquire(10 / portTICK_PERIOD_MS)) {
    return;
  }
  // checked one by one: the stack can change ColorMode on a command and leave EnhancedColorMode alone
  for (uint16_t attr : {EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_MODE_ID, EZB_ZCL_ATTR_COLOR_CONTROL_ENHANCED_COLOR_MODE_ID}) {
    uint8_t current;
    if (this->read_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, attr, current) && current != mode) {
      this->write_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, attr, mode);
    }
  }
  esp_zigbee_lock_release();
}

void ZigbeeLight::apply_level_(uint8_t level) {
  if (this->held_()) {
    return;
  }
  this->next_call_.set_brightness(level_to_brightness(level));
  if (this->has_xy_)
    this->next_call_.set_color_brightness_if_supported(1.0f);
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  this->zigbee_level_ = level;
  this->zigbee_level_set_ = true;
#endif
  this->schedule_call_();
}

void ZigbeeLight::apply_x_(uint16_t x) {
  if (this->held_()) {
    return;
  }
  this->x_ = x;
  this->apply_color_();
}

void ZigbeeLight::apply_y_(uint16_t y) {
  if (this->held_()) {
    return;
  }
  this->y_ = y;
  this->apply_color_();
}

void ZigbeeLight::apply_color_() {
  if (this->x_ == 0xFFFF || this->y_ == 0xFFFF) {
    return;
  }
  float r, g, b;
  if (!xy_to_rgb(this->x_, this->y_, r, g, b)) {
    return;
  }
  const auto &values = this->light_state_->get_reported_values();
  if (values.get_color_mode() != light::ColorMode::RGB)
    this->next_call_.set_color_brightness(1.0f);
  if (values.get_color_mode() == light::ColorMode::COLD_WARM_WHITE && !this->next_call_.has_brightness()) {
    auto white = white_scale(values);
    if (white > 0)
      this->next_call_.set_brightness(values.get_brightness() * white);
  }
  this->next_call_.set_rgb(r, g, b);
  this->next_call_.set_color_mode_if_supported(light::ColorMode::RGB);
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  this->zigbee_xy_set_ = true;
#endif
  this->schedule_call_();
}

void ZigbeeLight::apply_ct_(uint16_t ct) {
  if (this->held_()) {
    return;
  }
  const auto &values = this->light_state_->get_reported_values();
  // the level the light shows stays when it moves to white; a dark scale (or none) keeps the brightness as it is
  const float scale = channel_scale(values);
  if (scale > 0 && !this->next_call_.has_brightness())
    this->next_call_.set_brightness(values.get_brightness() * scale);
  this->next_call_.set_color_temperature(convert_color_temp(ct));
  this->next_call_.set_color_mode_if_supported(light::ColorMode::COLD_WARM_WHITE);
  this->next_call_.set_color_mode_if_supported(light::ColorMode::COLOR_TEMPERATURE);
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  this->zigbee_ct_ = ct;
  this->zigbee_ct_set_ = true;
#endif
  this->schedule_call_();
}
#endif

bool ZigbeeLight::stop_stack_changes_() {
  // the sdk internal state machine can only be stopped by sending local zigbee commands. We need to check
  // if a transition is active and send the appropriate commands. Those are applied before set_attr_value.
  uint16_t on_time = 0;
  uint16_t off_wait_time = 0;
  if (this->read_attr_(EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_ATTR_ON_OFF_ON_TIME_ID, on_time) &&
      this->read_attr_(EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_ATTR_ON_OFF_OFF_WAIT_TIME_ID, off_wait_time) &&
      (on_time > 0 || off_wait_time > 0)) {
    // on with timed off in progress: send off, then on in a later pass, each processed before the next step
    ezb_zcl_on_off_cmd_t cmd_req = {};
    cmd_req.cmd_ctrl = local_cmd_ctrl(this->endpoint_id_);
    ezb_err_t ret = on_time > 0 ? ezb_zcl_on_off_off_cmd_req(&cmd_req) : ezb_zcl_on_off_on_cmd_req(&cmd_req);
    this->start_hold_(true);
    if (ret != EZB_ERR_NONE) {
      ESP_LOGW(TAG, "Could not send %s command: Error %u", on_time > 0 ? LOG_STR_LITERAL("off") : LOG_STR_LITERAL("on"),
               ret);
    }
    return false;
  }

#ifdef USE_LIGHT_BRIGHTNESS
  uint16_t remaining_time = 0;
  if (this->has_level_ &&
      this->read_attr_(EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_REMAINING_TIME_ID, remaining_time) &&
      remaining_time > 0) {
    // level transition in progress, send stop
    this->start_hold_(false);
    ezb_zcl_level_stop_cmd_t cmd_req = {};
    cmd_req.cmd_ctrl = local_cmd_ctrl(this->endpoint_id_);
    ezb_err_t ret = ezb_zcl_level_stop_cmd_req(&cmd_req);
    if (ret != EZB_ERR_NONE) {
      ESP_LOGW(TAG, "Could not send stop command: Error %u", ret);
    }
    // the stack's Stop leaves this above 0, which would make every later local change stop a fade that is not running
    remaining_time = 0;
    this->write_attr_(EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_REMAINING_TIME_ID, remaining_time);
  }
  if ((this->has_xy_ || this->has_ct_) &&
      this->read_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_REMAINING_TIME_ID,
                       remaining_time) &&
      remaining_time > 0) {
    // color transition in progress, send stop
    this->start_hold_(false);
    ezb_zcl_color_control_stop_move_step_cmd_t cmd_req = {};
    cmd_req.cmd_ctrl = local_cmd_ctrl(this->endpoint_id_);
    ezb_err_t ret = ezb_zcl_color_control_stop_move_step_cmd_req(&cmd_req);
    if (ret != EZB_ERR_NONE) {
      ESP_LOGW(TAG, "Could not send stop_move_step command: Error %u", ret);
    }
  }
#endif
  return true;
}

void ZigbeeLight::set_attr_internal() {
  this->set_attr_requested_ = true;
  this->enable_loop();
  if (!this->zb_->is_started()) {
    return;
  }
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  // the target of the Zigbee call: its reported values are where its own short transition starts
  const bool write_back = this->sync_state_ == ZigbeeSyncState::ZIGBEE_SYNC_STATE_WRITE_BACK;
  const auto &values = write_back ? this->light_state_->remote_values : this->light_state_->get_reported_values();
#else
  const auto &values = this->light_state_->get_reported_values();
#endif
  bool on = values.is_on();
#ifdef USE_LIGHT_BRIGHTNESS
  const auto color_mode = values.get_color_mode();
  const bool write_level = this->has_level_ && (color_mode & light::ColorCapability::BRIGHTNESS);
  uint8_t level = write_level ? level_from_values(values) : 0;
  const bool write_xy = this->has_xy_ && (color_mode & light::ColorCapability::RGB);
  const bool write_ct = this->has_ct_ && ((color_mode & light::ColorCapability::COLOR_TEMPERATURE) ||
                                          (color_mode & light::ColorCapability::COLD_WARM_WHITE));
  uint16_t ct = write_ct ? this->ct_from_values_(values) : 0;
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  // the values Zigbee sent, which a conversion to the light's values and back can change
  const bool keep_xy = write_back && this->zigbee_xy_set_;
  if (write_back && this->zigbee_level_set_ && write_level)
    level = this->zigbee_level_;
  if (write_back && this->zigbee_ct_set_ && write_ct)
    ct = this->zigbee_ct_;
#else
  constexpr bool keep_xy = false;
#endif
  if (write_xy && !keep_xy) {
    rgb_to_xy(values.get_red(), values.get_green(), values.get_blue(), this->x_, this->y_);
  }
  uint8_t zb_color_mode = get_color_mode(color_mode, this->has_xy_, this->has_ct_);
#endif
  if (!esp_zigbee_lock_acquire(10 / portTICK_PERIOD_MS)) {
    return;
  }
  if (this->sync_state_ == ZigbeeSyncState::ZIGBEE_SYNC_STATE_LOCAL_CHANGE && !this->stop_stack_changes_()) {
    esp_zigbee_lock_release();
    return;
  }
  this->write_attr_(EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID, on);
#ifdef USE_LIGHT_BRIGHTNESS
  if (write_level) {
    this->write_attr_(EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID, level);
  }
  if (write_xy) {
    this->write_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_X_ID, this->x_);
    this->write_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_Y_ID, this->y_);
  }
  if (ct > 0) {
    this->write_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_MIREDS_ID, ct);
  }
  if (write_xy || write_ct) {
    this->write_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_MODE_ID, zb_color_mode);
    this->write_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_ENHANCED_COLOR_MODE_ID,
                      zb_color_mode);
  }
#endif
  if (this->sync_state_ == ZigbeeSyncState::ZIGBEE_SYNC_STATE_LOCAL_CHANGE) {
    // Zigbee values queued until now were overwritten here, and are dropped
    this->write_events_ = this->zb_->event_order().queued_count();
  }
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  if (this->sync_state_ != ZigbeeSyncState::ZIGBEE_SYNC_STATE_LOCAL_CHANGE) {
    // Zigbee values queued until now were overwritten here, and are written back after their call
    this->samples_.wrote(this->zb_->event_order().queued_count());
  }
  if (write_back)
    this->clear_zigbee_values_();
#endif
  this->sync_state_ = ZigbeeSyncState::ZIGBEE_SYNC_STATE_IDLE;
  // cleared before report_() so it can disable the loop
  // when the report has to wait for join
  this->set_attr_requested_ = false;
  if (this->force_report_) {
    this->report_internal(true);
  }
  esp_zigbee_lock_release();
}

void ZigbeeLight::report_internal(bool has_lock) {
  if (!this->report_enabled) {
    return;
  }
  if (!this->zb_->is_joined()) {
    this->report_requested_ = true;
    return;
  }
  if (!has_lock && !esp_zigbee_lock_acquire(10 / portTICK_PERIOD_MS)) {
    return;
  }
  this->send_report_(EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID);
#ifdef USE_LIGHT_BRIGHTNESS
  if (this->has_level_) {
    this->send_report_(EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID);
  }
  if (this->has_xy_ || this->has_ct_) {
    // before the color values, so a coordinator applies them in the new mode
    this->send_report_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_MODE_ID);
  }
  if (this->has_xy_) {
    this->send_report_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_X_ID);
    this->send_report_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_Y_ID);
  }
  if (this->has_ct_) {
    this->send_report_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_MIREDS_ID);
  }
#endif
  this->report_requested_ = false;
  if (!has_lock) {
    esp_zigbee_lock_release();
  }
}

}  // namespace esphome::zigbee

#endif
