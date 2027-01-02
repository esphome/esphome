#ifdef USE_HOST
#include "fake_device.h"

namespace esphome::homematicip::testing {

static int gone;        // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static bool connected;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class UnpairTest : public AccessPointTest {
 protected:
  void create() override {
    this->radio_.devices = {&this->lamp_};
    this->device_ = std::make_unique<Device>(DEVICE, BOSCH_LIGHT_CONTROL, 3);
    this->device_->set_contact_publisher([](bool is_connected, float /*rssi*/) {
      connected = is_connected;
      gone += !is_connected;
    });
    this->hub_->register_device(this->device_.get());
    this->hub_->register_device(&this->other_device_);
  }
  void pair_and_verify_() {
    this->pair_(this->lamp_);
    this->lamp_.next_request = 0;
    this->lamp_.report(this->lamp_.status());
    this->run_(1000);
    gone = 0;
  }
  void unpair_until_it_is_ready_() {
    this->hub_->unpair(1);
    this->run_until_([this] { return this->lamp_.is_ready; });
  }
  /// And keeps the commands that are reported as lost
  void start_with_lamp_() {
    this->lamp_.forget();
    this->radio_.devices = {&this->lamp_};
    this->pair_and_verify_();
    this->lost_.clear();
    entities[0].clear();
    entities[0].emplace_back([this](const Status &status) {
      if (status.message.empty())
        this->lost_.emplace_back(status.command.begin(), status.command.end());
      return false;
    });
    this->device_->set_status_publisher(publish<0>);
  }
  /// Another device gets its number, and no command
  void replace_lamp_(uint32_t asks_after_ms) {
    this->other_.forget();
    this->other_.label_key = LABEL_KEY_2;
    this->other_.sgtin = SGTIN_2;
    this->other_.commands = 0;
    this->other_.next_request = millis() + asks_after_ms;
    this->radio_.devices = {&this->other_};
    this->run_(30000);
    // Every request can collide with a command that is sent again, but devices ask for 3 minutes
    for (int s = 30; s < 180 && !this->other_.paired; s += 10)
      this->run_(10000);
    EXPECT_TRUE(this->other_.paired);
    EXPECT_EQ(this->other_.commands, 0);
    entities[0].clear();
  }
  /// In the next minute
  void expect_only_replies_() {
    const size_t sent = this->radio_.sent.size();
    this->run_(60 * 1000);
    for (size_t i = sent; i < this->radio_.sent.size(); i++) {
      Frame frame;
      ASSERT_TRUE(frame.decode(this->radio_.sent[i]));
      EXPECT_NE(frame.content(), Content::CONTENT_APPLICATION);
    }
  }

  FakeSwitch lamp_{this->radio_};
  FakeSwitch other_{this->radio_};
  Device other_device_{DEVICE_2, BOSCH_LIGHT_CONTROL, 3};
  std::vector<Bytes> lost_;
  std::unique_ptr<Device> device_;
};

TEST_F(UnpairTest, ADeviceCanBePairedAgain) {
  this->pair_and_verify_();
  for (int i = 0; i < 3; i++) {
    this->hub_->unpair(1);
    this->run_(2000);
    EXPECT_FALSE(this->lamp_.paired);
    EXPECT_EQ(gone, 1);
    this->hub_->pair(1, QR_CODE);
    this->run_(20000);
    EXPECT_TRUE(this->lamp_.paired);
    gone = 0;
    this->device_->send_command({2, 4, uint8_t(i % 2 == 0 ? 200 : 0)});
    this->run_(3000);
    EXPECT_EQ(this->lamp_.relay, i % 2 == 0);
    EXPECT_EQ(gone, 0);
  }
  this->expect_unique_counters_();
}

// As recorded from a plug
TEST_F(UnpairTest, IsNotConnectedAlthoughItSendsOneMoreMessage) {
  this->pair_and_verify_();
  this->unpair_until_it_is_ready_();
  this->lamp_.report(this->lamp_.status(), 0x85, this->radio_.now + 300);
  this->run_(2000);
  EXPECT_FALSE(this->lamp_.paired);
  EXPECT_FALSE(connected);
  this->hub_->pair(1, QR_CODE);
  this->run_(20000);
  EXPECT_TRUE(connected);
}

// It may sleep all the time in between
TEST_F(UnpairTest, WaitsForAMessageOfTheDevice) {
  this->pair_and_verify_();
  this->radio_.loss = 1;
  this->hub_->unpair(1);
  this->run_(60000);
  this->radio_.loss = 0;
  this->run_(60000);
  EXPECT_TRUE(this->lamp_.paired);
  for (int i = 0; i < 2; i++) {  // After the first one, the hub may ask for the counter
    this->lamp_.report(this->lamp_.status());
    this->run_(2000);
  }
  EXPECT_FALSE(this->lamp_.paired);
}

TEST_F(UnpairTest, IsConnectedAgainUntilItIsUnpaired) {
  this->pair_and_verify_();
  this->radio_.loss = 1;
  this->hub_->unpair(1);
  this->run_(60000);
  EXPECT_FALSE(connected);
  this->radio_.loss = 0;
  this->lamp_.report(this->lamp_.status());
  this->run_until_([] { return connected; });
  EXPECT_TRUE(connected);
  EXPECT_TRUE(this->lamp_.paired);
  this->lamp_.report(this->lamp_.status());
  this->run_(2000);
  EXPECT_FALSE(this->lamp_.paired);
  EXPECT_FALSE(connected);
}

TEST_F(UnpairTest, NoticesThatTheDeviceLostItsPowerMeanwhile) {
  this->pair_and_verify_();
  this->unpair_until_it_is_ready_();
  this->radio_.loss = 1;
  this->run_(5 * 60 * 60 * 1000);
  EXPECT_FALSE(connected);
}

TEST_F(UnpairTest, NothingIsSentToADeviceThatIsGone) {
  this->pair_and_verify_();
  this->device_->add_status_channel(7);  // The hub asks for this one after the other
  this->unpair_until_it_is_ready_();
  this->run_until_([this] { return !this->lamp_.paired; });
  this->run_(100);
  const size_t sent = this->radio_.sent.size();
  this->run_(5 * 60 * 60 * 1000);  // After two hours of silence, the hub asks a device that is paired
  EXPECT_EQ(this->radio_.sent.size(), sent);
}

// For example after a double click
TEST_F(UnpairTest, NothingIsSentWhenADeviceThatIsGoneIsUnpairedAgain) {
  this->start_with_lamp_();
  this->unpair_until_it_is_ready_();
  this->run_until_([this] { return !this->lamp_.paired; });
  this->run_(100);
  const size_t sent = this->radio_.sent.size();
  this->hub_->unpair(1);
  this->run_(60000);
  this->device_->send_command({2, 4, 200});
  this->run_(60000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
  EXPECT_EQ(this->lost_, (std::vector<Bytes>{{}, {2, 4, 200}}));
  this->hub_->pair(1, QR_CODE_2);
  this->replace_lamp_(300);
}

// As recorded from a plug, it sends one more message that wants an answer. Only the reply to it is sent.
TEST_F(UnpairTest, NoAnswerIsSentToADeviceThatIsGone) {
  this->pair_and_verify_();
  this->unpair_until_it_is_ready_();
  this->lamp_.report(this->lamp_.status(), 0x85, this->radio_.now + 300);
  this->run_until_([this] { return !this->lamp_.paired; });
  this->expect_only_replies_();
}

// A shutter that ends its calibration just then has a new running time
TEST_F(UnpairTest, ASettingThatChangedAtTheEndIsOnlyReadAfterPairingAgain) {
  struct Reader {
    bool on_status(const Status &status) { return this->setting.read_if_needed(status); }
    Setting &setting;
  };
  Setting setting{this->device_.get(), 3, 1, 0x9D, 2};
  Reader reader{setting};
  this->add_entity_(this->device_.get(), &reader);
  this->lamp_.memory[{3, 1, 0x9D}] = 0x40;
  this->lamp_.memory[{3, 1, 0x9E}] = 0x64;
  this->pair_and_verify_();
  this->run_(5000);
  ASSERT_EQ(this->lamp_.reads, 1);
  this->unpair_until_it_is_ready_();
  this->lamp_.memory[{3, 1, 0x9E}] = 0xC8;
  this->lamp_.report({0, 0x80, 8, 3, 0, 13, 3, 1}, 0x85, this->radio_.now + 300);
  this->run_until_([this] { return !this->lamp_.paired; });
  this->expect_only_replies_();
  this->hub_->pair(1, QR_CODE);
  this->run_(20000);
  EXPECT_EQ(this->lamp_.reads, 2);
  EXPECT_EQ(this->lamp_.stored, 0);
  EXPECT_EQ(this->lamp_.stored_value(3, 1, 0x9D), 0x40C8);
}

// Someone may open the pairing for it first, as it is already paired
TEST_F(UnpairTest, IsNotPairedAgainWhenItAsks) {
  this->pair_and_verify_();
  this->hub_->pair(1, QR_CODE);
  this->run_(1000);
  this->hub_->unpair(1);
  this->run_(20000);
  EXPECT_FALSE(this->lamp_.paired);
}

// The device is ready, but the hub does not know it yet
TEST_F(UnpairTest, ACommandAtTheEndIsReportedAsLost) {
  this->pair_and_verify_();
  int lost = 0;
  entities[0].emplace_back([&lost](const Status &status) {
    lost += status.message.empty();
    return false;
  });
  this->device_->set_status_publisher(publish<0>);
  this->unpair_until_it_is_ready_();
  this->radio_.lose_from_device = 1;
  this->radio_.lose_from_access_point = 1;
  this->device_->send_command({2, 4, 200});
  this->run_until_([this] { return !this->lamp_.paired; });
  this->run_(100);
  const size_t sent = this->radio_.sent.size();
  this->run_(10000);
  EXPECT_EQ(lost, 1);
  EXPECT_EQ(this->radio_.sent.size(), sent);
  entities[0].clear();
}

TEST_F(UnpairTest, ARecordingDoesNotLookLikeTheEnd) {
  this->pair_and_verify_();
  this->unpair_until_it_is_ready_();
  const Bytes recording = to_packet(this->lamp_.last);
  this->run_(2000);
  this->hub_->pair(1, QR_CODE);
  this->run_(20000);
  ASSERT_TRUE(this->lamp_.paired);
  this->restart_();
  this->radio_.loss = 1;
  this->run_(5000);
  this->hub_->unpair(1);
  this->run_(5000);
  this->radio_.loss = 0;
  gone = 0;
  this->radio_.waiting.emplace_back(0, recording);
  this->run_(100);
  EXPECT_EQ(gone, 0);
  this->run_(5000);
  EXPECT_FALSE(this->lamp_.paired);  // The question for the counter was enough for the real one
}

TEST_F(UnpairTest, WorksWithABadConnection) {
  for (int i = 0; i < 20; i++) {
    this->radio_.loss = 0;
    this->pair_and_verify_();
    this->hub_->unpair(1);
    this->radio_.loss = 0.4;
    int messages = 0;
    for (; this->lamp_.paired && messages < 30; messages++) {
      this->lamp_.report(this->lamp_.status());
      this->run_(5000);
    }
    EXPECT_LT(messages, 30);
    EXPECT_GE(gone, 1);
  }
}

TEST_F(UnpairTest, RepeatsTheEnd) {
  this->pair_and_verify_();
  this->unpair_until_it_is_ready_();
  this->radio_.lose_from_access_point = 2;
  this->run_(800);
  EXPECT_FALSE(this->lamp_.paired);
  this->run_(3000);
  EXPECT_EQ(gone, 1);
}

TEST_F(UnpairTest, IsNotOverBeforeTheEndWasSent) {
  this->pair_and_verify_();
  this->unpair_until_it_is_ready_();
  this->radio_.jammed = true;
  this->run_(200);
  EXPECT_EQ(gone, 0);
  this->radio_.jammed = false;
  this->run_(3000);
  EXPECT_FALSE(this->lamp_.paired);
  EXPECT_EQ(gone, 1);
}

// An automation can react to the lost connection. Another device may already ask to be paired with the same number.
TEST_F(UnpairTest, ACommandAfterTheEndIsReportedAsLostAndNotSent) {
  static Device *device;
  for (const bool is_busy : {false, true}) {
    for (const uint32_t asks_after_ms : {30, 100, 300}) {
      SCOPED_TRACE(::testing::Message() << "busy " << is_busy << ", asks after " << asks_after_ms);
      this->start_with_lamp_();
      device = this->device_.get();
      this->device_->set_contact_publisher([](bool is_connected, float /*rssi*/) {
        if (!is_connected && device != nullptr)
          std::exchange(device, nullptr)->send_command({2, 4, 200});
      });
      this->unpair_until_it_is_ready_();
      this->hub_->pair(1, QR_CODE_2);
      if (is_busy)
        this->other_device_.send_command({2, 4, 200});  // It does not reply, so the hub sends to it for a while
      this->run_until_([] { return device == nullptr; });
      this->replace_lamp_(asks_after_ms);
      EXPECT_EQ(this->lost_, (std::vector<Bytes>{{}, {2, 4, 200}}));
    }
  }
}

// The first one did not finish, for example as the device has no power
TEST_F(UnpairTest, ACommandForADeviceThatIsGoneIsNotSentToTheNextOne) {
  for (const uint32_t asks_after_ms : {30, 300, 1000}) {
    SCOPED_TRACE(asks_after_ms);
    this->start_with_lamp_();
    this->radio_.devices.clear();
    this->hub_->unpair(1);
    this->device_->send_command({2, 4, 200});
    this->hub_->pair(1, QR_CODE_2);
    this->replace_lamp_(asks_after_ms);
    EXPECT_EQ(this->lost_, (std::vector<Bytes>{{2, 4, 200}}));
  }
}

// An automation can send it again when it is reported as lost, which is just before the next device is paired
TEST_F(UnpairTest, ACommandThatIsSentAgainIsNotSentToTheNextDevice) {
  for (const uint32_t asks_after_ms : {30, 300, 1000}) {
    SCOPED_TRACE(asks_after_ms);
    this->start_with_lamp_();
    entities[0].emplace_back([this](const Status &status) {
      if (status.message.empty())
        this->device_->send_command({2, 4, 200});
      return false;
    });
    this->radio_.devices.clear();
    this->hub_->unpair(1);
    this->device_->send_command({2, 4, 200});
    this->hub_->pair(1, QR_CODE_2);
    this->replace_lamp_(asks_after_ms);
  }
}

// Also in the middle of a pairing, when the command for the last device is reported as lost
TEST_F(UnpairTest, AnAutomationCanEndThePairingWhenACommandIsLost) {
  for (const bool is_replaced : {false, true}) {
    SCOPED_TRACE(is_replaced);
    this->start_with_lamp_();
    entities[0].emplace_back([this, is_replaced](const Status &status) {
      if (status.command.empty() || !status.message.empty())
        return false;  // Also reported when the device cannot be reached
      if (is_replaced) {
        this->hub_->pair(1, QR_CODE);
      } else {
        this->hub_->unpair(1);
      }
      return false;
    });
    this->other_.forget();
    this->other_.label_key = LABEL_KEY_2;
    this->other_.sgtin = SGTIN_2;
    this->other_.next_request = millis() + 300;
    this->radio_.devices = {&this->other_};
    this->hub_->unpair(1);
    this->device_->send_command({2, 4, 200});
    this->hub_->pair(1, QR_CODE_2);
    this->run_(30000);
    EXPECT_EQ(std::ranges::count(this->lost_, Bytes{2, 4, 200}), 1);
    EXPECT_FALSE(this->other_.paired);
    this->hub_->pair(1, QR_CODE_2);
    this->replace_lamp_(300);
  }
}

// An automation may send a command again each time it is reported as lost
TEST_F(UnpairTest, ACommandThatIsSentAgainEachTimeIsNotReportedAllTheTime) {
  this->start_with_lamp_();
  this->unpair_until_it_is_ready_();
  this->run_until_([this] { return !this->lamp_.paired; });
  this->run_(100);
  entities[0].emplace_back([this](const Status &status) {
    if (status.message.empty())
      this->device_->send_command({2, 2});
    return false;
  });
  this->lost_.clear();
  this->device_->send_command({2, 2});
  this->run_(1000);
  EXPECT_EQ(this->lost_.size(), 1);
  this->run_(8000);  // Not up to the next one
  EXPECT_EQ(this->lost_.size(), 4);
  entities[0].clear();
}

// It gave up, but is still paired
TEST_F(UnpairTest, StartsAgainIfTheDeviceMissedTheEnd) {
  this->pair_and_verify_();
  this->unpair_until_it_is_ready_();
  this->radio_.loss = 1;
  this->run_(3000);
  this->lamp_.send_again = 0;
  this->radio_.loss = 0;
  EXPECT_TRUE(this->lamp_.paired);
  this->lamp_.report(this->lamp_.status());
  this->run_(3000);
  EXPECT_FALSE(this->lamp_.paired);
}

TEST_F(UnpairTest, WorksAfterARestart) {
  this->pair_and_verify_();
  this->restart_();
  this->run_(1000);
  this->hub_->unpair(1);
  this->run_(3000);
  EXPECT_FALSE(this->lamp_.paired);
  this->expect_unique_counters_();
}

TEST_F(UnpairTest, AnotherDeviceCanTakeTheNumberAtOnce) {
  this->pair_and_verify_();
  this->other_.label_key = LABEL_KEY_2;
  this->other_.sgtin = SGTIN_2;
  this->unpair_until_it_is_ready_();
  this->hub_->pair(1, QR_CODE_2);
  this->radio_.devices.push_back(&this->other_);
  this->other_.next_request = millis() + 100;
  this->run_(5000);
  ASSERT_TRUE(this->other_.paired);
  gone = 0;
  this->device_->send_command({2, 4, 200});
  this->run_(20 * 60 * 1000);
  EXPECT_TRUE(this->other_.paired);
  EXPECT_TRUE(this->other_.relay);
  EXPECT_EQ(gone, 0);
}

// The device wanted an answer to the message that it was unpaired after
TEST_F(UnpairTest, OldAnswersAreNotSentAfterPairingAgain) {
  this->pair_and_verify_();
  this->hub_->unpair(1);
  this->lamp_.report(this->lamp_.status(), 0x85);
  this->run_(3000);
  ASSERT_FALSE(this->lamp_.paired);
  this->hub_->pair(1, QR_CODE);
  this->run_(15000);
  ASSERT_TRUE(this->lamp_.paired);
  this->lamp_.answers.clear();
  this->lamp_.report(this->lamp_.status(), 0x85);
  this->run_(3000);
  EXPECT_EQ(this->lamp_.answers, std::vector<uint8_t>{uint8_t(this->lamp_.sequence - 1)});
}

// Each frame needs a counter that was never used before
TEST_F(UnpairTest, WaitsForASavedCounter) {
  this->pair_and_verify_();
  this->preferences_.fail();
  this->restart_();
  this->radio_.sent.clear();
  this->hub_->unpair(1);
  this->lamp_.report(this->lamp_.status());
  this->run_(3000);
  for (const Bytes &packet : this->radio_.sent) {
    Frame frame;
    ASSERT_TRUE(frame.decode(packet));
    EXPECT_TRUE(frame.is_acknowledgement());
  }
  EXPECT_TRUE(this->lamp_.paired);
  this->preferences_.work_again();
  this->run_(11000);
  this->lamp_.report(this->lamp_.status());
  this->run_(3000);
  EXPECT_FALSE(this->lamp_.paired);
}

// The last saved counter can be used up at any step. Before it, there is always one for the end, and after it never.
TEST_F(UnpairTest, IsNotOverWithoutACounterForTheEnd) {
  int unpaired = 0;
  for (int requests = 42; requests < 52; requests++) {
    this->pair_and_verify_();
    this->preferences_.fail();
    for (int i = 0; i < requests; i++) {
      this->device_->request_status();
      this->run_(300);
    }
    gone = 0;
    this->hub_->unpair(1);
    this->run_(1500);
    EXPECT_EQ(gone, this->lamp_.paired ? 0 : 1) << requests;
    unpaired += gone;
    this->preferences_.work_again();
    this->lamp_.forget();
    this->run_(15 * 60 * 1000);
  }
  EXPECT_GT(unpaired, 0);
  EXPECT_LT(unpaired, 10);
}

TEST_F(UnpairTest, OnlyWhenAsked) {
  this->pair_and_verify_();
  this->hub_->unpair(2);
  this->hub_->unpair(255);
  this->lamp_.send(Content::CONTENT_NETWORK_MANAGEMENT, {0xF1}, 0);
  this->run_(3000);
  this->lamp_.report(this->lamp_.status());
  this->run_(3000);
  EXPECT_TRUE(this->lamp_.paired);
  EXPECT_EQ(gone, 0);
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
