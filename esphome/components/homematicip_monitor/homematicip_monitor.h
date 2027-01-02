#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

#include "esphome/components/homematicip/frame.h"
#include "esphome/components/homematicip/pairing.h"
#include "esphome/components/packet_interface/packet_interface.h"
#include "esphome/core/component.h"
#include "esphome/core/log.h"

namespace esphome::homematicip_monitor {

/// Shows what one device and its controller say to each other, so that ESPHome can learn to do the same. Like the
/// device, it reads the network key from the reply to the request to be paired, which takes the key on the label. It
/// cannot send, as it does not keep the interface.
class HomematicIPMonitor final : public Component {
 public:
  explicit HomematicIPMonitor(packet_interface::PacketInterface *interface);
  /// Waits until the device with this code is paired. Like the others, it forgets what it knew before.
  void start(const std::string &code, bool shows_key = false);
  /// Goes on with a device that was paired earlier, with the key that the log showed.
  void resume(const std::string &key);
  void stop();

 protected:
  void listen_();
  void forget_();
  void receive_(std::span<const uint8_t> packet);
  void receive_pairing_(const homematicip::Frame &frame);
  void expect_reply_();
  void log_key_();
  void receive_message_(std::span<const uint8_t> message, const LogString *verb);

  // The keys stay in RAM, and only get into the log if the user asks for it
  homematicip::Label label_{};
  homematicip::Membership membership_{};     // The address is 0 until the device is paired
  homematicip::Frame request_;               // The last one of the device
  std::array<uint32_t, 2> last_counters_{};  // Of the controller and of the device
  uint32_t other_device_{0};                 // The last other one that asked to be paired
  bool is_started_{false};
  bool shows_key_{false};
  bool has_told_of_format_{false};
};

}  // namespace esphome::homematicip_monitor
