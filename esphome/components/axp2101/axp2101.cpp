#include "axp2101.h"

#include "esphome/core/log.h"

#include <cmath>

namespace esphome::axp2101 {

ESPHOME_LOG_TAG(TAG, "axp2101");

static constexpr uint8_t REG_STATUS1 = 0x00;
static constexpr uint8_t REG_CHIP_ID = 0x03;
static constexpr uint8_t CHIP_ID = 0x4A;

#ifdef USE_AXP2101_SENSOR
static constexpr uint8_t REG_ADC_ENABLE = 0x30;
static constexpr uint8_t ADC_ENABLE_BATTERY = 1 << 0;
static constexpr uint8_t ADC_ENABLE_VBUS = 1 << 2;
static constexpr uint8_t ADC_ENABLE_TEMPERATURE = 1 << 4;
// Results with the high byte first: battery (13 bits), TS pin, VBUS, system and chip temperature (14 bits)
static constexpr uint8_t REG_ADC_RESULTS = 0x34;
static constexpr size_t ADC_RESULT_BYTES = 10;
static constexpr size_t ADC_BATTERY = 0;
static constexpr size_t ADC_VBUS = 4;
static constexpr size_t ADC_TEMPERATURE = 8;
static constexpr uint8_t REG_BATTERY_LEVEL = 0xA4;

static constexpr uint8_t STATUS1_BATTERY_PRESENT = 1 << 3;
static constexpr uint8_t STATUS1_VBUS_GOOD = 1 << 5;
#endif

void AXP2101Component::setup() {
  if (!this->check_chip_id(this, REG_CHIP_ID, CHIP_ID))
    return;
#ifdef USE_AXP2101_SENSOR
  uint8_t channels = 0;
  if (this->battery_voltage_sensor_ != nullptr)
    channels |= ADC_ENABLE_BATTERY;
  if (this->vbus_voltage_sensor_ != nullptr)
    channels |= ADC_ENABLE_VBUS;
  if (this->internal_temperature_sensor_ != nullptr)
    channels |= ADC_ENABLE_TEMPERATURE;
  // The other channels keep their state: the one of the TS pin also decides whether the battery is charged
  if (channels != 0)
    this->setup_check(this->update_register(REG_ADC_ENABLE, channels, channels));
#endif
}

void AXP2101Component::update() {
  AXP2101StatusRegisters status;
  if (!this->status_comm_check(this->read_bytes(REG_STATUS1, status.data(), status.size())))
    return;
#ifdef USE_AXP2101_STATUS_PUBLISHER
  if (this->status_publisher_ != nullptr)
    this->status_publisher_(status);
#endif
#ifdef USE_AXP2101_SENSOR
  if (!this->status_comm_check(this->publish_sensors_(status)))
    return;
#endif
  this->status_clear_warning();
}

#ifdef USE_AXP2101_SENSOR
bool AXP2101Component::publish_sensors_(const AXP2101StatusRegisters &status) {
  uint8_t adc[ADC_RESULT_BYTES];
  if (!this->read_bytes(REG_ADC_RESULTS, adc, sizeof(adc)))
    return false;
  const auto result = [&adc](size_t offset) {
    return encode_uint16(adc[offset] & (offset == ADC_BATTERY ? 0x1F : 0x3F), adc[offset + 1]);
  };
  // A channel that was just switched on reads 0 until its first conversion
  const auto volts = [&result](size_t offset) {
    const uint16_t millivolts = result(offset);
    return millivolts != 0 ? millivolts * 0.001f : NAN;
  };
  const bool battery = (status[0] & STATUS1_BATTERY_PRESENT) != 0;
  const bool vbus = (status[0] & STATUS1_VBUS_GOOD) != 0;

  PUBLISH_STATE(this->battery_voltage_sensor_, battery ? volts(ADC_BATTERY) : NAN);
  PUBLISH_STATE(this->vbus_voltage_sensor_, vbus ? volts(ADC_VBUS) : NAN);
  const uint16_t temperature = result(ADC_TEMPERATURE);
  PUBLISH_STATE(this->internal_temperature_sensor_, temperature != 0 ? 22.0f + (7274 - temperature) * 0.05f : NAN);

  if (this->battery_level_sensor_ == nullptr)
    return true;
  uint8_t level;
  if (!this->read_byte(REG_BATTERY_LEVEL, &level))
    return false;
  this->battery_level_sensor_->publish_state(battery ? level : NAN);
  return true;
}
#endif

void AXP2101Component::dump_config() {
  ESP_LOGCONFIG(TAG, "AXP2101:");
  LOG_I2C_DEVICE(this);
  LOG_UPDATE_INTERVAL(this);
#ifdef USE_AXP2101_SENSOR
  LOG_SUB_SENSORS(this);
#endif
}

}  // namespace esphome::axp2101
