#pragma once

#ifdef USE_HOST
#include "common.h"

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

#include "esphome/components/homematicip/homematicip.h"
#include "esphome/components/host/preferences.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::homematicip::testing {

// Made up
static constexpr Key LABEL_KEY{0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                               0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
static const char *const QR_CODE = "XX01SG3014F711A000000000000001DLK00112233445566778899AABBCCDDEEFF";
static constexpr Sgtin SGTIN{0x30, 0x14, 0xF7, 0x11, 0xA0, 0, 0, 0, 0, 0, 0, 1};
// Another device
static constexpr Key LABEL_KEY_2{0xFF, 0xEE, 0xDD, 0xCC, 0xBB, 0xAA, 0x99, 0x88,
                                 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00};
static const char *const QR_CODE_2 = "XX01SG3014F711A000000000000002DLKFFEEDDCCBBAA99887766554433221100";
static constexpr Sgtin SGTIN_2{0x30, 0x14, 0xF7, 0x11, 0xA0, 0, 0, 0, 0, 0, 0, 2};
static constexpr uint32_t DEVICE_2 = ACCESS_POINT + 255;
static constexpr uint32_t DEVICE_3 = ACCESS_POINT + 2;
static constexpr uint32_t UNPAIRED_ADDRESS = 0x1ED165;

/// A frame that also acknowledges the one before it.
struct AcknowledgingFrame : public Frame {
  explicit AcknowledgingFrame(const Frame &frame) : Frame(frame) { this->data_[1] |= FLAG_ACKNOWLEDGES; }
};

/// As a device sends it again.
struct RepeatedFrame : public Frame {
  explicit RepeatedFrame(const Frame &frame) : Frame(frame) { this->data_[1] &= ~FLAG_ACKNOWLEDGES; }
};

/// Also reads frames to a router, and makes those that come from one.
struct RoutedFrame : public Frame {
  RoutedFrame() = default;
  RoutedFrame(uint32_t router, uint32_t destination, uint32_t origin, Content content, const Bytes &payload,
              uint32_t counter, const Key &key)
      : Frame(0x10 | static_cast<uint8_t>(content), router, origin, destination, payload) {
    this->data_[1] |= FLAG_FORWARDED;
    put_be32(&this->data_[COUNTER_OFFSET], counter);
    const auto data = std::span(this->data_).first(this->size_).subspan(SECURED_HEADER_SIZE);
    std::ranges::copy(encrypt(key, std::span(this->data_).first<MIC_OFFSET>(), data), &this->data_[MIC_OFFSET]);
  }
  explicit RoutedFrame(const Bytes &packet) { this->decode(packet); }  // False if it is for a router
  bool is_to_router() const { return !this->is_acknowledgement() && (this->data_[1] & ROUTING_MASK) == FLAG_ROUTED; }
  bool is_forwarded() const { return this->is_forwarded_(); }
  uint32_t final_destination() const { return this->address_(this->header_size_() - ADDRESS_SIZE); }
};

struct Radio;

/// Behaves like the devices whose radio traffic was recorded, with their reply times. The first byte of a message is
/// 2 for an answer, 5 for a status, 6 for a command and 33 for a status request, plus 0x80 if it has to be answered.
/// The second one is its number.
struct FakeDevice {
  FakeDevice(Radio &radio, uint32_t type) : radio(radio), type(type) {}
  virtual ~FakeDevice() = default;
  /// The flags and values of a status, without its number. If empty, the device only confirms the request.
  virtual Bytes status() = 0;
  /// The one that it sends when this channel is asked for.
  virtual Bytes channel_status(uint8_t channel) {
    EXPECT_EQ(channel, this->state_channel);
    return this->status();
  }
  /// Carries out a command. Returns the flags and values of the answer.
  virtual Bytes command(const Bytes &command) = 0;
  /// What it does by itself as time goes by.
  virtual void act(uint32_t now) {}
  /// Sends a status by itself, of type 0x85 if it wants an answer.
  void report(Bytes status, uint8_t type = 0x05, uint32_t at = 0) {
    status.insert(status.begin(), {type, this->sequence++});
    this->send(Content::CONTENT_APPLICATION, status, at);
  }
  void report_status(uint8_t type = 0x05) { this->report(this->status(), type); }
  /// Whether it and the hub hear each other.
  void set_reach(bool is_near) { this->hears_access_point = this->is_heard = is_near; }
  /// Changes its memory, or reads it. The values count only after the last step.
  void configure(const Bytes &message, uint32_t now);
  /// As recorded: it asks to be paired again a few seconds later.
  void unpair(const Frame &frame, uint32_t now);
  /// Looks for routers, as some devices do every 10 minutes.
  void look_for_routers(const Key &key);
  /// A two-byte value in its memory, high byte first.
  uint16_t stored_value(uint8_t channel, uint8_t list, uint8_t index) {
    return this->memory[{channel, list, index}] << 8 | this->memory[{channel, list, uint8_t(index + 1)}];
  }
  /// The channel of the button, plus 0x40 for a long press.
  void press(uint8_t button) { this->send(Content::CONTENT_APPLICATION, {0x88, this->sequence++, button, 1}, 0); }
  virtual void receive(const Bytes &packet, uint32_t now);
  /// Answers a command or a status request.
  void carry_out(const Bytes &payload, uint32_t now);
  void loop(uint32_t now);
  void request_pairing();
  /// Asks for the counter of the access point.
  void request_counter() { this->send(Content::CONTENT_COUNTER, {0, 3, 0, 0, 0, 0}, 0); }
  void send(Content content, const Bytes &payload, uint32_t at);
  // As after a reset by hand
  void forget() {
    this->paired = this->knows_counter = this->is_ready = false;
    this->unanswered.clear();
    this->held_back.clear();
    this->address = UNPAIRED_ADDRESS;
    this->send_again = 0;
  }
  /// Acknowledges a message and answers it in the same frame.
  void answer(const Bytes &message, uint32_t now, Content content = Content::CONTENT_APPLICATION);

  Radio &radio;
  Key label_key{LABEL_KEY};
  Sgtin sgtin{SGTIN};
  Key network_key{};
  uint32_t address{UNPAIRED_ADDRESS};
  uint32_t access_point{0};
  uint32_t counter{0};
  uint32_t other_counter{0};
  uint32_t next_request{0};
  uint32_t send_again{0};
  uint32_t type;
  uint8_t version{1};  // The first number, plus 0x80 for a test version
  uint8_t mode{0};     // How it can be reached. 4 if it only listens after its own messages.
  uint8_t state_channel{3};
  uint8_t sequence{1};
  bool paired{false};
  bool knows_counter{false};
  bool is_ready{false};  // To be unpaired
  bool refuses{false};
  /// Answers commands without its new state
  bool only_confirms{false};
  /// Acknowledges commands and status requests, but nothing follows
  bool only_acknowledges{false};
  uint8_t last_number{0};
  // Whether this device and the access point reach each other. If not, only the others hear it.
  bool hears_access_point{true};
  bool is_heard{true};
  /// The router that passed on the last message
  uint32_t via{0};
  std::map<uint32_t, uint32_t> router_counters;
  int tries{0};
  int commands{0};
  int counter_requests{0};
  int repeated{0};
  Bytes counter_reply;
  std::vector<uint8_t> answers;
  /// As recorded: only acknowledges commands while its last message that needs an answer has none. After 13.2 s, it
  /// sends this message once more and then goes on without an answer. The next message makes it carry them out.
  bool holds_back{false};
  Bytes unanswered;
  uint32_t unanswered_at{0};
  std::vector<Bytes> held_back;
  std::vector<Bytes> time_replies;
  /// By channel, list and index
  std::map<std::array<uint8_t, 3>, uint8_t> memory;
  std::map<std::array<uint8_t, 3>, uint8_t> not_stored;
  uint8_t list{0};
  bool is_configured{false};
  int stored{0};
  int reads{0};
  uint8_t read_answer{0x0B};  // Its kind
  /// Does not answer this step
  uint8_t deaf_to{0};
  uint8_t last_kind{0};
  std::vector<uint8_t> links;
  Frame last;
};

/// The channel between the access point and the switch. Frames take their time, collide and get lost.
struct Radio : public packet_interface::PacketInterface {
  Radio() : PacketInterface(Frame::MAX_SIZE) {}
  bool send_to_interface(const packet_interface::PacketBuffer &data,
                         const packet_interface::PacketMetaData & /*meta_data*/) override {
    this->now = millis();  // The hub waits before it replies
    if (this->jammed || this->is_busy())
      return false;
    Bytes packet(data.size());
    data.copy_to(packet.data(), packet.size());
    this->sent.push_back(packet);
    this->sent_at.push_back(this->now);
    this->transmit(true, packet);
    return true;
  }
  // Also after weeks, and when the milliseconds overflow
  bool is_over(uint32_t end) const { return static_cast<int32_t>(this->now - end) >= 0; }
  bool is_busy() const {
    return std::ranges::any_of(this->on_air, [this](const OnAir &frame) { return !this->is_over(frame.end); });
  }
  void transmit(bool from_access_point, const Bytes &packet) {
    const bool collision = this->is_busy();
    if (collision) {
      for (auto &frame : this->on_air)
        frame.lost = true;
    }
    const uint32_t end = this->now + airtime_us(packet.size()) / 1000 + 1;
    int &lose = from_access_point ? this->lose_from_access_point : this->lose_from_device;
    const bool lost = collision || lose > 0 || std::uniform_real_distribution<>(0, 1)(this->random) < this->loss;
    lose -= lose > 0;
    this->on_air.push_back({end, packet, from_access_point, lost});
  }
  void step() {
    // A device cannot send two frames at once, so its next one waits
    const auto source = [](const Bytes &packet) { return RoutedFrame(packet).source(); };
    const auto is_sending = [&](uint32_t from) {
      return std::ranges::any_of(
          this->on_air, [&](const OnAir &frame) { return !this->is_over(frame.end) && source(frame.packet) == from; });
    };
    for (size_t i = 0; i < this->waiting.size();) {
      const bool has_to_wait =
          this->is_polite && this->is_busy() && !RoutedFrame(this->waiting[i].second).is_acknowledgement();
      if (this->waiting[i].first <= this->now && !has_to_wait && !is_sending(source(this->waiting[i].second))) {
        this->transmit(false, this->waiting[i].second);
        this->waiting.erase(this->waiting.begin() + i);
      } else {
        i++;
      }
    }
    while (!this->on_air.empty() && this->is_over(this->on_air.front().end)) {
      const auto frame = this->on_air.front();
      this->on_air.pop_front();
      if (frame.lost)
        continue;
      bool is_heard = !frame.from_access_point;
      for (FakeDevice *device : this->devices) {
        const bool is_sender = !frame.from_access_point && device->address == source(frame.packet);
        if (is_sender) {
          is_heard = device->is_heard;
        } else if (frame.from_access_point ? device->hears_access_point : this->has_router) {
          device->receive(frame.packet, this->now);
        }
      }
      if (is_heard) {
        this->on_receive_from_interface_(packet_interface::PacketBuffer(frame.packet), {.rssi = this->rssi});
      }
    }
  }

  void forget_listeners() {
    std::destroy_at(&this->callback_);
    std::construct_at(&this->callback_);
  }

  struct OnAir {
    uint32_t end;
    Bytes packet;
    bool from_access_point;
    bool lost;
  };
  std::vector<FakeDevice *> devices;
  bool has_router{false};  // Then the devices also hear each other
  std::deque<OnAir> on_air;
  std::vector<std::pair<uint32_t, Bytes>> waiting;
  /// The airtime of all that the hub sent
  uint32_t sent_us() const {
    return std::accumulate(this->sent.begin(), this->sent.end(), 0u,
                           [](uint32_t sum, const Bytes &packet) { return sum + airtime_us(packet.size()); });
  }
  std::vector<Bytes> sent;
  std::vector<uint32_t> sent_at;
  bool jammed{false};
  bool is_polite{false};  // The devices wait until the channel is free
  // How many of the next frames in each direction are lost
  int lose_from_access_point{0};
  int lose_from_device{0};
  std::mt19937 random{1};  // NOLINT(cert-msc32-c,cert-msc51-cpp,bugprone-random-generator-seed) reproducible
  double loss{0};
  float rssi{-60};
  uint32_t now{0};
};

inline void FakeDevice::send(Content content, const Bytes &payload, uint32_t at) {
  this->last =
      Frame::encrypted(this->address, this->access_point, content, payload, this->counter++, this->network_key);
  this->tries = this->via != 0 ? 3 : 1;
  this->send_again = std::max(at, this->radio.now) + 150;
  if (this->holds_back && content == Content::CONTENT_APPLICATION && (payload[0] & 0x80) != 0) {
    this->unanswered = payload;
    this->unanswered_at = this->radio.now;
  }
  this->radio.waiting.emplace_back(at, to_packet(this->last));
}

inline void FakeDevice::look_for_routers(const Key &key) {
  const Bytes payload{0x88, 0};
  this->radio.waiting.emplace_back(
      0, to_packet(Frame::encrypted(this->address, 0xF00001, static_cast<Content>(2), payload, this->counter++, key)));
}

inline void FakeDevice::answer(const Bytes &message, uint32_t now, Content content) {
  if (this->via != 0) {  // The router got an acknowledgement, and the answer is for the access point
    this->send(content, message, now + 60);
    return;
  }
  this->send(content, message, now + 10);
  this->last = AcknowledgingFrame(this->last);
  this->radio.waiting.back().second = to_packet(this->last);
}

inline void FakeDevice::configure(const Bytes &message, uint32_t now) {
  const uint8_t channel = message[2], kind = this->last_kind = message[3];
  if (kind == this->deaf_to)
    return;
  if (kind == 5) {
    ASSERT_EQ(Bytes(message.begin() + 4, message.begin() + 8), (Bytes{0, 0, 0, 0}));
    ASSERT_EQ(message.size(), 10u);
    this->list = message[8];
    this->not_stored.clear();
    this->is_configured = true;
  } else if (kind == 8) {
    ASSERT_EQ(message.size(), 6u);
    ASSERT_TRUE(this->is_configured);
    this->not_stored[{channel, this->list, message[4]}] = message[5];
  } else if (kind == 4) {
    if (!this->refuses) {
      ASSERT_EQ(message, (Bytes{0xC1, message[1], channel, 4, 0, 0, 0, 0, message[8], 0}));
      this->reads++;
      Bytes reply{0x01, message[1], channel, this->read_answer, 0, 0, 0, 0, message[8], 0xFF};
      for (const auto &[address, value] : this->memory) {
        if (address[0] == channel && address[1] == message[8])
          reply.insert(reply.end(), {address[2], value});
      }
      this->send(Content::CONTENT_APPLICATION, reply, now + 60);
      return;
    }
  } else {
    ASSERT_EQ(message, (Bytes{0xC1, message[1], channel, 6}));
    ASSERT_TRUE(this->is_configured);
    this->is_configured = false;
    this->stored++;
    for (const auto &[address, value] : this->not_stored)
      this->memory[address] = value;
  }
  this->send(Content::CONTENT_APPLICATION, {0x02, message[1], uint8_t(this->refuses ? 0x81 : 0)}, now + 60);
}

inline void FakeDevice::unpair(const Frame &frame, uint32_t now) {
  const uint8_t kind = frame.payload()[0];
  if (kind == 0xF0) {
    this->is_ready = true;
    this->answer({0xF1}, now, Content::CONTENT_NETWORK_MANAGEMENT);
    return;
  }
  ASSERT_EQ(kind, 0xF2);
  ASSERT_TRUE(this->is_ready);
  this->radio.waiting.emplace_back(now + 10, to_packet(Frame::acknowledgement(frame)));
  this->forget();
  this->next_request = now + 3500;
}

inline void FakeDevice::request_pairing() {
  Bytes payload{0x10};
  payload.insert(payload.end(), this->sgtin.begin(), this->sgtin.end());
  payload.insert(payload.end(), {0, 1, 0, 0, uint8_t(this->type >> 8), uint8_t(this->type)});
  payload.insert(payload.end(),
                 {this->version, 22, 8, this->mode, 3, 0xEA, 2, 23, 0, 9, 9, 9, 9, 1, 2, 3, 4, 5, 6, 7, 8});
  this->radio.waiting.emplace_back(
      0, to_packet(Frame::plain(this->address, 0xF00003, Content::CONTENT_NETWORK_MANAGEMENT, payload)));
}

inline void FakeDevice::loop(uint32_t now) {
  if (!this->paired) {
    if (this->next_request != 0 && now >= this->next_request) {
      this->next_request = now + 10000;
      this->request_pairing();
    }
    return;
  }
  this->act(now);
  if (!this->unanswered.empty() && now - this->unanswered_at >= 13200) {
    this->send(Content::CONTENT_APPLICATION, Bytes(this->unanswered), 0);
    this->unanswered.clear();
  }
  if (this->send_again != 0 && now >= this->send_again) {
    this->last = RepeatedFrame(this->last);
    this->send_again = now + 150 + this->radio.random() % 100;
    if (this->radio.has_router) {
      // As recorded, it tries it three times, or once after a message from a router. Then over a router and directly in
      // turns, until it gives up.
      static constexpr uint32_t PAUSES_MS[] = {325, 135, 885, 135, 885, 135};
      if (this->tries > 2) {
        const uint32_t router = this->tries % 2 == 0 ? 0 : this->via != 0 ? this->via : 0xE00002;
        Frame plain = this->last;
        plain.decrypt(this->network_key);
        const Bytes payload(plain.payload().begin(), plain.payload().end());
        this->last = Frame::encrypted(this->address, this->access_point, plain.content(), payload, this->counter++,
                                      this->network_key, router);
      }
      this->send_again = this->tries < 7 ? now + PAUSES_MS[this->tries - 1] + this->radio.random() % 50 : 0;
      this->tries++;
    }
    this->radio.waiting.emplace_back(now, to_packet(this->last));
  }
}

inline void FakeDevice::receive(const Bytes &packet, uint32_t now) {
  RoutedFrame frame(packet);
  if (frame.destination() != this->address || frame.is_to_router())
    return;
  if (frame.is_acknowledgement()) {
    if (frame.source() == this->access_point || this->radio.has_router)
      this->send_again = 0;
    return;
  }
  if (!frame.is_encrypted()) {
    const auto payload = frame.payload();
    ASSERT_EQ(payload.size(), 45u);
    ASSERT_EQ(payload[0], 0x20);
    ASSERT_EQ(payload[1], 2);
    // Undo both encryptions. Encrypting twice with the same nonce gives the data back.
    const auto nonce = [this](std::span<const uint8_t> value) {
      Nonce result;
      std::copy_n(value.begin(), 4, std::copy(this->sgtin.begin() + 3, this->sgtin.end(), result.begin()));
      return result;
    };
    Key key;
    std::copy_n(&payload[18], key.size(), key.begin());
    encrypt(this->label_key, nonce(payload.subspan(2)), key);
    Key check = key;
    if (!std::ranges::equal(encrypt(this->label_key, nonce(payload.subspan(2)), check), payload.subspan(41)))
      return;  // The access point does not know the key on the label
    Key one_time_key{1, 2, 3, 4, 5, 6, 7, 8};
    std::copy_n(&payload[10], 8, &one_time_key[8]);
    const Bytes own_nonce{0xEA, 2, 23, 0};
    encrypt(one_time_key, nonce(own_nonce), key);
    check = key;
    ASSERT_TRUE(std::ranges::equal(encrypt(one_time_key, nonce(own_nonce), check), payload.subspan(6, 4)));
    this->network_key = key;
    this->access_point = frame.source();
    this->paired = true;
    this->radio.waiting.emplace_back(now + 10, to_packet(Frame::acknowledgement(frame)));
    this->address = encode_uint24(payload[34], payload[35], payload[36]);
    this->counter = encode_uint32(payload[37], payload[38], payload[39], payload[40]);
    this->send(Content::CONTENT_NETWORK_MANAGEMENT, {0x30}, now + 150);
    return;
  }
  if (!this->paired || !frame.decrypt(this->network_key) || frame.origin() != this->access_point)
    return;
  this->via = frame.is_forwarded() ? frame.source() : 0;
  const Bytes payload(frame.payload().begin(), frame.payload().end());
  if (frame.content() == Content::CONTENT_COUNTER) {
    this->send_again = 0;
    this->other_counter = frame.counter();
    this->knows_counter = true;
    ASSERT_EQ(payload[0], 0);
    if (payload[1] == 1) {  // The reply to a request of its own
      EXPECT_EQ(encode_value<uint32_t>(&payload[2]), this->last.counter());
      return;
    }
    ASSERT_EQ(payload[1], 3);
    this->counter_requests++;
    Bytes reply{0, 1, 0, 0, 0, 0};
    put_be32(&reply[2], frame.counter());
    this->send(Content::CONTENT_COUNTER, reply, now + 10);
    this->counter_reply = to_packet(this->last);
    return;
  }
  uint32_t &other_counter = this->via != 0 ? this->router_counters[this->via] : this->other_counter;
  if ((this->via == 0 && !this->knows_counter) || frame.counter() < other_counter)
    return;
  const bool is_repeated = frame.counter() == other_counter;
  this->repeated += is_repeated;
  other_counter = frame.counter();
  if (frame.content() == Content::CONTENT_NETWORK_MANAGEMENT) {
    // Else it would send its message again instead of listening
    EXPECT_TRUE(frame.acknowledges());
    this->send_again = 0;
    this->unpair(frame, now);
    return;
  }
  const uint8_t number = this->last_number = payload[1];
  const bool is_command = payload[0] == 0x86, is_status_request = payload[0] == 0xA1;
  this->commands += is_command && !is_repeated;
  if (!is_repeated && !this->unanswered.empty() && payload[0] == 0x02 && number == this->unanswered[1])
    this->unanswered.clear();
  const bool is_held_back = !this->unanswered.empty() && (is_command || is_status_request);
  if (!is_repeated && this->unanswered.empty()) {
    for (const Bytes &message : std::exchange(this->held_back, {}))
      this->carry_out(message, now);
  }
  const bool only_acknowledged =
      is_repeated || is_held_back || this->only_acknowledges || this->refuses || !(is_command || is_status_request);
  if (only_acknowledged || this->via != 0)
    this->radio.waiting.emplace_back(now + 10, to_packet(Frame::acknowledgement(frame)));
  if (only_acknowledged) {
    if (is_repeated || this->only_acknowledges)
      return;
    if (is_held_back) {
      this->held_back.push_back(payload);
      return;
    }
    if (is_command || is_status_request) {
      this->send(Content::CONTENT_APPLICATION, {0x02, number, 0x81}, now + 60);
    } else if (payload[0] == 0xC1) {
      this->configure(payload, now);
    } else if (payload[0] == 0x23 || payload[0] == 0x63) {
      this->time_replies.push_back(payload);
    } else if (payload[0] == 0x81) {
      ASSERT_EQ(Bytes(payload.begin() + 3, payload.end()), (Bytes{1, 0x12, 0x34, 0x56, 0, 0, 0x80}));
      this->links.push_back(payload[2]);
      this->send(Content::CONTENT_APPLICATION, {0x02, number, uint8_t(this->refuses ? 0x81 : 0)}, now + 60);
    } else {
      ASSERT_EQ(payload, (Bytes{0x02, number, 0}));
      this->answers.push_back(number);
    }
    return;
  }
  this->carry_out(payload, now);
}

inline void FakeDevice::carry_out(const Bytes &payload, uint32_t now) {
  const bool is_command = payload[0] == 0x86;
  const uint8_t number = payload[1];
  if (!is_command) {
    ASSERT_EQ(payload.size(), 3u);
  }
  Bytes status =
      is_command ? this->command(Bytes(payload.begin() + 2, payload.end())) : this->channel_status(payload[2]);
  if (status.empty() || (is_command && this->only_confirms)) {
    this->answer({0x02, number, 0}, now);
    return;
  }
  status[0] |= 0x20;
  status.insert(status.begin(), {0x05, number});
  this->answer(status, now);
}

class FakeClock : public time::RealTimeClock {
 public:
  void update() override {}
  time_t timestamp_now() override {
    delay(this->delay_ms);
    return this->timestamp == 0 ? 0 : this->timestamp + (millis() - this->started) / 1000;
  }
  const uint32_t started{millis()};
  time_t timestamp{1800000000};
  uint32_t delay_ms{0};
};

/// Preferences that are written to a folder of their own.
class TestPreferences {
 public:
  TestPreferences() : previous_(global_preferences), previous_host_(host::host_preferences) {
    setenv("ESPHOME_PREFDIR", mkdtemp(this->directory_), 1);
    global_preferences = &this->preferences_;
    host::host_preferences = &this->preferences_;
  }
  // From now on, nothing can be written
  void fail() { std::filesystem::remove_all(this->directory_); }
  void work_again() { std::filesystem::create_directory(this->directory_); }
  ~TestPreferences() {
    global_preferences = this->previous_;
    host::host_preferences = this->previous_host_;
    unsetenv("ESPHOME_PREFDIR");
    std::filesystem::remove_all(this->directory_);
  }

 protected:
  char directory_[32]{"/tmp/esphome_homematicip_XXXXXX"};
  host::HostPreferences preferences_;
  ESPPreferences *previous_;
  host::HostPreferences *previous_host_;
};

/// The generated publishers are plain functions, so the entities of both devices are kept here.
inline std::vector<std::function<bool(const Status &)>> entities[2];
template<size_t N> bool publish(const Status &status) {
  bool is_ignored = false;
  for (const auto &entity : entities[N])
    is_ignored |= entity(status);
  return is_ignored;
}

static constexpr uint16_t BOSCH_LIGHT_CONTROL = 355;
static constexpr uint16_t BOSCH_SMART_PLUG = 273;

constexpr uint32_t decode_duration(uint16_t value) { return (value >> 5) * 100 << (value & 0x1F); }

/// A device with a relay and a button.
struct FakeSwitch : public FakeDevice {
  explicit FakeSwitch(Radio &radio) : FakeDevice(radio, BOSCH_LIGHT_CONTROL) {}
  uint8_t state() const { return !this->relay ? 0 : this->off_at != 0 ? 0xC2 : 0x42; }
  uint8_t command_channel() const { return this->state_channel + 1; }
  Bytes status() override {
    const uint8_t first = this->state_channel;
    const uint8_t state = this->state();
    return {0x02, 0x80, 8, first, state, uint8_t(first + 1), state, uint8_t(first + 2), 0, uint8_t(first + 3), 0};
  }
  Bytes command(const Bytes &command) override {
    const uint8_t channel = this->command_channel();
    EXPECT_TRUE(command == (Bytes{2, channel, 0}) || command == (Bytes{2, channel, 200}) || command.size() == 7);
    this->last_command = command;
    if (this->ignored > 0) {
      this->ignored--;
    } else {
      this->relay = command[2] != 0;
      this->off_at = command.size() == 7 ? this->radio.now + decode_duration(command[5] << 8 | command[6]) : 0;
      this->report_at = 0;
    }
    if (this->hidden > 0) {
      this->hidden--;
      return {0x01, 0x80, 5, 8, 0};
    }
    return {0x01, 0x80, this->command_channel(), 8, this->state()};
  }
  void act(uint32_t now) override {
    if (this->off_at != 0 && now >= this->off_at) {
      this->off_at = 0;
      this->relay = false;
      this->report_at = now + 3500;  // As recorded, it reports this 3 to 4 seconds later
    }
    if (this->report_at != 0 && now >= this->report_at) {
      this->report_at = 0;
      this->report(this->status());
    }
  }
  // Someone presses a button on the device, which it reports
  Bytes switch_by_hand(bool on) {
    this->relay = on;
    this->report(this->status());
    return to_packet(this->last);
  }

  Bytes last_command;
  uint32_t off_at{0};
  uint32_t report_at{0};
  bool relay{false};
  int ignored{0};
  int hidden{0};  // Answers that do not include the relay
};

/// An access point with devices around it.
class AccessPointTest : public ::testing::Test {
 protected:
  /// Creates the devices and entities, also after a restart.
  virtual void create() = 0;
  virtual void loop_entities() {}
  void SetUp() override { this->create_(); }
  void create_() {
    // A board starts at 0, so its devices are never created shortly before the milliseconds overflow
    static constexpr uint32_t HOURS_MS = 3 * 60 * 60 * 1000;
    if (0u - millis() < HOURS_MS)
      delay(HOURS_MS);
    this->forget_timers_();
    this->hub_ = std::make_unique<HomematicIP>(&this->radio_, &this->clock_, ACCESS_POINT, NETWORK_KEY);
    for (auto &of_device : entities)
      of_device.clear();
    this->create();
  }
  template<size_t N = 0, typename T> void add_entity_(Device *device, T *entity) {
    entities[N].push_back([entity](const Status &status) { return entity->on_status(status); });
    device->set_status_publisher(publish<N>);
  }
  // As a new board does, or the same one if the preferences are kept
  void restart_(uint32_t after_ms = 10000) {  // By then nothing is left to send
    this->run_(after_ms);
    this->radio_.forget_listeners();
    this->create_();
    this->start_();
  }
  void TearDown() override {
    this->radio_.loss = 0;
    this->radio_.jammed = false;
    this->run_(30000);  // Until nothing is left to send
    this->forget_timers_();
  }
  // Those of a device that sleeps, as they would call a hub that is gone
  void forget_timers_() {
    if (this->hub_ != nullptr) {
      for (const uint32_t number : {DEVICE - ACCESS_POINT, DEVICE_2 - ACCESS_POINT, DEVICE_3 - ACCESS_POINT})
        App.scheduler.cancel_timeout(this->hub_.get(), number);
    }
  }
  void start_() { this->hub_->call(); }
  void run_(uint32_t ms, bool with_main_loop = true) {
    for (uint32_t i = 0; i < ms; i++) {
      delay(1);
      this->radio_.now = millis();
      this->radio_.step();
      for (FakeDevice *device : this->radio_.devices)
        device->loop(this->radio_.now);
      const LoopBlockingGuard guard{nullptr, nullptr, millis()};  // As in the main loop, after the radio's one
      if (with_main_loop) {
        App.scheduler.call(millis());
        this->hub_->loop();
        this->loop_entities();
      }
    }
  }
  // Until no command has to wait
  void wait_for_free_commands_() {
    this->run_(10000);
    delay(7 * 60 * 1000);
    this->run_(1);
  }

  // The hub restarts while it cannot hear any device, so none is verified yet afterwards
  void restart_unverified_() {
    this->radio_.loss = 1;
    this->restart_();
    this->run_(10000);
    this->radio_.loss = 0;
  }
  // Fails instead of waiting forever
  void run_until_(const std::function<bool()> &condition, int at_most = 20000) {
    for (int i = 0; i < at_most && !condition(); i++)
      this->run_(1);
    ASSERT_TRUE(condition());
  }
  void pair_(FakeDevice &device) {
    this->start_();
    this->hub_->pair(1, QR_CODE);
    device.next_request = 1;
    this->run_(15000);  // Time for a second request, as the first one may collide with the status request at the start
    ASSERT_TRUE(device.paired);
  }
  // Every encrypted frame has a counter of its own, unless it is exactly the same frame
  void expect_unique_counters_() {
    std::map<uint32_t, Bytes> frames;
    for (const Bytes &packet : this->radio_.sent) {
      const RoutedFrame frame(packet);
      if (frame.is_acknowledgement() || !frame.is_encrypted())
        continue;
      const auto [entry, is_new] = frames.try_emplace(frame.counter(), packet);
      EXPECT_TRUE(is_new || entry->second == packet);
    }
  }

  TestPreferences preferences_;
  Radio radio_;
  FakeClock clock_;
  std::unique_ptr<HomematicIP> hub_;
};

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
