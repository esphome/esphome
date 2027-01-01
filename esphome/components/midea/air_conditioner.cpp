#if (defined(USE_ARDUINO) && !defined(USE_RP2) && !defined(USE_LIBRETINY)) || defined(USE_ESP_IDF)

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include "air_conditioner.h"
#include "ac_adapter.h"
#include <cmath>
#include <cstdint>
#include <utility>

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

// The entities backed by a property. Polling and publishing both go through these, so neither can miss one
#ifdef USE_SWITCH
template<typename F> void AirConditioner::for_each_property_switch_(F &&f) {
  const std::pair<switch_::Switch *, MideaProperty> switches[] = {
      {this->jet_cool_switch_, MideaProperty::MIDEA_PROPERTY_JET_COOL},
      {this->breeze_away_switch_, MideaProperty::MIDEA_PROPERTY_BREEZE_AWAY},
      {this->breezeless_switch_, MideaProperty::MIDEA_PROPERTY_BREEZELESS},
      {this->out_silent_switch_, MideaProperty::MIDEA_PROPERTY_OUT_SILENT},
      {this->ieco_switch_, MideaProperty::MIDEA_PROPERTY_IECO},
      {this->sound_switch_, MideaProperty::MIDEA_PROPERTY_SOUND},
  };
  for (const auto &[sw, prop] : switches) {
    if (sw != nullptr)
      f(sw, prop);
  }
}
#endif

#ifdef USE_SELECT
template<typename F> void AirConditioner::for_each_property_select_(F &&f) {
  const std::pair<select::Select *, MideaProperty> selects[] = {
      {this->vertical_swing_angle_select_, MideaProperty::MIDEA_PROPERTY_SWING_UD_ANGLE},
      {this->horizontal_swing_angle_select_, MideaProperty::MIDEA_PROPERTY_SWING_LR_ANGLE},
      {this->cascade_select_, MideaProperty::MIDEA_PROPERTY_CASCADE},
      {this->fresh_air_select_, MideaProperty::MIDEA_PROPERTY_FRESH_AIR},
      {this->rate_select_select_, MideaProperty::MIDEA_PROPERTY_RATE_SELECT},
      {this->breeze_mode_select_, MideaProperty::MIDEA_PROPERTY_BREEZE_CONTROL},
      {this->breeze_away_direction_select_, MideaProperty::MIDEA_PROPERTY_BREEZE_AWAY_DIRECTION},
  };
  for (const auto &[sel, prop] : selects) {
    if (sel != nullptr)
      f(sel, prop);
  }
}
#endif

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
  if (this->self_cleaning_binary_sensor_ != nullptr)
    b.request_property(MideaProperty::MIDEA_PROPERTY_SELF_CLEAN);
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
#ifdef USE_SWITCH
  this->for_each_property_switch_([&b](switch_::Switch *, MideaProperty prop) { b.request_property(prop); });
#endif
#ifdef USE_SELECT
  this->for_each_property_select_([&b](select::Select *, MideaProperty prop) { b.request_property(prop); });
#endif
}

// Every reading is published, also an unchanged one: filters such as timeout need to see it. NAN is a value the
// appliance does not report: publish it only once, when it replaces a known reading.
static void publish_reading(Sensor *sensor, float value) {
  if (sensor != nullptr && (!std::isnan(value) || !std::isnan(sensor->get_raw_state())))
    sensor->publish_state(value);
}

// The entity state is the output of the filters or the inversion, so it is not compared with the raw value here:
// publish_state() skips repeated raw values itself
#ifdef USE_BINARY_SENSOR
static void publish_binary(binary_sensor::BinarySensor *sensor, bool value) {
  if (sensor != nullptr)
    sensor->publish_state(value);
}
#endif

#ifdef USE_SWITCH
static void publish_switch(switch_::Switch *sw, bool value) {
  if (sw != nullptr)
    sw->publish_state(value);
}
#endif

#ifdef USE_SELECT
static void publish_select(select::Select *sel, size_t index) {
  if (sel == nullptr)
    return;
  auto active = sel->active_index();
  if (!active.has_value() || *active != index)
    sel->publish_state(index);
}
#endif

#ifdef USE_NUMBER
static void publish_number(number::Number *num, float value) {
  if (num == nullptr)
    return;
  // Publish on change; NAN (unknown) equals NAN.
  if (!num->has_state() || (num->state != value && (!std::isnan(num->state) || !std::isnan(value))))
    num->publish_state(value);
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
#ifdef USE_SWITCH
    publish_switch(this->purifier_switch_, e.purifier);
    publish_switch(this->fahrenheit_switch_, e.fahrenheit);
#endif
#ifdef USE_SELECT
    publish_select(this->aux_heat_mode_select_, static_cast<size_t>(e.aux_heat_mode));
#endif
#ifdef USE_NUMBER
    // 102 is auto; the number only shows a manual speed and is unknown otherwise
    publish_number(this->fan_speed_number_, e.fan_speed >= 1 && e.fan_speed <= 100 ? e.fan_speed : NAN);
    if (e.target_humidity != 0)
      publish_number(this->target_humidity_number_, e.target_humidity);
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
#ifdef USE_BINARY_SENSOR
  if (b.is_fresh(MideaProperty::MIDEA_PROPERTY_SELF_CLEAN))
    publish_binary(this->self_cleaning_binary_sensor_, b.get_property(MideaProperty::MIDEA_PROPERTY_SELF_CLEAN));
#endif
#ifdef USE_SWITCH
  this->for_each_property_switch_([&b](switch_::Switch *sw, MideaProperty prop) {
    if (b.is_fresh(prop))
      publish_switch(sw, b.get_property(prop) != 0);
  });
#endif
#ifdef USE_SELECT
  this->for_each_property_select_([this, &b](select::Select *sel, MideaProperty prop) {
    if (!b.is_fresh(prop))
      return;
    const uint8_t value = b.get_property(prop);
    const int8_t option = find_option(prop, select_options(prop, this->rate_select_levels_), value);
    const uint16_t bit = 1U << static_cast<uint8_t>(prop);
    if (option >= 0) {
      publish_select(sel, option);
      this->unmapped_logged_ &= ~bit;
    } else if (!(this->unmapped_logged_ & bit)) {
      // The select keeps its option; a wrong rate_select levels shows up here
      this->unmapped_logged_ |= bit;
      ESP_LOGW(Constants::TAG, "%s: reported value %u has no option", LOG_STR_ARG(sel->get_log_name()), value);
    }
  });
#endif
}

void AirConditioner::control_select(MideaProperty prop, size_t index) {
  const OptionValues options = select_options(prop, this->rate_select_levels_);
  if (index < options.size)
    this->base_.set_property(prop, option_value(options, index));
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
  this->base_.request_control(ctrl);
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
  LOG_BINARY_SENSOR("  ", "Self Cleaning", this->self_cleaning_binary_sensor_);
#endif
#ifdef USE_SWITCH
  LOG_SWITCH("  ", "Purifier", this->purifier_switch_);
  LOG_SWITCH("  ", "Fahrenheit", this->fahrenheit_switch_);
  LOG_SWITCH("  ", "Jet Cool", this->jet_cool_switch_);
  LOG_SWITCH("  ", "Breeze Away", this->breeze_away_switch_);
  LOG_SWITCH("  ", "Breezeless", this->breezeless_switch_);
  LOG_SWITCH("  ", "Out Silent", this->out_silent_switch_);
  LOG_SWITCH("  ", "iECO", this->ieco_switch_);
  LOG_SWITCH("  ", "Sound", this->sound_switch_);
#endif
#ifdef USE_NUMBER
  LOG_NUMBER("  ", "Fan Speed", this->fan_speed_number_);
  LOG_NUMBER("  ", "Target Humidity", this->target_humidity_number_);
#endif
#ifdef USE_SELECT
  LOG_SELECT("  ", "Aux Heat Mode", this->aux_heat_mode_select_);
  LOG_SELECT("  ", "Vertical Swing Angle", this->vertical_swing_angle_select_);
  LOG_SELECT("  ", "Horizontal Swing Angle", this->horizontal_swing_angle_select_);
  LOG_SELECT("  ", "Cascade", this->cascade_select_);
  LOG_SELECT("  ", "Fresh Air", this->fresh_air_select_);
  LOG_SELECT("  ", "Rate Select", this->rate_select_select_);
  if (this->rate_select_select_ != nullptr) {
    ESP_LOGCONFIG(TAG, "    Levels: %u", this->rate_select_levels_);
  }
  LOG_SELECT("  ", "Breeze Mode", this->breeze_mode_select_);
  LOG_SELECT("  ", "Breeze Away Direction", this->breeze_away_direction_select_);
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
using dudanov::midea::ac::StatusData;

static constexpr uint8_t GROUP_IDS[] PROGMEM = {1, 2, 4, 5, 7, 11};
static constexpr uint16_t PROPERTY_IDS[] PROGMEM = {
    0x0009,  // SWING_UD_ANGLE
    0x000A,  // SWING_LR_ANGLE
    0x0018,  // BREEZELESS
    0x0039,  // SELF_CLEAN
    0x0042,  // BREEZE_AWAY
    0x0043,  // BREEZE_CONTROL
    0x0048,  // RATE_SELECT
    0x004B,  // FRESH_AIR
    0x0058,  // BREEZE_AWAY_DIRECTION
    0x0059,  // CASCADE
    0x0067,  // FLASH (jet cool)
    0x00CD,  // OUT_SILENT
    0x00E3,  // IECO
    0x022C,  // SOUND
};
static_assert(sizeof(GROUP_IDS) == static_cast<uint8_t>(MideaGroup::MIDEA_GROUP_COUNT));
static_assert(sizeof(PROPERTY_IDS) / sizeof(PROPERTY_IDS[0]) ==
              static_cast<uint8_t>(MideaProperty::MIDEA_PROPERTY_COUNT));
static constexpr uint16_t PROPERTY_ID_BUZZER = 0x001A;
static constexpr uint8_t MAX_FAILED_ROUNDS = 3;
static constexpr uint8_t QUERY_ANSWERED = 0xFF;
static constexpr uint8_t PROPERTIES_SLOT = static_cast<uint8_t>(MideaGroup::MIDEA_GROUP_COUNT);
static uint8_t group_id(uint8_t idx) { return progmem_read_byte(&GROUP_IDS[idx]); }
static uint16_t property_id(uint8_t idx) { return progmem_read_uint16(&PROPERTY_IDS[idx]); }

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

// 0xB1 get properties and 0xB0 set properties requests
class PropertiesData : public FrameData {
 public:
  explicit PropertiesData(uint8_t id) : FrameData({id, 0x00}) {}
  void add_id(uint16_t id) {
    this->m_data.push_back(id & 0xFF);
    this->m_data.push_back(id >> 8);
    ++this->m_data[1];
  }
  void add_value(uint16_t id, const uint8_t *value, uint8_t size) {
    this->add_id(id);
    this->m_data.push_back(size);
    this->m_data.insert(this->m_data.end(), value, value + size);
  }
  void finish() {
    this->m_data.push_back(FrameData::m_getID());
    this->appendCRC();
  }
};

// 0x40 set status request with the fields MideaUART does not expose
class StatusRequest : public StatusData {
 public:
  explicit StatusRequest(const StatusData &status) : StatusData(status) {}
  void set_fan_speed(uint8_t speed) { this->m_setValue(3, speed); }
  void set_purifier(bool state) { this->m_setMask(9, state, 0x20); }
  void set_aux_heat(bool state) { this->m_setMask(9, state, 0x08); }
  void set_independent_aux_heat(bool state) {
    // The status report has this flag in byte 8, the request in byte 22; copyStatus() copies byte 8 over
    this->m_setMask(8, false, 0x40);
    this->m_setMask(22, state, 0x08);
  }
  void set_target_humidity(uint8_t humidity) { this->m_setValue(19, humidity & 0x7F, 0x7F); }
  // m_status holds report bytes 1-10 as reported and older request bytes past them. Encode the climate settings
  // the way a request carries them, as MideaUART's control() does, so the request keeps them.
  void set_climate(dudanov::midea::ac::Preset preset, float target_temp) {
    this->m_setMask(9, false, 0x10);   // ECO as reported; the request has it in bit 0x80, which setPreset() sets
    this->setPreset(preset);           // also sets freeze protection (byte 21), which reports do not refresh
    this->setTargetTemp(target_temp);  // also sets byte 18, which reports do not refresh
  }
};

static void apply_pending(const PendingStatus &pending, StatusRequest &status) {
  if (pending.fields & PendingStatus::FAN_SPEED)
    status.set_fan_speed(pending.fan_speed);
  if (pending.fields & PendingStatus::PURIFIER)
    status.set_purifier(pending.purifier);
  if (pending.fields & PendingStatus::FAHRENHEIT)
    status.setFahrenheits(pending.fahrenheit);
  if (pending.fields & PendingStatus::TARGET_HUMIDITY)
    status.set_target_humidity(pending.target_humidity);
  if (pending.fields & PendingStatus::AUX_HEAT_MODE) {
    status.set_aux_heat(pending.aux_heat_mode == MideaAuxHeatMode::MIDEA_AUX_HEAT_MODE_AUX_HEAT);
    status.set_independent_aux_heat(pending.aux_heat_mode == MideaAuxHeatMode::MIDEA_AUX_HEAT_MODE_AUX_ONLY);
  }
}

/* ############### */
/* ### POLLING ### */
/* ############### */

// Replaces MideaUART's m_onIdle(), which only queues the status query; its power usage query runs on its own timer
void Appliance::m_onIdle() {
  // Controls go first. They are queued only here, where the queue is empty, and built from the state at this
  // point, so they are sent in order and a queued request never carries an older state than a later one.
  if (this->queue_next_control_())
    return;
  // Group and properties queries take turns with the status query, so the climate state is refreshed every second
  // request, however many groups are polled
  if (!this->status_turn_ && this->queue_next_data_query_()) {
    this->status_turn_ = true;
    return;
  }
  this->status_turn_ = false;
  this->queue_status_query_();
}

bool Appliance::queue_next_data_query_() {
  constexpr uint8_t group_count = static_cast<uint8_t>(MideaGroup::MIDEA_GROUP_COUNT);
  // One slot per group, then one for all the properties
  for (uint8_t tries = 0; tries <= group_count; ++tries) {
    const uint8_t idx = this->next_query_;
    this->next_query_ = (idx + 1) % (group_count + 1);
    if (idx < group_count) {
      if (this->polled_groups_ & (1U << idx)) {
        this->queue_group_query_(static_cast<MideaGroup>(idx));
        return true;
      }
    } else if (this->polled_properties_) {
      this->queue_properties_query_();
      return true;
    }
  }
  return false;
}

void Appliance::queue_status_query_() {
  this->status_answered_ = false;
  dudanov::midea::ac::QueryStateData data{};
  ESP_LOGV(Constants::TAG, "Enqueuing a GET_STATUS(0x41) request");
  this->m_queueRequest(FrameType::DEVICE_QUERY, std::move(data),
                       [this](FrameData data) -> ResponseStatus { return this->read_status_(std::move(data)); });
}

// Status reports answer both the status query and the 0x40 set status request
ResponseStatus Appliance::read_status_(FrameData data) {
  if (!data.hasStatus())
    return ResponseStatus::RESPONSE_WRONG;
  this->status_answered_ = true;
  const DecodeResult result = decode_status(data.data(), data.size(), this->state_);
  if (result == DecodeResult::DECODE_RESULT_TOO_SHORT && !this->short_status_logged_) {
    this->short_status_logged_ = true;
    ESP_LOGW(Constants::TAG, "Status reply has only %u bytes; the status entities stay unknown", data.size());
  }
  const ResponseStatus status = this->m_readStatus(std::move(data));
  if (this->state_.status_valid) {
    // m_readStatus() refreshes only bytes 1-10 of the request template; set the ones past it that the
    // controls change from the report too, so a value the appliance refused is not sent again
    StatusRequest request(this->m_status);
    if (this->state_.target_humidity != 0)  // 0: the report is too short to carry it
      request.set_target_humidity(this->state_.target_humidity);
    request.set_independent_aux_heat(this->state_.aux_heat_mode == MideaAuxHeatMode::MIDEA_AUX_HEAT_MODE_AUX_ONLY);
    this->m_status = std::move(request);
  }
  if (result == DecodeResult::DECODE_RESULT_OK) {
    this->fresh_status_ = true;
    this->publish_fresh_();
  }
  return status;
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

void Appliance::queue_properties_query_() {
  PropertiesData data(0xB1);
  for (uint8_t idx = 0; idx < static_cast<uint8_t>(MideaProperty::MIDEA_PROPERTY_COUNT); ++idx) {
    if (this->polled_properties_ & (1U << idx))
      data.add_id(property_id(idx));
  }
  data.finish();
  ESP_LOGV(Constants::TAG, "Enqueuing a GET_PROPERTIES(0xB1) request");
  this->m_queueRequest(
      FrameType::DEVICE_QUERY, std::move(data),
      [this](const FrameData &data) -> ResponseStatus { return this->read_properties_(data); }, nullptr,
      [this]() { this->on_query_failed_(PROPERTIES_SLOT); });
}

// A query without a reply holds up everything else until its last attempt times out, so stop sending one the
// appliance never answers. If the status query before it failed too, the appliance is just disconnected.
void Appliance::on_query_failed_(uint8_t slot) {
  if (!this->status_answered_ || this->failed_rounds_[slot] == QUERY_ANSWERED)
    return;
  if (++this->failed_rounds_[slot] < MAX_FAILED_ROUNDS)
    return;
  if (slot == PROPERTIES_SLOT) {
    ESP_LOGW(Constants::TAG, "No reply to the properties query, not sending it again");
    this->polled_properties_ = 0;
    this->stopped_queries_ |= 1U << PROPERTIES_SLOT;
    return;
  }
  ESP_LOGW(Constants::TAG, "No reply to the group %u query, not sending it again; its values stay unknown",
           group_id(slot));
  this->stop_group_(slot);
}

void Appliance::stop_group_(uint8_t idx) {
  this->polled_groups_ &= ~(1U << idx);
  this->stopped_queries_ |= 1U << idx;
}

void Appliance::dump_config() const {
  ESP_LOGCONFIG(TAG,
                "  [x] Energy format: %s\n"
                "  [x] iECO number: %u",
                LOG_STR_ARG(this->energy_format_ == MideaEnergyFormat::MIDEA_ENERGY_FORMAT_BINARY ? LOG_STR("BINARY")
                                                                                                  : LOG_STR("BCD")),
                this->ieco_number_);
  for (uint8_t idx = 0; idx < static_cast<uint8_t>(MideaGroup::MIDEA_GROUP_COUNT); ++idx) {
    if (this->stopped_queries_ & (1U << idx)) {
      ESP_LOGCONFIG(TAG, "  [x] Group %u query: stopped", group_id(idx));
    }
  }
  if (this->stopped_queries_ & (1U << PROPERTIES_SLOT)) {
    ESP_LOGCONFIG(TAG, "  [x] Properties query: stopped");
  }
}

/* ############### */
/* ### PARSING ### */
/* ############### */

void Appliance::publish_fresh_() {
  this->sendUpdate();
  this->fresh_status_ = false;
  this->fresh_groups_ = 0;
  this->fresh_properties_ = 0;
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

static int8_t property_index(uint16_t id) {
  for (uint8_t idx = 0; idx < static_cast<uint8_t>(MideaProperty::MIDEA_PROPERTY_COUNT); ++idx) {
    if (property_id(idx) == id)
      return static_cast<int8_t>(idx);
  }
  return -1;
}

ResponseStatus Appliance::read_properties_(const FrameData &data) {
  if (!data.hasID(0xB0) && !data.hasID(0xB1))
    return ResponseStatus::RESPONSE_WRONG;
  if (data.size() < 4) {
    ESP_LOGW(Constants::TAG, "Properties reply too short (%u bytes)", data.size());
    return ResponseStatus::RESPONSE_WRONG;
  }
  const uint8_t *d = data.data();
  // Leave out the message counter and the CRC; some units send a wrong CRC here, so it is not checked
  const uint8_t *const end = d + data.size() - 2;
  const bool is_ack = data.hasID(0xB0);
  if (!is_ack)
    this->failed_rounds_[PROPERTIES_SLOT] = QUERY_ANSWERED;
  uint8_t count = d[1];
  const uint8_t *it = d + 2;
  PropertyEntry entry;
  for (; count && next_property(it, end, entry); --count) {
    const uint16_t id = entry.id;
    const uint8_t result = entry.result;
    const int8_t idx = property_index(id);
    if ((result & 0x10) && (is_ack || idx < 0 || !(this->failed_properties_ & (1U << idx)))) {
      if (idx >= 0)
        this->failed_properties_ |= 1U << idx;
      ESP_LOGW(Constants::TAG, "Property 0x%04X failed, result 0x%02X", id, result);
    }
    // A failed poll result carries no real value, so the entity stays unknown; an acknowledgement still holds
    // the current value
    if (idx < 0 || entry.size == 0 || ((result & 0x10) && !is_ack))
      continue;
    const uint16_t bit = 1U << idx;
    uint8_t decoded;
    if (!decode_property(static_cast<MideaProperty>(idx), entry.value, entry.size, decoded)) {
      if (!(this->failed_properties_ & bit)) {
        this->failed_properties_ |= bit;
        ESP_LOGW(Constants::TAG, "Property 0x%04X value has only %u bytes; it stays unchanged", id, entry.size);
      }
      continue;
    }
    this->property_values_[idx] = decoded;
    this->fresh_properties_ |= bit;
  }
  if (count && !this->short_properties_logged_) {
    this->short_properties_logged_ = true;
    ESP_LOGW(Constants::TAG, "Properties reply ends before its last %u entries; they stay unchanged", count);
  }
  this->publish_fresh_();
  return ResponseStatus::RESPONSE_OK;
}

/* ################ */
/* ### CONTROLS ### */
/* ################ */

void Appliance::request_control(const dudanov::midea::ac::Control &control) {
  if (replaces_fan_speed(control)) {
    this->pending_status_.fields &= ~PendingStatus::FAN_SPEED;
    this->dirty_status_fields_ &= ~PendingStatus::FAN_SPEED;
  }
  // While a climate request is out (m_sendControl), MideaUART's control() drops another one. While a status or
  // properties request is, one queued now would go out before it, although that one was built without it.
  // m_onIdle() sends what is held after the request on its way, so also hold what comes after a held control.
  if (this->m_sendControl || this->control_in_flight_ || this->held_control_.active()) {
    this->held_control_.add(control);
    return;
  }
  this->send_climate_control_(control);
}

void Appliance::request_power(bool state) {
  if (state) {
    this->held_control_.add_power_on();
    return;
  }
  dudanov::midea::ac::Control control;
  control.mode = dudanov::midea::ac::Mode::MODE_OFF;
  this->request_control(control);
}

void Appliance::send_climate_control_(const dudanov::midea::ac::Control &control) {
  if (this->pending_status_.fields) {
    // control() builds its request from m_status; put the status controls not yet confirmed in it
    StatusRequest status(this->m_status);
    apply_pending(this->pending_status_, status);
    this->m_status = std::move(status);
  }
  this->control(control);
}

bool Appliance::queue_next_control_() {
  if (this->held_control_.active()) {
    this->send_climate_control_(this->held_control_.take(this->m_status.getRawMode()));
    return true;
  }
  if (this->dirty_status_fields_) {
    this->queue_status_control_();
    return true;
  }
  if (this->pending_properties_) {
    this->queue_properties_control_();
    return true;
  }
  return false;
}

bool Appliance::status_ready_() const {
  if (this->state_.status_valid)
    return true;
  // m_status is only a template until the first status report; sending it would change other settings
  ESP_LOGW(Constants::TAG, "No usable status received from the appliance yet, control ignored");
  return false;
}

void Appliance::set_pending_status_(uint8_t field) {
  this->pending_status_.fields |= field;
  this->dirty_status_fields_ |= field;
}

void Appliance::queue_status_control_() {
  this->dirty_status_fields_ = 0;
  StatusRequest status(this->m_status);
  status.set_climate(this->m_preset, this->m_targetTemp);
  apply_pending(this->pending_status_, status);
  status.setBeeper(this->m_beeper);
  status.appendCRC();
  ESP_LOGD(Constants::TAG, "Enqueuing a SET_STATUS(0x40) request");
  this->control_in_flight_ = true;
  // The entities change only when the status report in the reply shows that the appliance applied the request
  this->m_queueRequest(
      FrameType::DEVICE_CONTROL, std::move(status),
      [this](FrameData data) -> ResponseStatus { return this->read_status_(std::move(data)); },
      [this]() { this->on_status_control_done_(); },
      [this]() {
        ESP_LOGW(Constants::TAG, "SET_STATUS(0x40) request failed");
        this->on_status_control_done_();
      });
}

void Appliance::on_status_control_done_() {
  this->control_in_flight_ = false;
  // The reply has been read into m_status; keep only the controls set after the request was built, so a value
  // the appliance refused is not sent again with the next request
  this->pending_status_.fields = this->dirty_status_fields_;
}

void Appliance::set_fan_speed(uint8_t speed) {
  if (speed < 1 || speed > 100) {
    ESP_LOGW(Constants::TAG, "Fan speed %u is outside 1-100, control ignored", speed);
    return;
  }
  if (!this->status_ready_())
    return;
  this->pending_status_.fan_speed = speed;
  this->set_pending_status_(PendingStatus::FAN_SPEED);
}

void Appliance::set_purifier(bool state) {
  if (!this->status_ready_())
    return;
  this->pending_status_.purifier = state;
  this->set_pending_status_(PendingStatus::PURIFIER);
}

void Appliance::set_fahrenheit(bool state) {
  if (!this->status_ready_())
    return;
  this->pending_status_.fahrenheit = state;
  this->set_pending_status_(PendingStatus::FAHRENHEIT);
}

void Appliance::set_target_humidity(uint8_t humidity) {
  if (!this->status_ready_())
    return;
  this->pending_status_.target_humidity = humidity;
  this->set_pending_status_(PendingStatus::TARGET_HUMIDITY);
}

void Appliance::set_aux_heat_mode(MideaAuxHeatMode mode) {
  if (!this->status_ready_())
    return;
  this->pending_status_.aux_heat_mode = mode;
  this->set_pending_status_(PendingStatus::AUX_HEAT_MODE);
}

void Appliance::set_property(MideaProperty prop, uint8_t value) {
  const uint8_t idx = static_cast<uint8_t>(prop);
  // A later write to the same property replaces one not sent yet
  this->pending_property_values_[idx] = value;
  this->pending_properties_ |= 1U << idx;
}

void Appliance::queue_properties_control_() {
  PropertiesData data(0xB0);
  for (uint8_t idx = 0; idx < static_cast<uint8_t>(MideaProperty::MIDEA_PROPERTY_COUNT); ++idx) {
    if (!(this->pending_properties_ & (1U << idx)))
      continue;
    const uint8_t value = this->pending_property_values_[idx];
    uint8_t raw[MAX_PROPERTY_SIZE]{};
    const uint8_t len = encode_property(static_cast<MideaProperty>(idx), value, this->ieco_number_, raw);
    data.add_value(property_id(idx), raw, len);
    ESP_LOGD(Constants::TAG, "SET_PROPERTIES(0xB0): 0x%04X = %u", property_id(idx), value);
  }
  this->pending_properties_ = 0;
  const uint8_t buzzer = this->m_beeper ? 1 : 0;
  data.add_value(PROPERTY_ID_BUZZER, &buzzer, 1);
  data.finish();
  ESP_LOGD(Constants::TAG, "Enqueuing a SET_PROPERTIES(0xB0) request");
  this->control_in_flight_ = true;
  // The acknowledgement carries each property's value after the request, so a refused one keeps its old value
  this->m_queueRequest(
      FrameType::DEVICE_CONTROL, std::move(data),
      [this](const FrameData &data) -> ResponseStatus { return this->read_properties_(data); },
      [this]() { this->control_in_flight_ = false; },
      [this]() {
        ESP_LOGW(Constants::TAG, "SET_PROPERTIES(0xB0) request failed");
        this->control_in_flight_ = false;
      });
}

}  // namespace esphome::midea::ac

#endif  // USE_ARDUINO || USE_ESP_IDF
