#pragma once
// Stand-in for the Wi-Fi component: counts the roaming suppression requests and releases audio_http makes.
#include <cstdint>

namespace esphome::wifi {

class WiFiComponent {
 public:
  // Like the real one, a release with no outstanding request is ignored
  void set_roaming_suppressed(bool suppressed) {
    if (suppressed) {
      this->requests++;
      this->count++;
    } else {
      this->releases++;
      if (this->count > 0)
        this->count--;
    }
  }

  unsigned requests{0};
  unsigned releases{0};
  unsigned count{0};
};

inline WiFiComponent *global_wifi_component{nullptr};

}  // namespace esphome::wifi
