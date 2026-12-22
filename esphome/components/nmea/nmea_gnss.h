#pragma once

#include "esphome/components/geolocation/geolocation.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/line_reader.h"
#include "nmea_parser.h"

namespace esphome::nmea {

/// A receiver that sends NMEA 0183 sentences.
class NMEAGNSS final : public geolocation::GeolocationComponent, public uart::UARTDevice {
 public:
  void dump_config() override;
  void loop() override;

 protected:
  void handle_line_(char *line, size_t len);

  LineReader<NMEA_MAX_LINE + 1> line_reader_;
};

}  // namespace esphome::nmea
