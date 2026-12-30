#pragma once

#include "esphome/components/homematicip/homematicip.h"
#include "esphome/components/valve/valve.h"

namespace esphome::homematicip {

/// One of the valves that a device moves. Shows the position that the device wants to reach, as it does not report
/// where the valve is.
class HomematicIPValve final : public valve::Valve {
 public:
  HomematicIPValve(Device *device, uint8_t channel) : device_(device), channel_(channel) {
    this->position = POSITION_UNKNOWN;
  }

  /// The device closes the valve when no position came for so long, also if this board is gone by then. The board does
  /// not send it again by itself, as the valve would then stay open if whatever controls it fails. It sends the same
  /// position only every 4 minutes, so the time should be that much longer than the longest gap between positions.
  void set_close_after(uint32_t duration_ms) { this->duration_ = encode_duration(duration_ms); }
  valve::ValveTraits get_traits() override;
  bool on_status(const Status &status);

 protected:
  void control(const valve::ValveCall &call) override;

  static constexpr float POSITION_UNKNOWN = 0.5f;  // So that it can be opened and closed

  Device *const device_;
  uint32_t set_at_{0};    // Or when a command to the device was lost
  uint16_t duration_{0};  // 0 if it stays open
  const uint8_t channel_;
  uint8_t level_{0xFF};          // The last one that was set, none yet
  bool is_out_of_reach_{false};  // The last command or request to the device was lost
  bool is_retry_{false};         // The same level is sent again after RETRY_MS instead of REPEAT_MS
};

}  // namespace esphome::homematicip
