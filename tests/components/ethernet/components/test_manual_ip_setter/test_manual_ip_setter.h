#pragma once

#include "esphome/components/ethernet/ethernet_component.h"
#include "esphome/core/component.h"

namespace esphome::test_manual_ip_setter {

class TestManualIPSetter final : public Component {
 public:
  explicit TestManualIPSetter(bool use_static_ip) : use_static_ip_(use_static_ip) {}

  // Before Ethernet setup reads the address
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  void setup() override {
    if (!this->use_static_ip_)
      return;
    ethernet::global_eth_component->set_manual_ip(
        {network::IPAddress(192, 168, 1, 50), network::IPAddress(192, 168, 1, 1), network::IPAddress(255, 255, 255, 0),
         network::IPAddress(1, 1, 1, 1), network::IPAddress(8, 8, 8, 8)});
  }

 protected:
  bool use_static_ip_;
};

}  // namespace esphome::test_manual_ip_setter
