#ifdef USE_HOST
#include "../fake_device.h"

#include "esphome/components/homematicip/event/homematicip_event.h"
#include "esphome/components/homematicip/switch/homematicip_switch.h"

namespace esphome::homematicip::testing {

struct FakeButtons : public FakeDevice {
  explicit FakeButtons(Radio &radio) : FakeDevice(radio, 355) {}
  Bytes status() override { return {0x02, 0x80, 8, 3, this->state, 4, this->state}; }
  Bytes command(const Bytes &command) override {
    if (this->ignored > 0) {
      this->ignored--;
    } else {
      this->state = command[2] != 0 ? 0x42 : 0;
    }
    return this->status();
  }
  uint8_t state{0};
  int ignored{0};
};

using Presses = std::vector<std::pair<uint8_t, bool>>;
static Presses presses;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class ButtonTest : public AccessPointTest {
 protected:
  void create() override {
    presses.clear();
    this->radio_.devices = {&this->buttons_};
    this->device_ = std::make_unique<Device>(DEVICE, 355, 3);
    this->device_->add_button(1);
    this->device_->add_button(2);
    this->device_->set_button_publisher([](uint8_t channel, bool is_long) { presses.emplace_back(channel, is_long); });
    this->hub_->register_device(this->device_.get());
    this->relay_ = std::make_unique<HomematicIPSwitch>(this->device_.get());
    this->add_entity_(this->device_.get(), this->relay_.get());
  }
  void pair_() { AccessPointTest::pair_(this->buttons_); }
  void lose_contact_() {
    this->radio_.loss = 1;
    this->device_->send_command({2, 4, 200});
    this->run_(10000);
    this->radio_.loss = 0;
  }

  FakeButtons buttons_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<HomematicIPSwitch> relay_;
};

TEST_F(ButtonTest, ReportsAndAnswersThem) {
  this->pair_();
  EXPECT_EQ(this->buttons_.links, (Bytes{1, 2}));
  const uint8_t first = this->buttons_.sequence;
  this->buttons_.press(1);
  this->run_(500);
  this->buttons_.press(0x40 | 2);
  this->run_(500);
  EXPECT_EQ(presses, (Presses{{1, false}, {2, true}}));
  EXPECT_EQ(this->buttons_.answers, (Bytes{first, uint8_t(first + 1)}));
}

TEST_F(ButtonTest, AnswersEachOfTwoQuickPresses) {
  this->pair_();
  this->radio_.jammed = true;  // The answers have to wait
  const uint8_t first = this->buttons_.sequence;
  for (int i = 0; i < 2; i++) {
    this->buttons_.press(1);
    this->buttons_.send_again = 0;
    this->run_(100);
  }
  this->radio_.jammed = false;
  this->run_(3000);
  EXPECT_EQ(presses.size(), 2u);
  EXPECT_EQ(this->buttons_.answers, (Bytes{first, uint8_t(first + 1)}));
}

TEST_F(ButtonTest, AnswersAllPressesThatCameDuringACommand) {
  this->pair_();
  const uint8_t first = this->buttons_.sequence;
  this->radio_.lose_from_access_point = 3;
  this->device_->send_command({2, 4, 200});
  for (int i = 0; i < 2; i++) {
    this->run_(60);
    this->buttons_.press(1);
    this->buttons_.send_again = 0;
  }
  this->run_(3000);
  EXPECT_EQ(presses.size(), 2u);
  EXPECT_EQ(this->buttons_.answers, (Bytes{first, uint8_t(first + 1)}));
}

// Some may be new in the configuration
TEST_F(ButtonTest, LinksThemAtEachStartAndAfterPairing) {
  this->pair_();
  for (int i = 2; i < 5; i++) {
    this->buttons_.links.clear();
    if (i % 2 == 0) {
      this->restart_();
      this->run_(3000);
    } else {
      this->buttons_.forget();
      this->hub_->pair(1, QR_CODE);
      this->buttons_.next_request = this->radio_.now + 1;
      this->run_(15000);
    }
    EXPECT_EQ(this->buttons_.links, (Bytes{1, 2})) << i;
  }
}

TEST_F(ButtonTest, TwoPressesThatAreSentAgainCountOnce) {
  this->pair_();
  const uint8_t first = this->buttons_.sequence;
  for (int i = 0; i < 2; i++) {
    this->buttons_.sequence = first;
    this->buttons_.press(1);
    this->run_(300);
    this->buttons_.press(2);
    this->run_(300);
  }
  EXPECT_EQ(presses, (Presses{{1, false}, {2, false}}));
}

// It does this if it missed the answer
TEST_F(ButtonTest, APressThatIsSentAgainCountsOnce) {
  this->pair_();
  this->buttons_.press(1);
  this->run_(500);
  this->buttons_.sequence--;
  this->buttons_.press(1);
  this->run_(500);
  EXPECT_EQ(presses.size(), 1u);
  this->buttons_.press(1);
  this->run_(500);
  EXPECT_EQ(presses.size(), 2u);
  this->run_(20000);
  this->buttons_.sequence--;  // All numbers were used since
  this->buttons_.press(1);
  this->run_(500);
  EXPECT_EQ(presses.size(), 3u);
}

// The device does not send a press again once it was acknowledged
TEST_F(ButtonTest, NoPressIsLostWhenContactReturns) {
  this->pair_();
  for (int i = 0; i < 5; i++) {
    this->lose_contact_();
    presses.clear();
    this->buttons_.press(2);
    this->run_(5000);
    EXPECT_EQ(presses, (Presses{{2, false}})) << i;
  }
}

// It sends its counter again then, which must not collide with a new request for it
TEST_F(ButtonTest, NoPressIsLostWhenItsProofIsRepeated) {
  this->pair_();
  for (int i = 0; i < 20; i++) {
    this->lose_contact_();
    presses.clear();
    this->buttons_.press(2);
    this->run_(50);
    this->radio_.lose_from_device = 1;
    this->run_(5000);
    EXPECT_EQ(presses, (Presses{{2, false}})) << i;
  }
}

TEST_F(ButtonTest, ARecordedPressDoesNotCountAgain) {
  this->pair_();
  for (const bool after_restart : {false, true}) {
    this->buttons_.press(1);
    this->run_(20000);
    EXPECT_EQ(presses.size(), 1u);
    const Bytes recorded = to_packet(this->buttons_.last);
    if (after_restart)
      this->restart_();
    this->lose_contact_();
    presses.clear();
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(5000);
    EXPECT_TRUE(presses.empty()) << after_restart;
  }
}

TEST_F(ButtonTest, AnOlderRecordedPressDoesNotCount) {
  this->pair_();
  this->buttons_.press(1);
  this->run_(500);
  const Bytes recorded = to_packet(this->buttons_.last);
  this->buttons_.press(2);
  this->run_(20000);
  this->lose_contact_();
  presses.clear();
  this->radio_.waiting.emplace_back(0, recorded);
  this->run_(5000);
  EXPECT_TRUE(presses.empty());
}

// The hub does not know that it is an old one, but it is too far from the proof
TEST_F(ButtonTest, ARecordedPressThatTheHubNeverHeardDoesNotCount) {
  this->pair_();
  this->lose_contact_();
  this->radio_.lose_from_device = 1000;
  this->buttons_.press(1);
  const Bytes recorded = to_packet(this->buttons_.last);
  for (int i = 0; i < 4; i++) {
    this->run_(100);
    this->buttons_.report(this->buttons_.status());
  }
  this->buttons_.send_again = 0;
  this->run_(1000);
  this->radio_.lose_from_device = 0;
  this->radio_.waiting.emplace_back(0, recorded);
  this->run_(5000);
  EXPECT_TRUE(presses.empty());
}

TEST_F(ButtonTest, APressDoesNotCountMuchLater) {
  this->pair_();
  this->lose_contact_();
  this->radio_.lose_from_access_point = 1000;
  this->buttons_.press(1);
  this->run_(11000);
  this->radio_.lose_from_access_point = 0;
  this->run_(5000);
  EXPECT_TRUE(presses.empty());
  this->buttons_.press(1);
  this->run_(500);
  EXPECT_EQ(presses.size(), 1u);
}

TEST_F(ButtonTest, DoesNotAnswerOldPressesWhenContactReturns) {
  this->pair_();
  this->device_->send_command({2, 4, 200});
  this->run_(20);
  this->radio_.lose_from_access_point = 1000;
  this->device_->send_command({2, 4, 0});
  for (int i = 0; i < 4; i++) {
    this->buttons_.press(1);
    this->run_(80);
    this->buttons_.send_again = 0;
  }
  this->run_(20000);
  this->radio_.lose_from_access_point = 0;
  this->buttons_.answers.clear();
  const uint8_t last = this->buttons_.sequence;
  this->buttons_.press(2);
  this->run_(3000);
  EXPECT_EQ(this->buttons_.answers, (Bytes{last}));
}

TEST_F(ButtonTest, LinksThemWhenThereIsAirtimeAgain) {
  this->pair_();
  do {
    this->device_->send_command({2, 4, 200});
    this->run_(250);
  } while (this->radio_.now - this->radio_.sent_at.back() < 1000);
  this->buttons_.links.clear();
  this->buttons_.forget();
  this->hub_->pair(1, QR_CODE);
  this->buttons_.next_request = this->radio_.now + 1;
  this->run_(15000);
  ASSERT_TRUE(this->buttons_.paired);
  EXPECT_TRUE(this->buttons_.links.empty());
  delay(70 * 60 * 1000);
  this->run_(5000);
  EXPECT_EQ(this->buttons_.links, (Bytes{1, 2}));
}

TEST_F(ButtonTest, LinksThemAlsoWhenACommandIsIgnored) {
  this->pair_();
  this->restart_();
  this->buttons_.links.clear();
  this->buttons_.ignored = 2;
  this->device_->send_command({2, 4, 200});
  this->run_(20000);
  EXPECT_EQ(this->buttons_.links, (Bytes{1, 2}));
}

// At any moment, also during the last try of a command
TEST_F(ButtonTest, AnswersAPressWhileContactIsLost) {
  this->pair_();
  for (uint32_t after = 0; after < 3000; after += 20) {
    this->device_->send_command({2, 4, 200});
    this->radio_.lose_from_access_point = 1000;
    this->run_(after);
    this->radio_.lose_from_access_point = 0;
    presses.clear();
    this->buttons_.answers.clear();
    const uint8_t last = this->buttons_.sequence;
    this->buttons_.press(1);
    this->run_(10000);
    ASSERT_LE(presses.size(), 1u) << after;  // It may collide with a frame of the hub each time
    if (!presses.empty())
      ASSERT_EQ(this->buttons_.answers.back(), last) << after;
    delay(5 * 60 * 1000);
  }
}

TEST_F(ButtonTest, DoesNotAnswerOldPressesWhenThereIsAirtimeAgain) {
  this->pair_();
  do {
    this->device_->send_command({2, 4, 200});
    this->run_(250);
  } while (this->radio_.now - this->radio_.sent_at.back() < 1000);
  this->buttons_.press(1);
  this->run_(500);
  delay(60 * 60 * 1000);
  this->buttons_.answers.clear();
  const uint8_t last = this->buttons_.sequence;
  this->buttons_.press(1);
  this->run_(3000);
  EXPECT_EQ(this->buttons_.answers, (Bytes{last}));
}

TEST(HomematicIPEvent, TriggersForItsButton) {
  event::Event event;
  std::vector<std::string> types;
  event.set_event_types({"press", "long_press"});
  event.add_on_event_callback([&types](auto type) { types.emplace_back(type); });
  trigger_button(&event, 2, 1, false);
  EXPECT_TRUE(types.empty());
  trigger_button(&event, 2, 2, false);
  trigger_button(&event, 2, 2, true);
  EXPECT_EQ(types, (std::vector<std::string>{"press", "long_press"}));
}

TEST_F(ButtonTest, DoesNotAskForeverIfLinksAreRefused) {
  this->buttons_.refuses = true;
  this->pair_();
  EXPECT_EQ(this->buttons_.links, (Bytes{1, 2}));
  const size_t sent = this->radio_.sent.size();
  this->run_(60000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
