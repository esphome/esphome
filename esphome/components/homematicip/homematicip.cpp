#include "homematicip.h"

#include <algorithm>
#include <bit>
#include <cinttypes>
#include <cmath>
#include <numeric>
#include <utility>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::homematicip {

ESPHOME_LOG_TAG(TAG, "homematicip");

static constexpr uint32_t PREF_HASH = fnv1a_hash("homematicip");
static constexpr uint32_t SETTING_PREF_HASH = fnv1a_hash("homematicip setting");

// The second payload byte of counter frames; the last counter of the other side follows
static constexpr uint8_t COUNTER_REPLY = 1;
static constexpr uint8_t COUNTER_REQUEST = 3;
static constexpr size_t COUNTER_SIZE = 6;

// The first payload byte of application frames. The second one is a sequence number, the third one an error or flags.
static constexpr uint8_t ANSWER_REQUESTED = 0x80;
static constexpr uint8_t TYPE_MASK = 0x3F;
static constexpr uint8_t TYPE_CONFIGURATION = 1;
static constexpr uint8_t TYPE_ANSWER = 2;
static constexpr uint8_t TYPE_STATUS = 5;
static constexpr uint8_t TYPE_COMMAND = 6;
static constexpr uint8_t TYPE_STATUS_REQUEST = 33;
static constexpr uint8_t TYPE_TIME = 35;
static constexpr uint8_t IS_REPLY = 0x40;
static constexpr uint8_t TIME_REQUEST = 1;
static constexpr uint8_t TIME_REPLY = 0;
static constexpr uint8_t ANSWER_ERROR = 0x80;
static constexpr uint8_t ANSWER_OK = 0;
static constexpr uint8_t STAY_AWAKE = 0x40;  // For the next step of a configuration
static constexpr uint8_t CONFIGURATION_REQUEST = ANSWER_REQUESTED | STAY_AWAKE | TYPE_CONFIGURATION;
// The fourth byte of a configuration message, after the channel. The first step, a request to read and the values go on
// with a linked device, a list and an index. More values than fit into one answer are not supported.
static constexpr uint8_t CONFIGURATION_READ = 4;
static constexpr uint8_t CONFIGURATION_START = 5;
static constexpr uint8_t CONFIGURATION_COMMIT = 6;
static constexpr uint8_t CONFIGURATION_SET = 8;
static constexpr uint8_t CONFIGURATION_VALUES = 11;
static constexpr size_t CONFIGURATION_HEADER_SIZE = 10;
static constexpr uint8_t NO_LINK = 0;
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
static constexpr uint8_t TYPE_BUTTON = 8;
static constexpr uint8_t ADD_LINK = 1;  // Of a configuration
static constexpr uint8_t LINK_FLAGS = 0x80;
static constexpr uint8_t BUTTON_CHANNEL_MASK = 0x3F;
static constexpr uint8_t BUTTON_IS_LONG = 0x40;
#endif

static constexpr uint32_t REPLY_DELAY_MS = 6;   // Devices expect the reply to a frame 7 to 13 ms after it
static constexpr uint32_t REPLY_WINDOW_MS = 8;  // After that, it is too late
// Leaves the device the time to send what it has to say before the next command
static constexpr uint32_t QUIET_MS = 90;
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
static constexpr uint32_t PRESS_REPEAT_MS = 30000;  // Without an answer, the device sends a press again after 13 s
// Frames from a press to the one that proves it. The device may answer earlier requests for its counter in between.
static constexpr uint32_t MAX_UNVERIFIED_FRAMES = 3;
#endif
static constexpr uint32_t MAX_UNVERIFIED_MS = 10000;  // Someone can hold back a message or a proof, to send it later
static constexpr uint32_t PAIRING_DELAY_MS = 170;     // A router repeats a request to be paired in the meantime
static constexpr uint32_t PAIRING_TIME_MS = 5 * 60 * 1000;  // Devices ask for 3 minutes after a press of their button
static constexpr uint32_t ACKNOWLEDGEMENT_TIMEOUT_MS = 150;
static constexpr uint32_t BUSY_TIMEOUT_MS = 500;
static constexpr uint32_t ANSWER_TIMEOUT_MS = 2500;
// A router has the channel for itself until it has usually passed on the message and the answer. Otherwise, stops for
// several devices would collide with that.
static constexpr uint32_t PASS_ON_MS = 600;
// After that, it can still look for the device, and other devices have their turn. It was recorded to take 3.4 s.
static constexpr uint32_t MAX_SEARCH_MS = 3400;
// A device that gets no acknowledgement sends its answer over a router every second
static constexpr uint32_t OTHER_WAY_DELAY_MS = 1200;
static constexpr uint8_t MAX_SENDS = 4;
static constexpr uint8_t MAX_FAILURES = 2;
// Levels that wait go out together, as they share the answer with all values. Each after the first counts as a half, so
// that valves which move all the time leave airtime for other devices.
static constexpr uint32_t NEXT_LEVEL_COST_MS = CommandLimit::COST_MS / 2;
// The status after a confirmation may wait for an exchange with another device that gets no answer, and then needs
// all its own sends. A longer timer is still running when the status comes, which shows whether it was ignored.
static constexpr uint32_t MAX_STATUS_WAIT_MS =
    2 * MAX_SENDS * (BUSY_TIMEOUT_MS + ACKNOWLEDGEMENT_TIMEOUT_MS) + ANSWER_TIMEOUT_MS;

// The 868 MHz band may be used for 36 s of any hour, also all at once. The last request may need more than was left.
static constexpr uint32_t MAX_AIRTIME_MS = 35700;
// A device that gets no reply repeats its message for some seconds, and reacts late to its buttons meanwhile
static constexpr uint32_t RESERVED_FOR_REPLIES_MS = 15000;
// Some messages need an answer as well, also after too many commands
static constexpr uint32_t RESERVED_FOR_ANSWERS_MS = 2700;
// So that a shutter can still be stopped when the commands have used up their share
static constexpr uint32_t RESERVED_FOR_STOPS_MS = 900;
// Many devices, or recorded frames, can cause any number of replies and status requests
static constexpr uint32_t RESERVED_FOR_COMMANDS_MS = 3000;
static constexpr uint32_t AIRTIME_SLOT_MS = 5 * 60 * 1000;

// The counter limit is written to flash once for so many frames, when half of them are left. A restart skips the rest.
static constexpr uint32_t COUNTER_BLOCK = 50;

#ifdef USE_HOMEMATICIP_SLEEPING
// In all recordings, a device that sleeps sends a message every 2 to 3 minutes, and some of them get lost
static constexpr uint32_t MAX_SILENCE_MS = 15 * 60 * 1000;
#endif

// Some devices send a frame to this address every 10 minutes
static constexpr uint32_t ALL_ROUTERS = 0xF00001;

static bool expects_answer(Task task) { return task >= Task::TASK_COMMAND; }
// Replies to the device, which it does not answer
static bool is_answer_task(Task task) { return task > Task::TASK_COUNTER && !expects_answer(task); }

static bool reached(uint32_t now, uint32_t time) { return static_cast<int32_t>(now - time) >= 0; }

#ifdef USE_HOMEMATICIP_SETTINGS
Setting::Setting(Device *device, uint8_t channel, uint8_t list, uint8_t index, uint8_t size)
    : device_(device), channel_(channel), list_(list), index_(index), size_(size) {
  Setting **end = &device->settings_;
  while (*end != nullptr)
    end = &(*end)->next_;
  *end = this;  // They are sent in this order, and the required ones are created first
}
#endif

void Setting::setup_() {
  uint32_t hash = fnv1a_hash_extend(SETTING_PREF_HASH, this->device_->address_);
  for (const uint8_t part : {this->channel_, this->list_, this->index_})
    hash = fnv1a_hash_extend(hash, part);
  this->preference_ = global_preferences->make_preference<Stored>(hash, true);
  const Stored configured = this->stored_;
  Stored stored;
  if (this->preference_.load(&stored) && stored.is_set) {
    this->stored_ = stored;
    this->stored_.initial = configured.initial;
    // Without an entity, only the configuration can change it, also if there was one before
    const uint16_t last = this->value_publisher_ == nullptr ? stored.wanted : stored.initial;
    if (this->is_new_ || (configured.is_set && configured.initial != last))
      this->set(configured.wanted);  // An automation can set it before this, or the configuration was changed
  } else if (this->is_new_) {
    this->save_();
  }
  this->publish_();
}

void Setting::save_() {
  this->preference_.save(&this->stored_);
  this->preference_.sync();  // The device gets the wrong value after a power failure if this one is lost
}

void Setting::set(uint16_t value) {
  // An automation can repeat a value often, which must not wear out the flash
  const bool is_known = this->stored_.has_value && !this->stored_.is_pending && this->stored_.value == value;
  this->is_new_ = true;
  this->stored_.wanted = value;
  this->stored_.is_set = this->stored_.is_pending = true;
  if (!is_known)
    this->save_();
  this->device_->request_(Task::TASK_SETTING);
}

#ifdef USE_HOMEMATICIP_SETTINGS
bool Setting::read_if_needed(const Status &status) {
  static constexpr uint8_t VALUE_TYPE_CALIBRATED = 13;
  // After a failed request, there is no message, and asking again would never end
  if (status.message.empty())
    return false;
  if (!status.find(VALUE_TYPE_CALIBRATED, this->channel_).empty()) {  // Also if someone stopped it
    this->was_read_ = false;
    // One that is still to be sent replaces what the device measured, unless the device refuses it
    if (this->stored_.is_pending) {
      this->stored_.has_value = false;
    } else {
      this->stored_ = {};
    }
    this->save_();  // Otherwise the device could get the old one after a reset, if it cannot be asked before
  }
  // The status after the setting asks for it then
  if (!this->was_read_ && !this->stored_.is_pending)
    this->device_->read_settings(this->channel_, this->list_);
  return false;
}

void Setting::read_(std::span<const uint8_t> pairs) {
  if (this->stored_.is_pending)
    return;
  this->was_read_ = true;
  uint16_t value = 0;
  uint8_t size = 0;
  for (size_t i = 0; i + 1 < pairs.size() && size < this->size_; i += 2) {
    if (pairs[i] == this->index_ + size) {
      value = value << 8 | pairs[i + 1];
      size++;
    }
  }
  if (size < this->size_ || (this->stored_.has_value && this->stored_.value == value))
    return;
  this->stored_.wanted = value;
  this->stored_.is_set = true;  // The device gets it again after a reset
  this->finish_(value, true);
}
#endif

void Setting::reset_() {
  this->was_read_ = false;
  this->stored_.is_pending = this->stored_.is_set;
  this->stored_.has_value = false;
  this->preference_.save(&this->stored_);  // The caller writes all of them to flash at once
}

void Setting::finish_(uint16_t value, bool accepted) {
  if (accepted) {
    this->stored_.value = value;
    this->stored_.has_value = true;
  }
  this->stored_.is_pending = this->stored_.wanted != value;  // It was set again meanwhile
  if (!this->stored_.is_pending && this->stored_.has_value)
    this->stored_.wanted = this->stored_.value;
  this->save_();
  this->publish_();
}

void Setting::publish_() {
  if (this->stored_.has_value && !this->stored_.is_pending && this->value_publisher_ != nullptr)
    this->value_publisher_(this->stored_.value);
}

static Command make_level_command(uint8_t channel, uint8_t level, uint16_t duration) {
  static constexpr uint16_t RAMP = encode_duration(500);  // Until it is on, for a lamp that can be dimmed
  Command command{COMMAND_SET_LEVEL, channel, level};
  if (duration != 0) {
    command.resize(MAX_COMMAND_SIZE);
    put_be16(put_be16(&command[3], RAMP), duration);
  }
  return command;
}

void Device::turn_on_for(uint32_t duration_ms) {
  // The limits of the configuration, also for a lambda
  duration_ms = std::clamp<uint32_t>(duration_ms, 1000, 24 * 60 * 60 * 1000);
  this->send_command(make_level_command(this->command_channel(), LEVEL_ON, encode_duration(duration_ms)));
}

void Device::forget_timed_command_() {
  if (!this->has_timer_())
    return;
  const uint16_t duration = encode_uint16(this->command_[5], this->command_[6]);  // As encode_duration() makes it
  const uint32_t duration_ms = static_cast<uint32_t>(duration >> 5) * 100 << (duration & 0x1F);
  if (duration_ms <= MAX_STATUS_WAIT_MS)
    this->command_.clear();
}

void Device::take_level_() {
#ifdef USE_HOMEMATICIP_LEVELS
  if (this->unsent_levels_ == 0)
    return;
  this->is_level_waiting_ = false;
  const uint8_t index = this->next_level_ + std::countr_zero<uint8_t>(this->unsent_levels_ >> this->next_level_);
  this->next_level_ = index + 1;
  this->next_command_ = make_level_command(index + 1, this->levels_[index], this->level_durations_[index]);
  this->sent_level_ = index;
  this->is_interrupted_ = false;
#endif
}

void Device::finish_level_([[maybe_unused]] bool accepted) {
#ifdef USE_HOMEMATICIP_LEVELS
  const uint8_t index = std::exchange(this->sent_level_, NO_LEVEL);
  if (index < this->levels_.size()) {  // Else it was set again meanwhile, or it was another command
    this->unsent_levels_ &= ~(1 << index);
    // Not published yet if a newer command waits. That one stays, as it is for another channel.
    if (!accepted && this->is_replaced_())
      this->publish_({}, false);
  }
  this->is_level_waiting_ = this->unsent_levels_ != 0;
#endif
}

bool Device::take_next_command_(uint32_t now) {
  this->limit_.update(now);
  if (this->next_command_.empty() && !this->has_waiting_level_())
    return true;
  if (!this->is_stop_())
    this->command_.clear();  // It is not sent again, also if the next one has to wait
  if (this->has_next_level_()) {
    this->limit_.add(NEXT_LEVEL_COST_MS);
  } else if (!this->limit_.allows(now)) {
    this->is_limited_ = true;
    return false;
  } else {
    this->limit_.add(CommandLimit::COST_MS);
    this->start_levels_();
  }
  this->take_level_();
  this->send_next_step(Command(this->next_command_));
  return true;
}

bool Device::drop_limited_command() {
  // Also if the limit ended just now, as the device is in contact again. But the report can show a command before it
  // whose answer was lost.
  if (this->is_limited_ && this->is_last_certain_ && !this->next_command_.empty()) {
    // The state that the entity publishes next names the device
    ESP_LOGD(TAG, "Dropped the command that waited, as the device was used by hand");
    this->next_command_.clear();
    // The one before was answered. If it stayed, the next status would look as if it was ignored, and it would be sent
    // again. Only a stop may still have to be repeated.
    if (!this->is_stop_())
      this->command_.clear();
  }
  return this->next_command_.empty();
}

bool Device::publish_(std::span<const uint8_t> message, bool is_answer) {
  const bool is_waiting = !is_answer && !this->next_command_.empty();
  Status status{message, is_waiting ? this->next_command_ : this->command_, is_answer, is_waiting};
  if (!message.empty() && !status.is_reply())
    status.is_new_report = std::exchange(this->last_report_, message[1]) != message[1];
  // Also one that came while the hub waited for an answer. But not one that an entity sends now.
  this->is_limited_ |= !this->limit_.allows(millis());
  if (!this->is_last_certain_ && status.is_reply() && this->is_reply_(message)) {
    this->is_last_certain_ = true;  // It shows what the last command did
    status.is_answer_to_last = is_waiting;
  }
  if (is_answer)
    this->command_.clear();  // Before the entities get it, as they can send another one
  const bool is_ignored = this->status_publisher_ != nullptr && this->status_publisher_(status) && is_answer;
  if (is_ignored && this->command_.empty())
    this->command_ = status.command;
  return is_ignored;
}

bool Device::is_reply_(std::span<const uint8_t> message) const {
  const uint8_t type = message[0] & TYPE_MASK;
  return message[1] == this->sequence_ &&
         (type == TYPE_ANSWER || (type == TYPE_STATUS && (message[2] & Status::STATUS_IS_REPLY) != 0));
}

void HomematicIP::setup() {
  // With another network key, and so another address, all counters are new
  this->preference_ = global_preferences->make_preference<uint32_t>(PREF_HASH ^ this->address_, true);
  if (this->preference_.load(&this->counter_limit_))
    this->counter_ = this->counter_limit_;
  this->interface_->add_packet_interface_listener([this](const packet_interface::PacketBuffer &data,
                                                         const packet_interface::PacketMetaData &meta_data) {
    this->receive_(data.as_span(), meta_data.rssi);  // Final validation allows no layers, which would add other parts
  });
  for (Device *device : this->devices_) {
    for (Setting *setting = device->first_setting_(); setting != nullptr; setting = setting->next_)
      setting->setup_();
    device->request_(Task::TASK_STATUS);
#ifdef USE_HOMEMATICIP_SLEEPING
    this->expect_message_(*device);
#endif
  }
}

void HomematicIP::dump_config() {
  ESP_LOGCONFIG(TAG, "Homematic IP:\n  Address: 0x%06" PRIX32, this->address_);
  if (this->counter_ == 0) {
    ESP_LOGW(TAG, "  No commands are sent until the time is known");
  }
}

void HomematicIP::reserve_counters_() {
  if (!this->clock_used_) {
    const ESPTime time = this->clock_->utcnow();
    if (time.is_valid()) {
      // Far less than one frame is sent per second, so the time is ahead of the counters of a board that this one
      // replaces. The devices then accept its frames without being paired again.
      this->counter_ = std::max(this->counter_, static_cast<uint32_t>(time.timestamp));
      this->clock_used_ = true;
    }
  }
  // Also when the clock moved the counter past the limit
  if (this->counter_ + COUNTER_BLOCK / 2 < this->counter_limit_ || this->counter_ == 0 ||
      (this->status_has_warning() && !this->save_retry_.allow(App.get_loop_component_start_time())))
    return;
  // A counter that is used again after a restart would break the encryption, so the limit is saved first
  const uint32_t limit = this->counter_ + COUNTER_BLOCK;
  if (this->status_comm_result(this->preference_.save(&limit) && this->preference_.sync(),
                               LOG_STR("Cannot save the counter, so nothing is sent")))
    this->counter_limit_ = limit;
}

static bool is_counter(const Frame &frame, uint8_t kind) {
  const auto payload = frame.payload();
  return frame.content() == Content::CONTENT_COUNTER && payload.size() == COUNTER_SIZE && payload[1] == kind;
}

static bool is_forwarded(const Frame &frame) { return frame.content() == Content::CONTENT_FORWARDED; }

// Also one that a router passes on
static bool is_message(const Frame &frame) {
  return frame.forwarded_content() == Content::CONTENT_APPLICATION && frame.payload().size() > 2;
}

static bool is_press(const Frame &frame) {
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
  return is_message(frame) && (frame.payload()[0] & TYPE_MASK) == TYPE_BUTTON;
#else
  return false;
#endif
}

Frame HomematicIP::make_counter_(Device &device, uint8_t kind, uint32_t last_counter) {
  if (kind == COUNTER_REQUEST) {
    device.challenge_ = this->counter_;  // The device replies with its counter and this frame's one
    device.challenged_at_ = App.get_loop_component_start_time();
  }
  uint8_t payload[COUNTER_SIZE] = {0, kind};
  put_be32(&payload[2], last_counter);
  return this->seal_(device, Content::CONTENT_COUNTER, payload);
}

Frame HomematicIP::make_task_(Device &device, Task task) {
  if (task == Task::TASK_COUNTER)
    return this->make_counter_(device, COUNTER_REQUEST, device.counter_);
  StaticVector<uint8_t, 10> message;
  if (task == Task::TASK_ANSWER) {
    message = {TYPE_ANSWER, device.answers_.front(), ANSWER_OK};
    device.answers_.pop();
    if (!device.answers_.empty())
      device.request_(task);
  } else if (task == Task::TASK_TIME) {
    const ESPTime time = this->clock_->now();
    message = {device.time_type_,
               device.time_sequence_,
               TIME_REPLY,
               static_cast<uint8_t>(time.year % 100),
               time.month,
               static_cast<uint8_t>((time.day_of_week - 1) << 5 | time.day_of_month),
               static_cast<uint8_t>((time.is_dst ? 2 : 1) << 6 | time.hour),
               time.minute,
               time.second};
#ifdef USE_HOMEMATICIP_SETTINGS
  } else if (task == Task::TASK_SETTING) {
    if (device.setting_step_ == 0) {
      device.sent_setting_ = device.pending_setting_();
      device.sent_value_ = device.sent_setting_->stored_.wanted;
    }
    const Setting &setting = *device.sent_setting_;
    const uint8_t kind = CONFIGURATION_REQUEST;
    const uint8_t sequence = ++device.sequence_;
    if (device.setting_step_ == 0) {
      message = {kind,    sequence, setting.channel_, CONFIGURATION_START, NO_LINK,
                 NO_LINK, NO_LINK,  NO_LINK,          setting.list_,       0};
    } else if (device.setting_step_ <= setting.size_) {
      const uint8_t byte = device.setting_step_ - 1;
      message = {kind,
                 sequence,
                 setting.channel_,
                 CONFIGURATION_SET,
                 static_cast<uint8_t>(setting.index_ + byte),
                 static_cast<uint8_t>(device.sent_value_ >> 8 * (setting.size_ - 1 - byte))};
    } else {
      message = {kind, sequence, setting.channel_, CONFIGURATION_COMMIT};
    }
  } else if (task == Task::TASK_READ) {
    message = {CONFIGURATION_REQUEST,
               ++device.sequence_,
               device.read_channel_,
               CONFIGURATION_READ,
               NO_LINK,
               NO_LINK,
               NO_LINK,
               NO_LINK,
               device.read_list_,
               0};
#endif
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
  } else if (task == Task::TASK_LINK) {
    const auto channel = static_cast<uint8_t>(std::countr_zero(device.unlinked_buttons_));
    message = {ANSWER_REQUESTED | TYPE_CONFIGURATION, ++device.sequence_, channel, ADD_LINK, 0, 0, 0, 0, 0, LINK_FLAGS};
    put_be24(&message[4], this->address_);  // In place of the first three zeros
#endif
  } else if (task == Task::TASK_COMMAND) {
    message = {ANSWER_REQUESTED | TYPE_COMMAND, ++device.sequence_};
    for (const uint8_t byte : device.command_)
      message.push_back(byte);
  } else {
    message = {ANSWER_REQUESTED | TYPE_STATUS_REQUEST, ++device.sequence_,
               static_cast<uint8_t>(std::countr_zero(device.unasked_channels_))};
    device.unasked_channels_ &= device.unasked_channels_ - 1;  // Without the lowest bit
    if (device.unasked_channels_ != 0)
      device.requested_ |= static_cast<uint8_t>(Task::TASK_STATUS);
  }
#ifdef USE_HOMEMATICIP_CUSTOM
  if (device.is_custom_())
    this->log_message_(device, LOG_STR("is to get"), message);
#endif
  return this->seal_(device, Content::CONTENT_APPLICATION, message, device.way_.router());
}

Frame HomematicIP::make_reply_(Device &device, const Frame &frame) {
  // After pairing, the device ignores everything else until it knows the counter. For a press, or a message of a device
  // that then sleeps again, this also works as an acknowledgement. The reply shows whether it was sent just before. The
  // same goes for a message without the router that was needed before, as it can be a recording of one that got lost.
  // Someone could also have recorded that a device was ready to be unpaired.
  const bool needs_proof =
      (!is_forwarded(frame) &&
       (is_press(frame) || (is_message(frame) && (device.sleeps_() || device.way_.router() != nullptr)))) ||
      (device.is_unpairing_() && frame.content() != Content::CONTENT_COUNTER);
  if ((confirms_pairing(frame) || (!device.verified_ && needs_proof)) && this->has_counter_())
    return this->make_counter_(device, COUNTER_REQUEST, frame.counter());
  if (is_counter(frame, COUNTER_REQUEST) && this->has_counter_())
    return this->make_counter_(device, COUNTER_REPLY, frame.counter());
  if (device.is_unpairing_() && this->has_counter_()) {
    // In place of the acknowledgement, as a device with a battery sleeps after that
    const uint8_t message[] = {is_ready_to_unpair(frame) ? UNPAIRING_CONFIRMATION : UNPAIRING_REQUEST};
    Frame reply = this->seal_(device, Content::CONTENT_NETWORK_MANAGEMENT, message);
    reply.set_acknowledges();
    return reply;
  }
  return Frame::acknowledgement(frame);
}

void Airtime::start_slot() {
  std::copy_backward(this->slots_ms_.begin(), this->slots_ms_.end() - 1, this->slots_ms_.end());
  this->slots_ms_[0] = 0;
}

uint32_t Airtime::used() const { return std::accumulate(this->slots_ms_.begin(), this->slots_ms_.end(), 0u); }

void HomematicIP::update_airtime_() {
  const uint32_t now = App.get_loop_component_start_time();
  while (now - this->airtime_slot_started_ >= AIRTIME_SLOT_MS) {
    this->airtime_slot_started_ += AIRTIME_SLOT_MS;
    this->reply_airtime_.start_slot();
    this->answer_airtime_.start_slot();
    this->request_airtime_.start_slot();
  }
}

bool HomematicIP::can_reply_() {
  this->update_airtime_();
  const uint32_t replies = this->reply_airtime_.used();
  return replies < RESERVED_FOR_REPLIES_MS ||
         replies + this->answer_airtime_.used() + this->request_airtime_.used() <
             MAX_AIRTIME_MS - RESERVED_FOR_ANSWERS_MS - RESERVED_FOR_STOPS_MS - RESERVED_FOR_COMMANDS_MS;
}

bool HomematicIP::can_request_(uint32_t reserved_ms) {
  this->update_airtime_();
  const uint32_t requests =
      this->request_airtime_.used() + std::max(this->answer_airtime_.used(), RESERVED_FOR_ANSWERS_MS);
  return requests < MAX_AIRTIME_MS - RESERVED_FOR_REPLIES_MS - reserved_ms &&
         requests + this->reply_airtime_.used() < MAX_AIRTIME_MS - reserved_ms;
}

bool HomematicIP::send_(const Frame &frame, Airtime &airtime) {
  uint8_t buffer[Frame::MAX_SIZE];
  const auto packet = frame.encode(buffer);
  if (!this->interface_->send_to_interface(packet_interface::PacketBuffer(packet.data(), packet.size()), {}))
    return false;
  airtime.add((airtime_us(packet.size()) + 999) / 1000);
  return true;
}

void HomematicIP::receive_(std::span<const uint8_t> packet, float rssi) {
  Frame frame;
  if (!frame.decode(packet))
    return;
  const uint32_t now = millis();
  if (!frame.is_acknowledgement() && !frame.is_encrypted()) {
    this->receive_pairing_request_(frame, now);
    return;
  }
  Device *const device = this->find_device_(frame.source());
  if (device == nullptr)
    return;
  // The device may be back, but its next message to the hub could take almost two hours. The hub only asks, as this can
  // also be a recording.
  if (frame.destination() == ALL_ROUTERS && device->is_missed_() && frame.decrypt(this->network_key_)) {
    device->request_(Task::TASK_STATUS);
    if (device->is_router_())
      this->ask_missing_();
  }
  if (frame.destination() != this->address_)
    return;
  if (frame.is_acknowledgement()) {
    this->receive_acknowledgement_(*device, now);
  } else {
    this->receive_from_device_(*device, frame, rssi, now);
  }
}

Device *HomematicIP::find_device_(uint32_t address) const {
  auto *const device = std::ranges::find(this->devices_, address, &Device::address_);
  return device != this->devices_.end() ? *device : nullptr;
}

void HomematicIP::ask_missing_() {
  for (Device *device : this->devices_) {
    if (!device->has_contact_())
      device->request_(Task::TASK_STATUS);
  }
}

void HomematicIP::receive_pairing_request_(const Frame &frame, uint32_t now) {
  const auto request = PairingRequest::parse(frame);
  if (!request.has_value())
    return;
  const Pairing &pairing = this->pairing_;
  const bool has_code = pairing.device != nullptr && std::ranges::equal(request->sgtin, pairing.label.sgtin);
  if (has_code && (request->type == pairing.device->type_ || pairing.device->is_custom_())) {
#ifdef USE_HOMEMATICIP_CUSTOM
    if (pairing.device->is_custom_()) {
      const uint32_t number = this->number_(*pairing.device);
      // The highest bit of the version only marks a test version
      ESP_LOGI(TAG, "Device %" PRIu32 " is of type %" PRIu32 ", firmware %u.%u.%u, mode %02x%02x", number,
               request->type, request->version[0] & 0x7F, request->version[1], request->version[2], request->mode[0],
               request->mode[1]);
      if (!request->is_always_listening()) {
        ESP_LOGW(TAG, "Device %" PRIu32 ": it sleeps to save its battery, which is not supported for custom devices",
                 number);
      }
    }
#endif
    this->accept_pairing_(frame, *request, now);
  } else if (this->request_log_.allow(now)) {
    // Only the end of its number, as people publish logs
    constexpr size_t end = std::tuple_size_v<Sgtin>;
    ESP_LOGI(TAG, "Device ...%02X%02X of type %" PRIu32 " wants to be paired, which needs %s", request->sgtin[end - 2],
             request->sgtin[end - 1], request->type,
             has_code ? LOG_STR_LITERAL("another model in the configuration") : LOG_STR_LITERAL("its code"));
  }
}

void HomematicIP::pair(uint32_t number, const std::string &code) {
  auto *const device = std::ranges::find(this->devices_, this->address_ + number, &Device::address_);
  const auto label = Label::parse(code);
  if (device == this->devices_.end() || !label.has_value()) {
    ESP_LOGE(TAG, "Device %" PRIu32 " is not in the configuration, or this is not the text of its QR code", number);
    return;
  }
  ESP_LOGI(TAG, "Device %" PRIu32 ": waiting for it to ask to be paired, and for no other", number);
  this->pairing_ = {.device = *device, .label = *label, .deadline = millis() + PAIRING_TIME_MS};
  this->pairing_reply_ = {};  // It may be for another device, which would get the same address
}

#ifdef USE_HOMEMATICIP_UNPAIR
void HomematicIP::unpair(uint32_t number) {
  auto *const device = std::ranges::find(this->devices_, this->address_ + number, &Device::address_);
  if (device == this->devices_.end()) {
    ESP_LOGE(TAG, "Device %" PRIu32 " is not in the configuration", number);
    return;
  }
  ESP_LOGI(TAG, "Device %" PRIu32 ": will be unpaired when it sends something", number);
  if (this->pairing_.device == *device) {  // Else it would be paired again when it asks next
    this->pairing_ = {};
    this->pairing_reply_ = {};
  }
  (*device)->unpairing_ = true;
  (*device)->request_(Task::TASK_STATUS);  // So that it does so now
}
#endif

bool HomematicIP::drop_requests_(Device &device) {
  if (this->exchange_.device == &device)
    this->release_exchange_(false);  // A command may wait for its end
  device.drop_waiting_();
  if (!device.next_command_.empty())
    device.command_ = std::exchange(device.next_command_, {});  // Which is then reported
  const bool has_command =
      !device.command_.empty() || device.is_requested_(Task::TASK_COMMAND) || device.has_waiting_level_();
  device.requested_ = 0;
  device.is_interrupted_ = false;
  device.drop_levels_();
  device.answers_.clear();
  return has_command;
}

void HomematicIP::accept_pairing_(const Frame &frame, const PairingRequest &request, uint32_t now) {
  Pairing &pairing = this->pairing_;
  // The device will count from the next counter of this side, which is set to the time first
  this->clock_used_ = false;
  this->reserve_counters_();  // The reply is sent later, so it can wait for the flash
  std::array<uint8_t, 12> random;
  if (!this->can_reply_() || !this->clock_->utcnow().is_valid() || !random_bytes(random.data(), random.size()) ||
      !this->has_counter_()) {
    ESP_LOGW(TAG, "Cannot pair a device without airtime, the time, random numbers and a saved counter");
    return;
  }
  // Ahead of what the device used when it was paired before
  const uint32_t counter = std::max(this->counter_, pairing.device->counter_ + 1);
  pairing.counter = std::min(pairing.counter, counter);  // The device may confirm any of the replies
  const auto accept =
      make_pairing_accept(pairing.label, request, this->network_key_, pairing.device->address_, counter, random);
  this->pairing_reply_ = Frame::plain(this->address_, frame.source(), Content::CONTENT_NETWORK_MANAGEMENT, accept);
  this->pairing_reply_at_ = now + PAIRING_DELAY_MS;
#ifdef USE_HOMEMATICIP_UNPAIR
  Device &device = *pairing.device;
  device.unpaired_ = false;
  if (std::exchange(device.unpairing_, false) && this->drop_requests_(device)) {
    // Last, as an automation can end this pairing then
    this->report_failure_(device, LOG_STR("command dropped, as it was unpaired"));
    // It may also send the command again, but the next device must not get it either
    this->drop_requests_(device);
    device.command_.clear();
  }
#endif
}

void HomematicIP::receive_from_device_(Device &device, Frame &frame, float rssi, uint32_t now) {
  if (!frame.decrypt(this->network_key_))
    return;
  const uint32_t counter = frame.counter();
  if (device.verified_ && counter < device.counter_)
    return;  // Recorded and sent again by someone else
  const bool repeated = device.verified_ && counter == device.counter_;
  this->last_received_ = now;
  bool is_confirmed = false;
  // Also to a repeated frame, as the device missed the first reply. One that cannot be sent would use up a counter.
  if (this->can_reply_()) {
    const Frame reply = this->make_reply_(device, frame);
    // Waits here, as the next pass of the main loop can be too late, and so can the entities, which publish and log
    if (const uint32_t passed = millis() - now; passed < REPLY_DELAY_MS)
      delay(REPLY_DELAY_MS - passed);
    if (millis() - now >= REPLY_DELAY_MS + REPLY_WINDOW_MS || !this->send_(reply, this->reply_airtime_)) {
      ESP_LOGW(TAG, "No reply sent in time, as the radio was busy");
      this->reply_airtime_.add(30);  // It may have used up a counter, and these must stay behind the clock
    } else {
      is_confirmed = !reply.is_acknowledgement();
    }
  } else if (this->request_log_.allow(now)) {
    ESP_LOGW(TAG, "No reply sent, as the airtime for replies is used up");
  }
  if (device.is_unpairing_() && is_ready_to_unpair(frame) && !is_confirmed)
    return;  // It is still paired, so this starts again
  if (!repeated)
    this->handle_message_(device, frame, rssi, now);
}

void HomematicIP::finish_unpairing_(Device &device, uint32_t counter, uint32_t now) {
  ESP_LOGI(TAG, "Device %" PRIu32 ": unpaired", this->number_(device));
#ifdef USE_HOMEMATICIP_UNPAIR
  device.unpaired_ = true;
#endif
  this->drop_requests_(device);
#ifdef USE_HOMEMATICIP_ROUTER
  device.set_can_route(false);
  for (Device *other : this->devices_) {
    if (other->way_.router() == &device) {  // It has to be reached in another way
      other->way_.set_router(nullptr);
      other->request_(Task::TASK_STATUS);
    }
  }
#endif
  device.counter_ = counter;
#ifdef USE_HOMEMATICIP_SLEEPING
  this->cancel_timeout(this->number_(device));
#endif
  device.publish_({}, true);
  device.publish_contact_(false, NAN, now);  // Last, as an automation can send a command then
}

void HomematicIP::handle_message_(Device &device, const Frame &frame, float rssi, uint32_t now) {
  const uint32_t counter = frame.counter();
  if (device.is_unpairing_() && device.verified_ && is_ready_to_unpair(frame)) {
    this->finish_unpairing_(device, counter, now);
    return;
  }
  const auto payload = frame.payload();
  // A lower counter is that of a recording from an earlier pairing
  const bool is_paired = this->pairing_.device == &device && counter >= this->pairing_.counter;
  if (is_paired || confirms_pairing(frame)) {  // The confirmation may be lost
    // It was reset
    for (Setting *setting = device.first_setting_(); setting != nullptr; setting = setting->next_)
      setting->reset_();
    if (device.first_setting_() != nullptr)
      global_preferences->sync();  // Once, as each write can take longer than the device waits for a reply
    device.restart_setting_();
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
    device.unlinked_buttons_ = device.buttons_;
#endif
    if (is_paired) {
      ESP_LOGI(TAG, "Device %" PRIu32 ": paired", this->number_(device));
      this->pairing_ = {};
      // Its numbers start anew
      device.last_report_ = Device::NO_REPORT;
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
      device.press_count_ = 0;
#endif
    }
    if (this->exchange_.device == &device)  // It did not fail, but was interrupted
      this->release_exchange_(!is_answer_task(this->exchange_.task));
    // It is paired directly, and gets what is pending once it knows the counter
    device.drop_waiting_();
    device.way_.set_router(nullptr);
    for (Frame &held : this->held_messages_) {
      if (held.origin() == device.address_)
        held = {};  // From before, maybe over a router
    }
    device.failures_ = 0;  // What was requested meanwhile can be sent now
#ifdef USE_HOMEMATICIP_ROUTER
    device.set_can_route(false);  // Until it has its setting again
#endif
    device.verified_ = false;
  }
  // It may have changed in the meantime. But the hub may hear a device behind a router that does not hear the hub. Then
  // each answer would lead to the next question.
  const bool is_direct_reply =
      device.way_.router() != nullptr && is_message(frame) && !is_forwarded(frame) && device.is_reply_(payload);
  if (!device.verified_ && !is_direct_reply)
    device.request_(Task::TASK_STATUS);
  // The reply to a press can also ask while the hub repeats a request, so the device may answer either of them
  const bool is_asking = this->current_task_(device) == Task::TASK_COUNTER;
  if (is_counter(frame, COUNTER_REPLY)) {
    const uint32_t echoed = encode_value<uint32_t>(&payload[2]);
    if ((echoed == device.challenge_ && now - device.challenged_at_ < MAX_UNVERIFIED_MS) ||
        (is_asking && echoed == this->exchange_.frame.counter())) {
      device.challenge_ = 0;  // It counts only once
      device.verified_ = true;
      if (device.way_.router() == nullptr)
        device.start_contact_(now);
      if (is_asking)
        this->finish_exchange_(true);
    }
  }
  if (!device.verified_) {
    const bool is_own_press = is_press(frame) && !is_forwarded(frame);
    if (is_message(frame) && !is_own_press)
      this->hold_message_(device, frame, now);
    if (Device *const origin = is_forwarded(frame) ? this->find_device_(frame.origin()) : nullptr; origin != nullptr)
      origin->request_(Task::TASK_STATUS);  // The hub keeps only one, and the proof can get lost
#ifdef USE_HOMEMATICIP_CUSTOM
    if (device.is_custom_())
      this->log_unused_(device, frame, LOG_STR("may have sent"));  // As it can also be a recording
#endif
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
    // Someone else could send an older press again, and after a restart, nobody knows which ones are older
    if (is_own_press && counter > device.unverified_counter_ && !device.is_custom_()) {
      if (device.unverified_press_[0] != 0 && device.unverified_press_[1] != payload[1])
        this->log_ignored_(device, LOG_STR("press"));  // Only the last one is kept
      device.unverified_counter_ = counter;
      // The last press may have come over a router, and so with another counter
      const bool is_known =
          device.way_.router() != nullptr && device.press_count_ != 0 && device.presses_[0] == payload[1];
      if (device.counter_ != 0 && counter > device.counter_ && !is_known) {
        std::copy_n(payload.begin(), device.unverified_press_.size(), device.unverified_press_.begin());
        device.unverified_at_ = now;
      } else {
        this->log_ignored_(device, LOG_STR("press"));
      }
    }
#endif
    return;
  }
  device.counter_ = counter;
  if (!device.is_unpaired_())  // It may send one more message when it has forgotten the key
    device.publish_contact_(true, rssi, now);
#ifdef USE_HOMEMATICIP_SLEEPING
  this->expect_message_(device);
#endif
  if (frame.acknowledges())
    this->receive_acknowledgement_(device, now);
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
  if (const auto press = std::exchange(device.unverified_press_, {}); press[0] != 0) {
    if (counter - device.unverified_counter_ <= MAX_UNVERIFIED_FRAMES &&
        now - device.unverified_at_ < MAX_UNVERIFIED_MS) {
      this->receive_message_(device, press, now);  // The device sent it just before
    } else {
      this->log_ignored_(device, LOG_STR("press"));
    }
  }
  device.unverified_counter_ = 0;  // A recording from an earlier pairing can have a higher one than the next press
#endif
  device.held_counter_ = 0;  // A recording from an earlier pairing can have a higher one than the next message
  // The message before this one. Without an answer to it, some devices carry out nothing for 13 s.
  for (Frame &held : this->held_messages_) {
    if (held.source() != frame.source()) {
      if (held.origin() == frame.origin() && is_message(frame) && !is_press(held))
        held = {};  // It came another way that is not verified yet, and this one is newer
      continue;
    }
    const Frame last = std::exchange(held, {});
    if (last.counter() + 1 == counter && now - device.held_at_ < MAX_UNVERIFIED_MS) {
      this->receive_content_(device, last, rssi, now);
    } else {
      this->log_ignored_(device, LOG_STR("message"));
    }
  }
  this->receive_content_(device, frame, rssi, now);
}

void HomematicIP::receive_content_(Device &device, const Frame &frame, float rssi, uint32_t now) {
  if (!is_message(frame)) {
#ifdef USE_HOMEMATICIP_CUSTOM
    if (device.is_custom_())
      this->log_unused_(device, frame, LOG_STR("also sent"));
#endif
    return;
  }
  if (is_forwarded(frame)) {
    this->receive_forwarded_(device, frame, rssi, now);
  } else {
    this->receive_message_(device, frame.payload(), now);
  }
}

// The counter of the router was checked, so this is no recording
void HomematicIP::receive_forwarded_(Device &router, const Frame &frame, float rssi, uint32_t now) {
  Device *const device = this->find_device_(frame.origin());
  if (device == nullptr || device->is_unpaired_())  // The router may have got it before
    return;
  if (device->way_.router() == nullptr) {
    ESP_LOGD(TAG, "Device %" PRIu32 ": reached over device %" PRIu32, this->number_(*device), this->number_(router));
    device->request_(Task::TASK_STATUS);  // A newer message may have come before this one, without the router
    if (!device->verified_)
      device->start_contact_(now);
  }
  device->way_.set_router(&router);
  // Frames that did not arrive directly could be sent again by someone else, also a reply to the last question
  device->verified_ = false;
  device->challenge_ = 0;
  device->publish_contact_(true, rssi, now);
#ifdef USE_HOMEMATICIP_SLEEPING
  this->expect_message_(*device);
#endif
  this->receive_message_(*device, frame.payload(), now);
}

void HomematicIP::receive_message_(Device &device, std::span<const uint8_t> message, uint32_t now) {
  if (!device.way_.is_waiting()) {
    this->receive_application_(device, message, now);
    return;
  }
  // It can be the answer to the exchange that was set aside, which takes the place of the current one meanwhile
  Exchange other = this->exchange_;
  if (other.device == &device)
    device.requested_ |= std::exchange(other.others, 0);  // A newer command among them must not count as answered
  const bool stop_sent = this->stop_sent_;
  this->resume_exchange_(device);
  this->receive_application_(device, message, now);
  if (this->exchange_.device != nullptr)
    this->set_exchange_aside_(this->exchange_.at);
  this->exchange_ = other;
  this->stop_sent_ = stop_sent;
}

void HomematicIP::hold_message_(Device &device, const Frame &frame, uint32_t now) {
  const Device *const origin = this->find_device_(frame.origin());  // The device itself, or one behind this router
  if (origin == nullptr || origin->is_custom_())
    return;  // It may start something, which must not happen twice
  // After a restart, the hub asks for the state instead. It cannot ask a device that sleeps.
  // But if it heard that one itself since then, this can be an older message over a router.
  if (device.counter_ == 0 && (is_press(frame) || !origin->sleeps_() || origin->counter_ != 0))
    return;
  const uint32_t counter = frame.counter();
  if (counter == device.counter_)
    return;  // It was used already
  if (is_forwarded(frame) && counter < device.counter_)
    return;  // Probably a recording. If the router counts anew, its first message is lost.
  if (counter < device.held_counter_)
    return;
  Frame &held = this->held_messages_[origin->sleeps_()];
  // A recording must not replace what came over a router
  if (counter < device.counter_ && held.origin() == frame.origin() && held.source() != frame.source())
    return;
  if (counter > device.held_counter_) {  // Someone else can send the same one again any time, which is not newer
    device.held_counter_ = counter;
    device.held_at_ = now;
  }
  held = frame;
}

void HomematicIP::log_ignored_(const Device &device, const LogString *what) {
  ESP_LOGD(TAG, "Device %" PRIu32 ": %s ignored, as it may be a recording", this->number_(device), LOG_STR_ARG(what));
}

#ifdef USE_HOMEMATICIP_CUSTOM
void HomematicIP::log_message_(const Device &device, const LogString *verb, std::span<const uint8_t> message) {
  char message_hex[format_hex_size(Frame::MAX_SIZE)];
  ESP_LOGD(TAG, "Device %" PRIu32 " %s %s", this->number_(device), LOG_STR_ARG(verb),
           format_hex_to(message_hex, message.data(), message.size()));
}

void HomematicIP::log_unused_(const Device &device, const Frame &frame, const LogString *verb) {
  if (frame.content() == Content::CONTENT_COUNTER || confirms_pairing(frame))
    return;
  if (frame.content() == Content::CONTENT_APPLICATION) {
    this->log_message_(device, verb, frame.payload());
  } else {
    // Only how it starts, as people publish this log, and the rest could be a key or a serial number
    ESP_LOGD(TAG, "Device %" PRIu32 " %s something of content type %u, which starts with %02x", this->number_(device),
             LOG_STR_ARG(verb), static_cast<uint8_t>(frame.content()), frame.payload()[0]);
  }
}
#endif

void HomematicIP::receive_application_(Device &device, std::span<const uint8_t> message, uint32_t now) {
#ifdef USE_HOMEMATICIP_CUSTOM
  if (device.is_custom_()) {
    this->log_message_(device, LOG_STR("sent"), message);
  } else
#endif
  {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
    char message_hex[2 * Frame::MAX_SIZE + 1];
    ESP_LOGV(TAG, "Device %" PRIu32 " sent %s", this->number_(device),
             format_hex_to(message_hex, message.data(), message.size()));
#endif
  }
#ifdef USE_HOMEMATICIP_CUSTOM
  device.message_callback_.call(message);
#endif
  const uint8_t type = message[0] & TYPE_MASK;
  const Task task = this->current_task_(device);
  // Devices also send other messages of this type by themselves
  const bool has_values = task == Task::TASK_READ && type == TYPE_CONFIGURATION &&
                          message.size() >= CONFIGURATION_HEADER_SIZE && message[3] == CONFIGURATION_VALUES;
  const bool is_reply = device.is_reply_(message) || (has_values && message[1] == device.sequence_);
  const bool is_answer = expects_answer(task) && is_reply;
  const bool is_late = is_reply && !is_answer && device.is_interrupted_;
  if (!is_answer && device.must_repeat_stop_(now))
    device.retry_.reset();  // It may have moved
  const bool is_accepted = type != TYPE_ANSWER || message[2] < ANSWER_ERROR;
  bool is_ignored = false;
  // The answer ends it, but the router may still pass on the move before it
  const Command stop = is_answer && device.must_repeat_stop_(now) ? device.command_ : Command{};
  if (type == TYPE_STATUS) {
    // Not to a command that still waits, but one that was interrupted may be confirmed late
    is_ignored = device.publish_(message, is_late || (is_answer && !device.is_replaced_()));
    if (is_late && device.command_.empty())  // It was confirmed late
      this->finish_late_command_(device);
  } else if (is_late && is_accepted) {
    this->finish_late_command_(device);  // Or a timer would run twice
    device.forget_timed_command_();
    device.request_(Task::TASK_STATUS);
    device.retry_.reset();  // Asks now, as a short timer may soon be over
  } else if (is_answer && task == Task::TASK_COMMAND) {
    if (is_accepted && !device.is_requested_(Task::TASK_COMMAND))  // Not a newer command
      device.forget_timed_command_();
    device.request_(Task::TASK_STATUS);  // This answer does not show what the command did
  } else if (is_answer && task == Task::TASK_STATUS && is_accepted && !device.is_requested_(Task::TASK_COMMAND)) {
    device.command_.clear();  // The values follow in messages of their own
  }
  if (is_ignored && is_answer) {
    device.retry_.mark(now);  // Meanwhile, the others get their turn
    this->exchange_.step = Step::STEP_ANSWER;
    this->exchange_.task = Task::TASK_COMMAND;  // Also if only the status after it showed this
    this->fail_exchange_(now);
  } else if (is_answer) {
#ifdef USE_HOMEMATICIP_SETTINGS
    if (has_values)
      this->receive_settings_(device, message);
#endif
    this->finish_exchange_(is_accepted);
    if (!stop.empty() && device.command_.empty()) {
      // The next command may have to wait, and replaces the stop as soon as it is sent
      device.command_ = stop;
      device.failures_ = 0;
      device.request_(Task::TASK_COMMAND);
      device.retry_.mark(now);
    }
  }
  if (is_answer && task == Task::TASK_COMMAND)
    device.finish_level_(is_accepted);  // Only now, as a waiting level would keep a refusal from the entities
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
  if (type == TYPE_BUTTON && device.button_publisher_ != nullptr) {
    // With the same number, it is the same press, as the answer to it was lost
    if (now - device.press_at_ >= PRESS_REPEAT_MS)
      device.press_count_ = 0;
    device.press_at_ = now;
    const auto recent = std::span(device.presses_).first(device.press_count_);
    if (std::ranges::find(recent, message[1]) == recent.end()) {
      std::copy_backward(device.presses_.begin(), device.presses_.end() - 1, device.presses_.end());
      device.presses_[0] = message[1];
      device.press_count_ = std::min<uint8_t>(device.press_count_ + 1, device.presses_.size());
      device.button_publisher_(message[2] & BUTTON_CHANNEL_MASK, (message[2] & BUTTON_IS_LONG) != 0);
    }
  }
#endif
  if (device.is_unpairing_() && device.way_.router() == nullptr)
    return;  // The reply acknowledged it, and an answer could still be waiting when another device takes the number
  if (type == TYPE_TIME) {
    if (message[2] != TIME_REQUEST || !this->clock_->utcnow().is_valid())
      return;
    device.time_type_ = (message[0] & ANSWER_REQUESTED) != 0 ? IS_REPLY | TYPE_TIME : TYPE_TIME;
    device.time_sequence_ = message[1];
    device.request_(Task::TASK_TIME);
  } else if ((message[0] & ANSWER_REQUESTED) != 0) {
    bool is_waiting = false;
    for (const uint8_t number : device.answers_)
      is_waiting |= number == message[1];
    if (!is_waiting)
      device.answers_.push(message[1]);  // If there are too many, the device sends its message again
    device.request_(Task::TASK_ANSWER);
  }
}

void HomematicIP::finish_late_command_(Device &device) {
  device.unrequest_(Task::TASK_COMMAND);
  if (this->exchange_.device == &device)
    this->exchange_.others &= ~static_cast<uint8_t>(Task::TASK_COMMAND);
  device.finish_level_(true);  // Only called once the command was confirmed
}

void HomematicIP::receive_acknowledgement_(const Device &device, uint32_t now) {
  Exchange &exchange = this->exchange_;
  const Device *const receiver = exchange.router != nullptr ? exchange.router : exchange.device;
  if (exchange.device == nullptr || receiver != &device || exchange.step != Step::STEP_ACKNOWLEDGEMENT)
    return;
  this->last_received_ = now;
  if (is_answer_task(exchange.task)) {
    this->finish_exchange_(true);
  } else if (exchange.router != nullptr) {
    exchange.step = Step::STEP_ROUTER;
    exchange.at = now + PASS_ON_MS;
  } else {
    exchange.step = Step::STEP_ANSWER;
    exchange.at = now + ANSWER_TIMEOUT_MS;
  }
}

void HomematicIP::set_exchange_aside_(uint32_t until) {
  const Exchange &exchange = this->exchange_;
  exchange.device->way_.set_waiting({.router = exchange.router,
                                     .until = until,
                                     .task = exchange.task,
                                     .others = exchange.others,
                                     .step = exchange.step,
                                     .was_busy = exchange.was_busy});
  this->exchange_.device = nullptr;
}

void HomematicIP::resume_exchange_(Device &device) {
  const Waiting waiting = device.way_.waiting();
  device.way_.set_waiting({});
  this->exchange_ = {.device = &device,
                     .router = waiting.router,
                     .at = waiting.until,
                     .task = waiting.task,
                     .others = waiting.others,
                     .step = waiting.step,
                     .was_busy = waiting.was_busy};
}

void HomematicIP::fail_waiting_(uint32_t now) {
  for (Device *device : this->devices_) {
    if (device->way_.is_waiting() && reached(now, device->way_.waiting().until)) {
      this->resume_exchange_(*device);
      this->change_way_(*device, now);
      this->fail_exchange_(now);
    }
  }
}

Device &HomematicIP::release_exchange_(bool repeat) {
  Device &device = *std::exchange(this->exchange_.device, nullptr);
  if (repeat)
    device.request_(this->exchange_.task);
  device.requested_ |= this->exchange_.others;
  return device;
}

void HomematicIP::finish_exchange_(bool accepted) {
  Device &device = this->release_exchange_(false);
  if (this->exchange_.task != Task::TASK_COMMAND)
    this->stop_sent_ = false;  // It is still to come
  const bool is_setting = this->exchange_.task == Task::TASK_SETTING;
#ifdef USE_HOMEMATICIP_SETTINGS
  if (is_setting)
    this->finish_setting_step_(device, accepted);
#endif
  const bool is_link = this->exchange_.task == Task::TASK_LINK;
#ifdef USE_HOMEMATICIP_BUTTON_PUBLISHER
  if (is_link) {
    device.unlinked_buttons_ &= device.unlinked_buttons_ - 1;  // Without the lowest bit. Not again if it was refused.
    device.request_links_();
  }
#endif
  if (device.way_.router() != nullptr)
    device.request_pending_();  // Without a router, the hub does this when it knows the counter
  // Only after everything. A device that replies, but never does what it is told, must not get the command forever.
  if (device.requested_ == 0)
    device.failures_ = 0;
  if (!accepted) {
    this->report_failure_(device, is_setting ? LOG_STR("it refused a setting")
                                  : is_link  ? LOG_STR("it refused to report a button")
                                             : LOG_STR("it refused a request"));
  }
}

#ifdef USE_HOMEMATICIP_SETTINGS
void HomematicIP::finish_setting_step_(Device &device, bool accepted) {
  Setting &setting = *device.sent_setting_;
  const uint8_t last_step = setting.size_ + 1;  // One step starts, one for each byte, and one commits all
  if (accepted && device.setting_step_ < last_step) {
    device.setting_step_++;
  } else {
    device.setting_step_ = 0;
    setting.finish_(device.sent_value_, accepted);
    device.request_(Task::TASK_STATUS);  // It can change the state, as a shutter does not know its position then
  }
  // It was requested as well if someone set the value again that was just stored
  device.unrequest_(Task::TASK_SETTING);
  if (device.pending_setting_() != nullptr)
    device.request_(Task::TASK_SETTING);
}

void HomematicIP::receive_settings_(Device &device, std::span<const uint8_t> message) {
  for (Setting *setting = device.settings_; setting != nullptr; setting = setting->next_) {
    if (setting->channel_ == message[2] && setting->list_ == message[8])
      setting->read_(message.subspan(CONFIGURATION_HEADER_SIZE));
  }
}
#endif

void HomematicIP::fail_exchange_(uint32_t now) {
  Device &device = *this->exchange_.device;
  device.restart_setting_();  // It may have restarted
  if (!device.is_stop_() && this->exchange_.step == Step::STEP_ACKNOWLEDGEMENT)
    device.limit_.add_lost(now);
  // Without an answer or the time, the device asks again
  const bool repeat = !is_answer_task(this->exchange_.task);
  // Not again if a new command replaced it meanwhile, which then gets all attempts
  const bool counts = repeat && !device.is_requested_(Task::TASK_COMMAND);
  if (counts && !device.must_repeat_stop_(now))
    device.failures_ += MAX_SENDS;
  if (!repeat || (counts && device.failures_ < this->max_failures_(device))) {
    this->release_exchange_(repeat);
    return;
  }
  this->give_up_exchange_(now);
}

void HomematicIP::give_up_exchange_(uint32_t now) {
  Device &device = *this->exchange_.device;
  // Contact starts again when the device sends something, or with the next command. The rest is dropped.
  this->exchange_.device = nullptr;
  if (this->exchange_.task == Task::TASK_STATUS)
    device.unrequest_(Task::TASK_STATUS);  // Of its other channels
  device.failures_ = 0;
  // Someone could have recorded its answer, to send it much later
  device.challenge_ = 0;
  if (!device.is_requested_(Task::TASK_ANSWER))  // Else a message came meanwhile
    device.answers_.clear();
  // It acknowledged the last request, but its answer did not come, or showed that nothing had changed
  const bool has_received = this->exchange_.step == Step::STEP_ANSWER;
  if (!has_received && !device.is_requested_(Task::TASK_COMMAND))
    device.way_.set_router(nullptr);
  if (device.has_contact_()) {  // It only ignored a command
    device.requested_ |= this->exchange_.others;
    device.request_pending_();
  }
  if (!device.is_replaced_())
    device.drop_levels_();  // They must not come much later
  if (!has_received)
    device.publish_contact_(false, NAN, now);
  this->report_failure_(
      device, has_received ? LOG_STR("it did not carry out a request") : LOG_STR("no reply, or the channel was busy"));
}

uint8_t HomematicIP::count_routers_(const Device &device) const {
  return std::ranges::count_if(this->devices_,
                               [&device](const Device *router) { return router != &device && router->can_pass_on_(); });
}

uint16_t HomematicIP::max_failures_(const Device &device) const {
  return MAX_FAILURES * MAX_SENDS * (1 + this->count_routers_(device));
}

void HomematicIP::change_way_(Device &device, uint32_t now) {
  const Exchange &exchange = this->exchange_;
  Device *const last = exchange.router;
  if (last == nullptr) {
    device.verified_ = false;  // It may have forgotten the counter
  } else if (exchange.step == Step::STEP_ACKNOWLEDGEMENT && !exchange.was_busy && !device.must_repeat_stop_(now)) {
    last->verified_ = false;  // So may the router, or it is gone. But it may not listen while it looks for a device.
    last->request_(Task::TASK_STATUS);
  }
  // Neither says that the way is a wrong one, or a message just came over another one
  if (exchange.was_busy || exchange.step == Step::STEP_ANSWER || device.way_.router() != last)
    return;
  bool is_next = last == nullptr;
  device.way_.set_router(nullptr);
  for (Device *router : this->devices_) {
    if (is_next && router != &device && router->can_pass_on_()) {
      device.way_.set_router(router);
      return;
    }
    is_next |= router == last;
  }
}

void HomematicIP::report_failure_(Device &device, const LogString *failure) {
  ESP_LOGW(TAG, "Device %" PRIu32 ": %s", this->number_(device), LOG_STR_ARG(failure));
  if (!device.is_replaced_())  // Else the new command is still to come
    device.publish_({}, true);
}

#ifdef USE_HOMEMATICIP_SLEEPING
void HomematicIP::expect_message_(Device &device) {
  if (!device.is_sleeping_ || device.is_unpaired_())
    return;
  this->set_timeout(this->number_(device), MAX_SILENCE_MS, [this, &device]() {
    device.verified_ = false;  // Someone could have recorded a message that did not arrive, to send it much later
    device.publish_contact_(false, NAN, App.get_loop_component_start_time());
    this->report_failure_(device, LOG_STR("no message for 15 minutes that is certain to be new"));
  });
}
#endif

bool HomematicIP::start_exchange_(uint32_t now) {
#ifdef USE_HOMEMATICIP_ROUTER
  for (Device *device : this->devices_) {
    if (!device->can_pass_on_()) {
      device->could_pass_on_ = false;
    } else if (!device->could_pass_on_ && device->ask_missing_.allow(now)) {
      device->could_pass_on_ = true;
      this->ask_missing_();
    }
  }
#endif
  // A stop goes first, but not twice in a row, as an automation may send them all the time
  const bool only_stops = !std::exchange(this->stop_sent_, false) && this->has_stop_(now);
  const size_t count = this->devices_.size();
  const auto after = [count](size_t turn) -> size_t { return turn + 1 < count ? turn + 1 : 0; };
  // They take turns, so that one that does not reply cannot hold up the others for long
  for (size_t i = 0, turn = this->next_device_; i < count; i++, turn = after(turn)) {
    Device *device = this->devices_[turn];
    if (device->is_unpaired_()) {
      if (device->retry_.ready(now) && this->drop_requests_(*device)) {
        this->report_failure_(*device, LOG_STR("command dropped, as it was unpaired"));
        device->retry_.mark(now);  // An automation may send it again each time
      }
      continue;
    }
    if (only_stops && !device->has_stop_(now))
      continue;
    if (!device->take_next_command_(now) && device->limit_.should_log()) {
      ESP_LOGW(TAG, "Device %" PRIu32 ": too many commands, so only the last one is sent now and then",
               this->number_(*device));
    }
    const bool is_stop = device->has_stop_(now);
    if (device->command_.empty())
      device->unrequest_(Task::TASK_COMMAND);  // It was replaced or confirmed late
    device->choose_way_();
    const Task task = device->next_task_();
    if (task == Task::TASK_NONE || (expects_answer(task) && !device->retry_.ready(now)))
      continue;
    // Until the answer to the last message comes, only a newer command replaces it
    if (device->way_.is_waiting() && !is_answer_task(task) && !device->is_requested_(Task::TASK_COMMAND))
      continue;
    // Also until a status shows whether it was carried out. Otherwise it could be repeated much later.
    const bool is_command = !device->command_.empty();
    const uint32_t reserved_ms = (is_stop ? 0 : RESERVED_FOR_STOPS_MS) + (is_command ? 0 : RESERVED_FOR_COMMANDS_MS);
    const bool has_airtime = this->can_request_(reserved_ms) ||
                             (is_answer_task(task) && this->answer_airtime_.used() < RESERVED_FOR_ANSWERS_MS);
    if (!has_airtime || !this->has_counter_()) {
      // The rest would come too late
      device->requested_ &= static_cast<uint8_t>(Task::TASK_SETTING) | static_cast<uint8_t>(Task::TASK_LINK);
      device->request_(Task::TASK_STATUS);
      device->answers_.clear();
      device->restart_setting_();  // The device does not wait that long for the next step
      if (is_command) {
        device->drop_levels_();
        this->report_failure_(
            *device, LOG_STR("command dropped, as the time or a saved counter is missing, or the airtime used up"));
      }
      continue;
    }
    if (!only_stops || turn == this->next_device_)  // A stop does not take the turn of another device
      this->next_device_ = after(turn);
    if (!is_answer_task(task))
      device->drop_waiting_();
    const uint8_t others = std::exchange(device->requested_, 0) & ~static_cast<uint8_t>(task);
    // Making the frame can request the task again
    this->exchange_ = {.device = device,
                       .router = device->way_.router(),
                       .frame = this->make_task_(*device, task),
                       .at = now,
                       .task = task,
                       .others = others};
    this->stop_sent_ = is_stop;
    if (expects_answer(task))
      device->is_interrupted_ = false;  // A reply to the old frame no longer has its sequence number
    return true;
  }
#ifdef USE_HOMEMATICIP_CONTACT_PUBLISHER
  // One at a time, so that a command does not have to wait for all that are gone
  for (Device *device : this->devices_) {
    if (device->contact_publisher_ != nullptr && device->status_check_.allow(now)) {
      device->request_(Task::TASK_STATUS);
      break;
    }
  }
#endif
  return false;
}

bool HomematicIP::has_stop_(uint32_t now) const {
  return std::ranges::any_of(this->devices_, [now](const Device *device) { return device->has_stop_(now); });
}

// Makes way for a stop, but not before the reply to a frame that was just sent, as the two would collide. Stops do not
// interrupt each other, or it takes longer until all of them arrive.
void HomematicIP::interrupt_exchange_(uint32_t now) {
  const Exchange &exchange = this->exchange_;
  if (this->stop_sent_ || is_answer_task(exchange.task) ||
      (exchange.step == Step::STEP_ACKNOWLEDGEMENT && !reached(now, exchange.at)) || !this->has_stop_(now))
    return;
  if (exchange.step == Step::STEP_ROUTER) {  // The router has it, so it can still arrive
    this->set_exchange_aside_(exchange.at + MAX_SEARCH_MS);
    return;
  }
  Device &device = *exchange.device;
  const bool is_replaced = device.is_replaced_();  // By a newer command, such as this stop
  if (expects_answer(exchange.task) && !is_replaced) {
    // The answer may still come, and a command must not run twice
    device.is_interrupted_ = true;
    device.retry_.mark(now);
  }
  device.restart_setting_();
  // Frames without an acknowledgement count, or stops all the time would keep the command of a device that is gone.
  // A missing answer counts as one, so that a device that never answers cannot keep it either. Only reaching the limit
  // is a failure.
  if (!is_replaced)
    device.failures_ += exchange.step == Step::STEP_ANSWER ? 1 : exchange.sends;
  if (is_replaced || device.failures_ < this->max_failures_(device)) {
    this->release_exchange_(true);
    return;
  }
  this->change_way_(device, now);  // As after its last send
  this->give_up_exchange_(now);
}

void HomematicIP::continue_exchange_(uint32_t now) {
  Exchange &exchange = this->exchange_;
  if (now - this->last_received_ < QUIET_MS)
    return;
  if (exchange.device != nullptr)
    this->interrupt_exchange_(now);
  if (exchange.device == nullptr)
    this->fail_waiting_(now);
  if ((exchange.device == nullptr && !this->start_exchange_(now)) || !reached(now, exchange.at))
    return;
  if (exchange.step == Step::STEP_SEND) {
    // If the channel is busy, this counts as a lost frame, but leaves it more time. A stop tries it once more soon.
    const bool is_sent =
        this->send_(exchange.frame, is_answer_task(exchange.task) ? this->answer_airtime_ : this->request_airtime_);
    const bool is_soon = is_sent || (this->stop_sent_ && exchange.sends == 0);
    if (is_sent && exchange.router != nullptr && exchange.task == Task::TASK_COMMAND && !exchange.device->is_stop_())
      exchange.device->way_.mark_command(now);
    exchange.sends++;
    exchange.was_busy |= !is_sent;
    exchange.step = is_sent ? Step::STEP_ACKNOWLEDGEMENT : Step::STEP_BUSY;
    exchange.at = millis() + (is_soon ? ACKNOWLEDGEMENT_TIMEOUT_MS : BUSY_TIMEOUT_MS);
  } else if (exchange.step == Step::STEP_ROUTER) {
    this->set_exchange_aside_(now + MAX_SEARCH_MS);
  } else if (exchange.step != Step::STEP_ANSWER && exchange.sends < MAX_SENDS) {
    // The same frame again, which the device recognizes if only its reply was lost
    exchange.step = Step::STEP_SEND;
    exchange.at = now + random_uint32() % ACKNOWLEDGEMENT_TIMEOUT_MS;
  } else if (exchange.step == Step::STEP_ACKNOWLEDGEMENT && exchange.task == Task::TASK_COMMAND &&
             exchange.device->must_run_once_() && this->count_routers_(*exchange.device) != 0) {
    this->set_exchange_aside_(now + OTHER_WAY_DELAY_MS);  // The device may have it, and send its answer over a router
  } else {
    if (!is_answer_task(exchange.task))
      this->change_way_(*exchange.device, now);
    this->fail_exchange_(now);
  }
}

void HomematicIP::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  this->reserve_counters_();  // Here, as the flash would make replies late
  if (this->pairing_reply_.empty()) {
    this->continue_exchange_(now);
  } else if (reached(now, this->pairing_reply_at_)) {
    this->send_(this->pairing_reply_, this->reply_airtime_);  // If it cannot be sent, the device asks again
    this->pairing_reply_ = {};
  }
  if (this->pairing_.device != nullptr && reached(now, this->pairing_.deadline)) {
    ESP_LOGW(TAG, "Device %" PRIu32 ": not paired in time, check its code and the radio settings",
             this->number_(*this->pairing_.device));
    this->pairing_ = {};
  }
}

}  // namespace esphome::homematicip
