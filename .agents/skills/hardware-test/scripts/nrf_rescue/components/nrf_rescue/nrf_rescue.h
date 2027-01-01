#pragma once
#include "esphome/core/component.h"
#include <cstdint>

// Events other code can record into the retained ring (weak no-op when this component is absent)
extern "C" void nrf_rescue_event(uint16_t code, uint32_t arg);
// Full fault capture; call it first in k_sys_fatal_error_handler (logger_zephyr.cpp) when that is patched in
extern "C" void nrf_rescue_fatal(unsigned int reason, const void *esf);

namespace esphome::nrf_rescue {

class NrfRescue final : public Component {
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::BUS; }

 protected:
  uint32_t last_report_{0};
  uint32_t last_line_{0};
  int16_t report_line_{-1};
  bool print_line_(int line);
};

}  // namespace esphome::nrf_rescue
