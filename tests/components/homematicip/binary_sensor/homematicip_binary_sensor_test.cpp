#ifdef USE_HOST
#include "../fake_device.h"

#include "esphome/components/homematicip/binary_sensor/homematicip_binary_sensor.h"

namespace esphome::homematicip::testing {

/// As recorded: it hears the reply to its regular messages, and after a change also what follows in the next moment.
struct FakeContact : public FakeDevice {
  explicit FakeContact(Radio &radio) : FakeDevice(radio, 257) { this->state_channel = 1; }
  Bytes status() override {
    const uint8_t flags = this->has_low_battery ? 0x80 : 0, opening = this->is_open ? 200 : 0;
    return {flags, 0x80, 2, 1, opening, 3, 0, 0x19, 6, 0, 0};
  }
  Bytes command(const Bytes & /*command*/) override { return {}; }
  void receive(const Bytes &packet, uint32_t now) override {
    const bool is_waiting = !this->paired || this->send_again != 0;
    if (!is_waiting && (this->is_regular || now - this->awake_at > 300)) {
      this->missed++;
      return;
    }
    this->awake_at = now;
    FakeDevice::receive(packet, now);
  }
  void act(uint32_t now) override {
    if (this->tries_left > 0 && this->send_again != 0 && now >= this->send_again && --this->tries_left == 0)
      this->send_again = 0;  // It gives up, and sleeps until the next message
  }
  void move(bool is_open) {
    this->is_open = is_open;
    this->tell_(0x85);
  }
  /// Every two or three minutes. It wants no answer.
  void tell_regularly() { this->tell_(0x05); }

  bool is_open{false};
  bool has_low_battery{false};
  bool is_regular{false};
  int tries_left{0};
  uint32_t awake_at{0};
  int missed{0};

 protected:
  void tell_(uint8_t type) {
    this->awake_at = this->radio.now;
    this->is_regular = type == 0x05;
    this->tries_left = 4;
    this->report(this->status(), type);
  }
};

struct Contact {
  bool on_status(const Status &status) {
    this->failures += status.message.empty();
    return publish_opening(&this->opening, status, 1) || publish_low_battery(&this->low_battery, status);
  }
  binary_sensor::BinarySensor opening, low_battery;
  int failures{0};
};

static bool connected;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class ContactTest : public AccessPointTest {
 protected:
  void create() override {
    this->radio_.devices = {&this->contact_};
    this->device_ = std::make_unique<Device>(DEVICE, 257, 1, true);
    this->device_->set_contact_publisher([](bool is_connected, float /*rssi*/) { connected = is_connected; });
    this->hub_->register_device(this->device_.get());
    this->entity_ = std::make_unique<Contact>();
    this->add_entity_(this->device_.get(), this->entity_.get());
  }
  void pair_() { AccessPointTest::pair_(this->contact_); }
  bool has_state_() const { return this->entity_->opening.has_state(); }
  bool is_open_() const { return this->entity_->opening.state; }
  void replay_(const Bytes &recording, uint32_t after = 0) {
    this->radio_.waiting.emplace_back(this->radio_.now + after, recording);
  }
  // The hub asks for it to prove that a message is new
  void run_until_counter_request_() {
    const int requests = this->contact_.counter_requests;
    this->run_until_([this, requests] { return this->contact_.counter_requests > requests; });
  }

  FakeContact contact_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<Contact> entity_;
};

TEST_F(ContactTest, ReportsEachChange) {
  this->pair_();
  for (const bool is_open : {true, false, true, false}) {
    this->contact_.move(is_open);
    this->run_(600);
    EXPECT_EQ(this->is_open_(), is_open);
    this->run_(60000);
  }
  EXPECT_EQ(this->contact_.answers.size(), 4u);
  EXPECT_EQ(this->contact_.counter_requests, 1);
  EXPECT_TRUE(connected);
}

// It is still paired, and the hub hears it
TEST_F(ContactTest, StaysConnectedWhileItMissesThatItIsUnpaired) {
  this->pair_();
  this->contact_.move(true);
  this->run_(1000);
  this->hub_->unpair(1);
  for (int i = 0; i < 10; i++) {
    this->radio_.lose_from_access_point = 1000;
    this->contact_.move(i % 2 != 0);
    this->run_(5 * 60 * 1000);
    EXPECT_TRUE(connected) << i;
    EXPECT_EQ(this->is_open_(), i % 2 != 0) << i;
  }
}

TEST_F(ContactTest, WarnsAboutTheBatteryAlsoWhenItIsEmpty) {
  this->pair_();
  this->contact_.move(true);
  this->run_(1000);
  EXPECT_FALSE(this->entity_->low_battery.state);
  this->contact_.has_low_battery = true;
  this->contact_.tell_regularly();
  this->run_(60 * 60 * 1000);
  EXPECT_FALSE(this->has_state_());
  EXPECT_TRUE(this->entity_->low_battery.has_state());
  EXPECT_TRUE(this->entity_->low_battery.state);
}

// It would not hear that, and it would take airtime from the others
TEST_F(ContactTest, IsLeftAloneWhileItSleeps) {
  this->pair_();
  this->contact_.move(true);
  this->run_(5000);
  this->contact_.missed = 0;
  const size_t sent = this->radio_.sent.size();
  this->contact_.look_for_routers(NETWORK_KEY);
  this->run_(10 * 60 * 1000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
  EXPECT_EQ(this->entity_->failures, 0);
  this->run_(3 * 60 * 60 * 1000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
  EXPECT_EQ(this->contact_.missed, 0);
}

// The hub does not know then whether the message is a recording
TEST_F(ContactTest, TheFirstMessageAfterARestartCounts) {
  this->pair_();
  for (const bool is_open : {true, false, true}) {
    this->restart_();
    EXPECT_FALSE(this->has_state_());
    this->contact_.move(is_open);
    this->run_(1000);
    EXPECT_TRUE(this->has_state_());
    EXPECT_EQ(this->is_open_(), is_open);
  }
  this->restart_();
  const size_t sent = this->radio_.sent.size();
  this->contact_.tell_regularly();
  this->run_(3000);
  EXPECT_TRUE(this->has_state_());
  EXPECT_TRUE(this->is_open_());
  EXPECT_EQ(this->contact_.missed, 0);
  EXPECT_EQ(this->radio_.sent.size() - sent, 2u);  // A request for the counter and an acknowledgement
}

// As recorded when a magnet passed by
TEST_F(ContactTest, TwoQuickChanges) {
  this->pair_();
  for (int i = 0; i < 3; i++) {
    this->contact_.move(false);
    this->run_(270);
    this->contact_.move(true);
    this->run_(1000);
    EXPECT_TRUE(this->is_open_());
  }
}

TEST_F(ContactTest, ARecordingChangesNothing) {
  this->pair_();
  this->contact_.move(true);
  const Bytes recording = to_packet(this->contact_.last);
  this->run_(5000);
  this->contact_.move(false);
  this->run_(5000);
  this->replay_(recording);
  this->run_(5000);
  EXPECT_FALSE(this->is_open_());
  this->restart_();
  this->replay_(recording);
  this->run_(5000);
  EXPECT_FALSE(this->has_state_());
}

// The device proves that it is awake, but not with which message
TEST_F(ContactTest, ARecordingDoesNotReplaceTheRealMessage) {
  this->pair_();
  for (const bool is_lost : {false, true}) {
    int reported = 0;
    for (int after = 40; after < 400; after += 5) {
      this->contact_.move(true);
      const Bytes recording = to_packet(this->contact_.last);
      this->restart_();
      this->contact_.move(false);
      this->radio_.lose_from_device = is_lost;
      this->replay_(recording, after);
      this->run_(3000);
      this->radio_.lose_from_device = 0;
      EXPECT_FALSE(this->has_state_() && this->is_open_()) << after;
      reported += this->has_state_();
    }
    EXPECT_GE(reported, 40);
  }
}

// Someone blocks the reply of a closed contact, and sends it when the window is open
TEST_F(ContactTest, AProofDoesNotCountMuchLater) {
  this->pair_();
  this->restart_();
  this->contact_.tell_regularly();
  this->run_until_counter_request_();
  this->radio_.loss = 1;
  this->run_(11000);
  this->contact_.is_open = true;
  this->radio_.loss = 0;
  this->replay_(this->contact_.counter_reply);
  this->run_(1000);
  EXPECT_FALSE(this->has_state_());
  this->contact_.tell_regularly();
  this->run_(1000);
  EXPECT_TRUE(this->has_state_());
  EXPECT_TRUE(this->is_open_());
}

TEST_F(ContactTest, IsUnknownWhenItFallsSilent) {
  this->pair_();
  this->contact_.move(true);
  for (int i = 0; i < 30; i++) {
    this->run_((i % 10 == 9 ? 14 : 3) * 60 * 1000);  // Some messages are lost
    EXPECT_TRUE(this->has_state_());
    EXPECT_TRUE(connected);
    this->contact_.tell_regularly();
  }
  this->run_(1000);
  const Bytes recording = to_packet(this->contact_.last);
  EXPECT_EQ(this->entity_->failures, 0);
  for (int i = 0; i < 2; i++) {
    this->run_(16 * 60 * 1000);
    EXPECT_FALSE(this->has_state_());
    EXPECT_FALSE(connected);
    this->replay_(recording);
    this->run_(60 * 60 * 1000);
    EXPECT_FALSE(this->has_state_());
    EXPECT_FALSE(connected);
    EXPECT_EQ(this->entity_->failures, i + 1);  // Only once
    this->contact_.tell_regularly();
    this->run_(1000);
    EXPECT_TRUE(this->has_state_());
    EXPECT_TRUE(connected);
  }
}

TEST_F(ContactTest, KeepsItsStateIfAMessageDoesNotHaveIt) {
  this->pair_();
  this->contact_.move(true);
  this->run_(60000);
  this->contact_.report({0, 0x80, 3, 0, 0x19});
  this->run_(1000);
  EXPECT_TRUE(this->has_state_());
  EXPECT_TRUE(this->is_open_());
}

// Such as with an empty battery
TEST_F(ContactTest, IsNotConnectedIfItSendsNothingAfterARestart) {
  this->pair_();
  this->restart_();
  connected = true;
  this->run_(16 * 60 * 1000);
  EXPECT_FALSE(connected);
}

TEST_F(ContactTest, ItsCounterMayStartLowerAfterAChangeOfTheBattery) {
  this->pair_();
  this->contact_.move(true);
  this->run_(16 * 60 * 1000);
  this->contact_.counter -= 1000;
  this->contact_.move(false);
  this->run_(1000);
  EXPECT_TRUE(this->has_state_());
  EXPECT_FALSE(this->is_open_());
}

TEST_F(ContactTest, WorksWithBadReception) {
  this->pair_();
  this->radio_.loss = 0.2;
  int right = 0;
  for (int i = 0; i < 200; i++) {
    if (i % 10 == 0)
      this->restart_();
    this->contact_.move(i % 2 == 0);
    this->run_(10000);
    right += this->has_state_() && this->is_open_() == (i % 2 == 0);
  }
  EXPECT_GE(right, 185);
}

TEST_F(ContactTest, IsNotReportedAsSilentOnceItIsUnpaired) {
  this->pair_();
  this->contact_.move(true);
  this->run_(1000);
  this->hub_->unpair(1);
  this->contact_.move(false);
  this->run_until_([this] { return this->contact_.is_ready; });
  // It can still send until it has forgotten the key
  this->contact_.report(this->contact_.status(), 0x85, this->radio_.now + 300);
  this->run_(2000);
  EXPECT_FALSE(this->contact_.paired);
  EXPECT_FALSE(connected);
  const int failures = this->entity_->failures;
  connected = true;  // To see whether it is published again
  this->run_(20 * 60 * 1000);
  EXPECT_EQ(this->entity_->failures, failures);
  EXPECT_TRUE(connected);
  this->hub_->pair(1, QR_CODE);
  this->run_(20000);
  ASSERT_TRUE(this->contact_.paired);
  this->contact_.move(true);
  this->run_(1000);
  EXPECT_TRUE(connected);
  this->run_(16 * 60 * 1000);
  EXPECT_FALSE(connected);
  EXPECT_EQ(this->entity_->failures, failures + 1);
}

class TwoContactsTest : public ContactTest {
 protected:
  void create() override {
    ContactTest::create();
    this->other_.label_key = LABEL_KEY_2;
    this->other_.sgtin = SGTIN_2;
    this->radio_.devices.push_back(&this->other_);
    this->other_device_ = std::make_unique<Device>(DEVICE_2, 257, 1, this->other_sleeps_);
    this->hub_->register_device(this->other_device_.get());
    this->other_entity_ = std::make_unique<Contact>();
    this->add_entity_<1>(this->other_device_.get(), this->other_entity_.get());
  }
  void pair_both_() {
    this->pair_();
    this->hub_->pair(255, QR_CODE_2);
    this->other_.next_request = millis() + 1;
    this->run_(15000);
    ASSERT_TRUE(this->other_.paired);
  }

  FakeContact other_{this->radio_};
  bool other_sleeps_{true};
  std::unique_ptr<Device> other_device_;
  std::unique_ptr<Contact> other_entity_;
};

TEST_F(TwoContactsTest, OneThatStillSendsDoesNotHideOneThatIsGone) {
  this->pair_both_();
  this->contact_.move(false);
  this->run_(1000);
  this->other_.move(true);
  for (int i = 0; i < 20; i++) {
    this->run_(60000);
    this->other_.tell_regularly();
  }
  EXPECT_FALSE(this->has_state_());
  EXPECT_FALSE(connected);
  EXPECT_TRUE(this->other_entity_->opening.state);
}

// It arrives just between the first message of the contact and its proof
TEST_F(TwoContactsTest, AMessageOfAnotherModelDoesNotReplaceThatOfAContact) {
  this->other_sleeps_ = false;
  this->pair_both_();
  this->radio_.loss = 1;
  this->restart_();
  this->run_(10000);
  this->radio_.loss = 0;
  this->contact_.move(true);
  this->run_until_counter_request_();
  this->radio_.lose_from_device = 1;  // It sends the proof again 150 ms later
  this->run_(60);
  this->other_.tell_regularly();
  this->run_(3000);
  EXPECT_TRUE(this->has_state_());
  EXPECT_TRUE(this->is_open_());
}

// Its message arrives while the hub waits for the proof of the first one, and both have the same counter
TEST_F(TwoContactsTest, TheStateOfTheOtherOneDoesNotCount) {
  this->pair_both_();
  this->restart_();
  this->contact_.counter = this->other_.counter = 5000;
  this->contact_.tell_regularly();
  this->run_until_counter_request_();
  this->radio_.lose_from_device = 1;  // It sends the proof again 150 ms later
  this->run_(60);
  this->radio_.lose_from_access_point = 1;
  this->other_.move(true);
  this->run_(3 * 60 * 1000);
  EXPECT_TRUE(connected);
  EXPECT_FALSE(this->has_state_() && this->is_open_());
  this->contact_.tell_regularly();
  this->run_(1000);
  this->other_.tell_regularly();
  this->run_(1000);
  EXPECT_TRUE(this->has_state_());
  EXPECT_FALSE(this->is_open_());
  EXPECT_TRUE(this->other_entity_->opening.state);
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
