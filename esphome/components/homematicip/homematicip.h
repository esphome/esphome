#pragma once

#include <string>

#include "esphome/components/packet_interface/packet_interface.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "frame.h"

namespace esphome::homematicip {

/// The unique number of a device
using Sgtin = std::array<uint8_t, 12>;

/// What the access point sends to a device, the most urgent first. Also used as bits.
enum class Task : uint8_t {
  TASK_NONE = 0,
  TASK_COUNTER = 1,
  TASK_ANSWER = 2,
  TASK_LEVEL = 4,
  TASK_STATUS = 8,
};

/// The connection to a device. One of its channels reports a level, and the next channel takes commands to change it.
class Device final {
 public:
  Device(uint32_t address, uint32_t type, uint8_t channel) : address_(address), type_(type), channel_(channel) {}

  /// Sent as soon as possible. The publisher gets the level when the device confirms it.
  void set_level(uint8_t level);
#ifdef USE_HOMEMATICIP_LEVEL_PUBLISHER
  HUB_PUBLISHER(level, uint8_t)
#endif

 protected:
  friend class HomematicIP;
  void request_(Task task) { this->requested_ |= static_cast<uint8_t>(task); }
  Task next_task_() const {
    const uint8_t most_urgent = this->requested_ & -this->requested_;  // The lowest bit
    return this->requested_ != 0 && !this->verified_ ? Task::TASK_COUNTER : static_cast<Task>(most_urgent);
  }
  void publish_level_(uint8_t level);

  /// Chosen by the access point, which tells it to the device when they are paired.
  const uint32_t address_;
  /// Of the model, which the device sends when it asks to be paired
  const uint32_t type_;
  /// Reports the level
  const uint8_t channel_;
  uint8_t level_{0};
  /// Of the last frame that is certain to be from the device
  uint32_t counter_{0};
  /// The own counter that the device has to send back, which a recorded frame cannot contain. 0 if not asked.
  uint32_t challenge_{0};
  uint8_t requested_{0};
  /// Of the last message to the device, which its answer contains
  uint8_t sequence_{0};
  /// Of the message from the device that has to be answered
  uint8_t answer_sequence_{0};
  uint8_t failures_{0};
  /// The device sent the challenge back since the start, so its counter is known. Until then, its frames may be
  /// recordings, and it may ignore commands.
  bool verified_{false};
};

/// An access point for Homematic IP devices. A device that asks to be paired gets the network key, encrypted with the
/// key on its label. Each side counts its frames and ignores those of the other that do not count up. To learn the
/// counter of the other side, it sends its own, which comes back.
class HomematicIP final : public Component {
 public:
  HomematicIP(packet_interface::PacketInterface *interface, time::RealTimeClock *clock, uint32_t address,
              const Key &network_key)
      : interface_(interface), clock_(clock), address_(address), network_key_(network_key) {}

  void setup() override;
  void loop() override;
  void dump_config() override;
  /// Lets a device join in the next minutes, with its number in the configuration and the text of its QR code.
  void pair(uint32_t number, const std::string &code);

  SLOT_LIST(Device, devices_, register_device, HOMEMATICIP_DEVICE_COUNT)

 protected:
  enum class Step : uint8_t { STEP_SEND, STEP_ACKNOWLEDGEMENT, STEP_ANSWER };
  /// A frame that is sent until the device acknowledges it, and then waits for its answer.
  struct Exchange {
    Device *device{nullptr};
    Frame frame;
    /// When to go on if nothing arrives
    uint32_t at{0};
    Task task{Task::TASK_NONE};
    /// What else was requested at the start. If the device does not reply, only later requests are kept.
    uint8_t others{0};
    Step step{Step::STEP_SEND};
    uint8_t sends{0};
    /// In the command
    uint8_t level{0};
  };

  void receive_(std::span<const uint8_t> packet);
  void receive_pairing_request_(const Frame &frame, uint32_t now);
  void receive_from_device_(Device &device, Frame &frame, uint32_t now);
  void receive_application_(Device &device, std::span<const uint8_t> payload);
  void receive_status_(Device &device, std::span<const uint8_t> payload);
  void receive_acknowledgement_(const Device &device, uint32_t now);

  void accept_pairing_(const Frame &frame, uint32_t now);
  bool start_exchange_(uint32_t now);
  void continue_exchange_(uint32_t now);
  void finish_exchange_(bool accepted);
  void fail_exchange_();
  Task current_task_(const Device &device) const {
    return this->exchange_.device == &device ? this->exchange_.task : Task::TASK_NONE;
  }
  /// The number of the device in the configuration
  uint32_t number_(const Device &device) const { return device.address_ - this->address_; }

  void schedule_reply_(const Frame &frame, uint32_t at);
  /// Whether less than that was used in the last hour.
  bool has_airtime_(uint32_t limit_ms);
  bool send_(const Frame &frame);
  /// These encrypt, so they require prepare_counter_().
  Frame seal_(const Device &device, Content content, std::span<const uint8_t> payload);
  Frame make_counter_(Device &device, uint8_t kind, uint32_t last_counter);
  Frame make_task_(Device &device, Task task);
  Frame make_reply_(Device &device, const Frame &frame);
  /// False while there is no counter that is certain to be new.
  bool prepare_counter_();

  packet_interface::PacketInterface *interface_;
  time::RealTimeClock *clock_;
  const uint32_t address_;
  /// Of the next frame. 0 if not known yet.
  uint32_t counter_{0};
  /// All counters below this one may have been used, also before a restart.
  uint32_t counter_limit_{0};
  uint32_t save_failed_at_{0};
  uint32_t reply_at_{0};
  uint32_t last_received_{0};
  uint32_t airtime_slot_started_{0};
  /// The current slot and all that are partly in the last hour
  std::array<uint16_t, 13> airtime_ms_{};
  uint8_t airtime_slot_{0};
  const Key network_key_;
  Frame reply_;
  Exchange exchange_;
  /// May join until the deadline
  Device *pairing_device_{nullptr};
  Sgtin pairing_sgtin_;
  Key pairing_key_;
  /// The device counts from this one if it accepts the key
  uint32_t pairing_counter_{0};
  uint32_t pairing_deadline_{0};
  ESPPreferenceObject preference_;
  HighFrequencyLoopRequester high_freq_;
  RateLimiter<1000> request_log_;
  uint8_t next_device_{0};
  bool reply_due_{false};
  bool clock_used_{false};
};

}  // namespace esphome::homematicip
