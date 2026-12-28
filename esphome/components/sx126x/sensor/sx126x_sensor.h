#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "../sx126x.h"
#include <span>

namespace esphome::sx126x {

// The noise floor: the median of the channel power, sampled while the radio listens with no packet arriving, over
// each update interval. Samples are taken from loop() at the sample interval, into storage sized by code generation.
class SX126xSensor final : public PollingComponent, public Parented<SX126x> {
 public:
  SX126xSensor(sensor::Sensor *noise_floor_sensor, uint32_t sample_interval_ms)
      : noise_floor_sensor_(noise_floor_sensor), sample_interval_ms_(sample_interval_ms) {}
  void loop() override;
  void update() override;
  void dump_config() override;
  void set_sample_storage(std::span<int16_t> storage) { this->samples_.init(storage); }

 protected:
  sensor::Sensor *noise_floor_sensor_;
  // In half dB, the radio's resolution
  StaticFixedVector<int16_t> samples_;
  uint32_t sample_interval_ms_;
  uint32_t last_sample_ms_{0};
};

}  // namespace esphome::sx126x
