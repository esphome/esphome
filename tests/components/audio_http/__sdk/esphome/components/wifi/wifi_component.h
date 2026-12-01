#pragma once
// This directory is on every translation unit's include path, so only the audio_http test, which defines
// AUDIO_HTTP_TEST_WIFI_STAND_IN, gets the stand-in; everything else gets the real header.
#ifdef AUDIO_HTTP_TEST_WIFI_STAND_IN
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
#else
#include_next <esphome/components/wifi/wifi_component.h>
#endif
