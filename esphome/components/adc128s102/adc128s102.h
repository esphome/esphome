#pragma once

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/spi/spi.h"

namespace esphome::adc128s102 {

#ifdef USE_HOST
namespace testing {
class ADC128S102Read;
}
#endif

class ADC128S102 final : public Component,
                         public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW,
                                               spi::CLOCK_PHASE_LEADING, spi::DATA_RATE_10MHZ> {
 public:
  ADC128S102() = default;

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override;
  uint16_t read_data(uint8_t channel);

#ifdef USE_HOST
 protected:
  friend class testing::ADC128S102Read;
#endif
};

}  // namespace esphome::adc128s102
