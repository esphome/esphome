#if (defined(USE_ARDUINO) && !defined(USE_RP2) && !defined(USE_LIBRETINY)) || defined(USE_ESP_IDF)

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include "air_conditioner.h"
#include "ac_adapter.h"
#include <cmath>
#include <cstdint>

namespace esphome::midea::ac {

ESPHOME_LOG_TAG(TAG, "midea");

static void set_sensor(Sensor *sensor, float value) {
  if (sensor != nullptr && (!sensor->has_state() || sensor->get_raw_state() != value))
    sensor->publish_state(value);
}

template<typename T> void update_property(T &property, const T &value, bool &flag) {
  if (property != value) {
    property = value;
    flag = true;
  }
}

void AirConditioner::on_status_change() {
  // Add frost protection custom preset once when autoconf completes
  if (this->base_.getAutoconfStatus() == dudanov::midea::AUTOCONF_OK &&
      this->base_.getCapabilities().supportFrostProtectionPreset() && !this->frost_protection_set_) {
    // Read existing presets (set by codegen), append frost protection, write back
    auto traits = this->get_traits();
    const auto &existing = traits.get_supported_custom_presets();
    bool found = false;
    for (const char *p : existing) {
      if (strcmp(p, Constants::FREEZE_PROTECTION) == 0) {
        found = true;
        break;
      }
    }
    if (!found) {
      std::vector<const char *> merged(existing.begin(), existing.end());
      merged.push_back(Constants::FREEZE_PROTECTION);
      this->set_supported_custom_presets(merged);
    }
    this->frost_protection_set_ = true;
  }
  bool need_publish = false;
  update_property(this->target_temperature, this->base_.getTargetTemp(), need_publish);
  update_property(this->current_temperature, this->base_.getIndoorTemp(), need_publish);
  auto mode = Converters::to_climate_mode(this->base_.getMode());
  update_property(this->mode, mode, need_publish);
  auto swing_mode = Converters::to_climate_swing_mode(this->base_.getSwingMode());
  update_property(this->swing_mode, swing_mode, need_publish);
  // Preset
  auto preset = this->base_.getPreset();
  if (Converters::is_custom_midea_preset(preset)) {
    if (this->set_custom_preset_(Converters::to_custom_climate_preset(preset)))
      need_publish = true;
  } else if (this->set_preset_(Converters::to_climate_preset(preset))) {
    need_publish = true;
  }
  // Fan mode
  auto fan_mode = this->base_.getFanMode();
  if (Converters::is_custom_midea_fan_mode(fan_mode)) {
    if (this->set_custom_fan_mode_(Converters::to_custom_climate_fan_mode(fan_mode)))
      need_publish = true;
  } else if (this->set_fan_mode_(Converters::to_climate_fan_mode(fan_mode))) {
    need_publish = true;
  }
  if (need_publish)
    this->publish_state();
  set_sensor(this->outdoor_temperature_sensor_, this->base_.getOutdoorTemp());
  set_sensor(this->power_usage_sensor_, this->base_.getPowerUsage());
  set_sensor(this->humidity_setpoint_sensor_, this->base_.getIndoorHum());
  this->publish_appliance_state_();
}

/* ################ */
/* ### ENTITIES ### */
/* ################ */

void AirConditioner::setup() {
  this->request_appliance_data_();
  ApplianceBase::setup();
}

// Poll only what the configured entities need
void AirConditioner::request_appliance_data_() {
  auto &b = this->base_;
  if (this->compressor_frequency_sensor_ != nullptr || this->compressor_target_frequency_sensor_ != nullptr ||
      this->compressor_current_sensor_ != nullptr || this->compressor_voltage_sensor_ != nullptr ||
      this->indoor_coil_temperature_sensor_ != nullptr || this->outdoor_coil_temperature_sensor_ != nullptr ||
      this->discharge_temperature_sensor_ != nullptr)
    b.request_group(MideaGroup::MIDEA_GROUP_1);
  bool group2 = this->indoor_fan_speed_sensor_ != nullptr || this->indoor_fan_target_speed_sensor_ != nullptr;
  bool group5 = this->indoor_humidity_sensor_ != nullptr || this->outdoor_fan_speed_sensor_ != nullptr;
#ifdef USE_BINARY_SENSOR
  group2 |= this->water_pump_binary_sensor_ != nullptr;
  group5 |= this->defrost_binary_sensor_ != nullptr;
#endif
  if (group2)
    b.request_group(MideaGroup::MIDEA_GROUP_2);
  if (group5)
    b.request_group(MideaGroup::MIDEA_GROUP_5);
  if (this->total_energy_sensor_ != nullptr || this->current_energy_sensor_ != nullptr ||
      this->real_time_power_sensor_ != nullptr)
    b.request_group(MideaGroup::MIDEA_GROUP_4);
  if (this->outdoor_unit_power_sensor_ != nullptr)
    b.request_group(MideaGroup::MIDEA_GROUP_7);
  if (this->horizontal_louver_angle_sensor_ != nullptr || this->vertical_louver_angle_sensor_ != nullptr)
    b.request_group(MideaGroup::MIDEA_GROUP_11);
}

// Every reading is published, also an unchanged one: filters such as timeout need to see it. NAN is a value the
// appliance does not report: publish it only once, when it replaces a known reading.
static void publish_reading(Sensor *sensor, float value) {
  if (sensor != nullptr && (!std::isnan(value) || !std::isnan(sensor->get_raw_state())))
    sensor->publish_state(value);
}

#ifdef USE_BINARY_SENSOR
// Forward the raw reading: state holds the filtered output, and the filter chain drops repeats itself
static void publish_binary(binary_sensor::BinarySensor *sensor, bool value) {
  if (sensor != nullptr)
    sensor->publish_state(value);
}
#endif

// Publish only what the reply just read reported
void AirConditioner::publish_appliance_state_() {
  const auto &b = this->base_;
  const auto &e = b.get_appliance_state();
  if (b.is_status_fresh()) {
    publish_reading(this->error_code_sensor_, e.error_code);
#ifdef USE_BINARY_SENSOR
    publish_binary(this->filter_alert_binary_sensor_, e.filter_alert);
    publish_binary(this->display_binary_sensor_, e.display_on);
    publish_binary(this->follow_me_binary_sensor_, e.follow_me);
#endif
  }
  if (b.is_fresh(MideaGroup::MIDEA_GROUP_1)) {
    publish_reading(this->compressor_frequency_sensor_, e.compressor_frequency);
    publish_reading(this->compressor_target_frequency_sensor_, e.compressor_target_frequency);
    publish_reading(this->compressor_current_sensor_, e.compressor_current);
    publish_reading(this->compressor_voltage_sensor_, e.compressor_voltage);
    publish_reading(this->indoor_coil_temperature_sensor_, e.indoor_coil_temperature);
    publish_reading(this->outdoor_coil_temperature_sensor_, e.outdoor_coil_temperature);
    publish_reading(this->discharge_temperature_sensor_, e.discharge_temperature);
  }
  if (b.is_fresh(MideaGroup::MIDEA_GROUP_2)) {
    publish_reading(this->indoor_fan_speed_sensor_, e.indoor_fan_speed);
    publish_reading(this->indoor_fan_target_speed_sensor_, e.indoor_fan_target_speed);
#ifdef USE_BINARY_SENSOR
    publish_binary(this->water_pump_binary_sensor_, e.water_pump);
#endif
  }
  if (b.is_fresh(MideaGroup::MIDEA_GROUP_4)) {
    publish_reading(this->total_energy_sensor_, e.total_energy);
    publish_reading(this->current_energy_sensor_, e.current_energy);
    publish_reading(this->real_time_power_sensor_, e.real_time_power);
  }
  if (b.is_fresh(MideaGroup::MIDEA_GROUP_5)) {
    publish_reading(this->indoor_humidity_sensor_, e.indoor_humidity);
    publish_reading(this->outdoor_fan_speed_sensor_, e.outdoor_fan_speed);
#ifdef USE_BINARY_SENSOR
    publish_binary(this->defrost_binary_sensor_, e.defrost);
#endif
  }
  if (b.is_fresh(MideaGroup::MIDEA_GROUP_7))
    publish_reading(this->outdoor_unit_power_sensor_, e.outdoor_unit_power);
  if (b.is_fresh(MideaGroup::MIDEA_GROUP_11)) {
    publish_reading(this->horizontal_louver_angle_sensor_, e.horizontal_louver_angle);
    publish_reading(this->vertical_louver_angle_sensor_, e.vertical_louver_angle);
  }
}

void AirConditioner::control(const ClimateCall &call) {
  dudanov::midea::ac::Control ctrl{};
  auto target_temp_val = call.get_target_temperature();
  if (target_temp_val.has_value())
    ctrl.targetTemp = *target_temp_val;
  auto swing_mode_val = call.get_swing_mode();
  if (swing_mode_val.has_value())
    ctrl.swingMode = Converters::to_midea_swing_mode(*swing_mode_val);
  auto mode_val = call.get_mode();
  if (mode_val.has_value())
    ctrl.mode = Converters::to_midea_mode(*mode_val);
  auto preset_val = call.get_preset();
  if (preset_val.has_value()) {
    ctrl.preset = Converters::to_midea_preset(*preset_val);
  } else if (call.has_custom_preset()) {
    // get_custom_preset() returns StringRef pointing to null-terminated string literals from codegen
    ctrl.preset = Converters::to_midea_preset(call.get_custom_preset().c_str());
  }
  auto fan_mode_val = call.get_fan_mode();
  if (fan_mode_val.has_value()) {
    ctrl.fanMode = Converters::to_midea_fan_mode(*fan_mode_val);
  } else if (call.has_custom_fan_mode()) {
    // get_custom_fan_mode() returns StringRef pointing to null-terminated string literals from codegen
    ctrl.fanMode = Converters::to_midea_fan_mode(call.get_custom_fan_mode().c_str());
  }
  this->base_.control(ctrl);
}

ClimateTraits AirConditioner::traits() {
  auto traits = ClimateTraits();
  traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE);
  traits.set_visual_min_temperature(17);
  traits.set_visual_max_temperature(30);
  traits.set_visual_temperature_step(0.5);
  traits.set_supported_modes(this->supported_modes_);
  traits.set_supported_swing_modes(this->supported_swing_modes_);
  traits.set_supported_presets(this->supported_presets_);
  // Custom fan modes and presets are stored on Climate base class and wired via get_traits()
  /* + MINIMAL SET OF CAPABILITIES */
  traits.add_supported_fan_mode(ClimateFanMode::CLIMATE_FAN_AUTO);
  traits.add_supported_fan_mode(ClimateFanMode::CLIMATE_FAN_LOW);
  traits.add_supported_fan_mode(ClimateFanMode::CLIMATE_FAN_MEDIUM);
  traits.add_supported_fan_mode(ClimateFanMode::CLIMATE_FAN_HIGH);
  if (this->base_.getAutoconfStatus() == dudanov::midea::AUTOCONF_OK) {
    Converters::to_climate_traits(traits, this->base_.getCapabilities());
  }
  if (!traits.get_supported_modes().empty())
    traits.add_supported_mode(ClimateMode::CLIMATE_MODE_OFF);
  if (!traits.get_supported_swing_modes().empty())
    traits.add_supported_swing_mode(ClimateSwingMode::CLIMATE_SWING_OFF);
  if (!traits.get_supported_presets().empty())
    traits.add_supported_preset(ClimatePreset::CLIMATE_PRESET_NONE);
  return traits;
}

#ifdef USE_REMOTE_TRANSMITTER
// Indexed by DisplayControl
PROGMEM_STRING_TABLE(DisplayControlStrings, "UART", "AUTO", "IR");
#endif

void AirConditioner::dump_config() {
  ESP_LOGCONFIG(Constants::TAG,
                "MideaDongle:\n"
                "  [x] Period: %" PRIu32 "ms\n"
                "  [x] Response timeout: %" PRIu32 "ms\n"
                "  [x] Request attempts: %d",
                this->base_.getPeriod(), this->base_.getTimeout(), this->base_.getNumAttempts());
#ifdef USE_REMOTE_TRANSMITTER
  ESP_LOGCONFIG(
      Constants::TAG,
      "  [x] Using RemoteTransmitter\n"
      "  [x] Display control: %s",
      LOG_STR_ARG(DisplayControlStrings::get_log_str(this->display_control_, DisplayControl::DISPLAY_CONTROL_AUTO)));
#endif
  if (this->base_.getAutoconfStatus() == dudanov::midea::AUTOCONF_OK) {
    this->base_.getCapabilities().dump();
  } else if (this->base_.getAutoconfStatus() == dudanov::midea::AUTOCONF_ERROR) {
    ESP_LOGW(Constants::TAG,
             "Failed to get 0xB5 capabilities report. Suggest to disable it in config and manually set your "
             "appliance options.");
  }
  this->base_.dump_config();
  this->dump_traits_(Constants::TAG);
  this->dump_sub_sensors_(Constants::TAG);
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Defrost", this->defrost_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Water Pump", this->water_pump_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Filter Alert", this->filter_alert_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Display", this->display_binary_sensor_);
  LOG_BINARY_SENSOR("  ", "Follow Me", this->follow_me_binary_sensor_);
#endif
}

/* ACTIONS */

void AirConditioner::do_follow_me(float temperature, bool use_fahrenheit, bool beeper) {
#ifdef USE_REMOTE_TRANSMITTER
  // Check if temperature is finite (not NaN or infinite)
  if (!std::isfinite(temperature)) {
    ESP_LOGW(Constants::TAG, "Follow me action requires a finite temperature, got: %f", temperature);
    return;
  }

  // Clamp to the uint8_t range before rounding so lroundf never sees an out-of-range value
  uint8_t temp_uint8 = static_cast<uint8_t>(std::lroundf(esphome::clamp(temperature, 0.0f, 255.0f)));

  char temp_symbol = use_fahrenheit ? 'F' : 'C';
  ESP_LOGD(Constants::TAG, "Follow me action called with temperature: %.5f °%c, rounded to: %u °%c", temperature,
           temp_symbol, temp_uint8, temp_symbol);

  // Create and transmit the data
  IrFollowMeData data(temp_uint8, use_fahrenheit, beeper);
  this->transmitter_.transmit(data);
#else
  ESP_LOGW(Constants::TAG, "Action needs remote_transmitter component");
#endif
}

void AirConditioner::do_swing_step() {
#ifdef USE_REMOTE_TRANSMITTER
  IrSpecialData data(0x01);
  this->transmitter_.transmit(data);
#else
  ESP_LOGW(Constants::TAG, "Action needs remote_transmitter component");
#endif
}

void AirConditioner::do_display_toggle() {
#ifdef USE_REMOTE_TRANSMITTER
  // AUTO uses IR unless the appliance reports light control over UART. Without a transmitter
  // built in, every setting sends the UART request: Mundoclima, Rotenso and others accept it
  // without advertising it in the 0xB5 capabilities report.
  const bool use_ir = this->display_control_ == DisplayControl::DISPLAY_CONTROL_IR ||
                      (this->display_control_ == DisplayControl::DISPLAY_CONTROL_AUTO &&
                       !this->base_.getCapabilities().supportLightControl());
  if (use_ir) {
    IrSpecialData data(0x08);
    this->transmitter_.transmit(data);
    return;
  }
#endif
  this->base_.displayToggle();
}

using dudanov::midea::FrameData;
using dudanov::midea::FrameType;
using dudanov::midea::ResponseStatus;

static constexpr uint8_t GROUP_IDS[] PROGMEM = {1, 2, 4, 5, 7, 11};
static_assert(sizeof(GROUP_IDS) == static_cast<uint8_t>(MideaGroup::MIDEA_GROUP_COUNT));
static constexpr uint8_t MAX_FAILED_ROUNDS = 3;
static constexpr uint8_t QUERY_ANSWERED = 0xFF;
static uint8_t group_id(uint8_t idx) { return progmem_read_byte(&GROUP_IDS[idx]); }

/* ################## */
/* ### FRAME DATA ### */
/* ################## */

// 0x41 group data query: {0x41, 0x21, 0x01, 0x40 | group, 0...} as sent by midea-msmart
class GroupQueryData : public FrameData {
 public:
  explicit GroupQueryData(uint8_t group) : FrameData(20) {
    this->m_data[0] = 0x41;
    this->m_data[1] = 0x21;
    this->m_data[2] = 0x01;
    this->m_data[3] = 0x40 | group;
    this->m_data.push_back(FrameData::m_getID());
    this->appendCRC();
  }
};

/* ############### */
/* ### POLLING ### */
/* ############### */

// Replaces MideaUART's m_onIdle(), which only queues the status query; its power usage query runs on its own timer
void Appliance::m_onIdle() {
  // Group queries take turns with the status query, so the climate state is refreshed every second request, however
  // many groups are polled
  if (!this->status_turn_ && this->queue_next_data_query_()) {
    this->status_turn_ = true;
    return;
  }
  this->status_turn_ = false;
  this->queue_status_query_();
}

bool Appliance::queue_next_data_query_() {
  constexpr uint8_t group_count = static_cast<uint8_t>(MideaGroup::MIDEA_GROUP_COUNT);
  for (uint8_t tries = 0; tries < group_count; ++tries) {
    const uint8_t idx = this->next_query_;
    this->next_query_ = (idx + 1) % group_count;
    if (this->polled_groups_ & (1U << idx)) {
      this->queue_group_query_(static_cast<MideaGroup>(idx));
      return true;
    }
  }
  return false;
}

void Appliance::queue_status_query_() {
  this->status_answered_ = false;
  dudanov::midea::ac::QueryStateData data{};
  ESP_LOGV(Constants::TAG, "Enqueuing a GET_STATUS(0x41) request");
  this->m_queueRequest(FrameType::DEVICE_QUERY, std::move(data), [this](FrameData data) -> ResponseStatus {
    if (!data.hasStatus())
      return ResponseStatus::RESPONSE_WRONG;
    this->status_answered_ = true;
    const DecodeResult result = decode_status(data.data(), data.size(), this->state_);
    if (result == DecodeResult::DECODE_RESULT_TOO_SHORT && !this->short_status_logged_) {
      this->short_status_logged_ = true;
      ESP_LOGW(Constants::TAG, "Status reply has only %u bytes; the status entities stay unknown", data.size());
    }
    const ResponseStatus status = this->m_readStatus(std::move(data));
    if (result == DecodeResult::DECODE_RESULT_OK) {
      this->fresh_status_ = true;
      this->publish_fresh_();
    }
    return status;
  });
}

void Appliance::queue_group_query_(MideaGroup group) {
  const uint8_t id = group_id(static_cast<uint8_t>(group));
  ESP_LOGV(Constants::TAG, "Enqueuing a GET_GROUP_DATA(0x41) request for group %u", id);
  GroupQueryData data(id);
  this->m_queueRequest(
      FrameType::DEVICE_QUERY, std::move(data),
      [this, group](const FrameData &data) -> ResponseStatus { return this->read_group_(group, data); }, nullptr,
      [this, group]() { this->on_query_failed_(static_cast<uint8_t>(group)); });
}

// A query without a reply holds up everything else until its last attempt times out, so stop sending one the
// appliance never answers. If the status query before it failed too, the appliance is just disconnected.
void Appliance::on_query_failed_(uint8_t idx) {
  if (!this->status_answered_ || this->failed_rounds_[idx] == QUERY_ANSWERED)
    return;
  if (++this->failed_rounds_[idx] < MAX_FAILED_ROUNDS)
    return;
  ESP_LOGW(Constants::TAG, "No reply to the group %u query, not sending it again; its values stay unknown",
           group_id(idx));
  this->stop_group_(idx);
}

void Appliance::stop_group_(uint8_t idx) {
  this->polled_groups_ &= ~(1U << idx);
  this->stopped_queries_ |= 1U << idx;
}

void Appliance::dump_config() const {
  ESP_LOGCONFIG(TAG, "  [x] Energy format: %s",
                LOG_STR_ARG(this->energy_format_ == MideaEnergyFormat::MIDEA_ENERGY_FORMAT_BINARY ? LOG_STR("BINARY")
                                                                                                  : LOG_STR("BCD")));
  for (uint8_t idx = 0; idx < static_cast<uint8_t>(MideaGroup::MIDEA_GROUP_COUNT); ++idx) {
    if (this->stopped_queries_ & (1U << idx)) {
      ESP_LOGCONFIG(TAG, "  [x] Group %u query: stopped", group_id(idx));
    }
  }
}

/* ############### */
/* ### PARSING ### */
/* ############### */

void Appliance::publish_fresh_() {
  this->sendUpdate();
  this->fresh_status_ = false;
  this->fresh_groups_ = 0;
}

ResponseStatus Appliance::read_group_(MideaGroup group, const FrameData &data) {
  const uint8_t *d = data.data();
  const uint8_t size = data.size();
  const uint8_t idx = static_cast<uint8_t>(group);
  const uint8_t id = group_id(idx);
  if (size < 4 || !data.hasID(0xC1) || (d[3] & 0x0F) != (id & 0x0F))
    return ResponseStatus::RESPONSE_WRONG;
  this->failed_rounds_[idx] = QUERY_ANSWERED;
  const DecodeResult result = decode_group(group, d, size, this->energy_format_, this->state_);
  if (result != DecodeResult::DECODE_RESULT_OK)
    this->stop_group_(idx);
  if (result == DecodeResult::DECODE_RESULT_TOO_SHORT) {
    ESP_LOGW(Constants::TAG, "Group %u reply has only %u bytes; its values stay unknown", id, size);
    return ResponseStatus::RESPONSE_OK;
  }
  // Binary values can pass for BCD by chance, so do not read any more of them
  if (result == DecodeResult::DECODE_RESULT_NOT_BCD) {
    ESP_LOGW(Constants::TAG, "Energy data is not BCD; set energy_format: BINARY");
  }
  this->fresh_groups_ = 1U << idx;
  this->publish_fresh_();
  return ResponseStatus::RESPONSE_OK;
}

}  // namespace esphome::midea::ac

#endif  // USE_ARDUINO || USE_ESP_IDF
