#pragma once

#include <cstddef>
#include <cstdint>

#include "esphome/components/gps/gps.h"
#include "esphome/core/component.h"

namespace esphome::gpsdump {

// D line (DEBUG) per GGA or RMC sentence with the parser's scaled integers as exact decimals and v = valid bits;
// L line every 10 s: GGA count, epochs missed by the altitude step (the load feed adds 1 cm per epoch) and odd steps;
// with opt, ms/geoid/gs on the D line and an A line of field ages every 500 ms.
class GPSDump final : public Component, public gps::GPSListener {
 public:
  void setup() override;
  void on_update(const gps::GPSData &d) override;

 protected:
  static void dec_(char *out, size_t n, int64_t v, int places);

  uint32_t gga_{0};
  uint32_t missed_{0};
  uint32_t odd_{0};
  int32_t last_alt_e3_{0};
};

}  // namespace esphome::gpsdump
