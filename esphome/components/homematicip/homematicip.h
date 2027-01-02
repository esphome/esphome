#pragma once

#include <cmath>
#include <string>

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
};

class Device;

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
#ifdef USE_HOMEMATICIP_CUSTOM
  /// For a custom device, of which nobody knows yet where its settings are. Sent once, and not kept in flash.
  void write(uint8_t channel, uint8_t list, uint8_t index, uint8_t size, uint16_t value);
#endif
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
  uint8_t channel_, list_, index_, size_;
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
  /// A stop does not even wait for a command or a question that is on its way to this or another device.
  void send_command(const Command &command) {
    this->retry_.reset();
    this->is_interrupted_ = false;
    this->failures_ = 0;  // A new command gets all attempts
    this->command_ = command;
#ifdef USE_HOMEMATICIP_CUSTOM
    this->is_command_sent_ = false;
#endif
    this->request_(Task::TASK_COMMAND);
  }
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
#ifdef USE_HOMEMATICIP_CUSTOM
  /// Sends a command that the log showed, such as 86090201c8, with a new number in place of the 09. Others are refused,
  /// so that nobody changes the memory of a device by mistake. If the answer is lost, it is sent again and can have its
  /// effect twice.
  void send_message(const std::string &message);
#ifdef USE_HOMEMATICIP_SETTINGS
  /// Changes the memory of the device. The next one has to wait until the device confirmed it.
  void write_setting(uint32_t channel, uint32_t list, uint32_t index, uint32_t value, uint32_t size);
#endif
#endif
#ifdef USE_HOMEMATICIP_LEVELS
  /// For a device that controls something with each of its first 8 channels. Replaces only a level for the same channel
  /// that was not sent yet. With a duration, as encode_duration() returns it, the device goes back to 0 after that
  /// time.
  void set_level(uint8_t channel, uint8_t level, uint16_t duration) {
    const uint8_t index = channel - 1;
    this->level_durations_[index] = duration;
    this->levels_[index] = level;
    this->unsent_levels_ |= 1 << index;
    this->failures_ = 0;  // As with a command
    if (this->sent_level_ == index)
      this->sent_level_ = NO_LEVEL;  // The answer to the old one does not count for it
    this->request_(Task::TASK_COMMAND);
  }
#endif
  /// Opens, closes and opens a shutter to measure how long it takes.
  void calibrate() { this->send_command({COMMAND_CALIBRATE, this->state_channel(), PARAMETER_CALIBRATE, 1}); }
  /// For a relay. The device turns itself off again, also if this board is gone by then. Each call starts the time
  /// anew. If the answer is lost, the command is sent again, so a short time can run twice, and a longer one can last
  /// some seconds longer.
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
  /// Gets whether the device replied, and the strength of its signal. The strength is NAN when it does not reply,
  /// or when the interface does not measure it (UART, UDP).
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
  void drop_settings_() {
    for (Setting *setting = this->first_setting_(); setting != nullptr; setting = setting->next_)
      setting->stored_.is_pending = false;
    this->unrequest_(Task::TASK_SETTING);
  }
  bool publish_(std::span<const uint8_t> message, bool is_answer);
  void publish_contact_(bool connected, float rssi, [[maybe_unused]] uint32_t now) {
#ifdef USE_HOMEMATICIP_CONTACT_PUBLISHER
    this->status_check_.mark(now);
    if (this->contact_publisher_ != nullptr)
      this->contact_publisher_(connected, rssi);
#endif
  }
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
  bool is_custom_() const {
#ifdef USE_HOMEMATICIP_CUSTOM
    return this->type_ == ANY_TYPE;
#else
    return false;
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
  /// If a level was not sent yet, it becomes the command.
  void take_level_();
  /// The device has the command, or refused it, so the next level can follow.
  void finish_level_(bool accepted);
  void drop_levels_() {
#ifdef USE_HOMEMATICIP_LEVELS
    this->unsent_levels_ = 0;
#endif
  }
  /// A short timer may be over before the status comes, which then looks as if the command was ignored.
  void forget_timed_command_();
  /// Whether a stop is to be sent now
  bool has_stop_(uint32_t now) const {
    return this->is_requested_(Task::TASK_COMMAND) && !this->command_.empty() && this->command_[0] == COMMAND_STOP &&
           this->retry_.ready(now);
  }
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
  void request_links_() {
    if (this->unlinked_buttons_ != 0)
      this->request_(Task::TASK_LINK);
  }
#endif
  Task next_task_() const {
    const uint8_t most_urgent = this->requested_ & -this->requested_;  // The lowest bit
    return this->requested_ != 0 && !this->verified_ ? Task::TASK_COUNTER : static_cast<Task>(most_urgent);
  }

  const uint32_t address_;  // The device gets it when it is paired
  Command command_;         // Until the device confirms it
  uint32_t counter_{0};     // Of the last frame that is certain to be from the device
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
  uint16_t sent_value_{0};
#endif
  const uint16_t type_;       // Of the model, which the device sends when it asks to be paired. 0 for any.
  uint16_t status_channels_;  // One bit for each channel
  uint16_t unasked_channels_{0};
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
  std::array<uint16_t, 8> level_durations_{};
  std::array<uint8_t, 8> levels_{};
  uint8_t unsent_levels_{0};      // One bit for each, until the device has it
  uint8_t sent_level_{NO_LEVEL};  // Whose bit the answer to the command clears
  static constexpr uint8_t NO_LEVEL = 0xFF;
#endif
#ifdef USE_HOMEMATICIP_UNPAIR
  bool unpairing_{false};  // Until it is paired again, as it may miss the end
  bool unpaired_{false};   // It seems to have forgotten the key
#endif
#ifdef USE_HOMEMATICIP_CUSTOM
  bool is_command_sent_{false};  // At least once
#endif
  bool is_interrupted_{false};  // The answer to the last message may still come
  uint8_t failures_{0};         // In sends, so that the frames of an interrupted exchange count as well
  /// It sent the challenge back since the last failure. Before, frames may be recordings, and it may ignore commands.
  bool verified_{false};
  RateLimiter<2500> retry_;  // Of a command that it ignored, as it may be busy
#ifdef USE_HOMEMATICIP_CONTACT_PUBLISHER
  /// Starts anew with each message, and when the device does not reply. In all recordings, a device sends one at least
  /// every 108 minutes.
  RateLimiter<2 * 60 * 60 * 1000> status_check_;
#endif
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
  enum class Step : uint8_t { STEP_SEND, STEP_BUSY, STEP_ACKNOWLEDGEMENT, STEP_ANSWER };
  /// A frame that is sent until the device acknowledges it, and then waits for its answer.
  struct Exchange {
    Device *device{nullptr};
    Frame frame;
    uint32_t at{0};  // When to go on if nothing arrives
    Task task{Task::TASK_NONE};
    uint8_t others{0};  // What else was requested before it. Dropped if the device does not reply.
    Step step{Step::STEP_SEND};
    uint8_t sends{0};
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
  /// The last message of a device that was not verified, until it soon proves that this is no recording. There is only
  /// one, so of several devices that are back at the same moment, some have to send theirs again. One that sleeps does
  /// not do that, so the others do not replace its message.
  Frame &held_message_(const Device &device) {
#ifdef USE_HOMEMATICIP_SLEEPING
    if (device.is_sleeping_)
      return this->held_message_of_sleeping_;
#endif
    return this->held_message_of_others_;
  }
  void hold_message_(Device &device, const Frame &frame, uint32_t now);
  /// Of a message from before the device was verified
  void log_ignored_(const Device &device, const LogString *what);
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
  bool has_stop_(uint32_t now) const;
  bool start_exchange_(uint32_t now);
  void interrupt_exchange_(uint32_t now);
  void continue_exchange_(uint32_t now);
  void finish_exchange_(bool accepted);
#ifdef USE_HOMEMATICIP_SETTINGS
  void finish_setting_step_(Device &device, bool accepted);
  void receive_settings_(Device &device, std::span<const uint8_t> message);
#endif
  /// The sends count toward the limit of the device, and a failed exchange counts as all that it may send.
  void fail_exchange_(uint32_t now, uint8_t lost_sends);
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
  Frame seal_(const Device &device, Content content, std::span<const uint8_t> payload) {
    return Frame::encrypted(this->address_, device.address_, content, payload, this->counter_++, this->network_key_);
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
  Frame held_message_of_others_;
#ifdef USE_HOMEMATICIP_SLEEPING
  Frame held_message_of_sleeping_;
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
