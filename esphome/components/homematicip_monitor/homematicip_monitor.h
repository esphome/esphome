#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

#include "esphome/components/homematicip/frame.h"
#include "esphome/components/homematicip/pairing.h"
#include "esphome/components/packet_interface/packet_interface.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::homematicip_monitor {

/// Shows what one device and its controller say to each other, so that ESPHome can learn to do the same. That takes the
/// network key. Without it, the monitor reads it like the device from the reply to the request to be paired, which
/// takes the key on the label. It cannot send, as it does not keep the interface.
class HomematicIPMonitor final : public Component {
 public:
  explicit HomematicIPMonitor(packet_interface::PacketInterface *interface);
  /// Waits until the device with this code is paired. Like resume() and stop(), it forgets what it knew before.
  void start(const std::string &code, bool shows_key = false);
  /// Needs no pairing. Finds the devices with this key, of which the user then selects one.
  void resume(const std::string &network_key);
  void stop();
  /// Shows which devices were heard, the last one first, and what to do if there are none.
  void list();
  /// Shows the messages of the device with this number in the list from now on.
  void select(int32_t number);

 protected:
  struct Device {
    uint32_t address;
    uint32_t last_heard_ms;
    float rssi;
    uint8_t number;
  };
  struct FrameId {
    uint32_t source;
    uint32_t counter;
    bool operator==(const FrameId &) const = default;
  };
  static constexpr size_t MAX_DEVICES = 32;

  void stop_after_a_day_();
  void forget_();
  void clear_list_();
  void select_address_(uint32_t address);
  void receive_(std::span<const uint8_t> packet, float rssi);
  void hear_device_(uint32_t address, float rssi);
  void receive_pairing_(const homematicip::Frame &frame);
  void expect_reply_();
  void log_key_();
  void log_message_(std::span<const uint8_t> message, const LogString *verb);

  // The keys stay in RAM, and only get into the log if the user asks for it
  homematicip::Label label_{};
  homematicip::Membership membership_{};  // The address is 0 until a device is paired or selected
  std::array<FrameId, 2> last_frames_{};  // The last one to the device and the last one from it
  uint32_t other_device_{0};              // The last other one that asked to be paired
  uint32_t packets_{0};
  uint32_t packets_with_key_{0};
  StaticVector<Device, MAX_DEVICES> devices_;  // All that have the network key, the last one heard first
  homematicip::Frame request_;                 // The last one of the device
  // While it is stopped, it has neither
  bool has_label_{false};
  bool has_network_key_{false};
  bool shows_key_{false};
  bool has_told_of_format_{false};
  bool has_told_of_full_list_{false};
  bool has_heard_other_key_{false};
};

}  // namespace esphome::homematicip_monitor
