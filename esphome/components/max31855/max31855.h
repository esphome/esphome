#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/spi/spi.h"

#include <cinttypes>

namespace esphome::max31855 {

class MAX31855Sensor final : public sensor::Sensor,
                             public PollingComponent,
                             // SPI mode 0: SCK idles low, D31 is valid when CS falls and SO changes on
                             // the falling SCK edge (datasheet Figures 1 and 2).
                             public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_LOW,
                                                   spi::CLOCK_PHASE_LEADING, spi::DATA_RATE_1MHZ> {
  SUB_SENSOR(reference)

 public:
#ifdef USE_MAX31855_LINEARIZE
  void set_linearize(bool linearize) { this->linearize_ = linearize; }
#endif

  void setup() override;
  void dump_config() override;

  void update() override;

 protected:
  void read_data_();

#ifdef USE_MAX31855_LINEARIZE
  float linearize_reading_(float t_chip, float t_ref);

  bool linearize_{false};
  bool range_warned_{false};
#endif
};

}  // namespace esphome::max31855
