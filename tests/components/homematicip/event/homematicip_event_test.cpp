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
    if (this->has_events_) {
      this->device_->add_button(1);
      this->device_->add_button(2);
      this->device_->set_button_publisher(
          [](uint8_t channel, bool is_long) { presses.emplace_back(channel, is_long); });
    }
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
  bool has_events_{true};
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
  this->run_(13000);
  this->buttons_.sequence--;
  this->buttons_.press(1);
  this->run_(500);
  EXPECT_EQ(presses.size(), 1u);
  this->buttons_.press(1);
  this->run_(500);
  EXPECT_EQ(presses.size(), 2u);
  this->run_(40000);
  this->buttons_.sequence--;  // All numbers were used since
  this->buttons_.press(1);
  this->run_(500);
  EXPECT_EQ(presses.size(), 3u);
}

// The hub hears the device, but not the other way round
TEST_F(ButtonTest, APressWithoutAnAnswerCountsOnce) {
  this->pair_();
  this->radio_.lose_from_access_point = 1000;
  for (int i = 0; i < 4; i++) {
    this->buttons_.press(1);
    this->buttons_.sequence--;
    this->run_(13000);
  }
  EXPECT_EQ(presses.size(), 1u);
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

TEST_F(ButtonTest, APressCountsOnceWithOthersInBetween) {
  this->pair_();
  const uint8_t first = this->buttons_.sequence;
  this->radio_.lose_from_access_point = 1000;
  this->buttons_.press(1);
  this->run_(3000);
  this->radio_.lose_from_access_point = 0;
  for (int i = 0; i < 5; i++) {
    this->buttons_.press(2);
    this->run_(2000);
  }
  this->buttons_.sequence = first;  // Sent again, as there was no answer
  this->buttons_.press(1);
  this->run_(500);
  EXPECT_EQ(presses.size(), 6u);
}

// The counter of the device was ahead if the clock was wrong when it was paired before
TEST_F(ButtonTest, NoPressIsLostAfterANewPairing) {
  this->pair_();
  this->restart_();
  this->buttons_.counter += 100000000;
  this->radio_.lose_from_access_point = 1000;
  this->buttons_.press(1);
  this->run_(1000);
  this->radio_.lose_from_access_point = 0;
  this->buttons_.forget();
  this->hub_->pair(1, QR_CODE);
  this->buttons_.next_request = this->radio_.now + 1;
  this->run_(15000);
  this->lose_contact_();
  presses.clear();
  this->buttons_.press(1);
  this->run_(500);
  EXPECT_EQ(presses.size(), 1u);
}

TEST_F(ButtonTest, AnAnswerToAnAbandonedRequestProvesNothing) {
  this->pair_();
  this->lose_contact_();
  presses.clear();
  this->radio_.lose_from_device = 1000;
  this->device_->send_command({2, 4, 200});
  this->run_(10000);
  const Bytes answer = this->buttons_.counter_reply;
  this->buttons_.press(1);
  const Bytes press = to_packet(this->buttons_.last);
  this->run_(30000);
  this->buttons_.send_again = 0;  // Else the hub asks again
  this->radio_.lose_from_device = 0;
  this->radio_.lose_from_access_point = 1000;  // The device is not there any more
  delay(60 * 60 * 1000);
  this->radio_.waiting.emplace_back(0, answer);
  this->run_(200);
  this->radio_.waiting.emplace_back(0, press);
  this->run_(10000);
  EXPECT_TRUE(presses.empty());
}

TEST_F(ButtonTest, TheFirstPressAfterANewPairingCounts) {
  this->pair_();
  const uint8_t number = this->buttons_.sequence;
  this->buttons_.press(1);
  this->run_(500);
  this->buttons_.forget();
  this->hub_->pair(1, QR_CODE);
  this->buttons_.next_request = this->radio_.now + 1;
  this->run_(15000);
  this->buttons_.sequence = number;
  this->buttons_.press(1);
  this->run_(500);
  EXPECT_EQ(presses.size(), 2u);
}

// The clock was wrong then, so the counter in the recording is higher than any now
TEST_F(ButtonTest, NoPressIsLostAfterARecordingFromAnEarlierPairing) {
  this->pair_();
  this->radio_.lose_from_device = 1000;
  const uint32_t counter = this->buttons_.counter;
  this->buttons_.counter += 100000000;
  this->buttons_.press(1);
  const Bytes recorded = to_packet(this->buttons_.last);
  this->run_(30000);
  this->buttons_.counter = counter;
  this->radio_.lose_from_device = 0;
  this->lose_contact_();
  presses.clear();
  this->radio_.waiting.emplace_back(0, recorded);
  this->run_(5000);
  EXPECT_TRUE(presses.empty());
  this->lose_contact_();
  this->buttons_.press(1);
  this->run_(500);
  EXPECT_EQ(presses.size(), 1u);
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

// The hub cannot tell a recording from a press that it missed, so the proof has to come soon after it
TEST_F(ButtonTest, OnlyOneOfTheLastFramesCounts) {
  this->pair_();
  for (const int others : {2, 3}) {
    this->lose_contact_();
    this->radio_.lose_from_device = 1000;
    this->buttons_.press(1);
    const Bytes recorded = to_packet(this->buttons_.last);
    for (int i = 0; i < others; i++) {
      this->run_(100);
      this->buttons_.report(this->buttons_.status());
    }
    this->buttons_.send_again = 0;
    this->run_(1000);
    this->radio_.lose_from_device = 0;
    presses.clear();
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(5000);
    EXPECT_EQ(presses.size(), others < 3 ? 1u : 0u) << others;
  }
}

TEST_F(ButtonTest, AnOlderRecordingDoesNotReplaceAPress) {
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
  this->buttons_.press(2);
  this->run_(50);
  this->radio_.lose_from_device = 1;  // The first proof
  this->run_(50);
  this->radio_.waiting.emplace_back(0, recorded);
  this->run_(5000);
  EXPECT_EQ(presses, (Presses{{2, false}}));
}

TEST_F(ButtonTest, APressDoesNotCountMuchLater) {
  this->pair_();
  for (const uint32_t after : {7000, 11000}) {
    this->lose_contact_();
    presses.clear();
    this->radio_.lose_from_access_point = 1000;
    this->buttons_.press(1);
    this->run_(after);
    this->radio_.lose_from_access_point = 0;
    this->run_(2500);
    EXPECT_EQ(presses.size(), after < 10000 ? 1u : 0u) << after;
    presses.clear();
    this->buttons_.press(1);
    this->run_(500);
    EXPECT_EQ(presses.size(), 1u) << after;
  }
}

// Instead of an acknowledgement, but only if the press could be a recording
TEST_F(ButtonTest, TheReplyToAPressAsksForTheCounter) {
  this->pair_();
  for (const bool is_verified : {true, false}) {
    if (!is_verified)
      this->lose_contact_();
    presses.clear();
    const int before = this->buttons_.counter_requests;
    this->buttons_.press(1);
    this->run_(150);  // Too short for a request after an acknowledgement
    EXPECT_EQ(presses.size(), 1u) << is_verified;
    EXPECT_EQ(this->buttons_.counter_requests - before, is_verified ? 0 : 1) << is_verified;
    this->run_(5000);
  }
}

// Then its answer to an earlier request arrives first, which is as good a proof
TEST_F(ButtonTest, NoPressIsLostWhenTheHubAlreadyAsks) {
  this->pair_();
  for (uint32_t after = 200; after < 300; after += 2) {
    this->lose_contact_();
    presses.clear();
    this->radio_.lose_from_access_point = 1000;
    this->buttons_.press(1);
    this->run_(after);
    this->radio_.lose_from_access_point = 0;
    this->run_(5000);
    EXPECT_EQ(presses.size(), 1u) << after;
    delay(5 * 60 * 1000);
  }
}

// A counter that is used twice breaks the encryption
TEST_F(ButtonTest, DoesNotAskWithoutASavedCounter) {
  this->pair_();
  this->run_(10000);
  this->preferences_.fail();
  this->restart_();
  this->run_(3000);
  const size_t sent = this->radio_.sent.size();
  this->buttons_.press(1);
  this->run_(3000);
  ASSERT_GT(this->radio_.sent.size(), sent);
  for (size_t i = sent; i < this->radio_.sent.size(); i++) {
    Frame frame;
    ASSERT_TRUE(frame.decode(this->radio_.sent[i]));
    EXPECT_TRUE(frame.is_acknowledgement());
  }
}

// After 255, the numbers go on with 0, which is also in the unused places for the last ones
TEST_F(ButtonTest, CountsManyQuickPresses) {
  this->pair_();
  this->buttons_.sequence = 255;
  for (int i = 0; i < 9; i++) {
    this->buttons_.press(1);
    this->run_(900);  // Also if it is sent again
  }
  EXPECT_EQ(presses.size(), 9u);
}

TEST_F(ButtonTest, WithoutEventsNothingIsLinked) {
  this->has_events_ = false;
  this->restart_();
  this->pair_();
  const uint8_t number = this->buttons_.sequence;
  this->buttons_.press(1);  // It was linked before
  this->run_(500);
  EXPECT_EQ(this->buttons_.answers, (Bytes{number}));
  this->device_->send_command({2, 4, 200});
  this->buttons_.ignored = 2;
  this->run_(20000);
  EXPECT_TRUE(this->buttons_.links.empty());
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
    if (!presses.empty()) {
      ASSERT_FALSE(this->buttons_.answers.empty()) << after;
      ASSERT_EQ(this->buttons_.answers.back(), last) << after;
    }
    delay(5 * 60 * 1000);
  }
}

TEST_F(ButtonTest, AnswersAPressDuringTheLastTryOfACommand) {
  this->pair_();
  this->buttons_.press(1);  // So that the next number is not at the start of the buffer
  this->run_(500);
  this->buttons_.answers.clear();
  this->buttons_.only_acknowledges = true;
  this->device_->send_command({2, 4, 200});
  this->run_(4000);
  ASSERT_EQ(this->buttons_.commands, 2);
  const uint8_t number = this->buttons_.sequence;
  this->buttons_.press(1);
  this->run_(200);
  this->buttons_.only_acknowledges = false;
  this->run_(5000);
  EXPECT_EQ(this->buttons_.commands, 2);
  EXPECT_EQ(this->buttons_.answers, (Bytes{number}));
}

TEST_F(ButtonTest, AnswersAPressOnceThatIsSentManyTimes) {
  this->pair_();
  this->buttons_.only_acknowledges = true;
  this->device_->send_command({2, 4, 200});
  this->run_(300);  // The hub waits for the answer to the command
  this->buttons_.answers.clear();
  const uint8_t number = this->buttons_.sequence;
  for (int i = 0; i < 5; i++) {
    this->buttons_.sequence = number;
    this->buttons_.press(1);
    this->run_(300);
  }
  this->buttons_.only_acknowledges = false;
  this->run_(5000);
  EXPECT_EQ(this->buttons_.answers, (Bytes{number}));
  EXPECT_EQ(presses.size(), 1u);
}

TEST_F(ButtonTest, DoesNotAnswerOldPressesWhenThereIsAirtimeAgain) {
  this->pair_();
  do {
    this->device_->send_command({2, 4, 200});
    this->run_(250);
  } while (this->radio_.now - this->radio_.sent_at.back() < 1000);
  // Until there is no airtime for answers either
  do {
    this->buttons_.answers.clear();
    this->buttons_.press(1);
    this->run_(500);
  } while (!this->buttons_.answers.empty());
  delay(70 * 60 * 1000);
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
