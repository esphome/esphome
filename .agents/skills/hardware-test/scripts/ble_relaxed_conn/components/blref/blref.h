#pragma once
#include "esphome/core/component.h"

namespace esphome::blref {

class BlRef : public Component {
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::AFTER_BLUETOOTH; }
  /// R refuse, A accept, I<n> identity, D<ms> drop after connect (0 off), X disconnect, S stop advertising,
  /// P1 / P2 request a 1M / 2M PHY on the current link, ? status
  void command(const char *line);
};

}  // namespace esphome::blref
