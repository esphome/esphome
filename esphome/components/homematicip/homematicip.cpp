#include "homematicip.h"

#include <algorithm>
#include <cinttypes>
#include <numeric>
#include <utility>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::homematicip {

ESPHOME_LOG_TAG(TAG, "homematicip");

// The first payload byte of network management frames
static constexpr uint8_t PAIRING_REQUEST = 0x10;
static constexpr uint8_t PAIRING_ACCEPT = 0x20;
static constexpr uint8_t PAIRING_CONFIRMATION = 0x30;
static constexpr uint8_t VIA_LABEL_KEY = 2;

// Where the parts of a request start
static constexpr size_t REQUEST_SGTIN = 1;
static constexpr size_t REQUEST_TYPE = 15;
static constexpr size_t REQUEST_NONCE = 24;
static constexpr size_t REQUEST_KEY_PART = 32;
static constexpr size_t REQUEST_SIZE = 40;

// The second payload byte of counter frames; the last counter of the other side follows
static constexpr uint8_t COUNTER_REPLY = 1;
static constexpr uint8_t COUNTER_REQUEST = 3;
static constexpr size_t COUNTER_SIZE = 6;

// The first payload byte of application frames. The second one is a sequence number, the third one an error or flags.
static constexpr uint8_t ANSWER_REQUESTED = 0x80;
static constexpr uint8_t TYPE_MASK = 0x3F;
static constexpr uint8_t TYPE_ANSWER = 2;
static constexpr uint8_t TYPE_STATUS = 5;
static constexpr uint8_t TYPE_COMMAND = 6;
static constexpr uint8_t TYPE_STATUS_REQUEST = 33;
static constexpr uint8_t ANSWER_ERROR = 0x80;
static constexpr uint8_t ANSWER_OK = 0;

// A status goes on with flags, the signal strength and values. A type or channel that all of them share is given once.
static constexpr size_t STATUS_HEADER_SIZE = 4;
static constexpr uint8_t STATUS_IS_ANSWER = 0x20;  // To the message with the same sequence number
static constexpr uint8_t STATUS_FORMAT_MASK = 0x03;
static constexpr uint8_t STATUS_FORMAT_ONE_CHANNEL = 1;
static constexpr uint8_t STATUS_FORMAT_ONE_TYPE = 2;
// Bytes of a value by its type, 0 if not known
static constexpr uint8_t VALUE_SIZES[]{2, 3, 1, 0, 3, 0, 0, 0, 1, 10, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 3};

static constexpr uint32_t REPLY_DELAY_MS = 6;  // Devices expect the reply to a frame 7 to 13 ms after it
static constexpr uint32_t REPLY_WINDOW_MS = 8;
// Leaves the device the time to send what it has to say before the next command
static constexpr uint32_t QUIET_MS = 90;
static constexpr uint32_t PAIRING_DELAY_MS = 170;           // A router repeats a request to be paired in the meantime
static constexpr uint32_t PAIRING_TIME_MS = 5 * 60 * 1000;  // Devices ask for 3 minutes after a press of their button
static constexpr uint32_t ACKNOWLEDGEMENT_TIMEOUT_MS = 150;
static constexpr uint32_t BUSY_TIMEOUT_MS = 500;
static constexpr uint32_t ANSWER_TIMEOUT_MS = 2500;
static constexpr uint8_t MAX_SENDS = 4;
static constexpr uint8_t MAX_FAILURES = 2;

// A frame takes 0.8 ms per byte, with 15 more bytes for preamble, sync word, length and CRC
static constexpr uint32_t FRAME_OVERHEAD = 15;
// The 868 MHz band may be used for 36 s of any hour, also all at once. The last frame may need more than was left.
static constexpr uint32_t MAX_AIRTIME_MS = 35900;
// Many devices, or recorded frames, can cause that many replies. The rest is for commands.
static constexpr uint32_t MAX_REPLY_AIRTIME_MS = 30000;
static constexpr uint32_t AIRTIME_SLOT_MS = 5 * 60 * 1000;

// The counter limit is written to flash once for so many frames. A restart skips the rest of them.
static constexpr uint32_t COUNTER_BLOCK = 50;

static bool reached(uint32_t now, uint32_t time) { return static_cast<int32_t>(now - time) >= 0; }

std::span<const uint8_t> Status::find(uint8_t type, uint8_t channel) const {
  if (this->message.size() <= STATUS_HEADER_SIZE)
    return {};
  const uint8_t format = this->message[2] & STATUS_FORMAT_MASK;
  const bool is_one_type = format == STATUS_FORMAT_ONE_TYPE, is_one_channel = format == STATUS_FORMAT_ONE_CHANNEL;
  size_t i = is_one_type || is_one_channel ? STATUS_HEADER_SIZE + 1 : STATUS_HEADER_SIZE;
  while (i + 1 < this->message.size()) {
    const uint8_t value_type = this->message[is_one_type ? STATUS_HEADER_SIZE : i++];
    const uint8_t value_channel = this->message[is_one_channel ? STATUS_HEADER_SIZE : i++];
    const size_t size = value_type < std::size(VALUE_SIZES) ? VALUE_SIZES[value_type] : 0;
    if (size == 0 || i + size > this->message.size())
      break;
    if (value_type == type && value_channel == channel)
      return this->message.subspan(i, size);
    i += size;
  }
  return {};
}

bool Device::publish_(std::span<const uint8_t> message, bool is_answer) {
  const Status status{message, this->command_, is_answer};
  if (is_answer)
    this->command_.clear();  // Before the entities get it, as they can send another one
  const bool is_ignored = this->status_publisher_ != nullptr && this->status_publisher_(status) && is_answer;
  if (is_ignored && this->command_.empty())
    this->command_ = status.command;
  return is_ignored;
}

void HomematicIP::setup() {
  // With another network key, and so another address, all counters are new
  this->preference_ = global_preferences->make_preference<uint32_t>(fnv1_hash("homematicip") ^ this->address_, true);
  if (this->preference_.load(&this->counter_limit_))
    this->counter_ = this->counter_limit_;
  this->interface_->add_packet_interface_listener(
      [this](const packet_interface::PacketBuffer &data, const packet_interface::PacketMetaData & /*meta_data*/) {
        this->receive_(data.as_span());  // Final validation allows no layers, which would add other parts
      });
  for (Device *device : this->devices_)
    device->request_(Task::TASK_STATUS);
}

void HomematicIP::dump_config() { ESP_LOGCONFIG(TAG, "Homematic IP:\n  Address: 0x%06" PRIX32, this->address_); }

bool HomematicIP::prepare_counter_() {
  if (const ESPTime time = this->clock_->utcnow(); !this->clock_used_ && time.is_valid()) {
    // Far less than one frame is sent per second, so the time is ahead of the counters of a board that this one
    // replaces. The devices then accept its frames without being paired again.
    this->counter_ = std::max(this->counter_, static_cast<uint32_t>(time.timestamp));
    this->clock_used_ = true;
  }
  if (this->counter_ < this->counter_limit_)
    return true;
  if (this->counter_ == 0 ||
      (this->status_has_warning() && !this->save_retry_.allow(App.get_loop_component_start_time())))
    return false;
  // A counter that is used again after a restart would break the encryption, so the limit is saved first
  const uint32_t limit = this->counter_ + COUNTER_BLOCK;
  if (!this->status_comm_result(this->preference_.save(&limit) && this->preference_.sync(),
                                LOG_STR("Cannot save the counter, so nothing is sent")))
    return false;
  this->counter_limit_ = limit;
  return true;
}

static bool is_counter(const Frame &frame, uint8_t kind) {
  const auto payload = frame.payload();
  return frame.content() == Content::CONTENT_COUNTER && payload.size() == COUNTER_SIZE && payload[1] == kind;
}

static bool confirms_pairing(const Frame &frame) {
  return frame.content() == Content::CONTENT_NETWORK_MANAGEMENT && frame.payload()[0] == PAIRING_CONFIRMATION;
}

Frame HomematicIP::make_counter_(Device &device, uint8_t kind, uint32_t last_counter) {
  if (kind == COUNTER_REQUEST)
    device.challenge_ = this->counter_;  // The device replies with its counter and this frame's one
  uint8_t payload[COUNTER_SIZE] = {0, kind};
  put_be32(&payload[2], last_counter);
  return this->seal_(device, Content::CONTENT_COUNTER, payload);
}

Frame HomematicIP::make_task_(Device &device, Task task) {
  if (task == Task::TASK_COUNTER)
    return this->make_counter_(device, COUNTER_REQUEST, device.counter_);
  StaticVector<uint8_t, 8> message;
  if (task == Task::TASK_ANSWER) {
    message = {TYPE_ANSWER, device.answer_sequence_, ANSWER_OK};
  } else if (task == Task::TASK_COMMAND) {
    message = {ANSWER_REQUESTED | TYPE_COMMAND, ++device.sequence_};
    for (const uint8_t byte : device.command_)
      message.push_back(byte);
  } else {
    message = {ANSWER_REQUESTED | TYPE_STATUS_REQUEST, ++device.sequence_, device.channel_};
  }
  return this->seal_(device, Content::CONTENT_APPLICATION, message);
}

Frame HomematicIP::make_reply_(Device &device, const Frame &frame) {
  // After pairing, the device ignores everything else until it knows the counter
  if (confirms_pairing(frame) && this->prepare_counter_())
    return this->make_counter_(device, COUNTER_REQUEST, frame.counter());
  if (is_counter(frame, COUNTER_REQUEST) && this->prepare_counter_())
    return this->make_counter_(device, COUNTER_REPLY, frame.counter());
  return Frame::acknowledgement(frame);
}

void HomematicIP::schedule_reply_(const Frame &frame, uint32_t at) {
  this->reply_ = frame;
  this->reply_at_ = at;
  this->high_freq_.set(true);
}

bool HomematicIP::has_airtime_(uint32_t limit_ms) {
  const uint32_t now = App.get_loop_component_start_time();
  while (now - this->airtime_slot_started_ >= AIRTIME_SLOT_MS) {
    this->airtime_slot_started_ += AIRTIME_SLOT_MS;
    std::shift_right(this->airtime_ms_.begin(), this->airtime_ms_.end(), 1);
    this->airtime_ms_[0] = 0;
  }
  return std::accumulate(this->airtime_ms_.begin(), this->airtime_ms_.end(), 0u) < limit_ms;
}

bool HomematicIP::send_(const Frame &frame) {
  if (!this->has_airtime_(MAX_AIRTIME_MS))
    return false;
  uint8_t buffer[Frame::MAX_SIZE];
  const auto packet = frame.encode(buffer);
  if (!this->interface_->send_to_interface(packet_interface::PacketBuffer(packet.data(), packet.size()), {}))
    return false;
  this->airtime_ms_[0] += ((packet.size() + FRAME_OVERHEAD) * 8 + 9) / 10;
  return true;
}

void HomematicIP::receive_(std::span<const uint8_t> packet) {
  Frame frame;
  if (!frame.decode(packet))
    return;
  const uint32_t now = millis();
  if (!frame.is_acknowledgement() && !frame.is_encrypted()) {
    this->receive_pairing_request_(frame, now);
    return;
  }
  auto *const device = std::ranges::find(this->devices_, frame.source(), &Device::address_);
  if (device == this->devices_.end() || frame.destination() != this->address_)
    return;
  if (frame.is_acknowledgement()) {
    this->receive_acknowledgement_(**device, now);
  } else {
    this->receive_from_device_(**device, frame, now);
  }
}

void HomematicIP::receive_pairing_request_(const Frame &frame, uint32_t now) {
  const auto request = frame.payload();
  if (frame.content() != Content::CONTENT_NETWORK_MANAGEMENT || request.size() < REQUEST_SIZE ||
      request[0] != PAIRING_REQUEST)
    return;
  const auto sgtin = request.subspan(REQUEST_SGTIN, sizeof(Sgtin));
  const uint32_t type = encode_value<uint32_t>(&request[REQUEST_TYPE]);
  if (this->pairing_.device != nullptr && type == this->pairing_.device->type_ &&
      std::ranges::equal(sgtin, this->pairing_.sgtin)) {
    this->accept_pairing_(frame, now);
  } else if (this->request_log_.allow(now)) {
    char sgtin_hex[2 * sizeof(Sgtin) + 1];
    ESP_LOGI(TAG, "Device %s wants to be paired, which needs its code and a model of type %" PRIu32,
             format_hex_to(sgtin_hex, sgtin.data(), sgtin.size()), type);
  }
}

void HomematicIP::pair(uint32_t number, const std::string &code) {
  auto *const device = std::ranges::find(this->devices_, this->address_ + number, &Device::address_);
  // 4 characters, "SG", 24 hexadecimal digits, "DLK" and 32 of them
  Sgtin sgtin;
  Key key;
  if (device == this->devices_.end() || code.size() < 65 ||
      parse_hex(&code[6], 24, sgtin.data(), sizeof(Sgtin)) != 24 ||
      parse_hex(&code[33], 32, key.data(), sizeof(Key)) != 32) {
    ESP_LOGE(TAG, "Device %" PRIu32 " is not in the configuration, or this is not the text of its QR code", number);
    return;
  }
  ESP_LOGI(TAG, "Device %" PRIu32 ": waiting for it to ask to be paired", number);
  this->pairing_ = {.device = *device, .sgtin = sgtin, .key = key, .deadline = millis() + PAIRING_TIME_MS};
}

static Nonce pairing_nonce(const Sgtin &sgtin, std::span<const uint8_t, 4> value) {
  Nonce nonce;
  std::copy(value.begin(), value.end(), std::copy(sgtin.begin() + 3, sgtin.end(), nonce.begin()));
  return nonce;
}

void HomematicIP::accept_pairing_(const Frame &frame, uint32_t now) {
  const Device &device = *this->pairing_.device;
  // From byte 2: nonce, inner integrity code, own part of the one-time key, network key, address, counter, outer code
  std::array<uint8_t, 45> accept{PAIRING_ACCEPT, VIA_LABEL_KEY};
  const auto nonce = std::span(accept).subspan<2, 4>();
  const auto own_part = std::span(accept).subspan<10, 8>();
  const auto key = std::span(accept).subspan<18, 16>();
  // The device will count from the own counter, which is set to the time first. Saving it takes too long for a reply.
  this->clock_used_ = false;
  if (!this->clock_->utcnow().is_valid() || !random_bytes(nonce.data(), nonce.size()) ||
      !random_bytes(own_part.data(), own_part.size()) || !this->prepare_counter_()) {
    ESP_LOGW(TAG, "Cannot pair a device without the time, random numbers and a saved counter");
    return;
  }

  // The network key is encrypted with a one-time key, of which each side made up one half, and then with the label's
  const auto request = frame.payload();
  Key one_time_key;
  std::ranges::copy(own_part, std::copy_n(&request[REQUEST_KEY_PART], 8, one_time_key.begin()));
  std::ranges::copy(this->network_key_, key.begin());
  const Nonce device_nonce = pairing_nonce(this->pairing_.sgtin, request.subspan<REQUEST_NONCE, 4>());
  std::ranges::copy(encrypt(one_time_key, device_nonce, key), &accept[6]);
  // Ahead of what the device used when it was paired before
  this->pairing_.counter = std::max(this->counter_, device.counter_ + 1);
  put_be32(put_be24(&accept[34], device.address_), this->pairing_.counter);
  std::ranges::copy(encrypt(this->pairing_.key, pairing_nonce(this->pairing_.sgtin, nonce), key), &accept[41]);
  this->schedule_reply_(Frame::plain(this->address_, frame.source(), Content::CONTENT_NETWORK_MANAGEMENT, accept),
                        now + PAIRING_DELAY_MS);
}

void HomematicIP::receive_from_device_(Device &device, Frame &frame, uint32_t now) {
  if (!frame.decrypt(this->network_key_))
    return;
  const uint32_t counter = frame.counter();
  if (device.verified_ && counter < device.counter_)
    return;  // Recorded and sent again by someone else
  const bool repeated = device.verified_ && counter == device.counter_;
  this->last_received_ = now;
  // Also to a repeated frame, as the device missed the first reply. One that cannot be sent would use up a counter.
  if (this->has_airtime_(MAX_REPLY_AIRTIME_MS))
    this->schedule_reply_(this->make_reply_(device, frame), now + REPLY_DELAY_MS);
  if (repeated)
    return;

  const auto payload = frame.payload();
  if (confirms_pairing(frame)) {
    // A lower counter is that of a recording from an earlier pairing
    if (this->pairing_.device == &device && counter >= this->pairing_.counter) {
      ESP_LOGI(TAG, "Device %" PRIu32 ": paired", this->number_(device));
      this->pairing_ = {};
    }
    device.failures_ = 0;  // What was requested meanwhile can be sent now
    if (this->exchange_.device == &device)
      this->fail_exchange_();
    device.verified_ = false;
  }
  if (!device.verified_)
    device.request_(Task::TASK_STATUS);  // It may have changed in the meantime
  if (is_counter(frame, COUNTER_REPLY) && encode_value<uint32_t>(&payload[2]) == device.challenge_) {
    device.challenge_ = 0;  // It counts only once
    device.verified_ = true;
    if (this->current_task_(device) == Task::TASK_COUNTER)
      this->finish_exchange_(true);
  }
  if (!device.verified_)
    return;
  device.counter_ = counter;
  if (frame.acknowledges())
    this->receive_acknowledgement_(device, now);
  if (frame.content() == Content::CONTENT_APPLICATION && payload.size() > 2)
    this->receive_application_(device, payload);
}

void HomematicIP::receive_application_(Device &device, std::span<const uint8_t> message) {
  const uint8_t type = message[0] & TYPE_MASK;
  const Task task = this->current_task_(device);
  const bool is_answer = (task == Task::TASK_COMMAND || task == Task::TASK_STATUS) && message[1] == device.sequence_ &&
                         (type == TYPE_ANSWER || (type == TYPE_STATUS && (message[2] & STATUS_IS_ANSWER) != 0));
  bool is_ignored = false;
  if (type == TYPE_STATUS) {
    // Not to a command that still waits
    is_ignored = device.publish_(message, is_answer && !device.is_requested_(Task::TASK_COMMAND));
  } else if (is_answer && task == Task::TASK_COMMAND) {
    device.request_(Task::TASK_STATUS);  // This answer does not show what the command did
  }
  // An ignored command is sent again after the timeout, as the device may be busy
  if (is_answer && !is_ignored)
    this->finish_exchange_(type == TYPE_STATUS || message[2] < ANSWER_ERROR);
  if ((message[0] & ANSWER_REQUESTED) != 0) {
    device.answer_sequence_ = message[1];
    device.request_(Task::TASK_ANSWER);
  }
}

void HomematicIP::receive_acknowledgement_(const Device &device, uint32_t now) {
  Exchange &exchange = this->exchange_;
  if (this->current_task_(device) == Task::TASK_NONE || exchange.step == Step::STEP_ANSWER)
    return;
  this->last_received_ = now;
  if (exchange.task == Task::TASK_ANSWER) {
    this->finish_exchange_(true);
  } else {
    exchange.step = Step::STEP_ANSWER;
    exchange.at = now + ANSWER_TIMEOUT_MS;
  }
}

void HomematicIP::finish_exchange_(bool accepted) {
  Device &device = *std::exchange(this->exchange_.device, nullptr);
  device.requested_ |= this->exchange_.others;
  // Only after everything. A device that replies, but never does what it is told, must not get the command forever.
  if (device.requested_ == 0)
    device.failures_ = 0;
  if (!accepted)
    this->report_failure_(device, LOG_STR_LITERAL("it refused a request"));
}

void HomematicIP::fail_exchange_() {
  Device &device = *std::exchange(this->exchange_.device, nullptr);
  // Without an answer, the device sends its message again
  if (this->exchange_.task != Task::TASK_ANSWER) {
    device.verified_ = false;  // It may have forgotten the counter
    if (++device.failures_ == MAX_FAILURES) {
      // Contact starts again when the device sends something, or with the next command
      device.failures_ = 0;
      this->report_failure_(device, LOG_STR_LITERAL("it does not reply as it should"));
      return;
    }
    device.request_(this->exchange_.task);
  }
  device.requested_ |= this->exchange_.others;
}

void HomematicIP::report_failure_(Device &device, const char *failure) {
  ESP_LOGW(TAG, "Device %" PRIu32 ": %s", this->number_(device), failure);
  if (!device.is_requested_(Task::TASK_COMMAND))  // Which is still to come
    device.publish_({}, true);
}

bool HomematicIP::start_exchange_(uint32_t now) {
  for (size_t i = 0; i < this->devices_.size(); i++) {
    // They take turns, so that one that does not reply cannot hold up the others for long
    Device *device = this->devices_[this->next_device_];
    this->next_device_ = (this->next_device_ + 1) % this->devices_.size();
    const Task task = device->next_task_();
    if (task == Task::TASK_NONE)
      continue;
    const bool is_command = device->is_requested_(Task::TASK_COMMAND);
    // A command needs up to 200 ms for all its tries
    if (!this->has_airtime_(is_command ? MAX_AIRTIME_MS - 200 : MAX_AIRTIME_MS / 2) || !this->prepare_counter_()) {
      device->requested_ = static_cast<uint8_t>(Task::TASK_STATUS);  // The rest would come too late
      if (is_command)
        this->report_failure_(*device, LOG_STR_LITERAL("command dropped without the time, a saved counter or airtime"));
      continue;
    }
    this->exchange_ = {.device = device, .frame = this->make_task_(*device, task), .at = now, .task = task};
    this->exchange_.others = std::exchange(device->requested_, 0) & ~static_cast<uint8_t>(task);
    return true;
  }
  return false;
}

void HomematicIP::continue_exchange_(uint32_t now) {
  Exchange &exchange = this->exchange_;
  if (now - this->last_received_ < QUIET_MS || (exchange.device == nullptr && !this->start_exchange_(now)) ||
      !reached(now, exchange.at))
    return;
  if (exchange.step == Step::STEP_SEND) {
    // If the channel is busy, this counts as a lost frame, but leaves it more time
    const uint32_t timeout = this->send_(exchange.frame) ? ACKNOWLEDGEMENT_TIMEOUT_MS : BUSY_TIMEOUT_MS;
    exchange.sends++;
    exchange.step = Step::STEP_ACKNOWLEDGEMENT;
    exchange.at = millis() + timeout;
  } else if (exchange.step == Step::STEP_ACKNOWLEDGEMENT && exchange.sends < MAX_SENDS) {
    // The same frame again, which the device recognizes if only its reply was lost
    exchange.step = Step::STEP_SEND;
    exchange.at = now + random_uint32() % ACKNOWLEDGEMENT_TIMEOUT_MS;
  } else {
    this->fail_exchange_();
  }
}

void HomematicIP::loop() {
  const uint32_t now = App.get_loop_component_start_time();
  if (this->reply_.has_value()) {
    if (reached(now, this->reply_at_ + REPLY_WINDOW_MS) ||
        (reached(now, this->reply_at_) && this->send_(*this->reply_)))
      this->reply_.reset();
  } else {
    this->continue_exchange_(now);
  }
  if (this->pairing_.device != nullptr && reached(now, this->pairing_.deadline)) {
    ESP_LOGW(TAG, "Device %" PRIu32 ": not paired, check code and radio", this->number_(*this->pairing_.device));
    this->pairing_ = {};
  }
  this->high_freq_.set(this->reply_.has_value() || this->exchange_.device != nullptr);  // Replies are due within ms
}

}  // namespace esphome::homematicip
