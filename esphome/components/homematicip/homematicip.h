#pragma once

#include <cmath>
#include <string>
#include <utility>

#include "esphome/components/packet_interface/packet_interface.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "frame.h"
#include "pairing.h"
#include "status.h"

namespace esphome::homematicip {

/// What the access point sends to a device, the most urgent first. Also used as bits.
enum class Task : uint8_t {
  TASK_NONE = 0,
  TASK_COUNTER = 1,
  TASK_ANSWER = 2,
  TASK_TIME = 4,
  // The device answers the following ones
  TASK_COMMAND = 8,
  TASK_STATUS = 16,
  TASK_SETTING = 32,
  TASK_LINK = 64,
  TASK_READ = 128,
};

// Goes on with a channel and its level in steps of 0.5 %
static constexpr uint8_t COMMAND_SET_LEVEL = 2;
static constexpr uint8_t LEVEL_ON = 200;
static constexpr uint8_t COMMAND_STOP = 3;  // Goes on with a channel
// Its kind, a channel and parameters, such as a level with the time until it is reached and the time it lasts
static constexpr size_t MAX_COMMAND_SIZE = 7;
using Command = StaticVector<uint8_t, MAX_COMMAND_SIZE>;

/// In steps of 0.1 s in the upper 11 bits, times 2 to the power of the lower 5. Never less than the duration.
constexpr uint16_t encode_duration(uint32_t duration_ms) {
  uint32_t steps = (duration_ms + 99) / 100;
  uint8_t exponent = 0;
  for (; steps >= 1 << 11; exponent++)
    steps = (steps + 1) / 2;
  return steps << 5 | exponent;
}

/// The first two bits of a running time are its unit: 10 ms, which a shutter measures in, 100 ms or 1 s.
static constexpr uint16_t RUNNING_TIME_100_MS = 0x4000;
constexpr float decode_running_time(uint16_t value) {
  const uint16_t unit = value & 0xC000, steps = value & 0x3FFF;
  return unit == 0 ? steps / 100.0f : unit == RUNNING_TIME_100_MS ? steps / 10.0f : steps;
}

static constexpr uint8_t COMMAND_CALIBRATE = 0x87;
static constexpr uint8_t PARAMETER_CALIBRATE = 6;

/// What a device reports: values, each of a type and from a channel.
struct Status {
  /// The bytes of a value. Empty if it is not included.
  std::span<const uint8_t> find(uint8_t type, uint8_t channel) const {
    return find_value(this->message, type, channel);
  }
  /// Whether the device was asked for it, also if there is a newer command.
  bool is_reply() const { return this->message.size() > 2 && (this->message[2] & STATUS_IS_REPLY) != 0; }
  bool has_low_battery() const { return this->message.size() > 2 && (this->message[2] & STATUS_LOW_BATTERY) != 0; }

  static constexpr uint8_t STATUS_IS_REPLY = 0x20;  // To the message with the same sequence number
  static constexpr uint8_t STATUS_LOW_BATTERY = 0x80;
  std::span<const uint8_t> message;
  /// The last one, if the device did not confirm it yet
  Command command;
  /// It was sent after the command, so it shows whether that was carried out. Without a message, the command was lost.
  bool is_answer;
  /// It was not sent yet.
  bool is_waiting{false};
  /// The device sent it by itself. Not again, as it can then be older than the last command.
  bool is_new_report{false};
  /// The first answer since the last command was sent, while a newer one already waits. `command` is then the newer
  /// one, so the entity does not learn which one was answered.
  bool is_answer_to_last{false};
};

/// How often a device gets a command. An automation that got stuck may send them all the time, and use up the airtime
/// of all devices. So 10 are free, and then one every 30 s.
class CommandLimit final {
 public:
  static constexpr uint32_t COST_MS = 30000;
  /// Called all the time, as the milliseconds overflow.
  void update(uint32_t now) {
    if (this->used_(now) == 0) {
      this->all_free_at_ = now;
      this->is_logged_ = false;
    }
  }
  bool allows(uint32_t now) const { return this->used_(now) <= MAX_MS - COST_MS; }
  void add(uint32_t cost_ms) { this->all_free_at_ += cost_ms; }
  /// Frames without a reply take much more airtime than a command, if there was one lately. But the wait has a limit.
  void add_lost(uint32_t now) {
    if (const uint32_t used = this->used_(now); used != 0 && used < MAX_MS + 2 * COST_MS)
      this->add(COST_MS);
  }
  /// Allows at least one command.
  void free_one(uint32_t now) {
    if (!this->allows(now))
      this->all_free_at_ = now + MAX_MS - COST_MS;
  }
  /// Only once until there was a break.
  bool should_log() { return !std::exchange(this->is_logged_, true); }

 protected:
  static constexpr uint32_t MAX_MS = 10 * COST_MS;
  uint32_t used_(uint32_t now) const {
    const uint32_t used = this->all_free_at_ - now;
    return used < 60 * 60 * 1000 ? used : 0;  // It has passed, as it is never that far ahead
  }

  uint32_t all_free_at_{0};
  bool is_logged_{false};
};

class Device;

/// What an exchange does or waits for.
enum class Step : uint8_t { STEP_SEND, STEP_BUSY, STEP_ACKNOWLEDGEMENT, STEP_ANSWER, STEP_ROUTER };

/// An exchange that still waits for its answer while other devices have their turn, as a router can look for a device
/// for some seconds. The members are those of the exchange.
struct Waiting {
  Device *router{nullptr};
  uint32_t until{0};
  Task task{Task::TASK_NONE};  // None if there is no such exchange
  uint8_t others{0};
  Step step{Step::STEP_SEND};
  bool was_busy{false};
};

/// How the hub reaches a device: directly, or over a router that passes on the messages.
class Way final {
 public:
#ifdef USE_HOMEMATICIP_ROUTER
  /// Null if the way is direct.
  Device *router() const { return this->router_; }
  void set_router(Device *router) { this->router_ = router; }
  const Waiting &waiting() const { return this->waiting_; }
  void set_waiting(const Waiting &waiting) { this->waiting_ = waiting; }
  bool is_waiting() const { return this->waiting_.task != Task::TASK_NONE; }
  /// A router got a command, or may have got it although it did not acknowledge it.
  void mark_command(uint32_t now) { this->last_command_.mark(now); }
  /// Whether a router may still pass on a command, also after a newer one that took another way.
  bool may_hold_command(uint32_t now) const { return !this->last_command_.ready(now); }

 protected:
  Device *router_{nullptr};
  Waiting waiting_;
  // It was recorded to look for an unknown device for 2.5 s, and to give up one out of reach after 3.4 s. Maybe both.
  static constexpr uint32_t MAX_HOLD_MS = 6000;
  RateLimiter<MAX_HOLD_MS> last_command_;
#else
  Device *router() const { return nullptr; }
  void set_router(Device * /*router*/) {}
  Waiting waiting() const { return {}; }
  void set_waiting(const Waiting & /*waiting*/) {}
  bool is_waiting() const { return false; }
  void mark_command(uint32_t /*now*/) {}
  bool may_hold_command(uint32_t /*now*/) const { return false; }
#endif
};

/// A device whose type is only known when it asks to be paired
static constexpr uint16_t ANY_TYPE = 0;

/// A value of one or two bytes that a device keeps in its memory, such as whether its buttons are locked. The device
/// gets it again when it was reset.
class Setting final {
 public:
  Setting(Device *device, uint8_t channel, uint8_t list, uint8_t index, uint8_t size);

  /// Sent until another value is set. Without it, nothing is sent before. A new one replaces what was set.
  void set_initial(uint16_t value) {
    this->stored_ = {.wanted = value, .initial = value, .is_set = true, .is_pending = true};
  }
  void set(uint16_t value);
  void set_running_time(float seconds) { this->set(RUNNING_TIME_100_MS + lroundf(seconds * 10)); }
  /// For a running time without an initial value. A calibration replaces it, so the device is then asked for it, and
  /// also after each start and reset, as the hub can have missed one. Returns false, as no command waits for this.
  bool read_if_needed(const Status &status);
  /// Gets the value when the device confirms it, and at the start.
  HUB_PUBLISHER(value, uint16_t)

 protected:
  friend class Device;
  friend class HomematicIP;
  /// Kept in flash
  struct Stored {
    uint16_t value{0};
    uint16_t wanted{0};
    uint16_t initial{0};
    bool has_value{false};   // The device confirmed one since it was paired
    bool is_set{false};      // Someone wants one
    bool is_pending{false};  // The device does not have it yet
  };

  void setup_();
  void save_();
  /// After a reset of the device. Not yet written to flash.
  void reset_();
  /// The device has this value now, or refused it.
  void finish_(uint16_t value, bool accepted);
  /// Takes its value from pairs of an index and a byte, unless another one is still to be sent.
  void read_(std::span<const uint8_t> pairs);
  void publish_();

  Device *const device_;
  Setting *next_{nullptr};
  const uint8_t channel_, list_, index_, size_;
  Stored stored_{};
  bool is_new_{false};    // Set since the start
  bool was_read_{false};  // Since the start, a calibration or a reset
  ESPPreferenceObject preference_;
};

/// The connection to a device. Its entities send commands and get what it reports.
class Device final {
 public:
  Device(uint32_t address, uint16_t type, uint8_t channel)
      : address_(address), type_(type), status_channels_(1 << channel), channel_(channel) {}
#ifdef USE_HOMEMATICIP_SLEEPING
  /// One that sleeps runs on a battery and only hears what is sent right after its own messages.
  Device(uint32_t address, uint16_t type, uint8_t channel, bool is_sleeping) : Device(address, type, channel) {
    this->is_sleeping_ = is_sleeping;
  }
#endif

  uint8_t state_channel() const { return this->channel_; }
  uint8_t command_channel() const { return this->channel_ + 1; }
  /// Also asks for the values of this channel, as an answer has only those of similar channels.
  void add_status_channel(uint8_t channel) { this->status_channels_ |= 1 << channel; }
  /// Sent as soon as possible. Replaces a command that was not sent yet, as a device has only one thing to control.
  /// On a device with levels, a level that waits, or that has to be sent again, replaces it instead.
  /// After many in a short time, only the last one is sent now and then, as an automation may send them all the time.
  /// A stop does not wait for that, nor for a command or a question that is on its way to this or another device.
  void send_command(const Command &command) {
    this->is_interrupted_ = false;
    this->is_limited_ = false;  // Not known yet
    if (this->next_command_.empty())
      this->is_last_certain_ = this->command_.empty();
    if (command[0] == COMMAND_STOP) {
      this->send_next_step(command);
    } else {
      this->next_command_ = command;
    }
  }
  /// For a command that follows from the answer to the last one, so it does not have to wait.
  void send_next_step(const Command &command) {
    this->next_command_.clear();
    this->retry_.reset();
    this->failures_ = 0;  // A new command gets all attempts
    this->command_ = command;
    this->request_(Task::TASK_COMMAND);
  }
  /// For an entity that sees that someone used the device by hand. A command that waits because there were too many
  /// would undo that up to 30 s later. Returns whether no command waits any more.
  bool drop_limited_command();
  bool has_waiting_command() const { return !this->next_command_.empty(); }
  void request_status() { this->request_(Task::TASK_STATUS); }
#ifdef USE_HOMEMATICIP_SETTINGS
  /// Asks for the settings of a channel. Those in the configuration get their values.
  void read_settings(uint8_t channel, uint8_t list) {
    this->read_channel_ = channel;
    this->read_list_ = list;
    this->request_(Task::TASK_READ);
  }
#endif
  template<size_t N> void send_command(const uint8_t (&command)[N]) {
    this->send_command(Command(StaticVector<uint8_t, N>(std::begin(command), std::end(command))));  // It has to fit
  }
#ifdef USE_HOMEMATICIP_LEVELS
  /// For a device that controls something with each of its first 8 channels. Replaces only a level for the same channel
  /// that was not sent yet. With a duration, as encode_duration() returns it, the device goes back to 0 after that
  /// time.
  void set_level(uint8_t channel, uint8_t level, uint16_t duration) {
    const uint8_t index = channel - 1;
    this->level_durations_[index] = duration;
    this->levels_[index] = level;
    this->unsent_levels_ |= 1 << index;
    if (this->sent_level_ == index)
      this->sent_level_ = NO_LEVEL;  // The answer to the old one does not count for it
    this->is_level_waiting_ = true;
  }
#endif
#ifdef USE_HOMEMATICIP_ROUTER
  /// Whether the hub can reach other devices over this one.
  void set_can_route(bool can_route) { this->can_route_ = can_route; }
#endif
  /// Opens, closes and opens a shutter to measure how long it takes.
  void calibrate() { this->send_command({COMMAND_CALIBRATE, this->state_channel(), PARAMETER_CALIBRATE, 1}); }
  /// For a relay. The device turns itself off again, also if this board is gone by then. Each call starts the time
  /// anew, but after many of them it can take 30 s until the next one is sent. If the answer is lost, the command is
  /// sent again, so a short time can run twice, and a longer one can last some seconds longer.
  void turn_on_for(uint32_t duration_ms);
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
  /// The device sends a press of this button only when it is linked with it.
  void add_button(uint8_t channel) {
    this->buttons_ |= 1 << channel;
    this->unlinked_buttons_ = this->buttons_;  // Some may be new in the configuration
  }
  /// Gets the channel of a pressed button and whether the press was long.
  HUB_PUBLISHER(button, uint8_t, bool)
#endif
#ifdef USE_HOMEMATICIP_CONTACT_PUBLISHER
  /// Gets whether the device replied, and the strength of its signal, or that of the router between them. The strength
  /// is NAN when it does not reply, or when the interface does not measure it (UART, UDP).
  HUB_PUBLISHER(contact, bool, float)
#endif
#ifdef USE_HOMEMATICIP_CUSTOM
  /// Gets each message of the device: its type, a number that counts up, and the content.
  template<typename F> void add_on_message_callback(F &&callback) {
    this->message_callback_.add(std::forward<F>(callback));
  }
#endif
  /// An entity returns true if an answer shows that the command was not carried out. The request is then repeated.
  HUB_PUBLISHER_RETURNING(bool, status, const Status &)

 protected:
  friend class HomematicIP;
  friend class Setting;
  Setting *first_setting_() const {
#ifdef USE_HOMEMATICIP_SETTINGS
    return this->settings_;
#else
    return nullptr;
#endif
  }
  /// The device does not wait for the next step of a setting.
  void restart_setting_() {
#ifdef USE_HOMEMATICIP_SETTINGS
    this->setting_step_ = 0;
#endif
  }
  Setting *pending_setting_() const {
    Setting *setting = this->first_setting_();
    while (setting != nullptr && !setting->stored_.is_pending)
      setting = setting->next_;
    return setting;
  }
  /// What the device did not get yet.
  void request_pending_() {
    if (this->pending_setting_() != nullptr)
      this->request_(Task::TASK_SETTING);
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
    this->request_links_();
#endif
  }
  /// It is in contact again, directly or over a router.
  void start_contact_(uint32_t now) {
    // If it was given up, it may have been without power. Then its next command does not have to wait, unless something
    // else failed since.
    if (this->failures_ == 0 && this->command_.empty())
      this->limit_.free_one(now);
    this->request_pending_();
  }
  /// To the last message that it got.
  bool is_reply_(std::span<const uint8_t> message) const;
  /// Whether a frame to all routers asks for its state, as its next message to the hub could take hours. A plug that
  /// was reset is a router only after it got its setting.
  bool is_missed_() const {
    if (this->verified_)
      return false;
#ifdef USE_HOMEMATICIP_CONTACT_PUBLISHER
    if (this->contact_publisher_ != nullptr)
      return true;
#endif
    return this->is_router_() || this->pending_setting_() != nullptr;
  }
  bool publish_(std::span<const uint8_t> message, bool is_answer);
  /// The next command replaces the last one. False if it has to wait, as there were too many.
  bool take_next_command_(uint32_t now);
  void publish_contact_(bool connected, float rssi, [[maybe_unused]] uint32_t now) {
#ifdef USE_HOMEMATICIP_CONTACT_PUBLISHER
    this->status_check_.mark(now);
    if (this->contact_publisher_ != nullptr)
      this->contact_publisher_(connected, rssi);
#endif
  }
  /// Whether it only hears what is sent right after its own messages.
  bool sleeps_() const {
#ifdef USE_HOMEMATICIP_SLEEPING
    return this->is_sleeping_;
#else
    return false;
#endif
  }
  void request_(Task task) {
    if (task == Task::TASK_STATUS) {
      if (this->sleeps_())
        return;  // It would not hear this, and reports its state every few minutes
      this->unasked_channels_ = this->status_channels_;
    }
    this->requested_ |= static_cast<uint8_t>(task);
  }
  void unrequest_(Task task) { this->requested_ &= ~static_cast<uint8_t>(task); }
  bool is_requested_(Task task) const { return (this->requested_ & static_cast<uint8_t>(task)) != 0; }
  /// Whether a level can follow the last one at once. Each only once, as an automation may set one all the time.
  bool has_next_level_() const {
#ifdef USE_HOMEMATICIP_LEVELS
    return this->is_level_waiting_ && this->is_requested_(Task::TASK_STATUS) &&
           this->unsent_levels_ >> this->next_level_ != 0;
#else
    return false;
#endif
  }
  bool is_custom_() const {
#ifdef USE_HOMEMATICIP_CUSTOM
    return this->type_ == ANY_TYPE;
#else
    return false;
#endif
  }
  void start_levels_() {
#ifdef USE_HOMEMATICIP_LEVELS
    this->next_level_ = 0;
#endif
  }
  bool is_unpairing_() const {
#ifdef USE_HOMEMATICIP_UNPAIR
    return this->unpairing_;
#else
    return false;
#endif
  }
  bool is_unpaired_() const {
#ifdef USE_HOMEMATICIP_UNPAIR
    return this->unpaired_;
#else
    return false;
#endif
  }
  /// If a level waits, it becomes the next command.
  void take_level_();
  /// The device has the command, or refused it, so the next level can follow.
  void finish_level_(bool accepted);
  bool has_waiting_level_() const {
#ifdef USE_HOMEMATICIP_LEVELS
    return this->is_level_waiting_;
#else
    return false;
#endif
  }
  void drop_levels_() {
#ifdef USE_HOMEMATICIP_LEVELS
    this->unsent_levels_ = 0;
    this->is_level_waiting_ = false;
#endif
  }
  bool is_stop_() const { return !this->command_.empty() && this->command_[0] == COMMAND_STOP; }
  /// Whether a router can still make it move after the stop. Neither an answer nor a failure ends the stop until then.
  bool must_repeat_stop_(uint32_t now) const { return this->is_stop_() && this->way_.may_hold_command(now); }
  /// Whether it turns itself off again.
  bool has_timer_() const {
    return this->command_.size() == MAX_COMMAND_SIZE && this->command_[0] == COMMAND_SET_LEVEL;
  }
  /// Whether it does something else when it arrives a second time.
  bool must_run_once_() const {
    return this->has_timer_() || (!this->command_.empty() && this->command_[0] == COMMAND_CALIBRATE);
  }
  /// Whether there is a newer command, so that the last one does not matter any more. A stop still does, as the newer
  /// one may have to wait.
  bool is_replaced_() const {
    return this->is_requested_(Task::TASK_COMMAND) || this->has_waiting_level_() ||
           (!this->next_command_.empty() && !this->is_stop_());
  }
  /// A short timer may be over before the status comes, which then looks as if the command was ignored.
  void forget_timed_command_();
  /// Whether a stop is to be sent now
  bool has_stop_(uint32_t now) const {
    return this->is_requested_(Task::TASK_COMMAND) && this->is_stop_() && this->retry_.ready(now);
  }
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
  void request_links_() {
    if (this->unlinked_buttons_ != 0)
      this->request_(Task::TASK_LINK);
  }
#endif
  bool is_router_() const {
#ifdef USE_HOMEMATICIP_ROUTER
    return this->can_route_;
#else
    return false;
#endif
  }
  /// Whether the hub can reach another device over this one now.
  bool can_pass_on_() const { return this->is_router_() && this->verified_; }
  /// Directly or over a router.
  bool has_contact_() const { return this->verified_ || this->way_.router() != nullptr; }
  /// Goes directly again when the device has proven that it is in reach. But what the router still has must not
  /// overtake what is sent now, such as a move a stop.
  void choose_way_() {
    const Device *const router = this->way_.router();
    if (router == nullptr)
      return;
    if (!router->verified_ || (this->verified_ && !this->way_.is_waiting())) {
      this->way_.set_router(nullptr);
    } else {
      this->unrequest_(Task::TASK_COUNTER);  // Only that of the router counts
    }
  }
  /// A newer command replaces the message that waits for its answer. If that was no command, it is sent again.
  void drop_waiting_() {
    if (!this->way_.is_waiting())
      return;
    const Waiting waiting = this->way_.waiting();
    this->way_.set_waiting({});
    this->requested_ |= waiting.others;
    this->request_(waiting.task);
    this->restart_setting_();
  }
  Task next_task_() const {
    if (this->requested_ != 0 && !this->has_contact_())
      return Task::TASK_COUNTER;
    return static_cast<Task>(this->requested_ & -this->requested_);  // The lowest bit is the most urgent
  }

  const uint32_t address_;  // The device gets it when it is paired
  Command command_;         // Until the device confirms it
  Command next_command_;    // Until it can be sent
  CommandLimit limit_;
  uint32_t counter_{0};  // Of the last frame that is certain to be from the device
  /// A counter of this side that the device has to send back, which no earlier recording can contain. 0 if not asked.
  uint32_t challenge_{0};
  uint32_t challenged_at_{0};
  /// Of the newest message that came before the device was verified, also if that of another device replaced it
  uint32_t held_counter_{0};
  uint32_t held_at_{0};
#ifdef USE_HOMEMATICIP_CUSTOM
  LazyCallbackManager<void(std::span<const uint8_t>)> message_callback_;
#endif
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
  uint32_t unverified_counter_{0};  // Of the last press that came before the device was verified
  uint32_t unverified_at_{0};
  uint32_t press_at_{0};
#endif
#ifdef USE_HOMEMATICIP_SETTINGS
  Setting *settings_{nullptr};      // The first of a list
  Setting *sent_setting_{nullptr};  // Each is sent in several steps
#endif
  Way way_;
  static constexpr uint32_t RETRY_MS = 2500;
  RateLimiter<RETRY_MS> retry_;  // Of a command that it ignored, as it may be busy
#ifdef USE_HOMEMATICIP_ROUTER
  static constexpr uint32_t ASK_MISSING_MS = 60000;
  RateLimiter<ASK_MISSING_MS> ask_missing_;  // At the edge of its range, it comes and goes
#endif
#ifdef USE_HOMEMATICIP_CONTACT_PUBLISHER
  /// Starts anew with each message, and when the device does not reply. In all recordings, a device sends one at least
  /// every 108 minutes.
  RateLimiter<2 * 60 * 60 * 1000> status_check_;
#endif
  const uint16_t type_;       // Of the model, which the device sends when it asks to be paired. 0 for any.
  uint16_t status_channels_;  // One bit for each channel
  uint16_t unasked_channels_{0};
  uint16_t failures_{0};  // In sends, so that the frames of an interrupted exchange count as well
  static constexpr uint16_t NO_REPORT = 0xFFFF;
  uint16_t last_report_{NO_REPORT};  // Its number, which can be any byte
#ifdef USE_HOMEMATICIP_SETTINGS
  uint16_t sent_value_{0};
#endif
#ifdef USE_HOMEMATICIP_LEVELS
  std::array<uint16_t, 8> level_durations_{};
#endif
  const uint8_t channel_;
#ifdef USE_HOMEMATICIP_SLEEPING
  bool is_sleeping_{false};
#endif
  uint8_t requested_{0};
  uint8_t sequence_{0};                   // Of the last message to the device, which its answer contains
  StaticRingBuffer<uint8_t, 4> answers_;  // Sequence numbers of messages to answer, as a button can be pressed again
#ifdef USE_HOMEMATICIP_SETTINGS
  uint8_t setting_step_{0};
  uint8_t read_channel_{0};
  uint8_t read_list_{0};
#endif
  uint8_t time_type_{0};  // Of the reply to a request for the time
  uint8_t time_sequence_{0};
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
  std::array<uint8_t, 8> presses_{};           // Those of the last presses, the newest first
  std::array<uint8_t, 3> unverified_press_{};  // Kept until the counter is known. All 0 if there is none.
  uint8_t press_count_{0};
  uint8_t buttons_{0};  // One bit for each channel
  uint8_t unlinked_buttons_{0};
#endif
#ifdef USE_HOMEMATICIP_LEVELS
  std::array<uint8_t, 8> levels_{};
  uint8_t unsent_levels_{0};      // One bit for each, until the device has it
  uint8_t sent_level_{NO_LEVEL};  // Whose bit the answer to the command clears
  uint8_t next_level_{0};         // Those before it had their turn
  bool is_level_waiting_{false};  // Until it can be sent. It gets all attempts then.
  static constexpr uint8_t NO_LEVEL = 0xFF;
#endif
#ifdef USE_HOMEMATICIP_ROUTER
  bool can_route_{false};
  bool could_pass_on_{false};  // The missing devices were asked since it can route
#endif
  bool is_last_certain_{true};  // Whether the command before the next one was answered or given up
  bool is_limited_{false};      // The next command had to wait, as there were too many
#ifdef USE_HOMEMATICIP_UNPAIR
  bool unpairing_{false};  // Until it is paired again, as it may miss the end
  bool unpaired_{false};   // It seems to have forgotten the key
#endif
  bool is_interrupted_{false};  // The answer to the last message may still come
  /// It sent the challenge back since the last failure. Before, frames may be recordings, and it may ignore commands.
  bool verified_{false};
};

/// How long the radio sent in the last hour, in slots of 5 minutes: the current one and all that are partly in the hour
class Airtime final {
 public:
  void add(uint32_t ms) { this->slots_ms_[0] += ms; }
  void start_slot();
  uint32_t used() const;

 protected:
  std::array<uint16_t, 13> slots_ms_{};
};

/// An access point for Homematic IP devices. A device that asks to be paired gets the network key, encrypted with the
/// key on its label. Each side ignores frames that do not count up. It learns the other's counter by sending its own.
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
#ifdef USE_HOMEMATICIP_UNPAIR
  /// Makes a device forget the network key, so that it can be paired again without a reset by hand.
  void unpair(uint32_t number);
#endif

  SLOT_LIST(Device, devices_, register_device, HOMEMATICIP_DEVICE_COUNT)

 protected:
  /// A frame that is sent until the device acknowledges it, and then waits for its answer. A router acknowledges it for
  /// the device, and then needs the channel to pass on both.
  struct Exchange {
    Device *device{nullptr};
    Device *router{nullptr};  // Gets the frame for the device. Null if the way is direct.
    Frame frame;
    uint32_t at{0};  // When to go on if nothing arrives
    Task task{Task::TASK_NONE};
    uint8_t others{0};  // What else was requested before it. Dropped if the device does not reply.
    Step step{Step::STEP_SEND};
    uint8_t sends{0};
    bool was_busy{false};  // At one of them, which says nothing about the device or its router
  };

  struct Pairing {
    Device *device{nullptr};
    Label label;
    uint32_t deadline{0};          // When it cannot join any more
    uint32_t counter{UINT32_MAX};  // The lowest one that it was given to count from
  };

  void receive_(std::span<const uint8_t> packet, float rssi);
  void receive_pairing_request_(const Frame &frame, uint32_t now);
  void receive_from_device_(Device &device, Frame &frame, float rssi, uint32_t now);
  void handle_message_(Device &device, const Frame &frame, float rssi, uint32_t now);
  void hold_message_(Device &device, const Frame &frame, uint32_t now);
  /// Of a message from before the device was verified
  void log_ignored_(const Device &device, const LogString *what);
  void receive_content_(Device &device, const Frame &frame, float rssi, uint32_t now);
  void receive_forwarded_(Device &router, const Frame &frame, float rssi, uint32_t now);
  void receive_message_(Device &device, std::span<const uint8_t> message, uint32_t now);
#ifdef USE_HOMEMATICIP_CUSTOM
  /// The log shows the messages that a custom device sends and gets, as this is what it takes to support it.
  void log_message_(const Device &device, const LogString *verb, std::span<const uint8_t> message);
  /// For what the hub cannot use, or it would look as if the device had sent nothing.
  void log_unused_(const Device &device, const Frame &frame, const LogString *verb);
#endif
  void receive_application_(Device &device, std::span<const uint8_t> message, uint32_t now);
  void receive_acknowledgement_(const Device &device, uint32_t now);
  /// The answer to an interrupted command came. It is not sent again, also if another exchange with the device holds
  /// it back.
  void finish_late_command_(Device &device);

  /// For a device that is unpaired, as the next one with its number must not get what was meant for it. Returns whether
  /// there was a command.
  bool drop_requests_(Device &device);
  /// The confirmation was sent as the reply. If the device missed it, this starts again with its next message.
  void finish_unpairing_(Device &device, uint32_t counter, uint32_t now);
  void accept_pairing_(const Frame &frame, const PairingRequest &request, uint32_t now);
  Device *find_device_(uint32_t address) const;
  /// Asks for the states of those without contact, as a router may reach them now. Their next message could take hours.
  void ask_missing_();
  /// How many can pass on messages for this device now.
  uint8_t count_routers_(const Device &device) const;
  /// How many sends may fail until the device is given up. Each way to it gets the same number.
  uint16_t max_failures_(const Device &device) const;
  /// After the direct way, tries one router after the other, and then starts again.
  void change_way_(Device &device, uint32_t now);
  bool has_stop_(uint32_t now) const;
  bool start_exchange_(uint32_t now);
  void interrupt_exchange_(uint32_t now);
  void continue_exchange_(uint32_t now);
  /// Lets other devices have their turn while the answer can still come.
  void set_exchange_aside_(uint32_t until);
  void resume_exchange_(Device &device);
  /// Those that were set aside and got no answer in time.
  void fail_waiting_(uint32_t now);
  void finish_exchange_(bool accepted);
#ifdef USE_HOMEMATICIP_SETTINGS
  void finish_setting_step_(Device &device, bool accepted);
  void receive_settings_(Device &device, std::span<const uint8_t> message);
#endif
  /// Counts as all sends that an exchange may have, also if it had fewer.
  void fail_exchange_(uint32_t now);
  /// Drops what the device was to get, and reports it as gone or as not obeying.
  void give_up_exchange_(uint32_t now);
  /// Ends the exchange. What else was requested stays requested, and with repeat also its own task.
  Device &release_exchange_(bool repeat);
  void report_failure_(Device &device, const LogString *failure);
#ifdef USE_HOMEMATICIP_SLEEPING
  /// Starts to wait for the next message of a device that sleeps. Only its silence shows that it is gone.
  void expect_message_(Device &device);
#endif
  Task current_task_(const Device &device) const {
    return this->exchange_.device == &device ? this->exchange_.task : Task::TASK_NONE;
  }
  uint32_t number_(const Device &device) const { return device.address_ - this->address_; }

  void update_airtime_();
  bool can_reply_();
  bool can_request_(uint32_t reserved_ms);  // For what is more urgent
  bool send_(const Frame &frame, Airtime &airtime);
  /// These encrypt, so they require has_counter_().
  Frame seal_(const Device &device, Content content, std::span<const uint8_t> payload, const Device *router = nullptr) {
    return Frame::encrypted(this->address_, device.address_, content, payload, this->counter_++, this->network_key_,
                            router != nullptr ? router->address_ : 0);
  }
  Frame make_counter_(Device &device, uint8_t kind, uint32_t last_counter);
  Frame make_task_(Device &device, Task task);
  Frame make_reply_(Device &device, const Frame &frame);
  /// False while there is no counter that is certain to be new. Never writes to flash, so a reply stays in time.
  bool has_counter_() const { return this->counter_ < this->counter_limit_; }
  /// Moves the counter to the time once it is known, and saves the next block of counters before they are needed.
  void reserve_counters_();

  packet_interface::PacketInterface *interface_;
  time::RealTimeClock *clock_;
  const uint32_t address_;
  uint32_t counter_{0};        // Of the next frame. 0 if not known yet.
  uint32_t counter_limit_{0};  // All counters below it may have been used, also before a restart
  uint32_t pairing_reply_at_{0};
  uint32_t last_received_{0};
  uint32_t airtime_slot_started_{0};
  Airtime reply_airtime_;
  Airtime answer_airtime_;  // Not with the requests, so that neither takes the share of the other one
  Airtime request_airtime_;
  const Key network_key_;
  Frame pairing_reply_;  // Empty if there is none
  /// The last message that came from a device or over a router that was not verified, until it soon proves that this is
  /// no recording. There is one for all devices, so of several that are back at the same moment, some have to send
  /// theirs again. Those that sleep do not do that, so there is a second one for them. Of those behind the same router,
  /// only the very last message can be proven.
#ifdef USE_HOMEMATICIP_SLEEPING
  std::array<Frame, 2> held_messages_;
#else
  std::array<Frame, 1> held_messages_;
#endif
  Exchange exchange_;
  Pairing pairing_{};
  ESPPreferenceObject preference_;
  RateLimiter<1000> request_log_;
  RateLimiter<10000> save_retry_;
  uint8_t next_device_{0};
  bool clock_used_{false};
  bool stop_sent_{false};  // By the exchange, or what the device needs before it
};

}  // namespace esphome::homematicip
