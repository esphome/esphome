#ifdef USE_HOST
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <unistd.h>
#include <vector>

#include "esphome/components/homematicip/homematicip.h"
#include "esphome/components/host/preferences.h"
#include "esphome/components/switch/switch.h"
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
static constexpr uint32_t BOSCH_LIGHT_CONTROL = 355;
static constexpr uint32_t HMIP_BSM = 288;
static constexpr uint8_t CHANNEL = 3;

static constexpr uint8_t level(bool on) { return on ? 200 : 0; }

static Bytes to_packet(const Frame &frame) {
  uint8_t buffer[Frame::MAX_SIZE];
  const auto packet = frame.encode(buffer);
  return {packet.begin(), packet.end()};
}

TEST(HomematicIPFrame, DecodesWhatItEncoded) {
  const Bytes payload{0x86, 0x01, 0x02, 0x04, 0xC8};
  const Frame sent =
      Frame::encrypted(ACCESS_POINT, DEVICE, Content::CONTENT_APPLICATION, payload, 0xA0000001, NETWORK_KEY);
  Frame received;
  ASSERT_TRUE(received.decode(to_packet(sent)));
  EXPECT_TRUE(received.is_encrypted());
  EXPECT_FALSE(received.is_acknowledgement());
  EXPECT_EQ(received.source(), ACCESS_POINT);
  EXPECT_EQ(received.destination(), DEVICE);
  EXPECT_EQ(received.counter(), 0xA0000001);
  EXPECT_FALSE(std::ranges::equal(received.payload(), payload));
  ASSERT_TRUE(received.decrypt(NETWORK_KEY));
  EXPECT_TRUE(std::ranges::equal(received.payload(), payload));
}

// Scrambled, encrypted and made up with another implementation: a press of button 1 with the counter 1000
TEST(HomematicIPFrame, DecryptsAKnownFrame) {
  const Bytes packet{0x66, 0x42, 0x90, 0x09, 0xA6, 0xA3, 0x6D, 0x7D, 0x0F, 0xEB, 0xC7,
                     0xA0, 0x94, 0x3D, 0x90, 0xF8, 0x01, 0x11, 0x8D, 0x36, 0x5D};
  Frame frame;
  ASSERT_TRUE(frame.decode(packet));
  EXPECT_EQ(frame.source(), 0x654321u);
  EXPECT_EQ(frame.destination(), 0x123456u);
  EXPECT_EQ(frame.counter(), 1000u);
  ASSERT_TRUE(frame.decrypt(NETWORK_KEY));
  EXPECT_TRUE(std::ranges::equal(frame.payload(), Bytes{0x88, 0x07, 0x01, 0x05}));
}

TEST(HomematicIPFrame, EveryChangedByteIsNoticed) {
  const Bytes packet =
      to_packet(Frame::encrypted(DEVICE, ACCESS_POINT, Content::CONTENT_APPLICATION, Bytes{1, 2, 3}, 7, NETWORK_KEY));
  for (size_t i = 0; i < packet.size(); i++) {
    Bytes changed = packet;
    changed[i] ^= 0x10;
    Frame frame;
    EXPECT_FALSE(frame.decode(changed) && frame.is_encrypted() && frame.decrypt(NETWORK_KEY)) << "byte " << i;
  }
}

TEST(HomematicIPFrame, RejectsWrongSizesAndRoutedFrames) {
  Frame frame;
  EXPECT_FALSE(frame.decode({}));
  EXPECT_FALSE(frame.decode(Bytes(5)));
  EXPECT_FALSE(frame.decode(Bytes(Frame::MAX_SIZE + 1)));
  Bytes packet = to_packet(Frame::plain(DEVICE, ACCESS_POINT, Content::CONTENT_NETWORK_MANAGEMENT, Bytes{1, 2, 3}));
  EXPECT_TRUE(frame.decode(packet));
  packet[1] ^= 0x18;  // The routing flags; the scrambling changes the bytes after it, but not their number
  EXPECT_FALSE(frame.decode(packet));
}

/// A frame that also acknowledges the one before it.
struct AcknowledgingFrame : public Frame {
  explicit AcknowledgingFrame(const Frame &frame) : Frame(frame) { this->data_[1] |= FLAG_ACKNOWLEDGES; }
};

struct Radio;

/// Behaves like the light switch whose radio traffic was recorded, with its reply times.
struct FakeSwitch {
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
  // Someone presses a button on the device, which it reports
  Bytes switch_by_hand(bool on) {
    this->relay = on;
    this->send(Content::CONTENT_APPLICATION, this->status(0), 0);
    return to_packet(this->last);
  }
  Bytes status(uint8_t flags) {
    return {0x05, this->sequence++, uint8_t(flags | 0x02), 0x80, 8, 3, uint8_t(this->relay ? 0x42 : 0), 4, 0};
  }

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
  uint32_t type{BOSCH_LIGHT_CONTROL};
  uint8_t sequence{1};
  bool paired{false};
  bool knows_counter{false};
  bool relay{false};
  bool refuses{false};
  /// Acknowledges commands and status requests, but nothing follows
  bool only_acknowledges{false};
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
    if (this->jammed || this->now < this->busy_until)
      return false;
    Bytes packet(data.size());
    data.copy_to(packet.data(), packet.size());
    this->sent.push_back(packet);
    this->sent_at.push_back(this->now);
    this->transmit(true, packet);
    return true;
  }
  void transmit(bool from_access_point, const Bytes &packet) {
    const bool collision = this->now < this->busy_until;
    if (collision) {
      for (auto &frame : this->on_air)
        frame.lost = true;
    }
    const uint32_t end = this->now + (packet.size() + 15) * 8 / 10 + 1;
    int &lose = from_access_point ? this->lose_from_access_point : this->lose_from_device;
    const bool lost = collision || lose > 0 || std::uniform_real_distribution<>(0, 1)(this->random) < this->loss;
    lose -= lose > 0;
    this->on_air.push_back({end, packet, from_access_point, lost});
    this->busy_until = std::max(this->busy_until, end);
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
    while (!this->on_air.empty() && this->on_air.front().end <= this->now) {
      const auto frame = this->on_air.front();
      this->on_air.pop_front();
      if (frame.lost)
        continue;
      if (frame.from_access_point) {
        for (FakeSwitch *device : this->devices)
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
  std::vector<FakeSwitch *> devices;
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

void FakeSwitch::send(Content content, const Bytes &payload, uint32_t at) {
  this->last =
      Frame::encrypted(this->address, this->access_point, content, payload, this->counter++, this->network_key);
  this->send_again = std::max(at, this->radio.now) + 150;
  this->radio.waiting.emplace_back(at, to_packet(this->last));
}

void FakeSwitch::request_pairing(uint32_t at) {
  Bytes payload{0x10};
  payload.insert(payload.end(), this->sgtin.begin(), this->sgtin.end());
  payload.insert(payload.end(), {0, 1});
  payload.insert(payload.end(), {0, 0, uint8_t(this->type >> 8), uint8_t(this->type)});
  payload.insert(payload.end(), {1, 22, 8, 0, 3, 0xEA, 2, 23, 0, 9, 9, 9, 9, 1, 2, 3, 4, 5, 6, 7, 8});
  this->radio.waiting.emplace_back(
      at, to_packet(Frame::plain(this->address, 0xF00003, Content::CONTENT_NETWORK_MANAGEMENT, payload)));
}

void FakeSwitch::loop(uint32_t now) {
  if (!this->paired) {
    if (this->next_request != 0 && now >= this->next_request) {
      this->next_request = now + 10000;
      this->request_pairing(now);
    }
    return;
  }
  if (this->send_again != 0 && now >= this->send_again) {
    this->radio.waiting.emplace_back(now, to_packet(this->last));
    this->send_again = now + 150 + this->radio.random() % 100;
  }
  if (this->send_again == 0 && !this->plan.empty() && now >= this->plan.front().first) {
    this->send(Content::CONTENT_APPLICATION, this->plan.front().second, now);
    this->plan.pop_front();
  }
}

void FakeSwitch::receive(const Bytes &packet, uint32_t now) {
  Frame frame;
  ASSERT_TRUE(frame.decode(packet));
  if (frame.is_acknowledgement()) {
    if (frame.source() == this->address && frame.destination() == this->access_point)
      this->send_again = 0;
    return;
  }
  if (frame.destination() != this->address)
    return;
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
  if (this->only_acknowledges) {
    this->commands += payload[0] == 0x86;
    this->radio.waiting.emplace_back(now + 10, to_packet(Frame::acknowledgement(frame)));
    return;
  }
  if (payload[0] == 0xA1 && !is_repeated) {
    // The answer can also be the acknowledgement
    this->send(Content::CONTENT_APPLICATION, this->status(0x20), now + 10);
    this->last = AcknowledgingFrame(this->last);
    this->radio.waiting.back().second = to_packet(this->last);
    return;
  }
  this->radio.waiting.emplace_back(now + 10, to_packet(Frame::acknowledgement(frame)));
  if (is_repeated)
    return;
  switch (payload[0]) {
    case 0x86:
      this->commands++;
      if (this->refuses) {
        this->plan.push_back({now + 60, {0x02, payload[1], 0x81}});
        break;
      }
      ASSERT_EQ(Bytes(payload.begin() + 2, payload.begin() + 4), (Bytes{2, 4}));
      this->relay = payload[4] != 0;
      this->plan.push_back({now + 60, {0x05, this->sequence++, 0x21, 0x80, 4, 8, uint8_t(this->relay ? 0x42 : 0)}});
      break;
    case 0x02:
      this->answers.push_back(payload[1]);
      break;
    default:
      ADD_FAILURE() << "unknown command " << int(payload[0]);
      break;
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

class FakeRelay : public switch_::Switch {
 public:
  void reset() {
    this->states.clear();
    this->publish_dedup_ = {};
  }
  std::vector<bool> states;

 protected:
  void write_state(bool /*state*/) override {}
};

// The generated publishers are plain functions
static FakeRelay *relays[2];  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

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

class HomematicIPTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->radio_.devices = {&this->switch_};
    this->relay_.add_on_state_callback([this](bool state) { this->relay_.states.push_back(state); });
    this->create();
  }
  virtual void create() {
    this->device_ = std::make_unique<Device>(DEVICE, BOSCH_LIGHT_CONTROL, CHANNEL);
    relays[0] = &this->relay_;
    this->device_->set_level_publisher([](uint8_t level) { relays[0]->publish_state(level != 0); });
    this->hub_ = std::make_unique<HomematicIP>(&this->radio_, &this->clock_, ACCESS_POINT, NETWORK_KEY);
    this->hub_->register_device(this->device_.get());
  }
  // As a new board does, or the same one if the preferences are kept
  void restart_(uint32_t after_ms = 10000) {  // By then nothing is left to send
    this->run_(after_ms);
    this->radio_.forget_listeners();
    this->relay_.reset();
    this->create();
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
      for (FakeSwitch *device : this->radio_.devices)
        device->loop(this->radio_.now);
      this->hub_->loop();
    }
  }
  void pair_() {
    this->start_();
    this->hub_->pair(1, QR_CODE);
    this->switch_.next_request = 1;
    this->run_(15000);  // Time for a second request, as the first one may collide with the status request at the start
    ASSERT_TRUE(this->switch_.paired);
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
  FakeSwitch switch_{.radio = this->radio_};
  FakeClock clock_;
  FakeRelay relay_;
  std::unique_ptr<Device> device_;
  std::unique_ptr<HomematicIP> hub_;
};

TEST_F(HomematicIPTest, PairsADeviceThatAsks) {
  this->pair_();
  EXPECT_EQ(this->switch_.network_key, NETWORK_KEY);
  EXPECT_EQ(this->switch_.address, DEVICE);
  EXPECT_EQ(this->switch_.access_point, ACCESS_POINT);
  EXPECT_GE(this->switch_.counter, 1800000000u);
  EXPECT_EQ(this->switch_.counter_requests, 1);
  EXPECT_EQ(this->switch_.repeated, 0);
  EXPECT_EQ(this->relay_.states, std::vector<bool>{false});
  this->expect_unique_counters_();
}

TEST_F(HomematicIPTest, SwitchesOnceAndPublishesWhenConfirmed) {
  this->pair_();
  this->device_->set_level(level(true));
  EXPECT_FALSE(this->relay_.state);
  this->run_(500);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_.state);
  this->device_->set_level(level(false));
  this->run_(6000);
  EXPECT_FALSE(this->switch_.relay);
  EXPECT_FALSE(this->relay_.state);
  EXPECT_EQ(this->switch_.commands, 2);
}

TEST_F(HomematicIPTest, SendsALostFrameAgain) {
  this->pair_();
  for (const int lost : {1, 3}) {
    this->radio_.sent.clear();
    this->radio_.lose_from_access_point = lost;
    this->device_->set_level(level(lost == 1));
    this->run_(2000);
    EXPECT_EQ(this->relay_.state, lost == 1);
    for (int i = 1; i <= lost; i++)
      EXPECT_EQ(this->radio_.sent[i], this->radio_.sent[0]);
  }
  EXPECT_EQ(this->switch_.commands, 2);
}

TEST_F(HomematicIPTest, SwitchesWhenTheChannelIsFreeAgain) {
  this->pair_();
  this->radio_.jammed = true;
  this->device_->set_level(level(true));
  this->run_(2000);
  this->radio_.jammed = false;
  this->run_(3000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_.state);
}

// The confirmation of the first command arrives after the second one was sent, which is lost
TEST_F(HomematicIPTest, ALateConfirmationDoesNotCountForAnotherCommand) {
  this->pair_();
  this->device_->set_level(level(true));
  this->run_(60);
  ASSERT_TRUE(this->switch_.relay);
  const Bytes confirmation = this->switch_.plan.front().second;
  this->switch_.plan.clear();
  this->run_(2600);  // Until it is not expected any more
  this->device_->set_level(level(false));
  this->radio_.lose_from_access_point = 1;
  this->run_(100);
  this->switch_.send(Content::CONTENT_APPLICATION, confirmation, 0);
  this->run_(5000);
  EXPECT_EQ(this->relay_.state, this->switch_.relay);
  EXPECT_FALSE(this->switch_.relay);
}

TEST_F(HomematicIPTest, ACommandDuringPairingFollowsAfterwards) {
  this->pair_();
  this->switch_.forget();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = this->radio_.now + 1;
  while (!this->switch_.paired)
    this->run_(1);
  this->device_->set_level(level(true));
  this->run_(8000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_.state);
}

// Whether or not commands failed before
TEST_F(HomematicIPTest, NoCommandIsLostWhilePairing) {
  this->pair_();
  for (int before = 0; before < 2500; before += 100) {
    this->device_->set_level(level(false));
    this->run_(60000);
    this->switch_.forget();
    this->hub_->pair(1, QR_CODE);
    this->switch_.next_request = 0;
    this->device_->set_level(level(true));
    this->run_(before);
    this->switch_.next_request = this->radio_.now + 1;
    while (!this->switch_.paired)
      this->run_(1);
    this->device_->set_level(level(true));
    this->run_(8000);
    EXPECT_TRUE(this->switch_.relay) << before << " ms after the first command";
  }
}

TEST_F(HomematicIPTest, AnAnswerToAnotherMessageDoesNotCount) {
  this->pair_();
  this->radio_.lose_from_access_point = 1;
  this->device_->set_level(level(true));
  this->run_(60);
  this->switch_.send(Content::CONTENT_APPLICATION, {0x02, 0x77, 0}, 0);
  this->run_(100);
  EXPECT_FALSE(this->relay_.state);  // The command is still on its way
  this->run_(3000);
  EXPECT_TRUE(this->relay_.state);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, TellsADeviceItsCounter) {
  this->pair_();
  this->switch_.send(Content::CONTENT_COUNTER, {0, 3, 0, 0, 0, 0}, 0);
  const uint32_t counter = this->switch_.last.counter();
  this->radio_.sent.clear();
  this->run_(100);
  Frame reply;
  ASSERT_TRUE(reply.decode(this->radio_.sent[0]));
  ASSERT_FALSE(reply.is_acknowledgement());
  ASSERT_TRUE(reply.decrypt(NETWORK_KEY));
  EXPECT_EQ(reply.content(), Content::CONTENT_COUNTER);
  Bytes expected{0, 1, 0, 0, 0, 0};
  put_be32(&expected[2], counter);
  EXPECT_TRUE(std::ranges::equal(reply.payload(), expected));
}

TEST_F(HomematicIPTest, OnlyTheLastOfSeveralQuickCommandsCounts) {
  this->pair_();
  this->device_->set_level(level(true));
  this->device_->set_level(level(false));
  this->device_->set_level(level(true));
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_EQ(this->switch_.commands, 1);
}

TEST_F(HomematicIPTest, RepliesWhenTheDeviceListens) {
  this->pair_();
  this->radio_.sent.clear();
  this->radio_.sent_at.clear();
  this->switch_.switch_by_hand(true);
  this->run_(1);
  const uint32_t end = this->radio_.busy_until;
  this->run_(100);
  ASSERT_FALSE(this->radio_.sent.empty());
  EXPECT_EQ(this->radio_.sent[0].size(), 6u);
  EXPECT_GE(this->radio_.sent_at[0] - end, 5u);
  EXPECT_LE(this->radio_.sent_at[0] - end, 13u);
}

TEST_F(HomematicIPTest, DoesNotReplyTooLate) {
  this->pair_();
  this->switch_.switch_by_hand(true);
  this->run_(1);
  this->radio_.jammed = true;
  this->run_(70);
  this->radio_.sent.clear();
  this->radio_.jammed = false;
  this->run_(10);
  for (const Bytes &packet : this->radio_.sent)
    EXPECT_NE(packet.size(), 6u);
}

TEST_F(HomematicIPTest, RecordedFramesSentAgainAreIgnored) {
  this->pair_();
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(500);
  this->switch_.switch_by_hand(false);
  this->run_(500);
  EXPECT_EQ(this->relay_.states, (std::vector<bool>{false, true, false}));
  const size_t sent = this->radio_.sent.size();
  this->radio_.waiting.emplace_back(0, recorded);
  this->run_(500);
  EXPECT_EQ(this->relay_.states.size(), 3u);
  EXPECT_EQ(this->radio_.sent.size(), sent);
}

TEST_F(HomematicIPTest, RecordedFramesAreIgnoredAfterARestartToo) {
  this->pair_();
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(500);
  this->switch_.switch_by_hand(false);
  this->restart_();
  for (int i = 0; i < 3; i++) {
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(100);
  }
  this->run_(3000);
  EXPECT_EQ(this->relay_.states, std::vector<bool>{false});
}

TEST_F(HomematicIPTest, ARecordedCounterProvesNothing) {
  this->pair_();
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(500);
  this->restart_();
  // Out of reach, so only the recordings are heard
  this->switch_.paired = false;
  this->switch_.next_request = 0;
  for (int i = 0; i < 20; i++) {  // Some collide with frames from the access point
    this->run_(130);
    this->radio_.waiting.emplace_back(0, i % 2 == 0 ? this->switch_.counter_reply : recorded);
  }
  EXPECT_TRUE(this->relay_.states.empty());
}

TEST_F(HomematicIPTest, KnowsTheStateSoonAfterARestart) {
  this->pair_();
  this->device_->set_level(level(true));
  this->run_(1000);
  const int commands = this->switch_.commands;
  this->relay_.states.clear();
  this->restart_();
  this->run_(1000);
  EXPECT_EQ(this->relay_.states, std::vector<bool>{true});
  EXPECT_EQ(this->switch_.commands, commands);
  this->expect_unique_counters_();
}

TEST_F(HomematicIPTest, KnowsTheStateWhenTheDeviceIsBack) {
  this->pair_();
  this->switch_.paired = false;  // Out of reach
  this->switch_.next_request = 0;
  this->device_->set_level(level(true));
  this->run_(30000);
  this->relay_.reset();
  this->switch_.paired = true;
  this->switch_.switch_by_hand(true);
  this->run_(2000);
  EXPECT_EQ(this->relay_.states, std::vector<bool>{true});
  EXPECT_EQ(this->switch_.commands, 0);
}

TEST_F(HomematicIPTest, ACounterIsNeverUsedAgainAfterARestart) {
  this->pair_();
  for (int i = 0; i < 100; i++) {
    this->device_->set_level(level(i % 2 == 0));
    this->run_(1000);
  }
  this->clock_.timestamp = 0;  // So only the saved limit protects from it
  for (int i = 0; i < 5; i++) {
    this->restart_();
    this->device_->set_level(level(i % 2 == 0));
    this->run_(1000);
    EXPECT_EQ(this->switch_.relay, i % 2 == 0);
  }
  this->expect_unique_counters_();
}

TEST_F(HomematicIPTest, SendsNothingEncryptedIfTheCounterCannotBeSaved) {
  this->pair_();
  this->preferences_.fail();
  this->restart_();
  this->radio_.sent.clear();
  this->device_->set_level(level(true));
  this->run_(5000);
  EXPECT_TRUE(this->radio_.sent.empty());
  EXPECT_FALSE(this->switch_.relay);
}

TEST_F(HomematicIPTest, GivesUpWhenTheChannelStaysBusy) {
  this->pair_();
  this->radio_.jammed = true;
  this->device_->set_level(level(true));
  this->run_(20000);
  EXPECT_FALSE(HighFrequencyLoopRequester::is_high_frequency());
  this->radio_.jammed = false;
  this->run_(5000);
  EXPECT_FALSE(this->switch_.relay);
  this->device_->set_level(level(true));
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, WorksAfterWeeksWithoutAFrame) {
  this->pair_();
  for (int day = 0; day < 25; day++) {
    delay(24 * 3600 * 1000);
    this->run_(1);
  }
  this->device_->set_level(level(true));
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
}

// The limit of the counters is due to be saved in the last seconds before
TEST_F(HomematicIPTest, WorksUntilTheMillisecondsOverflow) {
  this->pair_();
  while (UINT32_MAX - millis() > 24 * 3600 * 1000) {
    delay(12 * 3600 * 1000);
    this->run_(1);
  }
  delay(UINT32_MAX - millis() - 9500);
  for (int i = 0; i < 60; i++) {  // Each reply uses a counter
    this->switch_.send(Content::CONTENT_COUNTER, {0, 3, 0, 0, 0, 0}, 0);
    this->run_(100);
  }
  this->device_->set_level(level(true));
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, PairsAgainWithAnEarlierClock) {
  this->pair_();
  this->clock_.timestamp -= 100000;
  this->switch_.forget();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = this->radio_.now + 1;
  this->run_(20000);
  ASSERT_TRUE(this->switch_.paired);
  this->device_->set_level(level(true));
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
}

TEST_F(HomematicIPTest, ADeviceNeverCountsFromACounterItUsed) {
  this->start_();
  this->run_(5000);
  delay(100000);  // Not paired at once
  this->pair_();
  for (int i = 0; i < 20; i++) {
    this->switch_.switch_by_hand(i % 2 == 0);
    this->run_(300);
  }
  const uint32_t used = this->switch_.last.counter();
  this->switch_.forget();
  this->restart_();
  this->clock_.timestamp -= 60;
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = this->radio_.now + 1;
  while (!this->switch_.paired)
    this->run_(1);
  EXPECT_GT(this->switch_.last.counter(), used);
}

// Each would be answered with a counter of its own, and the limit of the counters is saved to flash
TEST_F(HomematicIPTest, ReplaysDoNotUseUpCounters) {
  this->pair_();
  this->switch_.send(Content::CONTENT_COUNTER, {0, 3, 0, 0, 0, 0}, 0);
  const Bytes recorded = to_packet(this->switch_.last);
  this->run_(500);
  this->restart_();
  this->switch_.paired = false;  // Out of reach
  this->switch_.next_request = this->switch_.send_again = 0;
  this->run_(5000);
  this->radio_.sent.clear();
  for (int i = 0; i < 15000; i++) {
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(40);
  }
  uint32_t first = UINT32_MAX, last = 0;
  for (const Bytes &packet : this->radio_.sent) {
    Frame frame;
    ASSERT_TRUE(frame.decode(packet));
    if (!frame.is_acknowledgement()) {
      first = std::min(first, frame.counter());
      last = std::max(last, frame.counter());
    }
  }
  EXPECT_GT(last, first);
  EXPECT_LT(last - first, 1100u);  // In an hour, however many are replayed
}

TEST_F(HomematicIPTest, ACommandDuringTheLastTryOfAnotherIsCarriedOut) {
  this->pair_();
  for (int after = 0; after < 3000; after += 100) {
    this->device_->set_level(level(false));
    this->run_(20000);
    ASSERT_FALSE(this->switch_.relay);
    this->radio_.loss = 1;
    this->device_->set_level(level(false));
    this->run_(after);
    this->device_->set_level(level(true));
    this->run_(150);
    this->radio_.loss = 0;
    this->run_(10000);
    EXPECT_TRUE(this->switch_.relay) << after << " ms after the other";
  }
}

// The command arrives, but nothing comes back until the access point has given up
TEST_F(HomematicIPTest, KnowsTheStateAfterAllRepliesWereLost) {
  this->pair_();
  this->radio_.lose_from_device = 1000;
  this->device_->set_level(level(true));
  this->run_(10000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_FALSE(this->relay_.state);
  this->radio_.lose_from_device = 0;
  this->run_(5000);
  EXPECT_TRUE(this->relay_.state);
}

TEST_F(HomematicIPTest, KeepsToTheDutyCycleInAnyHour) {
  this->pair_();
  this->radio_.sent.clear();
  this->radio_.sent_at.clear();
  const uint32_t start = this->radio_.now;
  while (this->radio_.now - start < 9000000) {
    this->device_->set_level(level(!this->switch_.relay));
    this->run_(200);
  }
  const auto airtime_us = [this](size_t i) { return (this->radio_.sent[i].size() + 15) * 800; };
  uint32_t in_hour = 0, most = 0, at_once = 0;
  for (size_t first = 0, last = 0; last < this->radio_.sent.size(); last++) {
    in_hour += airtime_us(last);
    while (this->radio_.sent_at[last] - this->radio_.sent_at[first] >= 3600000)
      in_hour -= airtime_us(first++);
    most = std::max(most, in_hour);
    if (this->radio_.sent_at[last] - start < 600000)
      at_once += airtime_us(last);
  }
  EXPECT_LE(most, 36000000u);
  EXPECT_GE(at_once, 30000000u);  // Many devices can need it at the same time
  // When there is airtime again, everything is as before
  this->switch_.plan.clear();
  this->run_(3600000);
  EXPECT_EQ(this->relay_.state, this->switch_.relay);
  const bool on = !this->switch_.relay;
  this->device_->set_level(level(on));
  this->run_(1000);
  EXPECT_EQ(this->switch_.relay, on);
  EXPECT_EQ(this->relay_.state, on);
}

TEST_F(HomematicIPTest, RepliesLeaveAirtimeForCommands) {
  this->pair_();
  const Bytes recorded = this->switch_.switch_by_hand(false);
  this->run_(500);
  this->radio_.sent.clear();
  for (int i = 0; i < 5000; i++) {  // Each is acknowledged again, until 30 s are used up
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(60);
  }
  EXPECT_LT(this->radio_.sent.size(), 2000u);
  this->device_->set_level(level(true));
  this->run_(500);
  EXPECT_TRUE(this->relay_.state);
}

TEST_F(HomematicIPTest, CannotPairADeviceWithAnotherLabelKey) {
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.label_key[0] ^= 1;
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
}

TEST_F(HomematicIPTest, PairsOnlyWithTheCodeAndInTime) {
  this->start_();
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
  this->hub_->pair(1, "XX01SG3014F711A000000000000002DLK00112233445566778899AABBCCDDEEFF");
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
  this->switch_.next_request = 0;
  this->hub_->pair(1, QR_CODE);
  this->run_(5 * 60 * 1000 + 100);
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
}

TEST_F(HomematicIPTest, RefusesATextThatIsNoCode) {
  this->start_();
  this->switch_.next_request = 1;
  for (const char *code :
       {"", "3014F711A000000000000001", "XX01SG3014F711A00000000000000XDLK00112233445566778899AABBCCDDEEFF",
        "XX01SG3014F711A000000000000001DLK00112233445566778899AABBCCDDEEF"}) {
    this->hub_->pair(1, code);
    this->run_(11000);
    EXPECT_FALSE(this->switch_.paired) << code;
  }
}

TEST_F(HomematicIPTest, PairsADeviceAgainOnlyWithItsCode) {
  this->pair_();
  this->switch_.forget();
  this->switch_.next_request = this->radio_.now + 1;
  this->run_(15000);
  EXPECT_FALSE(this->switch_.paired);
  this->hub_->pair(1, QR_CODE);
  this->run_(15000);
  EXPECT_TRUE(this->switch_.paired);
}

TEST_F(HomematicIPTest, ATypoDoesNotEndThePairing) {
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->hub_->pair(1, "XX01SG4014F711A0000000000000XXDLK00112233445566778899AABBCCDDEEFF");
  this->hub_->pair(1, "XX01SG3014F711A000000000000001DLK99112233445566778899AABBCCDDEEFX");
  this->hub_->pair(3, QR_CODE_2);  // Not in the configuration
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_TRUE(this->switch_.paired);
}

TEST_F(HomematicIPTest, ARecordedConfirmationDoesNotEndThePairing) {
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = 1;
  while (!this->switch_.paired)
    this->run_(1);
  const Bytes confirmation = to_packet(this->switch_.last);
  this->run_(10000);
  this->switch_.forget();
  this->switch_.next_request = 0;
  this->restart_();
  this->run_(5000);
  this->hub_->pair(1, QR_CODE);
  this->radio_.waiting.emplace_back(0, confirmation);
  this->run_(500);
  this->switch_.next_request = this->radio_.now + 1;
  this->run_(15000);
  EXPECT_TRUE(this->switch_.paired);
}

TEST_F(HomematicIPTest, DoesNotPairAnotherModel) {
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.type = HMIP_BSM;
  this->switch_.request_pairing(0);
  this->run_(1000);
  for (const Bytes &packet : this->radio_.sent) {
    Frame frame;
    ASSERT_TRUE(frame.decode(packet));
    EXPECT_NE(frame.destination(), UNPAIRED_ADDRESS);
  }
}

TEST_F(HomematicIPTest, SendsNothingEncryptedBeforeANewCounterIsCertain) {
  this->clock_.timestamp = 0;
  global_preferences->reset();
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = 1;
  this->run_(3000);
  EXPECT_TRUE(this->radio_.sent.empty());
  this->clock_.timestamp = 1800000000;
  this->run_(15000);
  EXPECT_TRUE(this->switch_.paired);
}

TEST_F(HomematicIPTest, ACommandIsNotCarriedOutLater) {
  this->start_();
  this->device_->set_level(level(true));
  this->run_(10000);
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = 1;
  this->run_(15000);
  EXPECT_TRUE(this->switch_.paired);
  EXPECT_EQ(this->switch_.commands, 0);
}

TEST_F(HomematicIPTest, ACommandDoesNotWaitForTheTime) {
  this->pair_();
  global_preferences->reset();
  this->clock_.timestamp = 0;
  this->restart_();
  this->device_->set_level(level(true));
  this->run_(20000);
  this->clock_.timestamp = 1800001000;
  this->run_(5000);
  EXPECT_EQ(this->switch_.commands, 0);
  EXPECT_EQ(this->relay_.states, std::vector<bool>{false});  // But now the state is known
}

TEST_F(HomematicIPTest, IgnoresFramesWithAnotherKey) {
  this->pair_();
  this->switch_.network_key[0] ^= 1;
  this->switch_.switch_by_hand(true);
  const size_t sent = this->radio_.sent.size();
  this->run_(100);
  EXPECT_EQ(this->relay_.states, std::vector<bool>{false});
  EXPECT_EQ(this->radio_.sent.size(), sent);
}

TEST_F(HomematicIPTest, ARefusedCommandChangesNothing) {
  this->pair_();
  this->switch_.refuses = true;
  this->device_->set_level(level(true));
  this->run_(10000);
  EXPECT_EQ(this->switch_.commands, 1);
  EXPECT_EQ(this->relay_.states, std::vector<bool>{false});
}

TEST_F(HomematicIPTest, ACommandThatIsNeverConfirmedIsDropped) {
  this->pair_();
  this->switch_.only_acknowledges = true;
  this->device_->set_level(level(true));
  this->run_(60000);
  EXPECT_LE(this->switch_.commands, 2);
  const size_t sent = this->radio_.sent.size();
  this->run_(600000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
  EXPECT_FALSE(this->relay_.state);
}

TEST_F(HomematicIPTest, AnswersMessagesThatAskForIt) {
  this->pair_();
  const uint8_t sequence = this->switch_.sequence++;
  this->switch_.send(Content::CONTENT_APPLICATION, {0xA3, sequence, 1, 0}, 0);  // What time is it?
  this->run_(500);
  EXPECT_EQ(this->switch_.answers, std::vector<uint8_t>{sequence});
}

TEST_F(HomematicIPTest, IgnoresAStatusThatIsTooShort) {
  this->pair_();
  this->relay_.states.clear();
  for (const Bytes &status : {Bytes{0x05, 9, 0x22}, Bytes{0x05, 9, 0x22, 0x80, 8}, Bytes{0x05, 9, 0x22, 0x80, 8, 3}}) {
    this->switch_.send(Content::CONTENT_APPLICATION, status, 0);
    this->run_(300);
  }
  EXPECT_TRUE(this->relay_.states.empty());
}

TEST_F(HomematicIPTest, ANewBoardTakesOverTheDevice) {
  this->pair_();
  this->run_(60000);
  global_preferences->reset();
  this->restart_();
  this->device_->set_level(level(true));
  this->run_(1000);
  EXPECT_TRUE(this->switch_.relay);
  this->expect_unique_counters_();
}

/// Two devices, of which the second one is only there when a test wants it to be.
class HomematicIPTwoDevicesTest : public HomematicIPTest {
 protected:
  void create() override {
    HomematicIPTest::create();
    this->device_2_ = std::make_unique<Device>(DEVICE_2, HMIP_BSM, CHANNEL);
    relays[1] = &this->relay_2_;
    this->device_2_->set_level_publisher([](uint8_t level) { relays[1]->publish_state(level != 0); });
    this->hub_->register_device(this->device_2_.get());
  }

  FakeSwitch switch_2_{.radio = this->radio_, .label_key = LABEL_KEY_2, .sgtin = SGTIN_2, .type = HMIP_BSM};
  FakeRelay relay_2_;
  std::unique_ptr<Device> device_2_;
};

TEST_F(HomematicIPTwoDevicesTest, EachIsPairedAndSwitchedOnItsOwn) {
  this->radio_.devices.push_back(&this->switch_2_);
  this->start_();
  this->hub_->pair(255, QR_CODE_2);
  this->switch_.next_request = millis() + 1;
  this->switch_2_.next_request = millis() + 2000;
  this->run_(30000);
  EXPECT_FALSE(this->switch_.paired);
  ASSERT_TRUE(this->switch_2_.paired);
  EXPECT_EQ(this->switch_2_.address, DEVICE_2);
  this->hub_->pair(1, QR_CODE);
  this->run_(30000);
  ASSERT_TRUE(this->switch_.paired);
  EXPECT_EQ(this->switch_.address, DEVICE);

  this->device_2_->set_level(level(true));
  this->run_(1000);
  EXPECT_TRUE(this->switch_2_.relay);
  EXPECT_TRUE(this->relay_2_.state);
  EXPECT_FALSE(this->switch_.relay);
  EXPECT_FALSE(this->relay_.state);
  this->device_->set_level(level(true));
  this->device_2_->set_level(level(false));
  this->run_(2000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(this->relay_.state);
  EXPECT_FALSE(this->switch_2_.relay);
  EXPECT_FALSE(this->relay_2_.state);
  this->expect_unique_counters_();
}

TEST_F(HomematicIPTwoDevicesTest, ReplaysDoNotUseUpTheAirtimeForCommands) {
  this->pair_();
  const Bytes recorded = to_packet(Frame::encrypted(DEVICE_2, ACCESS_POINT, Content::CONTENT_APPLICATION,
                                                    Bytes{5, 1, 0x22, 0x80, 8, 3, 0}, 5, NETWORK_KEY));
  for (int i = 0; i < 360; i++) {
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(3000);
    if (i % 10 == 0) {
      this->device_->set_level(level(!this->switch_.relay));
      const bool on = !this->switch_.relay;
      this->run_(7000);
      EXPECT_EQ(this->switch_.relay, on) << "after " << i << " replays";
    }
  }
}

TEST_F(HomematicIPTwoDevicesTest, OneOutOfReachDoesNotHoldUpTheOther) {
  this->pair_();
  for (int i = 0; i < 30; i++) {
    this->device_2_->set_level(level(i % 2 == 0));
    if (i == 5)
      this->device_->set_level(level(true));
    this->run_(1000);
    if (i == 10) {
      EXPECT_TRUE(this->switch_.relay);
    }
  }
  EXPECT_FALSE(this->relay_2_.state);
}

class HomematicIPLossTest : public HomematicIPTest, public ::testing::WithParamInterface<unsigned> {};

TEST_P(HomematicIPLossTest, WorksWhenOneFrameInTenIsLost) {
  this->radio_.random.seed(GetParam());
  this->radio_.loss = 0.1;
  this->start_();
  this->hub_->pair(1, QR_CODE);
  this->switch_.next_request = 1;
  this->run_(60000);
  ASSERT_TRUE(this->switch_.paired);
  for (const bool on : {true, false, true}) {
    this->device_->set_level(level(on));
    this->run_(8000);
    EXPECT_EQ(this->switch_.relay, on);
    EXPECT_EQ(this->relay_.state, on);
  }
  this->expect_unique_counters_();
}

INSTANTIATE_TEST_SUITE_P(Seeds, HomematicIPLossTest, ::testing::Range(1u, 11u));

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
