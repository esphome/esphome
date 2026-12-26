#pragma once

#ifdef USE_HOST
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <unistd.h>
#include <vector>

#include "esphome/components/homematicip/homematicip.h"
#include "esphome/components/host/preferences.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::homematicip::testing {

using Bytes = std::vector<uint8_t>;

// Made up
static constexpr Key NETWORK_KEY{0x7E, 0x1C, 0x93, 0xA0, 0x5B, 0xD2, 0x46, 0x8F,
                                 0x0E, 0x39, 0xC7, 0x61, 0x4D, 0xB8, 0xF2, 0x25};
static constexpr Key LABEL_KEY{0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                               0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
static const char *const QR_CODE = "XX01SG3014F711A000000000000001DLK00112233445566778899AABBCCDDEEFF";
static constexpr Sgtin SGTIN{0x30, 0x14, 0xF7, 0x11, 0xA0, 0, 0, 0, 0, 0, 0, 1};
// Another device
static constexpr Key LABEL_KEY_2{0xFF, 0xEE, 0xDD, 0xCC, 0xBB, 0xAA, 0x99, 0x88,
                                 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00};
static const char *const QR_CODE_2 = "XX01SG3014F711A000000000000002DLKFFEEDDCCBBAA99887766554433221100";
static constexpr Sgtin SGTIN_2{0x30, 0x14, 0xF7, 0x11, 0xA0, 0, 0, 0, 0, 0, 0, 2};
static constexpr uint32_t ACCESS_POINT = 0x123456;
static constexpr uint32_t DEVICE = ACCESS_POINT + 1;
static constexpr uint32_t DEVICE_2 = ACCESS_POINT + 255;
static constexpr uint32_t UNPAIRED_ADDRESS = 0x1ED165;

inline Bytes to_packet(const Frame &frame) {
  uint8_t buffer[Frame::MAX_SIZE];
  const auto packet = frame.encode(buffer);
  return {packet.begin(), packet.end()};
}

/// A frame that also acknowledges the one before it.
struct AcknowledgingFrame : public Frame {
  explicit AcknowledgingFrame(const Frame &frame) : Frame(frame) { this->data_[1] |= FLAG_ACKNOWLEDGES; }
};

struct Radio;

/// Behaves like the devices whose radio traffic was recorded, with their reply times.
struct FakeDevice {
  FakeDevice(Radio &radio, uint32_t type) : radio(radio), type(type) {}
  virtual ~FakeDevice() = default;
  /// The flags and values of a status, without its number.
  virtual Bytes status() = 0;
  /// Carries out a command. Returns the flags and values of the answer.
  virtual Bytes command(const Bytes &command, uint32_t now) = 0;
  virtual void act(uint32_t now) {}
  void report(uint32_t at = 0) {
    Bytes message = this->status();
    message.insert(message.begin(), {0x05, this->sequence++});
    this->send(Content::CONTENT_APPLICATION, message, at);
  }
  void receive(const Bytes &packet, uint32_t now);
  void loop(uint32_t now);
  void request_pairing(uint32_t at);
  void send(Content content, const Bytes &payload, uint32_t at);
  // As after a reset by hand
  void forget() {
    this->paired = this->knows_counter = false;
    this->address = UNPAIRED_ADDRESS;
    this->send_again = 0;
    this->plan.clear();
  }
  /// Acknowledges a message and answers it in the same frame.
  void answer(uint8_t number, Bytes status, uint32_t now);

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
  uint8_t sequence{1};
  uint8_t state_channel{3};
  bool paired{false};
  bool knows_counter{false};
  bool refuses{false};
  /// Answers commands without its new state
  bool only_confirms{false};
  /// Acknowledges commands and status requests, but nothing follows
  bool only_acknowledges{false};
  uint8_t last_number{0};
  int commands{0};
  int counter_requests{0};
  int repeated{0};
  Bytes counter_reply;
  std::vector<uint8_t> answers;
  Frame last;
  std::deque<std::pair<uint32_t, Bytes>> plan;
};

/// The channel between the access point and the switch. Frames take their time, collide and get lost.
struct Radio : public packet_interface::PacketInterface {
  Radio() : PacketInterface(Frame::MAX_SIZE) {}
  bool send_to_interface(const packet_interface::PacketBuffer &data,
                         const packet_interface::PacketMetaData & /*meta_data*/) override {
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
    const uint32_t end = this->now + (packet.size() + 15) * 8 / 10 + 1;
    int &lose = from_access_point ? this->lose_from_access_point : this->lose_from_device;
    const bool lost = collision || lose > 0 || std::uniform_real_distribution<>(0, 1)(this->random) < this->loss;
    lose -= lose > 0;
    this->on_air.push_back({end, packet, from_access_point, lost});
    if (!collision || static_cast<int32_t>(end - this->busy_until) > 0)
      this->busy_until = end;
  }
  void step() {
    for (size_t i = 0; i < this->waiting.size();) {
      if (this->waiting[i].first <= this->now) {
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
      if (frame.from_access_point) {
        for (FakeDevice *device : this->devices)
          device->receive(frame.packet, this->now);
      } else {
        this->on_receive_from_interface_(packet_interface::PacketBuffer(frame.packet), {});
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
  std::deque<OnAir> on_air;
  std::vector<std::pair<uint32_t, Bytes>> waiting;
  std::vector<Bytes> sent;
  std::vector<uint32_t> sent_at;
  bool jammed{false};
  // How many of the next frames in each direction are lost
  int lose_from_access_point{0};
  int lose_from_device{0};
  std::mt19937 random{1};  // NOLINT(cert-msc32-c,cert-msc51-cpp,bugprone-random-generator-seed) reproducible
  double loss{0};
  uint32_t now{0};
  uint32_t busy_until{0};
};

inline void FakeDevice::send(Content content, const Bytes &payload, uint32_t at) {
  this->last =
      Frame::encrypted(this->address, this->access_point, content, payload, this->counter++, this->network_key);
  this->send_again = std::max(at, this->radio.now) + 150;
  this->radio.waiting.emplace_back(at, to_packet(this->last));
}

inline void FakeDevice::answer(uint8_t number, Bytes status, uint32_t now) {
  status[0] |= 0x20;
  status.insert(status.begin(), {0x05, number});
  this->send(Content::CONTENT_APPLICATION, status, now + 10);
  this->last = AcknowledgingFrame(this->last);
  this->radio.waiting.back().second = to_packet(this->last);
}

inline void FakeDevice::request_pairing(uint32_t at) {
  Bytes payload{0x10};
  payload.insert(payload.end(), this->sgtin.begin(), this->sgtin.end());
  payload.insert(payload.end(), {0, 1});
  payload.insert(payload.end(), {0, 0, uint8_t(this->type >> 8), uint8_t(this->type)});
  payload.insert(payload.end(), {1, 22, 8, 0, 3, 0xEA, 2, 23, 0, 9, 9, 9, 9, 1, 2, 3, 4, 5, 6, 7, 8});
  this->radio.waiting.emplace_back(
      at, to_packet(Frame::plain(this->address, 0xF00003, Content::CONTENT_NETWORK_MANAGEMENT, payload)));
}

inline void FakeDevice::loop(uint32_t now) {
  if (!this->paired) {
    if (this->next_request != 0 && now >= this->next_request) {
      this->next_request = now + 10000;
      this->request_pairing(now);
    }
    return;
  }
  this->act(now);
  if (this->send_again != 0 && now >= this->send_again) {
    this->radio.waiting.emplace_back(now, to_packet(this->last));
    this->send_again = now + 150 + this->radio.random() % 100;
  }
  if (this->send_again == 0 && !this->plan.empty() && now >= this->plan.front().first) {
    this->send(Content::CONTENT_APPLICATION, this->plan.front().second, now);
    this->plan.pop_front();
  }
}

inline void FakeDevice::receive(const Bytes &packet, uint32_t now) {
  Frame frame;
  ASSERT_TRUE(frame.decode(packet));
  if (frame.destination() != this->address)
    return;
  if (frame.is_acknowledgement()) {
    if (frame.source() == this->access_point)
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
  if (!this->paired || frame.source() != this->access_point || !frame.decrypt(this->network_key))
    return;
  const Bytes payload(frame.payload().begin(), frame.payload().end());
  if (frame.content() == Content::CONTENT_COUNTER) {
    this->send_again = 0;
    this->other_counter = frame.counter();
    this->knows_counter = true;
    if (payload[1] == 1)  // The reply to a request of its own
      return;
    ASSERT_EQ(payload[1], 3);
    this->counter_requests++;
    Bytes reply{0, 1, 0, 0, 0, 0};
    put_be32(&reply[2], frame.counter());
    this->send(Content::CONTENT_COUNTER, reply, now + 10);
    this->counter_reply = to_packet(this->last);
    return;
  }
  if (!this->knows_counter || frame.counter() < this->other_counter)
    return;
  const bool is_repeated = frame.counter() == this->other_counter;
  this->repeated += is_repeated;
  this->other_counter = frame.counter();
  this->last_number = payload[1];
  if (payload[0] == 0xA1) {
    ASSERT_EQ(payload, (Bytes{0xA1, payload[1], this->state_channel}));
  }
  if (this->only_acknowledges) {
    this->commands += payload[0] == 0x86;
    this->radio.waiting.emplace_back(now + 10, to_packet(Frame::acknowledgement(frame)));
    return;
  }
  if (payload[0] == 0xA1 && !is_repeated && !this->refuses) {
    this->answer(payload[1], this->status(), now);
    return;
  }
  if (payload[0] == 0x86 && !is_repeated && this->only_confirms) {
    this->commands++;
    this->command(Bytes(payload.begin() + 2, payload.end()), now);
    this->send(Content::CONTENT_APPLICATION, {0x02, payload[1], 0}, now + 10);
    this->last = AcknowledgingFrame(this->last);
    this->radio.waiting.back().second = to_packet(this->last);
    return;
  }
  if (payload[0] == 0x86 && !is_repeated && !this->refuses) {
    this->commands++;
    this->answer(payload[1], this->command(Bytes(payload.begin() + 2, payload.end()), now), now);
    return;
  }
  this->radio.waiting.emplace_back(now + 10, to_packet(Frame::acknowledgement(frame)));
  if (is_repeated)
    return;
  if (payload[0] == 0x86 || payload[0] == 0xA1) {
    this->commands += payload[0] == 0x86;
    this->plan.push_back({now + 60, {0x02, payload[1], 0x81}});
  } else if (payload[0] == 0x02) {
    ASSERT_EQ(payload, (Bytes{0x02, payload[1], 0}));
    this->answers.push_back(payload[1]);
  } else {
    ADD_FAILURE() << "unknown message " << int(payload[0]);
  }
}

class FakeClock : public time::RealTimeClock {
 public:
  void update() override {}
  time_t timestamp_now() override {
    return this->timestamp == 0 ? 0 : this->timestamp + (millis() - this->started) / 1000;
  }
  const uint32_t started{millis()};
  time_t timestamp{1800000000};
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

/// An access point with devices around it.
class AccessPointTest : public ::testing::Test {
 protected:
  /// Creates the devices and entities, also after a restart.
  virtual void create() = 0;
  virtual void loop_entities() {}
  void SetUp() override { this->create_(); }
  void create_() {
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
  }
  void start_() { this->hub_->call(); }
  void run_(uint32_t ms) {
    for (uint32_t i = 0; i < ms; i++) {
      delay(1);
      this->radio_.now = millis();
      const LoopBlockingGuard guard{nullptr, nullptr, this->radio_.now};
      this->radio_.step();
      for (FakeDevice *device : this->radio_.devices)
        device->loop(this->radio_.now);
      this->hub_->loop();
      this->loop_entities();
    }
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
      Frame frame;
      ASSERT_TRUE(frame.decode(packet));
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
