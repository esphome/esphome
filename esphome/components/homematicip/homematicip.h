#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "esphome/components/packet_interface/packet_interface.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "frame.h"
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif

namespace esphome::homematicip {

/// The unique number of a device
using Sgtin = std::array<uint8_t, 12>;

/// What the access point sends to a device, the most urgent first. Also used as bits.
enum class Task : uint8_t {
  TASK_NONE = 0,
  TASK_COUNTER = 1,
  TASK_ANSWER = 2,
  TASK_RELAY = 4,
  TASK_STATUS = 8,
};

/// A light switch.
class Device final {
 public:
  Device(uint32_t address, const Sgtin &sgtin, const Key &label_key)
      : address_(address), sgtin_(sgtin), label_key_(label_key) {}

  /// Sent as soon as possible. The switch entity changes when the device confirms it.
  void set_relay(bool on);
#ifdef USE_SWITCH
  SUB_SWITCH(relay)
#endif

 protected:
  friend class HomematicIP;

  void request_(Task task) { this->requested_ |= static_cast<uint8_t>(task); }
  void withdraw_(Task task) { this->requested_ &= ~static_cast<uint8_t>(task); }
  bool is_requested_(Task task) const { return (this->requested_ & static_cast<uint8_t>(task)) != 0; }
  Task next_task_() const {
    const uint8_t most_urgent = this->requested_ & -this->requested_;  // The lowest bit
    return this->requested_ != 0 && !this->verified_ ? Task::TASK_COUNTER : static_cast<Task>(most_urgent);
  }
  void publish_relay_(bool on);

  /// Chosen by the access point, which tells it to the device when they are paired.
  const uint32_t address_;
  /// Of the last frame that is certain to be from the device
  uint32_t counter_{0};
  /// The own counter that the device has to send back, which a recorded frame cannot contain. 0 if not asked.
  uint32_t challenge_{0};
  /// Anyone can send a request to be paired, but the device repeats it only every 10 s
  RateLimiter<8000> pairing_limit_;
  const Sgtin sgtin_;
  const Key label_key_;
  uint8_t requested_{0};
  /// Of the last message to the device, which its answer contains
  uint8_t sequence_{0};
  /// Of the message from the device that has to be answered
  uint8_t answer_sequence_{0};
  uint8_t failures_{0};
  bool relay_target_{false};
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
    Step step{Step::STEP_SEND};
    uint8_t sends{0};
    /// What the relay is switched to
    bool relay{false};
  };

  void receive_(std::span<const uint8_t> packet);
  void receive_pairing_request_(const Frame &frame, uint32_t now);
  void receive_from_device_(Device &device, Frame &frame, uint32_t now);
  void receive_application_(Device &device, std::span<const uint8_t> payload);
  void receive_status_(Device &device, std::span<const uint8_t> payload);
  void receive_acknowledgement_(const Device &device, uint32_t now);

  void accept_pairing_();
  bool start_exchange_(uint32_t now);
  void continue_exchange_(uint32_t now);
  void finish_exchange_(bool accepted);
  void fail_exchange_();
  Task current_task_(const Device &device) const {
    return this->exchange_.device == &device ? this->exchange_.task : Task::TASK_NONE;
  }

  bool send_(const Frame &frame);
  /// These encrypt, so they require prepare_counter_().
  Frame seal_(const Device &device, Content content, std::span<const uint8_t> payload);
  Frame make_counter_(const Device &device, uint8_t kind, uint32_t last_counter);
  Frame make_counter_request_(Device &device, uint32_t last_counter);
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
  uint32_t reply_at_{0};
  uint32_t last_received_{0};
  uint32_t airtime_ms_{0};
  uint32_t airtime_updated_{0};
  const Key network_key_;
  Frame reply_;
  Exchange exchange_;
  /// Asked to be paired, which is not accepted at once
  Device *pairing_device_{nullptr};
  Frame pairing_request_;
  uint32_t pairing_at_{0};
  ESPPreferenceObject preference_;
  HighFrequencyLoopRequester high_freq_;
  RateLimiter<60000> airtime_log_;
  RateLimiter<60000> key_log_;
  RateLimiter<10000> save_retry_;
  bool reply_due_{false};
  bool clock_used_{false};
};

}  // namespace esphome::homematicip
