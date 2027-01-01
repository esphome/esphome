#include "zigbee_light_esp32.h"
// add_light() enables caller ids, so this is left out when every light is internal
#if defined(USE_ESP32) && defined(USE_ZIGBEE) && defined(USE_LIGHT_CALLER_ID)
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "zigbee_converters.h"

namespace esphome::zigbee {

static constexpr uint32_t RECOVER_LEVEL_RETRY_TIMEOUT_ID = 0;
static constexpr uint32_t COLOR_MODE_RETRY_TIMEOUT_ID = 1;
static constexpr uint32_t FORCED_REPORT_TIMEOUT_ID = 2;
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

/// True when the command was sent.
static bool warn_if_failed(ezb_err_t ret, const LogString *command) {
  if (ret != EZB_ERR_NONE) {
    ESP_LOGW(TAG, "Could not send %s command: Error %u", LOG_STR_ARG(command), ret);
    return false;
  }
  return true;
}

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
  // workaround for https://github.com/espressif/esp-zigbee-sdk/issues/966, remove once fixed: an X/Y fade the stack
  // runs goes on after a change to color temperature, and its steps are dropped while this mode holds
  this->stack_color_mode_.store(message->in.new_mode, std::memory_order_relaxed);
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
    } else {
      ESP_LOGW(TAG, "Could not read the color attributes for the change to color temperature");
    }
  }
}
#endif

void ZigbeeLight::on_remote_values_() {
  if (this->light_state_->get_caller_id() == light::LightCallerId::LIGHT_CALLER_ID_ZIGBEE) {
#ifdef USE_LIGHT_BRIGHTNESS
    // the light can pick another mode than the one Zigbee set, e.g. white without a saved state
    this->sync_color_mode_();
#endif
    if (this->force_report_) {
      this->send_forced_report_(false);
    }
    return;
  }
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  // the light's own progress leaves the stack and pending Zigbee values alone; a pending local change or write-back
  // writes these values too
  if (TransitionSamples::is_progress(*this->light_state_)) {
    this->set_attr_internal();
    return;
  }
#endif
  this->sync_state_ = ZigbeeSyncState::ZIGBEE_SYNC_STATE_LOCAL_CHANGE;
  this->call_pending_ = false;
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
    uint16_t transition_time = transition_time_from_ms(this->light_state_->get_default_transition_length());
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
    this->stack_color_mode_.store(mode, std::memory_order_relaxed);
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
  if (queued_before_write(this->zb_->event_order().current(), this->drop_before_)) {
    ESP_LOGV(TAG, "Dropped a Zigbee value older than the last local change");
    return;
  }
#ifdef USE_LIGHT_BRIGHTNESS
  const bool xy =
      attribute.data.type == EZB_ZCL_ATTR_TYPE_UINT16 && (attribute.id == EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_X_ID ||
                                                          attribute.id == EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_Y_ID);
  if (xy && this->stack_color_mode_.load(std::memory_order_relaxed) == ZB_COLOR_MODE_COLOR_TEMPERATURE) {
    ESP_LOGV(TAG, "Dropped an X/Y step of a fade the stack runs in color temperature mode");
    return;
  }
#endif
  if (this->held_()) {
    return;
  }
  // OnOff and CurrentLevel are both attribute 0 of their cluster
  if (attribute.id == EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID && attribute.data.type == EZB_ZCL_ATTR_TYPE_BOOL) {
    this->apply_on_off_(*static_cast<const bool *>(value));
    return;
  }
#ifdef USE_LIGHT_BRIGHTNESS
  if (attribute.id == EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID && attribute.data.type == EZB_ZCL_ATTR_TYPE_UINT8) {
    this->zigbee_level_ = *static_cast<const uint8_t *>(value);
    this->schedule_call_();
    return;
  }
  if (attribute.data.type != EZB_ZCL_ATTR_TYPE_UINT16) {
    return;
  }
  const uint16_t value16 = *static_cast<const uint16_t *>(value);
  // the latest of a color temperature and a color wins
  if (attribute.id == EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_MIREDS_ID) {
    this->zigbee_ct_ = value16;
    this->zigbee_xy_set_ = false;
    this->schedule_call_();
    return;
  }
  if (!xy) {
    return;
  }
  (attribute.id == EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_X_ID ? this->x_ : this->y_) = value16;
  float r, g, b;
  if (this->x_ != 0xFFFF && this->y_ != 0xFFFF && xy_to_rgb(this->x_, this->y_, r, g, b)) {
    this->zigbee_xy_set_ = true;
    this->zigbee_ct_ = 0;
    this->schedule_call_();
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
  this->zigbee_on_set_ = false;
#ifdef USE_LIGHT_BRIGHTNESS
  this->zigbee_level_ = LEVEL_UNSET;
  this->zigbee_ct_ = 0;
  this->zigbee_xy_set_ = false;
#endif
}

void ZigbeeLight::make_call_() {
  this->call_pending_ = false;
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  // before the call, which ends a local transition; a write of the light's progress still pending is replaced by
  // the write-back
  const bool write_back =
      (this->set_attr_requested_ && this->sync_state_ != ZigbeeSyncState::ZIGBEE_SYNC_STATE_LOCAL_CHANGE) ||
      this->samples_.needs_write_back(*this->light_state_, this->call_event_);
#endif
  auto call = this->light_state_->make_call();
  if (this->zigbee_on_set_)
    call.set_state(this->zigbee_on_);
#ifdef USE_LIGHT_BRIGHTNESS
  this->add_zigbee_color_(call);
#endif
  call.set_caller_id(light::LightCallerId::LIGHT_CALLER_ID_ZIGBEE);
  call.perform();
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
  this->zigbee_on_ = on;
  this->zigbee_on_set_ = true;
#ifdef USE_LIGHT_BRIGHTNESS
  if (!on && this->has_level_) {
    // the zigbee sdk always sets brightness to the minimum while turning off (fade out).
    // Afterwards the attribute restores the previous level, but the application is not notified.
    if (!esp_zigbee_lock_acquire(10 / portTICK_PERIOD_MS)) {
      // in case lock fails (unlikely), retry in 50 ms
      this->set_timeout(RECOVER_LEVEL_RETRY_TIMEOUT_ID, 50, [this]() { this->apply_on_off_(false); });
      return;
    }
    uint8_t level;
    bool has_level = this->read_attr_(EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID, level);
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
    if (TransitionSamples::local_sampled_transition(*this->light_state_)) {
      // the attribute has a step of the light's own fade; the off keeps the level the fade goes to
      level = level_from_values(this->light_state_->remote_values);
      has_level = true;
    }
#endif
    if (has_level) {
      this->zigbee_level_ = level;
    } else {
      // a level from the off's fade would be its minimum, so none is applied
      this->zigbee_level_ = LEVEL_UNSET;
      ESP_LOGW(TAG, "Could not read the level after off");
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
  if (!esp_zigbee_lock_acquire(10 / portTICK_PERIOD_MS)) {
    // in case lock fails (unlikely), retry with the mode the light has then
    this->set_timeout(COLOR_MODE_RETRY_TIMEOUT_ID, 50, [this]() { this->sync_color_mode_(); });
    return;
  }
  if (this->zb_->event_order().waiting()) {
    // a queued hub value may come from a newer command with another mode; writing this one over it would make the
    // X/Y filter drop that command
    esp_zigbee_lock_release();
    this->set_timeout(COLOR_MODE_RETRY_TIMEOUT_ID, 50, [this]() { this->sync_color_mode_(); });
    return;
  }
  this->cancel_timeout(COLOR_MODE_RETRY_TIMEOUT_ID);
  this->write_color_mode_(call_color_mode(*this->light_state_, this->has_xy_, this->has_ct_));
  esp_zigbee_lock_release();
}

void ZigbeeLight::write_color_mode_(uint8_t mode) {
  this->stack_color_mode_.store(mode, std::memory_order_relaxed);
  // checked one by one: the stack can change ColorMode on a command and leave EnhancedColorMode alone
  for (uint16_t attr : {EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_MODE_ID, EZB_ZCL_ATTR_COLOR_CONTROL_ENHANCED_COLOR_MODE_ID}) {
    uint8_t current;
    if (this->read_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, attr, current) && current != mode) {
      this->write_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, attr, mode);
    }
  }
}

void ZigbeeLight::add_zigbee_color_(light::LightCall &call) {
  call.set_transition_length_if_supported(100);  // Zigbee sends a new state every 100 ms
  // the target, not a step the light publishes on an interval: a call that leaves the level or white mix out keeps
  // the one the last call asked for
  const auto &values = this->light_state_->remote_values;
  const auto mode = values.get_color_mode();
  // the level stays when the light moves to another mode, unless Zigbee sent one
  bool has_brightness = this->zigbee_level_ != LEVEL_UNSET;
  float r, g, b;
  if (this->zigbee_xy_set_ && xy_to_rgb(this->x_, this->y_, r, g, b)) {
    if (mode != light::ColorMode::RGB)
      call.set_color_brightness(1.0f);
    const float white = white_scale(values);
    if (mode == light::ColorMode::COLD_WARM_WHITE && !has_brightness && white > 0) {
      call.set_brightness(values.get_brightness() * white);
      has_brightness = true;
    }
    call.set_rgb(r, g, b);
    call.set_color_mode_if_supported(light::ColorMode::RGB);
  }
  if (this->zigbee_ct_ != 0) {
    // a dark scale (or none) keeps the brightness as it is
    const float scale = channel_scale(values);
    if (scale > 0 && !has_brightness) {
      call.set_brightness(values.get_brightness() * scale);
      has_brightness = true;
    }
    call.set_color_temperature(convert_color_temp(this->zigbee_ct_));
    call.set_color_mode_if_supported(light::ColorMode::COLD_WARM_WHITE);
    call.set_color_mode_if_supported(light::ColorMode::COLOR_TEMPERATURE);
  }
  if (this->zigbee_level_ != LEVEL_UNSET) {
    call.set_brightness(level_to_brightness(this->zigbee_level_));
    if (this->has_xy_)
      call.set_color_brightness_if_supported(1.0f);
  }
  // a brightness alone in cold/warm white mode keeps the channels' mix
  if (mode == light::ColorMode::COLD_WARM_WHITE && this->zigbee_ct_ == 0 && has_brightness) {
    const float white = white_scale(values);
    if (white > 0) {
      call.set_warm_white_if_supported(values.get_warm_white() / white);
      call.set_cold_white_if_supported(values.get_cold_white() / white);
    }
  }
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
    warn_if_failed(ret, on_time > 0 ? LOG_STR("off") : LOG_STR("on"));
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
    // the stack's Stop leaves this above 0, which would make every later local change stop a fade that is not running;
    // after a failed Stop it stays, so the next local change tries again
    if (warn_if_failed(ezb_zcl_level_stop_cmd_req(&cmd_req), LOG_STR("stop"))) {
      remaining_time = 0;
      this->write_attr_(EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_REMAINING_TIME_ID, remaining_time);
    }
  }
  if ((this->has_xy_ || this->has_ct_) &&
      this->read_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_REMAINING_TIME_ID,
                       remaining_time) &&
      remaining_time > 0) {
    // color transition in progress, send stop
    this->start_hold_(false);
    ezb_zcl_color_control_stop_move_step_cmd_t cmd_req = {};
    cmd_req.cmd_ctrl = local_cmd_ctrl(this->endpoint_id_);
    warn_if_failed(ezb_zcl_color_control_stop_move_step_cmd_req(&cmd_req), LOG_STR("stop_move_step"));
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
  // OnOff follows the target at once; with an interval the first step still has the old state, and a hub command for
  // the opposite state would then change nothing in the stack
  bool on = this->light_state_->remote_values.is_on();
#ifdef USE_LIGHT_BRIGHTNESS
  const auto color_mode = values.get_color_mode();
  const bool write_level = this->has_level_ && (color_mode & light::ColorCapability::BRIGHTNESS);
  // while the light fades off, CurrentLevel keeps the level it turns back on at, not the fade's steps
  uint8_t level = write_level ? level_from_values(on ? values : this->light_state_->remote_values) : 0;
  const bool write_xy = this->has_xy_ && (color_mode & light::ColorCapability::RGB);
  const bool write_ct = this->has_ct_ && ((color_mode & light::ColorCapability::COLOR_TEMPERATURE) ||
                                          (color_mode & light::ColorCapability::COLD_WARM_WHITE));
  uint16_t ct = write_ct ? this->ct_from_values_(values) : 0;
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  // the values Zigbee sent, which a conversion to the light's values and back can change
  if (write_back && this->zigbee_level_ != LEVEL_UNSET && write_level)
    level = this->zigbee_level_;
  if (write_back && this->zigbee_ct_ != 0 && write_ct)
    ct = this->zigbee_ct_;
#endif
  // X/Y a Zigbee call still has to apply, or writes back, stay as Zigbee sent them
  uint16_t x = this->x_;
  uint16_t y = this->y_;
  if (write_xy && !this->zigbee_xy_set_) {
    rgb_to_xy(values.get_red(), values.get_green(), values.get_blue(), x, y);
  }
  uint8_t zb_color_mode = get_color_mode(color_mode, this->has_xy_, this->has_ct_);
#endif
  if (!esp_zigbee_lock_acquire(10 / portTICK_PERIOD_MS)) {
    return;
  }
  if (this->sync_state_ == ZigbeeSyncState::ZIGBEE_SYNC_STATE_LOCAL_CHANGE) {
    if (!this->stop_stack_changes_()) {
      esp_zigbee_lock_release();
      return;
    }
  } else if (this->zb_->event_order().waiting()) {
    // not over hub values still queued, whose mode may be newer; set_attr_requested_ stays set for a later pass
    esp_zigbee_lock_release();
    return;
  }
  this->write_attr_(EZB_ZCL_CLUSTER_ID_ON_OFF, EZB_ZCL_ATTR_ON_OFF_ON_OFF_ID, on);
#ifdef USE_LIGHT_BRIGHTNESS
  if (write_level) {
    this->write_attr_(EZB_ZCL_CLUSTER_ID_LEVEL, EZB_ZCL_ATTR_LEVEL_CURRENT_LEVEL_ID, level);
  }
  if (write_xy) {
    this->x_ = x;
    this->y_ = y;
    this->write_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_X_ID, x);
    this->write_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_CURRENT_Y_ID, y);
  }
  if (ct > 0) {
    this->write_attr_(EZB_ZCL_CLUSTER_ID_COLOR_CONTROL, EZB_ZCL_ATTR_COLOR_CONTROL_COLOR_TEMPERATURE_MIREDS_ID, ct);
  }
  if (write_xy || write_ct) {
    this->write_color_mode_(zb_color_mode);
  }
#endif
  if (this->sync_state_ == ZigbeeSyncState::ZIGBEE_SYNC_STATE_LOCAL_CHANGE) {
    // Zigbee values queued until now were overwritten here, and are dropped
    this->drop_before_ = this->zb_->event_order().queued_count();
  }
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  else {
    // Zigbee values queued until now were overwritten here, and are written back after their call
    this->samples_.wrote(this->zb_->event_order().queued_count());
  }
  if (write_back)
    this->clear_zigbee_values_();
#endif
  this->sync_state_ = ZigbeeSyncState::ZIGBEE_SYNC_STATE_REPORTED;
  // cleared before report_() so it can disable the loop
  // when the report has to wait for join
  this->set_attr_requested_ = false;
  if (this->force_report_) {
    this->send_forced_report_(true);
  }
  esp_zigbee_lock_release();
}

void ZigbeeLight::send_forced_report_(bool has_lock) {
  if (!this->forced_report_limit_.allow(App.get_loop_component_start_time())) {
    if (!this->forced_report_due_) {
      this->forced_report_due_ = true;
      this->set_timeout(FORCED_REPORT_TIMEOUT_ID, FORCED_REPORT_INTERVAL_MS, [this]() {
        this->forced_report_due_ = false;
        this->send_forced_report_(false);
      });
    }
    return;
  }
  if (has_lock) {
    this->report_internal(true);
  } else {
    this->report();
  }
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
