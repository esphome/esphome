#include "adc128s102.h"
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"

namespace esphome::adc128s102 {

ESPHOME_LOG_TAG(TAG, "adc128s102");

float ADC128S102::get_setup_priority() const { return setup_priority::HARDWARE; }

void ADC128S102::setup() { this->spi_setup(); }

void ADC128S102::dump_config() {
  ESP_LOGCONFIG(TAG, "ADC128S102:");
  LOG_PIN("  CS Pin:", this->cs_);
}

uint16_t ADC128S102::read_data(uint8_t channel) {
  const uint8_t control = channel << 3;
  // Each 16-clock frame returns the conversion of the channel selected in the previous frame,
  // so select the channel in the first frame and read its result in the second.
  // Word aligned so ESP-IDF DMA uses the buffer in place.
  alignas(4) uint8_t buffer[4] = {control, 0x00, control, 0x00};

  this->enable();
  this->transfer_array(buffer, sizeof(buffer));
  this->disable();

  return encode_uint16(buffer[2], buffer[3]);
}

}  // namespace esphome::adc128s102
