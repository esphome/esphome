#include "bl0940.h"
#include "esphome/core/log.h"
#include <cinttypes>

namespace esphome::bl0940 {

ESPHOME_LOG_TAG(TAG, "bl0940");

static const uint8_t BL0940_FULL_PACKET = 0xAA;
static const uint8_t BL0940_PACKET_HEADER = 0x55;  // 0x58 according to en doc but 0x55 in cn doc

static const uint8_t BL0940_REG_I_FAST_RMS_CTRL = 0x10;
static const uint8_t BL0940_REG_MODE = 0x18;
static const uint8_t BL0940_REG_SOFT_RESET = 0x19;
static const uint8_t BL0940_REG_USR_WRPROT = 0x1A;
static const uint8_t BL0940_REG_TPS_CTRL = 0x1B;

// Register address and data (low byte first); the checksum covers the write command, so it is added when sent
static const uint8_t BL0940_INIT[5][4] = {
    // Reset to default
    {BL0940_REG_SOFT_RESET, 0x5A, 0x5A, 0x5A},
    // Enable User Operation Write
    {BL0940_REG_USR_WRPROT, 0x55, 0x00, 0x00},
    // 0x0100 = CF_UNABLE energy pulse, AC_FREQ_SEL 50Hz, RMS_UPDATE_SEL 800mS
    {BL0940_REG_MODE, 0x00, 0x10, 0x00},
    // 0x47FF = Over-current and leakage alarm on, Automatic temperature measurement, Interval 100mS
    {BL0940_REG_TPS_CTRL, 0xFF, 0x47, 0x00},
    // 0x181C = Half cycle, Fast RMS threshold 6172
    {BL0940_REG_I_FAST_RMS_CTRL, 0x1C, 0x18, 0x00}};

void BL0940::loop() {
  DataPacket buffer;
  if (!this->available()) {
    return;
  }
  if (read_array((uint8_t *) &buffer, sizeof(buffer))) {
    if (this->validate_checksum_(&buffer)) {
      this->received_package_(&buffer);
    }
  } else {
    ESP_LOGW(TAG, "Junk on wire. Throwing away partial message");
    while (read() >= 0)
      ;
  }
}

bool BL0940::validate_checksum_(DataPacket *data) {
  // Whole package but checksum
  const uint8_t checksum =
      sum_bytes(reinterpret_cast<const uint8_t *>(data), sizeof(*data) - 1, this->read_command_) ^ 0xFF;
  if (checksum != data->checksum) {
    ESP_LOGW(TAG, "Invalid checksum! 0x%02X != 0x%02X", checksum, data->checksum);
  }
  return checksum == data->checksum;
}

void BL0940::update() {
  this->flush();
  this->write_byte(this->read_command_);
  this->write_byte(BL0940_FULL_PACKET);
}

#ifdef USE_BL0940_NUMBER
void BL0940::restore_calibrations(uint8_t slot_mask) {
  const auto slots = this->calibration_slots_();
  for (size_t i = 0; i < slots.size(); i++) {
    if ((slot_mask & (1 << i)) == 0)
      continue;
    this->calibration_prefs_[i] = slots[i].number->make_entity_preference<float>();
    float value = 0.0f;
    this->calibration_prefs_[i].load(&value);
    // Before publishing, so an on_value automation that sets the number again wins
    *slots[i].cal = this->calculate_calibration_value_(value);
    slots[i].number->publish_state(value);
  }
  // Only when the hub set up first (a higher setup_priority); otherwise its setup() recalibrates
  if (this->is_ready())
    this->recalibrate_();
}
#endif

void BL0940::setup() {
#ifdef USE_BL0940_NUMBER
  this->recalibrate_();
#else
  this->voltage_reference_cal_ = this->voltage_reference_;
  this->current_reference_cal_ = this->current_reference_;
  this->power_reference_cal_ = this->power_reference_;
  this->energy_reference_cal_ = this->energy_reference_;
#endif

  for (const auto *i : BL0940_INIT) {
    uint8_t frame[6] = {this->write_command_, i[0], i[1], i[2], i[3]};
    frame[5] = sum_bytes(frame, 5) ^ 0xFF;
    this->write_array(frame, sizeof(frame));
    delay(1);
  }
  this->flush();
}

float BL0940::calculate_power_reference_() {
  // calculate power reference based on voltage and current reference
  return this->voltage_reference_cal_ * this->current_reference_cal_ * 4046 / 324004 / 79931;
}

float BL0940::calculate_energy_reference_() {
  // formula: 3600000 * 4046 * RL * R1 * 1000 / (1638.4 * 256) / Vref² / (R1 + R2)
  // or:  power_reference_cal_ * 3600000 / (1638.4 * 256)
  return this->power_reference_cal_ * 3600000 / (1638.4f * 256);
}

float BL0940::calculate_calibration_value_(float state) { return (100 + state) / 100; }

void BL0940::reset_calibration() {
  ESP_LOGI(TAG, "Resetting calibration defaults...");
#ifdef USE_BL0940_NUMBER
  for (const auto &slot : this->calibration_slots_()) {
    if (slot.number != nullptr && *slot.cal != 1)
      slot.number->make_call().set_value(0).perform();
  }
#endif
  ESP_LOGD(TAG, "external calibration values restored to initial state");
}

#ifdef USE_BL0940_NUMBER
void BL0940::apply_calibration(number::Number *number, float value) {
  const auto slots = this->calibration_slots_();
  for (size_t i = 0; i < slots.size(); i++) {
    if (slots[i].number != number)
      continue;
    // Applied before publishing, so a number.set from on_value wins
    this->calibration_prefs_[i].save(&value);
    *slots[i].cal = this->calculate_calibration_value_(value);
    number->publish_state(value);
    if (this->is_ready())  // otherwise setup() recalibrates with the final values
      this->recalibrate_();
    return;
  }
}
#endif

void BL0940::recalibrate_() {
  ESP_LOGV(TAG, "Recalibrating reference values");
  this->voltage_reference_cal_ = this->voltage_reference_ / this->voltage_cal_;
  this->current_reference_cal_ = this->current_reference_ / this->current_cal_;

  // The configured power and energy references stay as they are, so they apply again once the calibrations
  // are back at 0 %
  const bool voltage_or_current = this->voltage_cal_ != 1 || this->current_cal_ != 1;
  const float power_reference = voltage_or_current ? this->calculate_power_reference_() : this->power_reference_;
  this->power_reference_cal_ = power_reference / this->power_cal_;

  const float energy_reference =
      voltage_or_current || this->power_cal_ != 1 ? this->calculate_energy_reference_() : this->energy_reference_;
  this->energy_reference_cal_ = energy_reference / this->energy_cal_;

  ESP_LOGD(TAG,
           "Recalibrated reference values:\n"
           "  Voltage: %f\n"
           "  Current: %f\n"
           "  Power: %f\n"
           "  Energy: %f",
           this->voltage_reference_cal_, this->current_reference_cal_, this->power_reference_cal_,
           this->energy_reference_cal_);
}

float BL0940::update_temp_(sensor::Sensor *sensor, uint16_le_t temperature) const {
  auto tb = (float) temperature;
  float converted_temp = ((float) 170 / 448) * (tb / 2 - 32) - 45;
  if (sensor != nullptr) {
    if (sensor->has_state() && std::abs(converted_temp - sensor->get_state()) > max_temperature_diff_) {
      ESP_LOGD(TAG, "Invalid temperature change. Sensor: '%s', Old temperature: %f, New temperature: %f",
               LOG_STR_ARG(sensor->get_log_name()), sensor->get_state(), converted_temp);
      return 0.0f;
    }
    sensor->publish_state(converted_temp);
  }
  return converted_temp;
}

void BL0940::received_package_(DataPacket *data) {
  // Bad header
  if (data->frame_header != BL0940_PACKET_HEADER) {
    ESP_LOGI(TAG, "Invalid data. Header mismatch: %d", data->frame_header);
    return;
  }

  // cf_cnt is only 24 bits, so track overflows
  uint32_t cf_cnt = (uint24_t) data->cf_cnt;
  cf_cnt |= this->prev_cf_cnt_ & 0xff000000;
  if (cf_cnt < this->prev_cf_cnt_) {
    cf_cnt += 0x1000000;
  }
  this->prev_cf_cnt_ = cf_cnt;

  float v_rms = (uint24_t) data->v_rms / this->voltage_reference_cal_;
  float i_rms = (uint24_t) data->i_rms / this->current_reference_cal_;
  float watt = (int24_t) data->watt / this->power_reference_cal_;
  float total_energy_consumption = cf_cnt / this->energy_reference_cal_;

  float tps1 = update_temp_(this->internal_temperature_sensor_, data->tps1);
  float tps2 = update_temp_(this->external_temperature_sensor_, data->tps2);

  PUBLISH_STATE(this->voltage_sensor_, v_rms);
  PUBLISH_STATE(this->current_sensor_, i_rms);
  PUBLISH_STATE(this->power_sensor_, watt);
  PUBLISH_STATE(this->energy_sensor_, total_energy_consumption);

  ESP_LOGV(TAG, "BL0940: U %fV, I %fA, P %fW, Cnt %" PRId32 ", ∫P %fkWh, T1 %f°C, T2 %f°C", v_rms, i_rms, watt, cf_cnt,
           total_energy_consumption, tps1, tps2);
}

void BL0940::dump_config() {  // NOLINT(readability-function-cognitive-complexity)
  ESP_LOGCONFIG(TAG,
                "BL0940:\n"
                "  LEGACY MODE: %s\n"
                "  READ  CMD: 0x%02X\n"
                "  WRITE CMD: 0x%02X\n"
                "  ------------------\n"
                "  Current reference: %f\n"
                "  Energy reference: %f\n"
                "  Power reference: %f\n"
                "  Voltage reference: %f\n",
                TRUEFALSE(this->legacy_mode_enabled_), this->read_command_, this->write_command_,
                this->current_reference_, this->energy_reference_, this->power_reference_, this->voltage_reference_);
#ifdef USE_BL0940_NUMBER
  ESP_LOGCONFIG(TAG,
                "BL0940:\n"
                "  Current calibration: %f\n"
                "  Energy calibration: %f\n"
                "  Power calibration: %f\n"
                "  Voltage calibration: %f\n",
                this->current_cal_, this->energy_cal_, this->power_cal_, this->voltage_cal_);
#endif
  LOG_SENSOR("", "Voltage", this->voltage_sensor_);
  LOG_SENSOR("", "Current", this->current_sensor_);
  LOG_SENSOR("", "Power", this->power_sensor_);
  LOG_SENSOR("", "Energy", this->energy_sensor_);
  LOG_SENSOR("", "Internal temperature", this->internal_temperature_sensor_);
  LOG_SENSOR("", "External temperature", this->external_temperature_sensor_);
}

}  // namespace esphome::bl0940
