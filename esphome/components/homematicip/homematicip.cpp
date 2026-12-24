#include "homematicip.h"

#include <algorithm>
#include <cinttypes>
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

static constexpr uint8_t LEVEL_OFF = 0;
static constexpr uint8_t LEVEL_ON = 200;  // In steps of 0.5 %
static constexpr uint8_t VALUE_TYPE_BINARY = 8;
static constexpr uint8_t VALUE_ON_MASK = 0xC0;

// The light switch HmIP-BSM and its Bosch twin
static constexpr uint32_t DEVICE_TYPE_HMIP_BSM = 288;
static constexpr uint32_t DEVICE_TYPE_BOSCH_LIGHT_CONTROL = 355;
// This channel reports the relay; commands go to the next one
static constexpr uint8_t CHANNEL_RELAY_STATE = 3;
static constexpr uint8_t CHANNEL_RELAY_COMMAND = 4;

// Devices expect the reply to a frame 7 to 13 ms after it
static constexpr uint32_t REPLY_DELAY_MS = 6;
static constexpr uint32_t REPLY_WINDOW_MS = 8;
// Leaves the device the time to send what it has to say before the next command
static constexpr uint32_t QUIET_MS = 90;
// A router repeats a request to be paired in the meantime
static constexpr uint32_t PAIRING_DELAY_MS = 170;
static constexpr uint32_t ACKNOWLEDGEMENT_TIMEOUT_MS = 150;
static constexpr uint32_t BUSY_TIMEOUT_MS = 500;
static constexpr uint32_t ANSWER_TIMEOUT_MS = 2500;
static constexpr uint8_t MAX_SENDS = 4;
static constexpr uint8_t MAX_FAILURES = 2;

// A frame takes 0.8 ms per byte, with 15 more bytes for preamble, sync word, length and CRC
static constexpr uint32_t FRAME_OVERHEAD = 15;
// The 868 MHz band may be used for 1 % of the time, that is 36 s in an hour: 6 s at once and 30 s regained
static constexpr uint32_t MAX_AIRTIME_MS = 6000;
static constexpr uint32_t AIRTIME_DIVISOR = 120;

// The counter limit is written to flash once for so many frames. A restart skips the rest of them.
static constexpr uint32_t COUNTER_BLOCK = 50;

static bool reached(uint32_t now, uint32_t time) { return static_cast<int32_t>(now - time) >= 0; }

void Device::set_relay(bool on) {
  this->relay_target_ = on;
  this->request_(Task::TASK_RELAY);
}

void Device::publish_relay_(bool on) {
#ifdef USE_SWITCH
  PUBLISH_STATE(this->relay_switch_, on);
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
  for (Device *device : this->devices_) {
    device->request_(Task::TASK_STATUS);
#ifdef USE_SWITCH
    if (device->relay_switch_ != nullptr)
      device->relay_switch_->restore();
#endif
  }
}

void HomematicIP::dump_config() {
  ESP_LOGCONFIG(TAG, "Homematic IP:\n  Address: 0x%06" PRIX32, this->address_);
  for (const Device *device : this->devices_) {
    char sgtin[2 * sizeof(Sgtin) + 1];
    ESP_LOGCONFIG(TAG, "  Device %s, address 0x%06" PRIX32, format_hex_to(sgtin, device->sgtin_), device->address_);
#ifdef USE_SWITCH
    LOG_SWITCH("  ", "Relay", device->relay_switch_);
#endif
  }
}

bool HomematicIP::prepare_counter_() {
  if (!this->clock_used_) {
    const ESPTime now = this->clock_->utcnow();
    if (now.is_valid()) {
      // Far less than one frame is sent per second, so the time is ahead of the counters of a board that this one
      // replaces. The devices then accept its frames without being paired again.
      this->counter_ = std::max(this->counter_, static_cast<uint32_t>(now.timestamp));
      this->clock_used_ = true;
    }
  }
  if (this->counter_ == 0)
    return false;
  if (this->counter_ < this->counter_limit_)
    return true;
  // A counter that is used again after a restart would break the encryption, so the limit is saved first
  const uint32_t limit = this->counter_ + COUNTER_BLOCK;
  if (!this->save_retry_.ready(millis()))
    return false;
  const bool saved = this->preference_.save(&limit) && this->preference_.sync();
  this->status_comm_result(saved, LOG_STR("Cannot save the counter, so nothing is sent"));
  if (saved) {
    this->counter_limit_ = limit;
  } else {
    this->save_retry_.mark(millis());
  }
  return saved;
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

Frame HomematicIP::make_counter_(const Device &device, uint8_t kind, uint32_t last_counter) {
  uint8_t payload[COUNTER_SIZE] = {0, kind};
  put_be32(&payload[2], last_counter);
  return this->seal_(device, Content::CONTENT_COUNTER, payload);
}

// The device replies with its counter and this frame's one
Frame HomematicIP::make_counter_request_(Device &device, uint32_t last_counter) {
  device.challenge_ = this->counter_;
  return this->make_counter_(device, COUNTER_REQUEST, last_counter);
}

Frame HomematicIP::make_task_(Device &device, Task task) {
  if (task == Task::TASK_COUNTER)
    return this->make_counter_request_(device, device.counter_);
  StaticVector<uint8_t, 5> message;
  if (task == Task::TASK_ANSWER) {
    message = {TYPE_ANSWER, device.answer_sequence_, ANSWER_OK};
  } else if (task == Task::TASK_RELAY) {
    message = {ANSWER_REQUESTED | TYPE_COMMAND, ++device.sequence_, COMMAND_SET_LEVEL, CHANNEL_RELAY_COMMAND,
               device.relay_target_ ? LEVEL_ON : LEVEL_OFF};
  } else {
    message = {ANSWER_REQUESTED | TYPE_STATUS_REQUEST, ++device.sequence_, CHANNEL_RELAY_STATE};
  }
  return this->seal_(device, Content::CONTENT_APPLICATION, message);
}

Frame HomematicIP::make_reply_(Device &device, const Frame &frame) {
  // After pairing, the device ignores everything else until it knows the counter
  if (confirms_pairing(frame) && this->prepare_counter_())
    return this->make_counter_request_(device, frame.counter());
  if (is_counter(frame, COUNTER_REQUEST) && this->prepare_counter_())
    return this->make_counter_(device, COUNTER_REPLY, frame.counter());
  return Frame::acknowledgement(frame);
}

bool HomematicIP::send_(const Frame &frame) {
  const uint32_t now = millis();
  this->airtime_ms_ -= std::min(this->airtime_ms_, (now - this->airtime_updated_) / AIRTIME_DIVISOR);
  if (now - this->airtime_updated_ >= AIRTIME_DIVISOR)
    this->airtime_updated_ = now;
  const uint32_t airtime = (frame.size() + FRAME_OVERHEAD) * 8 / 10;
  if (this->airtime_ms_ + airtime > MAX_AIRTIME_MS) {
    if (this->airtime_log_.allow(now)) {
      ESP_LOGW(TAG, "Sending is paused, as the band may be used for only 1 %% of the time");
    }
    return false;
  }
  uint8_t buffer[Frame::MAX_SIZE];
  const auto packet = frame.encode(buffer);
  if (!this->interface_->send_to_interface(packet_interface::PacketBuffer(packet.data(), packet.size()), {}))
    return false;
  this->airtime_ms_ += airtime;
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
  for (Device *device : this->devices_) {
    if (!std::ranges::equal(sgtin, device->sgtin_))
      continue;
    if (!device->pairing_limit_.allow(now))
      return;
    if (type != DEVICE_TYPE_HMIP_BSM && type != DEVICE_TYPE_BOSCH_LIGHT_CONTROL) {
      ESP_LOGW(TAG, "Device %s of type %" PRIu32 " is not supported", sgtin_hex, type);
      return;
    }
    ESP_LOGI(TAG, "Pairing device %s", sgtin_hex);
    this->pairing_device_ = device;
    this->pairing_request_ = frame;
    this->pairing_at_ = now + PAIRING_DELAY_MS;
    return;
  }
  ESP_LOGD(TAG, "Device %s of type %" PRIu32 " wants to be paired, but is not in the configuration", sgtin_hex, type);
}

static Nonce pairing_nonce(const Sgtin &sgtin, std::span<const uint8_t, 4> value) {
  Nonce nonce;
  std::copy(value.begin(), value.end(), std::copy(sgtin.begin() + 3, sgtin.end(), nonce.begin()));
  return nonce;
}

void HomematicIP::accept_pairing_() {
  Device &device = *std::exchange(this->pairing_device_, nullptr);
  const ESPTime time = this->clock_->utcnow();
  // From byte 2: nonce, inner integrity code, own part of the one-time key, network key, address, counter, outer code
  std::array<uint8_t, 45> accept{PAIRING_ACCEPT, VIA_LABEL_KEY};
  const auto nonce = std::span(accept).subspan<2, 4>();
  const auto own_part = std::span(accept).subspan<10, 8>();
  const auto key = std::span(accept).subspan<18, 16>();
  // The own counter is prepared now, as saving it takes too long when the device waits for a reply
  if (!time.is_valid() || !random_bytes(nonce.data(), nonce.size()) ||
      !random_bytes(own_part.data(), own_part.size()) || !this->prepare_counter_()) {
    ESP_LOGW(TAG, "Cannot pair a device without the time, random numbers and a saved counter");
    return;
  }

  // The network key is encrypted with a one-time key, of which each side made up one half, and then with the label's
  const auto request = this->pairing_request_.payload();
  Key one_time_key;
  std::ranges::copy(own_part, std::copy_n(&request[REQUEST_KEY_PART], 8, one_time_key.begin()));
  std::ranges::copy(this->network_key_, key.begin());
  const Nonce device_nonce = pairing_nonce(device.sgtin_, request.subspan<REQUEST_NONCE, 4>());
  std::ranges::copy(encrypt(one_time_key, device_nonce, key), &accept[6]);
  // The device counts from here on. Like for the own counter, the time is ahead of what it used when paired before.
  put_be32(put_be24(&accept[34], device.address_),
           std::max(static_cast<uint32_t>(time.timestamp), device.counter_ + 1));
  std::ranges::copy(encrypt(device.label_key_, pairing_nonce(device.sgtin_, nonce), key), &accept[41]);
  // If the channel is busy, the device asks again
  this->send_(
      Frame::plain(this->address_, this->pairing_request_.source(), Content::CONTENT_NETWORK_MANAGEMENT, accept));
}

void HomematicIP::receive_from_device_(Device &device, Frame &frame, uint32_t now) {
  if (!frame.decrypt(this->network_key_)) {
    if (this->key_log_.allow(now)) {
      ESP_LOGW(TAG, "Frame from 0x%06" PRIX32 " does not match the network key", device.address_);
    }
    return;
  }
  const uint32_t counter = frame.counter();
  if (device.verified_ && counter < device.counter_)
    return;  // Recorded and sent again by someone else
  const bool repeated = device.verified_ && counter == device.counter_;
  this->last_received_ = now;
  // A repeated frame is replied to again, as the device missed the first reply
  this->reply_ = this->make_reply_(device, frame);
  this->reply_at_ = now + REPLY_DELAY_MS;
  this->reply_due_ = true;
  this->high_freq_.set(true);
  if (repeated)
    return;

  const auto payload = frame.payload();
  if (confirms_pairing(frame)) {
    ESP_LOGI(TAG, "Paired device 0x%06" PRIX32, device.address_);
    if (this->exchange_.device == &device)
      this->fail_exchange_();
    device.verified_ = false;
  } else if (is_counter(frame, COUNTER_REPLY) && encode_value<uint32_t>(&payload[2]) == device.challenge_) {
    device.challenge_ = 0;  // It counts only once
    device.verified_ = true;
    if (this->current_task_(device) == Task::TASK_COUNTER)
      this->finish_exchange_(true);
  }
  if (!device.verified_) {
    device.request_(Task::TASK_STATUS);  // It may have been switched in the meantime
    return;
  }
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
  } else {
    ESP_LOGV(TAG, "0x%06" PRIX32 ": unknown message type %u", device.address_, type);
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
  if (this->current_task_(device) == Task::TASK_RELAY && (payload[2] & STATUS_CONFIRMS_COMMAND) != 0 &&
      ((payload[6] & VALUE_ON_MASK) != 0) == this->exchange_.relay)
    this->finish_exchange_(true);
  if ((payload[2] & STATUS_FORMAT_MASK) != STATUS_FORMAT_ONE_TYPE || payload[4] != VALUE_TYPE_BINARY) {
    ESP_LOGV(TAG, "0x%06" PRIX32 ": status without the relay", device.address_);
    return;
  }
  for (size_t i = 5; i + 1 < payload.size(); i += 2) {
    if (payload[i] != CHANNEL_RELAY_STATE)
      continue;
    device.publish_relay_((payload[i + 1] & VALUE_ON_MASK) != 0);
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
  device.failures_ = 0;
  if (!accepted) {
    ESP_LOGW(TAG, "0x%06" PRIX32 ": the device refused a command", device.address_);
  } else if (this->exchange_.task == Task::TASK_RELAY) {
    device.publish_relay_(this->exchange_.relay);  // The device reports its new state only seconds later
  }
}

void HomematicIP::fail_exchange_() {
  Device &device = *std::exchange(this->exchange_.device, nullptr);
  if (this->exchange_.task == Task::TASK_ANSWER)
    return;  // The device sends its message again
  if (this->exchange_.task != Task::TASK_COUNTER)
    device.request_(this->exchange_.task);
  device.verified_ = false;  // It may have forgotten the counter
  if (++device.failures_ < MAX_FAILURES)
    return;
  ESP_LOGW(TAG, "0x%06" PRIX32 ": no reply", device.address_);
  // Contact starts again when the device sends something, or with the next command
  device.failures_ = 0;
  device.requested_ = 0;
}

bool HomematicIP::start_exchange_(uint32_t now) {
  for (Device *device : this->devices_) {
    const Task task = device->next_task_();
    if (task == Task::TASK_NONE)
      continue;
    if (!this->prepare_counter_()) {
      if (device->is_requested_(Task::TASK_RELAY)) {
        // It would be switched at some later time
        ESP_LOGW(TAG, "0x%06" PRIX32 ": not switched, as the time or a saved counter is missing", device->address_);
        device->withdraw_(Task::TASK_RELAY);
      }
      continue;
    }
    device->withdraw_(task);
    this->exchange_ = {.device = device, .frame = this->make_task_(*device, task), .at = now, .task = task};
    this->exchange_.relay = device->relay_target_;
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
  } else if (this->pairing_device_ != nullptr) {
    if (reached(now, this->pairing_at_))
      this->accept_pairing_();
  } else {
    this->continue_exchange_(now);
  }
  // Replies are due within milliseconds
  this->high_freq_.set(this->reply_due_ || this->pairing_device_ != nullptr || this->exchange_.device != nullptr);
}

}  // namespace esphome::homematicip
