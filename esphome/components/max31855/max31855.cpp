#include "max31855.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::max31855 {

ESPHOME_LOG_TAG(TAG, "max31855");

static constexpr uint32_t READ_TIMEOUT_ID = 0;

void MAX31855Sensor::update() {
  // The MAX31855 converts continuously and updates its output register only
  // while CS is high. Toggling CS restarts the conversion process, so the read
  // below returns a fresh result. Conversion time is 70ms typ, 100ms max
  // (datasheet, Electrical Characteristics); 220ms leaves ample margin.
  this->enable();
  delay(1);
  this->disable();

  this->set_timeout(READ_TIMEOUT_ID, 220, [this]() { this->read_data_(); });
}

void MAX31855Sensor::setup() { this->spi_setup(); }
void MAX31855Sensor::dump_config() {
  ESP_LOGCONFIG(TAG, "MAX31855:");
  LOG_PIN("  CS Pin: ", this->cs_);
  LOG_UPDATE_INTERVAL(this);
  LOG_SENSOR("  ", "Thermocouple", this);
  if (this->reference_temperature_sensor_) {
    LOG_SENSOR("  ", "Reference", this->reference_temperature_sensor_);
  } else {
    ESP_LOGCONFIG(TAG, "  Reference temperature disabled.");
  }
}
void MAX31855Sensor::read_data_() {
  this->enable();
  delay(1);
  uint8_t data[4];
  this->read_array(data, 4);
  this->disable();

  const uint32_t mem = encode_uint32(data[0], data[1], data[2], data[3]);

  // Verify we got data
  if (mem != 0xFFFFFFFF) {
    this->status_clear_error();
  } else {
    ESP_LOGE(TAG, "No data received from MAX31855 (0x%08" PRIX32 "). Check wiring!", mem);
    this->publish_state(NAN);
    PUBLISH_STATE(this->reference_temperature_sensor_, NAN);
    this->status_set_error();
    return;
  }

  // D17 and D3 are reserved and always read 0 (datasheet Table 2). If either
  // is set, the read is corrupt.
  if ((mem & 0x00020008) != 0) {
    ESP_LOGW(TAG, "Discarding corrupt read from MAX31855 (0x%08" PRIX32 ")", mem);
    this->status_set_warning();
    return;
  }

  // Internal reference temperature always works
  if (this->reference_temperature_sensor_) {
    int16_t val = (mem & 0x0000FFF0) >> 4;
    if (val & 0x0800) {
      val |= 0xF000;  // Pad out 2's complement
    }
    const float t_ref = float(val) * 0.0625f;
    ESP_LOGD(TAG, "Got reference temperature: %.4f°C", t_ref);
    this->reference_temperature_sensor_->publish_state(t_ref);
  }

  // Check thermocouple faults
  if (mem & 0x00000001) {
    ESP_LOGW(TAG, "Thermocouple open circuit (not connected) fault from MAX31855 (0x%08" PRIX32 ")", mem);
    this->publish_state(NAN);
    this->status_set_warning();
    return;
  }
  if (mem & 0x00000002) {
    ESP_LOGW(TAG, "Thermocouple short circuit to ground fault from MAX31855 (0x%08" PRIX32 ")", mem);
    this->publish_state(NAN);
    this->status_set_warning();
    return;
  }
  if (mem & 0x00000004) {
    ESP_LOGW(TAG, "Thermocouple short circuit to VCC fault from MAX31855 (0x%08" PRIX32 ")", mem);
    this->publish_state(NAN);
    this->status_set_warning();
    return;
  }
  if (mem & 0x00010000) {
    ESP_LOGW(TAG, "Got faulty reading from MAX31855 (0x%08" PRIX32 ")", mem);
    this->publish_state(NAN);
    this->status_set_warning();
    return;
  }

  // Decode thermocouple temperature
  int16_t val = (mem & 0xFFFC0000) >> 18;
  if (val & 0x2000) {
    val |= 0xC000;  // Pad out 2's complement
  }
  const float t_sense = float(val) * 0.25f;
  ESP_LOGD(TAG, "Got thermocouple temperature: %.2f°C", t_sense);
  this->publish_state(t_sense);
  this->status_clear_warning();
}

}  // namespace esphome::max31855
