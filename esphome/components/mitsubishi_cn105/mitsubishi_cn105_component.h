#pragma once

#include "mitsubishi_cn105.h"

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/optional.h"
#include "esphome/components/uart/uart.h"
#ifdef USE_SELECT
#include "esphome/components/select/select.h"
#endif

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace esphome::mitsubishi_cn105 {

struct TemperatureMapping {
  float to_mitsubishi(float value) const {
    if (!this->use_fahrenheit_) {
      return value;
    }
    const int fahrenheit = std::clamp(static_cast<int>(std::round(value)), 61, 88);
    return 0.5f * (fahrenheit - 28 + (fahrenheit > 68) - (fahrenheit < 68));
  }

  float from_mitsubishi(float value) const {
    if (!this->use_fahrenheit_) {
      return value;
    }
    if (value < 16.0f || value > 30.5f) {
      return celsius_to_fahrenheit(value);
    }
    const int mitsubishi_half_degrees = static_cast<int>(std::round(value * 2.0f));
    return mitsubishi_half_degrees + 29 - (mitsubishi_half_degrees >= 40) - (mitsubishi_half_degrees > 40);
  }

  bool get_use_fahrenheit() const { return this->use_fahrenheit_; }
  void set_use_fahrenheit(bool value) { this->use_fahrenheit_ = value; }

 protected:
  bool use_fahrenheit_{false};
};

enum VerticalVaneMode : uint8_t {
  VERTICAL_VANE_MODE_AUTO = static_cast<uint8_t>(MitsubishiCN105::VaneMode::AUTO),
  VERTICAL_VANE_MODE_POSITION_1 = static_cast<uint8_t>(MitsubishiCN105::VaneMode::POSITION_1),
  VERTICAL_VANE_MODE_POSITION_2 = static_cast<uint8_t>(MitsubishiCN105::VaneMode::POSITION_2),
  VERTICAL_VANE_MODE_POSITION_3 = static_cast<uint8_t>(MitsubishiCN105::VaneMode::POSITION_3),
  VERTICAL_VANE_MODE_POSITION_4 = static_cast<uint8_t>(MitsubishiCN105::VaneMode::POSITION_4),
  VERTICAL_VANE_MODE_POSITION_5 = static_cast<uint8_t>(MitsubishiCN105::VaneMode::POSITION_5),
  VERTICAL_VANE_MODE_SWING = static_cast<uint8_t>(MitsubishiCN105::VaneMode::SWING),
  VERTICAL_VANE_MODE_UNKNOWN = static_cast<uint8_t>(MitsubishiCN105::VaneMode::UNKNOWN),
};

enum HorizontalVaneMode : uint8_t {
  HORIZONTAL_VANE_MODE_POSITION_1 = static_cast<uint8_t>(MitsubishiCN105::WideVaneMode::POSITION_1),  // far left
  HORIZONTAL_VANE_MODE_POSITION_2 = static_cast<uint8_t>(MitsubishiCN105::WideVaneMode::POSITION_2),  // left
  HORIZONTAL_VANE_MODE_POSITION_3 = static_cast<uint8_t>(MitsubishiCN105::WideVaneMode::POSITION_3),  // center
  HORIZONTAL_VANE_MODE_POSITION_4 = static_cast<uint8_t>(MitsubishiCN105::WideVaneMode::POSITION_4),  // right
  HORIZONTAL_VANE_MODE_POSITION_5 = static_cast<uint8_t>(MitsubishiCN105::WideVaneMode::POSITION_5),  // far right
  HORIZONTAL_VANE_MODE_SPLIT = static_cast<uint8_t>(MitsubishiCN105::WideVaneMode::SPLIT),            // left and right
  HORIZONTAL_VANE_MODE_SWING = static_cast<uint8_t>(MitsubishiCN105::WideVaneMode::SWING),
  HORIZONTAL_VANE_MODE_UNKNOWN = static_cast<uint8_t>(MitsubishiCN105::WideVaneMode::UNKNOWN),
};

struct VaneState {
  struct Vertical {
    VerticalVaneMode direction;
  };

  struct Horizontal {
    HorizontalVaneMode direction;
  };

  Vertical vertical;
  Horizontal horizontal;
};

class MitsubishiCN105Component;

struct VaneCall {
  struct Vertical {
    void set_direction(VerticalVaneMode direction) { this->direction_ = direction; }
    const std::optional<VerticalVaneMode> &get_direction() const { return this->direction_; }

   protected:
    std::optional<VerticalVaneMode> direction_;
  };

  struct Horizontal {
    void set_direction(HorizontalVaneMode direction) { this->direction_ = direction; }
    const std::optional<HorizontalVaneMode> &get_direction() const { return this->direction_; }

   protected:
    std::optional<HorizontalVaneMode> direction_;
  };

  explicit VaneCall(MitsubishiCN105Component *parent) : parent_(parent) {}

  Vertical vertical;
  Horizontal horizontal;

  void perform();

 protected:
  MitsubishiCN105Component *parent_;
};

class MitsubishiCN105Component final : public Component, public uart::UARTDevice {
 public:
  explicit MitsubishiCN105Component() : hp_(*this) {}

  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_update_interval(uint32_t ms) { this->hp_.set_update_interval(ms); }
  void set_telemetry_request_min_interval(uint32_t ms) { this->hp_.set_telemetry_request_min_interval(ms); }
  void set_use_fahrenheit(bool value) { this->temperature_mapping_.set_use_fahrenheit(value); }

  void set_remote_temperature(float temperature) { this->hp_.set_remote_temperature(temperature); }
  void clear_remote_temperature() { this->hp_.clear_remote_temperature(); }
#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
  bool request_installer_settings() { return this->hp_.request_installer_settings(); }
  void query_installer_settings();
  bool request_installer_setting(int code, int value) { return this->hp_.request_installer_setting(code, value); }
  optional<uint8_t> installer_setting(uint8_t code) const { return this->hp_.installer_setting(code); }
  MitsubishiCN105::InstallerResult installer_result() const { return this->hp_.installer_result(); }

  HUB_PUBLISHER(installer)
  HUB_PUBLISHER(dump, const char *)
#endif

  void set_power(bool power_on) { this->hp_.set_power(power_on); }
  void set_target_temperature(float target_temperature) { this->hp_.set_target_temperature(target_temperature); }
  void set_mode(MitsubishiCN105::Mode mode) { this->hp_.set_mode(mode); }
  void set_fan_mode(MitsubishiCN105::FanMode fan_mode) { this->hp_.set_fan_mode(fan_mode); }
  void set_vane_mode(MitsubishiCN105::VaneMode vane_mode) { this->hp_.set_vane_mode(vane_mode); }
  void set_wide_vane_mode(MitsubishiCN105::WideVaneMode mode) { this->hp_.set_wide_vane_mode(mode); }
  VaneCall make_vane_call() { return VaneCall(this); }

  const MitsubishiCN105::Status &status() const { return this->hp_.status(); }
  bool is_status_initialized() const { return this->hp_.is_status_initialized(); }
  bool is_telemetry_polling_enabled() const { return this->hp_.is_telemetry_polling_enabled(); }
  MitsubishiCN105::RunDirection run_direction() const { return this->hp_.run_direction(); }
  const TemperatureMapping &get_temperature_mapping() const { return this->temperature_mapping_; }

  template<typename F> void add_on_status_callback(F &&callback) {
    this->status_callback_.add(std::forward<F>(callback));
  }

  template<typename F> void add_on_vane_state_callback(F &&callback) {
    this->vane_state_callback_.add(std::forward<F>(callback));
  }

  void publish_status() {
    if (this->is_status_initialized()) {
      this->notify_status_listeners_();
    }
  }

#ifdef USE_SELECT
  // The vane direction select options are in the order of the vane mode enums
  void control_vertical_vane_direction(size_t index) {
    this->set_vane_mode(static_cast<MitsubishiCN105::VaneMode>(index));
    this->publish_status();
  }
  void control_horizontal_vane_direction(size_t index) {
    this->set_wide_vane_mode(static_cast<MitsubishiCN105::WideVaneMode>(index));
    this->publish_status();
  }

  SUB_SELECT(vertical_vane_direction)
  SUB_SELECT(horizontal_vane_direction)
#endif

 protected:
#ifdef USE_SELECT
  // UNKNOWN is past the last option, so it leaves the select as it was
  static void publish_select_index(select::Select *entity, size_t index) {
    if (entity != nullptr && entity->has_index(index))
      entity->publish_state(index);
  }
#endif

  void notify_status_listeners_() {
#ifdef USE_SELECT
    publish_select_index(this->vertical_vane_direction_select_, static_cast<size_t>(this->status().vane_mode));
    publish_select_index(this->horizontal_vane_direction_select_, static_cast<size_t>(this->status().wide_vane_mode));
#endif
    this->status_callback_.call();
    this->vane_state_callback_.call(VaneState{
        .vertical = {.direction = static_cast<VerticalVaneMode>(this->status().vane_mode)},
        .horizontal = {.direction = static_cast<HorizontalVaneMode>(this->status().wide_vane_mode)},
    });
  }

#ifdef USE_MITSUBISHI_CN105_INSTALLER_NUMBER
  void update_installer_numbers_();
  static constexpr uint32_t INSTALLER_DISCOVERY_RETRY_MS = 30000;
  static constexpr uint8_t INSTALLER_DISCOVERY_MAX_ATTEMPTS = 3;
  uint32_t installer_discovery_request_ms_{0};
  uint8_t installer_discovery_attempts_{0};
  MitsubishiCN105::InstallerResult last_installer_result_{MitsubishiCN105::InstallerResult::INSTALLER_RESULT_IDLE};
#endif
  MitsubishiCN105 hp_;
  TemperatureMapping temperature_mapping_;
  CallbackManager<void()> status_callback_;
  LazyCallbackManager<void(const VaneState &)> vane_state_callback_;
};

}  // namespace esphome::mitsubishi_cn105
