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

// The first payload byte of application frames. The second one is a sequence number.
static constexpr uint8_t ANSWER_REQUESTED = 0x80;
static constexpr uint8_t TYPE_MASK = 0x3F;
static constexpr uint8_t TYPE_ANSWER = 2;
static constexpr uint8_t TYPE_STATUS = 5;
static constexpr uint8_t TYPE_COMMAND = 6;
static constexpr uint8_t TYPE_STATUS_REQUEST = 33;
// The third one
static constexpr uint8_t ANSWER_OK = 0;
static constexpr uint8_t ANSWER_ERROR = 0x80;
static constexpr uint8_t COMMAND_SET_LEVEL = 2;
static constexpr uint8_t STATUS_CONFIRMS_COMMAND = 0x20;
static constexpr uint8_t STATUS_FORMAT_MASK = 0x03;
static constexpr uint8_t STATUS_FORMAT_ONE_TYPE = 2;

static constexpr uint8_t VALUE_TYPE_BINARY = 8;
static constexpr uint8_t VALUE_ON_MASK = 0xC0;
static constexpr uint8_t LEVEL_ON = 200;  // In steps of 0.5 %

// Devices expect the reply to a frame 7 to 13 ms after it
static constexpr uint32_t REPLY_DELAY_MS = 6;
static constexpr uint32_t REPLY_WINDOW_MS = 8;
// Leaves the device the time to send what it has to say before the next command
static constexpr uint32_t QUIET_MS = 90;
// A router repeats a request to be paired in the meantime
static constexpr uint32_t PAIRING_DELAY_MS = 170;
// Devices ask for 3 minutes after a press of their button
static constexpr uint32_t PAIRING_TIME_MS = 5 * 60 * 1000;
static constexpr uint32_t ACKNOWLEDGEMENT_TIMEOUT_MS = 150;
static constexpr uint32_t BUSY_TIMEOUT_MS = 500;
static constexpr uint32_t ANSWER_TIMEOUT_MS = 2500;
static constexpr uint8_t MAX_SENDS = 4;
static constexpr uint8_t MAX_FAILURES = 2;

// A frame takes 0.8 ms per byte, with 15 more bytes for preamble, sync word, length and CRC
static constexpr uint32_t FRAME_OVERHEAD = 15;
// The 868 MHz band may be used for 1 % of any hour, that is 36 s, and the last frame may need more than was left. All
// of it can be used at once, as all devices report again after a power failure.
static constexpr uint32_t MAX_AIRTIME_MS = 35900;
// Many devices, or recorded frames, can cause that many replies. The rest is for commands.
static constexpr uint32_t MAX_REPLY_AIRTIME_MS = 30000;
static constexpr uint32_t AIRTIME_SLOT_MS = 5 * 60 * 1000;

// The counter limit is written to flash once for so many frames. A restart skips the rest of them.
static constexpr uint32_t COUNTER_BLOCK = 50;
static constexpr uint32_t SAVE_RETRY_MS = 10000;

static bool reached(uint32_t now, uint32_t time) { return static_cast<int32_t>(now - time) >= 0; }

void Device::set_level(uint8_t level) {
  this->level_ = level;
  this->request_(Task::TASK_LEVEL);
}

void Device::publish_level_(uint8_t level) {
#ifdef USE_HOMEMATICIP_LEVEL_PUBLISHER
  if (this->level_publisher_ != nullptr)
    this->level_publisher_(level);
#endif
}

void HomematicIP::setup() {
  // With another network key, and so another address, all counters are new
  this->preference_ = global_preferences->make_preference<uint32_t>(fnv1_hash("homematicip") ^ this->address_, true);
  if (this->preference_.load(&this->counter_limit_))
    this->counter_ = this->counter_limit_;
  this->interface_->add_packet_interface_listener(
      [this](const packet_interface::PacketBuffer &data, const packet_interface::PacketMetaData & /*meta_data*/) {
        // Final validation allows no layers on the link, and only they build packets from several parts
        if (data.is_contiguous())
          this->receive_(data.as_span());
      });
  for (Device *device : this->devices_)
    device->request_(Task::TASK_STATUS);
}

void HomematicIP::dump_config() { ESP_LOGCONFIG(TAG, "Homematic IP:\n  Address: 0x%06" PRIX32, this->address_); }

bool HomematicIP::prepare_counter_() {
  if (!this->clock_used_) {
    const ESPTime time = this->clock_->utcnow();
    if (time.is_valid()) {
      // Far less than one frame is sent per second, so the time is ahead of the counters of a board that this one
      // replaces. The devices then accept its frames without being paired again.
      this->counter_ = std::max(this->counter_, static_cast<uint32_t>(time.timestamp));
      this->clock_used_ = true;
    }
  }
  if (this->counter_ == 0)
    return false;
  if (this->counter_ < this->counter_limit_)
    return true;
  const uint32_t now = App.get_loop_component_start_time();
  if (this->status_has_warning() && now - this->save_failed_at_ < SAVE_RETRY_MS)
    return false;
  // A counter that is used again after a restart would break the encryption, so the limit is saved first
  const uint32_t limit = this->counter_ + COUNTER_BLOCK;
  if (!this->status_comm_result(this->preference_.save(&limit) && this->preference_.sync(),
                                LOG_STR("Cannot save the counter, so nothing is sent"))) {
    this->save_failed_at_ = now;
    return false;
  }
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

Frame HomematicIP::seal_(const Device &device, Content content, std::span<const uint8_t> payload) {
  return Frame::encrypted(this->address_, device.address_, content, payload, this->counter_++, this->network_key_);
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
  StaticVector<uint8_t, 5> message;
  if (task == Task::TASK_ANSWER) {
    message = {TYPE_ANSWER, device.answer_sequence_, ANSWER_OK};
  } else if (task == Task::TASK_LEVEL) {
    message = {ANSWER_REQUESTED | TYPE_COMMAND, ++device.sequence_, COMMAND_SET_LEVEL,
               static_cast<uint8_t>(device.channel_ + 1), device.level_};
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
  this->reply_due_ = true;
  this->high_freq_.set(true);
}

bool HomematicIP::has_airtime_(uint32_t limit_ms) {
  const uint32_t now = App.get_loop_component_start_time();
  while (now - this->airtime_slot_started_ >= AIRTIME_SLOT_MS) {
    this->airtime_slot_started_ += AIRTIME_SLOT_MS;
    this->airtime_slot_ = (this->airtime_slot_ + 1) % this->airtime_ms_.size();
    this->airtime_ms_[this->airtime_slot_] = 0;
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
  this->airtime_ms_[this->airtime_slot_] += ((packet.size() + FRAME_OVERHEAD) * 8 + 9) / 10;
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
  for (Device *device : this->devices_) {
    // An acknowledgement has the addresses of the acknowledged frame, which this access point sent
    if (frame.is_acknowledgement()) {
      if (frame.source() == this->address_ && frame.destination() == device->address_)
        this->receive_acknowledgement_(*device, now);
    } else if (frame.source() == device->address_ && frame.destination() == this->address_) {
      this->receive_from_device_(*device, frame, now);
    }
  }
}

void HomematicIP::receive_pairing_request_(const Frame &frame, uint32_t now) {
  const auto request = frame.payload();
  if (frame.content() != Content::CONTENT_NETWORK_MANAGEMENT || request.size() < REQUEST_SIZE ||
      request[0] != PAIRING_REQUEST)
    return;
  const auto sgtin = request.subspan(REQUEST_SGTIN, sizeof(Sgtin));
  const uint32_t type = encode_value<uint32_t>(&request[REQUEST_TYPE]);
  char sgtin_hex[2 * sizeof(Sgtin) + 1];
  format_hex_to(sgtin_hex, sgtin.data(), sgtin.size());
  const bool has_code = this->pairing_device_ != nullptr && std::ranges::equal(sgtin, this->pairing_sgtin_);
  if (has_code && type == this->pairing_device_->type_) {
    this->accept_pairing_(frame, now);
  } else if (this->request_log_.allow(now)) {
    ESP_LOGI(TAG, "Device %s of type %" PRIu32 " wants to be paired, which needs %s", sgtin_hex, type,
             has_code ? LOG_STR_LITERAL("another model in the configuration") : LOG_STR_LITERAL("its code"));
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
  this->pairing_device_ = *device;
  this->pairing_sgtin_ = sgtin;
  this->pairing_key_ = key;
  this->pairing_counter_ = UINT32_MAX;
  this->pairing_deadline_ = millis() + PAIRING_TIME_MS;
}

static Nonce pairing_nonce(const Sgtin &sgtin, std::span<const uint8_t, 4> value) {
  Nonce nonce;
  std::copy(value.begin(), value.end(), std::copy(sgtin.begin() + 3, sgtin.end(), nonce.begin()));
  return nonce;
}

void HomematicIP::accept_pairing_(const Frame &frame, uint32_t now) {
  const Device &device = *this->pairing_device_;
  // From byte 2: nonce, inner integrity code, own part of the one-time key, network key, address, counter, outer code
  std::array<uint8_t, 45> accept{PAIRING_ACCEPT, VIA_LABEL_KEY};
  const auto nonce = std::span(accept).subspan<2, 4>();
  const auto own_part = std::span(accept).subspan<10, 8>();
  const auto key = std::span(accept).subspan<18, 16>();
  // The own counter is prepared now, as saving it takes too long when the device waits for a reply. The device will
  // count from it, so it has to catch up with the time.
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
  const Nonce device_nonce = pairing_nonce(this->pairing_sgtin_, request.subspan<REQUEST_NONCE, 4>());
  std::ranges::copy(encrypt(one_time_key, device_nonce, key), &accept[6]);
  // Ahead of what the device used when it was paired before
  this->pairing_counter_ = std::max(this->counter_, device.counter_ + 1);
  put_be32(put_be24(&accept[34], device.address_), this->pairing_counter_);
  std::ranges::copy(encrypt(this->pairing_key_, pairing_nonce(this->pairing_sgtin_, nonce), key), &accept[41]);
  // If it cannot be sent, the device asks again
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
  // A repeated frame is replied to again, as the device missed the first reply. A reply that cannot be sent would use
  // up a counter.
  if (this->has_airtime_(MAX_REPLY_AIRTIME_MS))
    this->schedule_reply_(this->make_reply_(device, frame), now + REPLY_DELAY_MS);
  if (repeated)
    return;

  const auto payload = frame.payload();
  if (confirms_pairing(frame)) {
    // A lower counter is that of a recording from an earlier pairing
    if (this->pairing_device_ == &device && counter >= this->pairing_counter_) {
      ESP_LOGI(TAG, "Device %" PRIu32 ": paired", this->number_(device));
      this->pairing_device_ = nullptr;
      this->pairing_key_ = {};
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

void HomematicIP::receive_application_(Device &device, std::span<const uint8_t> payload) {
  const uint8_t type = payload[0] & TYPE_MASK;
  if (type == TYPE_ANSWER) {
    if (this->exchange_.device == &device && payload[1] == device.sequence_)
      this->finish_exchange_(payload[2] < ANSWER_ERROR);
  } else if (type == TYPE_STATUS) {
    this->receive_status_(device, payload);
  }
  if ((payload[0] & ANSWER_REQUESTED) != 0) {
    device.answer_sequence_ = payload[1];
    device.request_(Task::TASK_ANSWER);
  }
}

// After the sequence number: flags, the signal strength at the device, then values. Each value has a type and a
// channel, and the flags say which of the two is given only once, before all values.
void HomematicIP::receive_status_(Device &device, std::span<const uint8_t> payload) {
  if (payload.size() < 7)
    return;
  // A late confirmation can be that of an earlier command
  if (this->current_task_(device) == Task::TASK_LEVEL && (payload[2] & STATUS_CONFIRMS_COMMAND) != 0 &&
      ((payload[6] & VALUE_ON_MASK) != 0) == (this->exchange_.level != 0))
    this->finish_exchange_(true);
  if ((payload[2] & STATUS_FORMAT_MASK) != STATUS_FORMAT_ONE_TYPE || payload[4] != VALUE_TYPE_BINARY)
    return;
  for (size_t i = 5; i + 1 < payload.size(); i += 2) {
    if (payload[i] != device.channel_)
      continue;
    device.publish_level_((payload[i + 1] & VALUE_ON_MASK) != 0 ? LEVEL_ON : 0);
    if (this->current_task_(device) == Task::TASK_STATUS)
      this->finish_exchange_(true);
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
  // A device that replies to this, but never does what it is told, must not get the command forever
  if (this->exchange_.task != Task::TASK_COUNTER)
    device.failures_ = 0;
  device.requested_ |= this->exchange_.others;
  if (!accepted) {
    ESP_LOGW(TAG, "Device %" PRIu32 ": it refused a request", this->number_(device));
  } else if (this->exchange_.task == Task::TASK_LEVEL) {
    device.publish_level_(this->exchange_.level);  // The device reports its new state only seconds later
  }
}

void HomematicIP::fail_exchange_() {
  Device &device = *std::exchange(this->exchange_.device, nullptr);
  // Without an answer, the device sends its message again
  if (this->exchange_.task != Task::TASK_ANSWER) {
    device.verified_ = false;  // It may have forgotten the counter
    if (++device.failures_ == MAX_FAILURES) {
      // Contact starts again when the device sends something, or with the next command
      ESP_LOGW(TAG, "Device %" PRIu32 ": no reply", this->number_(device));
      device.failures_ = 0;
      return;
    }
    device.request_(this->exchange_.task);
  }
  device.requested_ |= this->exchange_.others;
}

bool HomematicIP::start_exchange_(uint32_t now) {
  for (size_t i = 0; i < this->devices_.size(); i++) {
    // They take turns, so that one that does not reply cannot hold up the others for long
    Device *device = this->devices_[this->next_device_];
    this->next_device_ = (this->next_device_ + 1) % this->devices_.size();
    const Task task = device->next_task_();
    if (task == Task::TASK_NONE)
      continue;
    const bool is_command = (device->requested_ & static_cast<uint8_t>(Task::TASK_LEVEL)) != 0;
    // A command needs up to 200 ms for all its tries
    if (!this->has_airtime_(is_command ? MAX_AIRTIME_MS - 200 : MAX_AIRTIME_MS / 2) || !this->prepare_counter_()) {
      if (is_command) {
        ESP_LOGW(TAG,
                 "Device %" PRIu32
                 ": command dropped, as the time or a saved counter is missing, or the airtime of 1 %% used up",
                 this->number_(*device));
      }
      device->requested_ = static_cast<uint8_t>(Task::TASK_STATUS);  // The rest would come too late
      continue;
    }
    this->exchange_ = {.device = device, .frame = this->make_task_(*device, task), .at = now, .task = task};
    this->exchange_.level = device->level_;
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
  if (this->reply_due_) {
    if (reached(now, this->reply_at_))
      this->reply_due_ = !reached(now, this->reply_at_ + REPLY_WINDOW_MS) && !this->send_(this->reply_);
  } else {
    this->continue_exchange_(now);
  }
  if (this->pairing_device_ != nullptr && reached(now, this->pairing_deadline_)) {
    ESP_LOGW(TAG, "Device %" PRIu32 ": not paired in time, check its code and the radio settings",
             this->number_(*this->pairing_device_));
    this->pairing_device_ = nullptr;
    this->pairing_key_ = {};
  }
  // Replies are due within milliseconds
  this->high_freq_.set(this->reply_due_ || this->exchange_.device != nullptr);
}

}  // namespace esphome::homematicip
