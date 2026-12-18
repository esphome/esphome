#pragma once

#include "esphome/components/ethernet/ethernet_component.h"
#include "esphome/core/component.h"

namespace esphome::test_ip_config_provider {

class TestIPConfigProvider final : public Component {
 public:
  explicit TestIPConfigProvider(bool use_static_ip) : use_static_ip_(use_static_ip) {}

  ethernet::IPConfigProvider get_ip_config_callback() {
    return {this, [](void *instance, ethernet::ManualIP &manual_ip) {
              return static_cast<TestIPConfigProvider *>(instance)->get_manual_ip_(manual_ip);
            }};
  }

 protected:
  bool get_manual_ip_(ethernet::ManualIP &manual_ip) const {
    if (!this->use_static_ip_)
      return false;
    manual_ip = {network::IPAddress(192, 168, 1, 50), network::IPAddress(192, 168, 1, 1),
                 network::IPAddress(255, 255, 255, 0), network::IPAddress(1, 1, 1, 1), network::IPAddress(8, 8, 8, 8)};
    return true;
  }

  bool use_static_ip_;
};

}  // namespace esphome::test_ip_config_provider
