#pragma once

#include "esphome/components/ethernet/ethernet_component.h"
#include "esphome/core/component.h"

namespace esphome::test_ip_config_provider {

class TestIPConfigProvider final : public Component, public ethernet::EthernetIPConfigProvider {
 public:
  explicit TestIPConfigProvider(bool use_static_ip) : use_static_ip_(use_static_ip) {}

  bool get_manual_ip(ethernet::ManualIP &manual_ip) const override {
    if (!this->use_static_ip_)
      return false;
    manual_ip = {network::IPAddress(192, 168, 1, 50), network::IPAddress(192, 168, 1, 1),
                 network::IPAddress(255, 255, 255, 0), network::IPAddress(1, 1, 1, 1), network::IPAddress(8, 8, 8, 8)};
    return true;
  }

 protected:
  bool use_static_ip_;
};

}  // namespace esphome::test_ip_config_provider
