#include "ads1115.h"
#include "esphome/components/ads1xxx/ads1xxx.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::ads1115 {

ESPHOME_LOG_TAG(TAG, "ads1115");
static constexpr uint8_t REGISTER_CONVERSION = 0x00;
static constexpr uint8_t REGISTER_CONFIG = 0x01;
static constexpr uint16_t CONFIG_COMPARATOR_DISABLE = 0b11;

void ADS1115Component::setup() {
  const uint16_t config = ads1xxx::CONFIG_DATA_RATE | CONFIG_COMPARATOR_DISABLE |
                          (this->continuous_mode_ ? 0 : ads1xxx::CONFIG_SINGLE_SHOT);
  if (!this->setup_check(this->write_byte_16(REGISTER_CONFIG, config)))
    return;
  this->prev_config_ = config;
}
void ADS1115Component::dump_config() {
  ESP_LOGCONFIG(TAG, "ADS1115:");
  LOG_I2C_DEVICE(this);
}
float ADS1115Component::request_measurement(uint16_t config_bits, uint8_t conversion_delay_ms) {
  const uint16_t config = CONFIG_COMPARATOR_DISABLE | config_bits |
                          (this->continuous_mode_ ? 0 : ads1xxx::CONFIG_SINGLE_SHOT | ads1xxx::CONFIG_START);

  if (!this->continuous_mode_ || this->prev_config_ != config) {
    if (!this->status_comm_check(this->write_byte_16(REGISTER_CONFIG, config)))
      return NAN;
    this->prev_config_ = config;
    // In continuous mode the conversion in progress completes with the previous settings before the first one
    // with the new settings starts (SBAS444E 7.4.2.2), so wait for both
    delay(this->continuous_mode_ ? this->prev_conversion_delay_ms_ + conversion_delay_ms : conversion_delay_ms);
    this->prev_conversion_delay_ms_ = conversion_delay_ms;

    // In continuous mode the delay alone covers a conversion with the new settings
    if (!this->continuous_mode_) {
      uint32_t start = millis();
      uint16_t status;
      while (true) {
        // A failed read is not a finished conversion: the conversion register still holds the previous
        // result, which can come from another multiplexer input.
        if (!this->status_comm_check(this->read_byte_16(REGISTER_CONFIG, &status)))
          return NAN;
        if (status & ads1xxx::CONFIG_START)
          break;
        if (millis() - start > 100) {
          this->status_comm_result(false, LOG_STR("Conversion timed out"));
          return NAN;
        }
        yield();
      }
    }
  }

  uint16_t raw;
  if (!this->status_comm_result(this->read_byte_16(REGISTER_CONVERSION, &raw)))
    return NAN;
  return ads1xxx::to_volts(static_cast<int16_t>(raw), config_bits);
}

}  // namespace esphome::ads1115
