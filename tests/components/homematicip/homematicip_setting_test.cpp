#ifdef USE_HOST
#include "fake_device.h"

#include <gmock/gmock.h>

#include <string>
#include <utility>

#include "esphome/components/logger/logger.h"

namespace esphome::homematicip::testing {

using ::testing::ContainsRegex;
using ::testing::HasSubstr;
using ::testing::Not;

struct ConfigurableDevice : public FakeDevice {
  explicit ConfigurableDevice(Radio &radio) : FakeDevice(radio, 354) {}
  Bytes status() override { return {0x02, 0x80, 8, 3, 0, 4, 0}; }
  Bytes command(const Bytes & /*command*/) override { return this->status(); }
};

// The generated publishers are plain functions
static std::vector<uint16_t> locks;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static std::vector<uint16_t> times;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class SettingTest : public AccessPointTest {
 protected:
  void create() override {
    locks.clear();
    times.clear();
    this->radio_.devices = {&this->memory_};
    this->device_ = std::make_unique<Device>(DEVICE, 354, 3);
    this->lock_ = std::make_unique<Setting>(this->device_.get(), 0, 0, 13, 1);
    this->time_ = std::make_unique<Setting>(this->device_.get(), 3, 1, 0x9D, 2);
    this->time_->set_initial(0x40B0);
    this->lock_->set_value_publisher([](uint16_t value) { locks.push_back(value); });
    this->time_->set_value_publisher([](uint16_t value) { times.push_back(value); });
    this->hub_->register_device(this->device_.get());
  }
  void pair_() { AccessPointTest::pair_(this->memory_); }
  // As with a new configuration, in which only the initial value changed
  void restart_with_initial_(uint16_t value) {
    this->run_(10000);
    this->radio_.forget_listeners();
    this->create_();
    this->time_->set_initial(value);
    this->start_();
    this->run_(10000);
  }
  void pair_again_() {
    this->memory_.forget();
    this->memory_.memory.clear();
    this->hub_->pair(1, QR_CODE);
    this->memory_.next_request = this->radio_.now + 1;
    this->run_until_([this] { return this->memory_.paired; });
  }
  uint16_t stored_time_() { return this->memory_.stored_value(3, 1, 0x9D); }

  ConfigurableDevice memory_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<Setting> lock_;
  std::unique_ptr<Setting> time_;
  const std::array<uint8_t, 3> lock_address_{0, 0, 13};
};

TEST_F(SettingTest, SendsOnlyWhatIsSet) {
  this->pair_();
  EXPECT_EQ(this->stored_time_(), 0x40B0);  // 17.6 s, as recorded
  EXPECT_EQ(times, (std::vector<uint16_t>{0x40B0}));
  EXPECT_FALSE(this->memory_.memory.contains(this->lock_address_));
  EXPECT_TRUE(locks.empty());
  this->lock_->set(1);
  this->run_(3000);
  EXPECT_EQ(this->memory_.memory[this->lock_address_], 1);
  EXPECT_EQ(locks, (std::vector<uint16_t>{1}));
  EXPECT_EQ(this->memory_.stored, 2);
  // Nothing again after a restart, but the values are known
  this->restart_();
  EXPECT_EQ(locks, (std::vector<uint16_t>{1}));
  this->run_(10000);
  EXPECT_EQ(this->memory_.stored, 2);
}

TEST_F(SettingTest, SendsThemAgainAfterAReset) {
  this->pair_();
  this->lock_->set(1);
  this->time_->set(0x428A);
  this->run_(5000);
  this->pair_again_();
  this->run_(10000);
  EXPECT_EQ(this->memory_.memory[this->lock_address_], 1);
  EXPECT_EQ(this->stored_time_(), 0x428A);
}

TEST_F(SettingTest, SendsThemAgainAlsoWhenTheConfirmationOfThePairingIsLost) {
  this->pair_();
  this->lock_->set(1);
  this->run_(5000);
  this->pair_again_();
  this->lock_->set(1);  // So the hub asks for the counter
  for (int i = 0; i < 2000; i++) {
    this->run_(1);
    std::erase_if(this->radio_.waiting, [](const auto &waiting) {
      Frame frame;
      return frame.decode(waiting.second) && frame.is_encrypted() &&
             frame.content() == Content::CONTENT_NETWORK_MANAGEMENT;
    });
  }
  this->run_(10000);
  EXPECT_EQ(this->memory_.memory[this->lock_address_], 1);
}

// It interrupts any of the steps, also when the reply to it is late
TEST_F(SettingTest, AStopDoesNotDisturbASetting) {
  this->pair_();
  uint16_t value = 0x40B0;
  for (uint32_t after = 0; after < 900; after += 15) {
    value ^= 0x023A;
    this->time_->set(value);
    this->run_(after);
    this->radio_.lose_from_device = 1;
    this->run_(100);
    this->device_->send_command({COMMAND_STOP, 4});
    this->run_(10000);
    EXPECT_EQ(this->stored_time_(), value) << after;
    EXPECT_EQ(times.back(), value) << after;
    delay(5 * 60 * 1000);
  }
}

// At any moment, also between the two bytes of a value
TEST_F(SettingTest, NeverLeavesHalfAValue) {
  this->pair_();
  uint16_t value = 0x40B0;
  for (uint32_t after = 0; after < 900; after += 20) {
    value ^= 0x023A;  // Both bytes change
    const uint16_t before = this->stored_time_();
    this->time_->set(value);
    for (uint32_t i = 0; i < after; i++) {
      this->run_(1);
      ASSERT_TRUE(this->stored_time_() == before || this->stored_time_() == value) << after;
    }
    this->restart_(0);
    this->run_(5000);
    ASSERT_EQ(this->stored_time_(), value) << after;
    ASSERT_EQ(times.back(), value) << after;
  }
}

TEST_F(SettingTest, TheLastValueCounts) {
  this->pair_();
  for (uint32_t pause = 0; pause < 900; pause += 10) {
    delay(70000);  // Otherwise the airtime would be used up
    this->lock_->set(1);
    this->run_(pause);
    this->lock_->set(0);
    this->run_(5000);
    ASSERT_EQ(this->memory_.memory[this->lock_address_], 0) << pause;
    ASSERT_EQ(locks.back(), 0) << pause;
  }
}

TEST_F(SettingTest, StartsAgainAfterAPowerFailure) {
  this->pair_();
  this->lock_->set(1);
  this->memory_.not_stored.clear();
  this->run_until_([this] { return !this->memory_.not_stored.empty(); });
  this->memory_.is_configured = this->memory_.knows_counter = false;
  this->memory_.not_stored.clear();
  this->memory_.report(this->memory_.status(), 0x05, this->radio_.now + 2000);
  this->run_(20000);
  EXPECT_EQ(this->memory_.memory[this->lock_address_], 1);
}

TEST_F(SettingTest, GivesUpIfTheDeviceStopsToAnswer) {
  this->pair_();
  for (const uint8_t kind : {5, 8, 6}) {
    this->memory_.deaf_to = kind;
    this->lock_->set(1);
    this->run_(60000);
    const size_t sent = this->radio_.sent.size();
    this->run_(600000);
    EXPECT_EQ(this->radio_.sent.size(), sent);
    EXPECT_TRUE(locks.empty());
  }
}

TEST_F(SettingTest, ARefusedValueDoesNotReplaceANewerOne) {
  this->pair_();
  this->memory_.refuses = true;
  this->lock_->set(5);
  this->run_(50);
  this->lock_->set(1);
  this->memory_.refuses = false;
  this->run_(5000);
  EXPECT_EQ(this->memory_.memory[this->lock_address_], 1);
}

TEST_F(SettingTest, KeepsTheOldValueIfTheNewOneIsRefused) {
  this->pair_();
  this->memory_.refuses = true;
  this->time_->set(0x428A);
  this->run_(5000);
  EXPECT_EQ(times.back(), 0x40B0);
  this->memory_.refuses = false;
  this->pair_again_();
  this->run_(10000);
  EXPECT_EQ(this->stored_time_(), 0x40B0);
}

// At any moment, also when the device just stored it
TEST_F(SettingTest, TheSameValueCanBeSetAgain) {
  this->pair_();
  for (uint32_t pause = 0; pause < 900; pause += 3) {
    delay(70000);  // Otherwise the airtime would be used up
    this->lock_->set(pause % 2);
    this->run_(pause);
    this->lock_->set(pause % 2);
    this->run_(3000);
    ASSERT_EQ(this->memory_.memory[this->lock_address_], pause % 2) << pause;
    ASSERT_EQ(locks.back(), pause % 2) << pause;
  }
}

// An automation can repeat it often. In flash, it would be one that waits.
TEST_F(SettingTest, TheSameValueIsNotSavedAgain) {
  this->pair_();
  this->lock_->set(1);
  this->run_(5000);
  this->lock_->set(1);
  this->restart_(0);
  EXPECT_EQ(locks, (std::vector<uint16_t>{1}));
}

// It forgot the old value, so that is not the one it has either
TEST_F(SettingTest, AValueThatIsRefusedAfterAResetIsNotConfirmed) {
  this->pair_();
  this->run_(5000);
  EXPECT_EQ(times.size(), 1u);
  this->memory_.refuses = true;
  this->pair_again_();
  this->run_(5000);
  EXPECT_EQ(times.size(), 1u);
  this->restart_();
  EXPECT_TRUE(times.empty());
}

TEST_F(SettingTest, ARefusedInitialValueIsTriedAgainAfterPairing) {
  this->memory_.refuses = true;
  this->pair_();
  this->run_(5000);
  EXPECT_EQ(this->memory_.stored, 0);
  const size_t sent = this->radio_.sent.size();
  this->run_(60000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
  this->restart_();
  this->memory_.refuses = false;
  this->pair_again_();
  this->run_(10000);
  EXPECT_EQ(this->stored_time_(), 0x40B0);
}

// An automation on_boot runs before the setup of the hub
TEST_F(SettingTest, AnAutomationCanSetItBeforeTheSetup) {
  this->pair_();
  this->lock_->set(1);
  this->run_(15000);
  this->radio_.forget_listeners();
  this->create_();
  this->lock_->set(1);
  this->start_();
  this->run_(5000);
  EXPECT_EQ(this->memory_.memory[this->lock_address_], 1);
}

TEST_F(SettingTest, WhatAnAutomationSetsBeforeTheSetupIsSaved) {
  this->pair_();
  this->run_(15000);
  this->radio_.loss = 1;
  this->radio_.forget_listeners();
  this->create_();
  this->lock_->set(1);  // For the first time
  this->start_();
  this->run_(1000);
  this->restart_();
  this->radio_.loss = 0;
  this->memory_.report(this->memory_.status());
  this->run_(10000);
  EXPECT_EQ(this->memory_.memory[this->lock_address_], 1);
}

TEST_F(SettingTest, ANewInitialValueReplacesTheOldOne) {
  this->pair_();
  EXPECT_EQ(this->stored_time_(), 0x40B0);
  this->restart_with_initial_(0x428A);
  EXPECT_EQ(this->stored_time_(), 0x428A);
  this->pair_again_();
  this->run_(10000);
  EXPECT_EQ(this->stored_time_(), 0x428A);
}

TEST_F(SettingTest, WithoutItsEntityTheConfigurationCounts) {
  this->pair_();
  this->time_->set(0x428A);
  this->restart_();
  this->run_(10000);
  EXPECT_EQ(this->stored_time_(), 0x428A);
  this->radio_.forget_listeners();
  this->create_();
  this->time_->set_value_publisher(nullptr);
  this->start_();
  this->run_(10000);
  EXPECT_EQ(this->stored_time_(), 0x40B0);
  EXPECT_EQ(this->memory_.stored, 3);
}

// At any step
TEST_F(SettingTest, SendsItAgainIfTheDeviceWasResetMeanwhile) {
  this->pair_();
  for (uint32_t after = 0; after < 900; after += 10) {
    delay(10 * 60 * 1000);
    const uint16_t value = 0x4000 + after;
    this->time_->set(value);
    this->run_(after);
    this->memory_.is_configured = false;
    this->memory_.not_stored.clear();
    this->pair_again_();
    this->run_(10000);
    ASSERT_EQ(this->stored_time_(), value) << after;
    ASSERT_EQ(times.back(), value) << after;
  }
}

// The airtime is used up between two steps
TEST_F(SettingTest, SendsItWhenThereIsAirtimeAgain) {
  this->pair_();
  for (int i = 0; i < 3; i++) {
    uint16_t value = 0;
    int changes = 0;
    do {
      this->time_->set(value = random_uint32());
      this->run_(730);
    } while (this->radio_.now - this->radio_.sent_at.back() < 5000 && ++changes < 5000);
    ASSERT_LT(changes, 5000);
    this->memory_.is_configured = false;  // It does not wait
    this->memory_.not_stored.clear();
    for (int minute = 0; minute < 70; minute++)
      this->run_(60000);
    ASSERT_EQ(this->stored_time_(), value) << i;
    ASSERT_EQ(times.back(), value) << i;
  }
}

// Else every restart would undo what was set since
TEST_F(SettingTest, AnInitialValueThatWasNewReplacesNothingLater) {
  this->pair_();
  this->restart_with_initial_(0x428A);
  this->time_->set(0x4100);
  this->run_(5000);
  this->restart_with_initial_(0x428A);
  EXPECT_EQ(this->stored_time_(), 0x4100);
}

// The device was paired before its settings were added to the configuration
TEST_F(SettingTest, APairedDeviceGetsAnInitialValueAsWell) {
  this->pair_();
  this->run_(10000);
  this->radio_.forget_listeners();
  this->create_();
  this->lock_->set_initial(1);
  this->start_();
  this->run_(10000);
  EXPECT_EQ(this->memory_.memory[this->lock_address_], 1);
  EXPECT_EQ(locks, (std::vector<uint16_t>{1}));
}

// The hub has no power for a moment, just after the device was paired again
TEST_F(SettingTest, ARestartRightAfterAResetLosesNothing) {
  this->pair_();
  this->run_(5000);
  this->pair_again_();
  this->run_until_([this] { return this->memory_.knows_counter; });
  ASSERT_NE(this->stored_time_(), 0x40B0);
  this->radio_.loss = 1;
  this->restart_(1);
  EXPECT_TRUE(times.empty());  // The device does not have it
  this->radio_.loss = 0;
  this->run_(20000);
  EXPECT_EQ(this->stored_time_(), 0x40B0);
}

TEST_F(SettingTest, AValueThatWaitsSurvivesARestart) {
  this->pair_();
  this->run_(5000);
  this->radio_.loss = 1;
  this->time_->set(0x428A);
  this->run_(30000);
  this->restart_(1);
  EXPECT_TRUE(times.empty());  // Not the old one
  this->radio_.loss = 0;
  this->run_(60000);
  this->memory_.report(this->memory_.status());
  this->run_(20000);
  EXPECT_EQ(this->stored_time_(), 0x428A);
}

// The others can have the same index
TEST_F(SettingTest, ReadsOnlyThoseOfAChannelAndList) {
  this->pair_();
  this->memory_.memory = {{{0, 0, 13}, 1}, {{0, 1, 13}, 2}, {{3, 0, 13}, 3}, {{3, 1, 13}, 4}, {{0, 0, 14}, 5}};
  for (const auto &[channel, list] : {std::pair<uint8_t, uint8_t>{0, 1}, {3, 0}, {3, 1}}) {
    this->device_->read_settings(channel, list);
    this->run_(1000);
  }
  EXPECT_EQ(this->memory_.reads, 3);
  EXPECT_TRUE(locks.empty());
  this->device_->read_settings(0, 0);
  this->run_(1000);
  EXPECT_EQ(locks, (std::vector<uint16_t>{1}));
  EXPECT_EQ(times, (std::vector<uint16_t>{0x40B0}));
}

// The last answer is as recorded. Devices send it by themselves, and its number can be that of any request.
TEST_F(SettingTest, OnlyValuesEndARead) {
  this->pair_();
  this->memory_.memory[this->lock_address_] = 1;
  int reads = 0;
  for (Bytes answer :
       {Bytes{0x01, 0, 0, 0x0B}, {0x01, 0, 0, 6, 0, 0, 0, 0, 0, 0xFF, 13, 5}, {0x81, 0, 0, 0x0E, 0, 0, 0}}) {
    this->memory_.only_acknowledges = true;
    this->device_->read_settings(0, 0);
    this->run_(1000);
    answer[1] = this->memory_.last_number;
    this->memory_.send(Content::CONTENT_APPLICATION, answer, 0);
    this->memory_.only_acknowledges = false;
    this->run_(5000);
    EXPECT_EQ(this->memory_.reads, ++reads);  // The hub asks again
  }
  EXPECT_EQ(locks, (std::vector<uint16_t>{1}));
}

TEST_F(SettingTest, OnlyTheAnswerToTheLastRequestCounts) {
  this->pair_();
  this->memory_.only_acknowledges = true;
  this->device_->read_settings(0, 0);
  this->run_(1000);
  Bytes answer{0x01, uint8_t(this->memory_.last_number - 1), 0, 0x0B, 0, 0, 0, 0, 0, 0xFF, 13, 0};
  this->memory_.send(Content::CONTENT_APPLICATION, answer, 0);
  this->run_(500);
  EXPECT_TRUE(locks.empty());
  answer[1]++;
  this->memory_.send(Content::CONTENT_APPLICATION, answer, 0);
  this->run_(500);
  EXPECT_EQ(locks, (std::vector<uint16_t>{0}));
}

TEST_F(SettingTest, AnotherMessageDoesNotConfirmASetting) {
  this->pair_();
  this->memory_.only_acknowledges = true;
  this->lock_->set(1);
  uint8_t last_number = this->memory_.last_number;
  for (int i = 0; i < 2000; i++) {
    this->run_(1);
    if (std::exchange(last_number, this->memory_.last_number) != this->memory_.last_number)  // Without a value
      this->memory_.send(Content::CONTENT_APPLICATION, {0x01, last_number, 0, 0x0B, 0, 0, 0, 0, 0, 0xFF}, 0);
  }
  EXPECT_TRUE(locks.empty());
  this->memory_.only_acknowledges = false;
  this->run_(20000);
  EXPECT_EQ(this->memory_.memory[this->lock_address_], 1);
}

class CustomSettingTest : public SettingTest {
 protected:
  void create() override {
    this->radio_.devices = {&this->memory_};
    this->device_ = std::make_unique<Device>(DEVICE, ANY_TYPE, 3);
    this->written_ = std::make_unique<Setting>(this->device_.get(), 0, 0, 0, 1);  // As the action creates it
    this->hub_->register_device(this->device_.get());
  }
  template<typename F> std::string log_of_(F &&run) {
    const uint32_t baud_rate = logger::global_logger->get_baud_rate();
    logger::global_logger->set_baud_rate(115200);
    ::testing::internal::CaptureStdout();
    run();
    logger::global_logger->set_baud_rate(baud_rate);
    return ::testing::internal::GetCapturedStdout();
  }
  std::string log_of_writing_() {
    return this->log_of_([this] {
      this->device_->write_setting(3, 1, 0x91, 2, 1);
      this->run_(20000);
    });
  }
  /// Nothing keeps the next one from being written.
  void expect_that_writing_works_() {
    const int stored = this->memory_.stored;
    EXPECT_THAT(this->log_of_writing_(), Not(ContainsRegex("not (have been )?written")));
    EXPECT_EQ(this->memory_.stored, stored + 1);
  }
  std::unique_ptr<Setting> written_;
};

TEST_F(CustomSettingTest, WritesOneAfterTheOther) {
  this->pair_();
  EXPECT_EQ(this->memory_.stored, 0);
  this->device_->write_setting(3, 1, 0x91, 2, 1);
  this->device_->write_setting(4, 1, 0x91, 2, 1);  // Too early
  this->run_(3000);
  this->device_->write_setting(3, 1, 0x9D, 0x40B0, 2);
  this->run_(3000);
  EXPECT_EQ(this->memory_.memory,
            (std::map<std::array<uint8_t, 3>, uint8_t>{{{3, 1, 0x91}, 2}, {{3, 1, 0x9D}, 0x40}, {{3, 1, 0x9E}, 0xB0}}));
  EXPECT_EQ(this->memory_.stored, 2);
}

TEST_F(CustomSettingTest, WritesNothingWithAWrongNumber) {
  this->pair_();
  this->device_->write_setting(256, 1, 0x91, 2, 1);
  this->device_->write_setting(3, 256, 0x91, 2, 1);
  this->device_->write_setting(3, 1, 256, 2, 1);
  this->device_->write_setting(3, 1, 255, 2, 2);
  this->device_->write_setting(3, 1, 0x91, 256, 1);
  this->device_->write_setting(3, 1, 0x91, 2, 0);
  this->device_->write_setting(3, 1, 0x91, 2, 3);
  this->run_(3000);
  EXPECT_TRUE(this->memory_.memory.empty());
  this->device_->write_setting(3, 1, 255, 255, 1);
  this->run_(3000);
  EXPECT_EQ(this->memory_.memory.size(), 1u);
}

// It waits while the device does not answer something else
TEST_F(CustomSettingTest, AnotherRequestThatFailsDoesNotDisturbIt) {
  this->pair_();
  for (uint32_t pause = 0; pause < 12000; pause += 500) {
    SCOPED_TRACE(pause);
    const int stored = this->memory_.stored;
    this->memory_.deaf_to = 4;  // To what reads
    this->device_->read_settings(3, 1);
    this->run_(pause);
    this->device_->write_setting(3, 1, 0x91, 2, 1);
    this->run_(20000);
    this->memory_.deaf_to = 0;
    this->run_(20000);
    this->device_->write_setting(3, 1, 0x91, 3, 1);
    this->run_(3000);
    EXPECT_GT(this->memory_.stored, stored);
    EXPECT_EQ(this->memory_.memory[(std::array<uint8_t, 3>{3, 1, 0x91})], 3);
  }
}

// Never without a word, whatever fails: another request, or one of its own steps while a command comes
TEST_F(CustomSettingTest, IsWrittenOrTheLogSaysThatItIsNot) {
  this->pair_();
  for (const uint8_t deaf_to : {4, 5}) {
    int dropped = 0;
    for (uint32_t pause = 0; pause < 7000; pause += 250) {
      SCOPED_TRACE(::testing::Message() << unsigned(deaf_to) << " " << pause);
      delay(10 * 60 * 1000);  // So that there is airtime
      this->run_(1);
      const int stored = this->memory_.stored;
      this->memory_.deaf_to = deaf_to;
      if (deaf_to == 4)
        this->device_->read_settings(3, 1);
      const std::string log = this->log_of_([&] {
        if (deaf_to == 5)
          this->device_->write_setting(3, 1, 0x91, 2, 1);
        this->run_(pause);
        if (deaf_to == 5) {
          this->device_->send_message("86090204c8");
        } else {
          this->device_->write_setting(3, 1, 0x91, 2, 1);
        }
        this->run_(20000);
      });
      const bool is_dropped = this->memory_.stored == stored;
      dropped += is_dropped;
      EXPECT_EQ(log.find("the setting may not have been written") != std::string::npos, is_dropped) << log;
      this->memory_.deaf_to = 0;
      this->run_(5000);
      EXPECT_EQ(this->memory_.stored, stored + !is_dropped);  // Nor later
    }
    EXPECT_GT(dropped, 0);
  }
  this->expect_that_writing_works_();
}

TEST_F(CustomSettingTest, TheLogDoesNotDenyItIfOnlyTheLastAnswerIsLost) {
  this->pair_();
  const std::string log = this->log_of_([this] {
    this->device_->write_setting(3, 1, 0x91, 2, 1);
    this->run_until_([this] { return this->memory_.stored == 1; });
    this->radio_.loss = 1;
    this->run_(20000);
  });
  EXPECT_THAT(log, HasSubstr("the setting may not have been written"));
  EXPECT_THAT(log, Not(HasSubstr("was not written")));
  EXPECT_EQ(this->memory_.stored, 1);
}

// Each time it proves that it is there, the hub asks for the state first
TEST_F(CustomSettingTest, DoesNotGoOnForeverIfTheDeviceNeverAnswers) {
  this->pair_();
  this->memory_.only_acknowledges = true;
  this->device_->request_status();
  EXPECT_THAT(this->log_of_writing_(), HasSubstr("the setting may not have been written"));
  const size_t sent = this->radio_.sent.size();
  this->run_(60000);
  EXPECT_EQ(this->radio_.sent.size(), sent);
  this->memory_.only_acknowledges = false;
  this->expect_that_writing_works_();
}

TEST_F(CustomSettingTest, IsDroppedWithoutAirtime) {
  this->pair_();
  std::string log;
  for (int i = 0; i < 5000 && log.find("airtime used up") == std::string::npos; i++) {
    log = this->log_of_([this] {
      this->device_->read_settings(3, 1);
      this->run_(730);
    });
  }
  ASSERT_THAT(log, HasSubstr("the airtime used up, so a setting may not"));
  EXPECT_THAT(this->log_of_writing_(), HasSubstr("the airtime used up, so a setting may not"));
  for (int i = 0; i < 70; i++) {
    delay(60 * 1000);
    this->run_(1000);
  }
  EXPECT_EQ(this->memory_.stored, 0);
  this->expect_that_writing_works_();
}

// A board does not know it right after the start
TEST_F(CustomSettingTest, IsDroppedWithoutTheTime) {
  this->pair_();
  this->run_(10000);
  this->radio_.forget_listeners();
  std::destroy_at(&this->preferences_);  // Nothing is stored
  std::construct_at(&this->preferences_);
  const auto timestamp = std::exchange(this->clock_.timestamp, 0);
  this->create_();
  this->start_();
  EXPECT_THAT(this->log_of_writing_(), HasSubstr("the airtime used up, so a setting may not"));
  this->clock_.timestamp = timestamp + 1000;
  this->run_(20000);
  EXPECT_EQ(this->memory_.stored, 0);
  this->expect_that_writing_works_();
}

TEST_F(CustomSettingTest, IsDroppedIfTheDeviceWasUnpaired) {
  this->pair_();
  this->hub_->unpair(1);
  this->run_until_([this] { return !this->memory_.paired; });
  this->memory_.next_request = 0;
  this->run_(5000);
  for (int i = 0; i < 2; i++)
    EXPECT_THAT(this->log_of_writing_(), HasSubstr("it was unpaired, so a setting may not"));
  this->pair_again_();
  this->run_(10000);
  EXPECT_EQ(this->memory_.stored, 0);
  this->expect_that_writing_works_();
}

TEST_F(SettingTest, AnActionDoesNotChangeWhereASettingOfAKnownModelIs) {
  this->pair_();
  const auto before = this->memory_.memory;
  this->device_->write_setting(3, 1, 0x91, 2, 1);
  this->run_(3000);
  EXPECT_EQ(this->memory_.memory, before);
  this->lock_->set(1);
  this->run_(3000);
  EXPECT_EQ(this->memory_.memory[this->lock_address_], 1);
}

TEST_F(CustomSettingTest, IsDroppedWhenTheDeviceIsPaired) {
  this->pair_();
  // In each step of the setting
  for (uint32_t delay = 0; delay < 400; delay += 20) {
    SCOPED_TRACE(delay);
    this->memory_.forget();
    this->hub_->pair(1, QR_CODE);
    this->memory_.next_request = this->radio_.now + 200;
    this->run_(delay);
    this->device_->write_setting(3, 1, 0x91, 2, 1);
    this->run_until_([this] { return this->memory_.paired; });
    this->run_(20000);
    const int stored = this->memory_.stored;
    this->device_->write_setting(3, 1, 0x91, 3, 1);
    this->run_(3000);
    EXPECT_EQ(this->memory_.stored, stored + 1);
  }
}

TEST_F(CustomSettingTest, WritesNothingLater) {
  this->pair_();
  this->radio_.loss = 1;
  this->device_->write_setting(3, 1, 0x91, 2, 1);
  this->run_(60000);
  this->radio_.loss = 0;
  this->memory_.report(this->memory_.status());
  this->run_(10000);
  EXPECT_EQ(this->memory_.stored, 0);
  this->device_->write_setting(3, 1, 0x91, 3, 1);
  this->run_(3000);
  EXPECT_EQ(this->memory_.stored, 1);
  // Nor after a restart or a reset, also if it was read since
  this->device_->read_settings(3, 1);
  this->run_(3000);
  EXPECT_EQ(this->memory_.reads, 1);
  this->pair_again_();
  this->run_(3000);
  this->restart_();
  this->run_(10000);
  EXPECT_EQ(this->memory_.stored, 1);
}

TEST_F(CustomSettingTest, SaysThatNothingIsReadFromADeviceThatWasUnpaired) {
  this->pair_();
  this->hub_->unpair(1);
  this->run_until_([this] { return !this->memory_.paired; });
  this->memory_.next_request = 0;
  this->run_(5000);
  const size_t sent = this->radio_.sent.size();
  const std::string log = this->log_of_([this] {
    this->device_->read_settings(3, 1);
    this->run_(20000);
  });
  EXPECT_EQ(this->radio_.sent.size(), sent);
  EXPECT_THAT(log, HasSubstr("Device 1: it was unpaired, so a setting may not"));
}

TEST_F(CustomSettingTest, UnpairingDoesNotDenyItIfOnlyTheLastAnswerIsLost) {
  this->radio_.is_polite = true;
  this->pair_();
  const std::string log = this->log_of_([this] {
    this->device_->write_setting(3, 1, 0x91, 2, 1);
    this->run_until_([this] { return this->memory_.stored == 1; });
    this->radio_.loss = 1;
    this->run_(1000);
    this->memory_.send_again = 0;  // Else its answer could still arrive
    this->radio_.waiting.clear();
    this->radio_.loss = 0;
    this->hub_->unpair(1);
    this->memory_.report(this->memory_.status());
    this->run_(5000);
  });
  EXPECT_FALSE(this->memory_.paired);
  EXPECT_THAT(log, HasSubstr("it was unpaired, so a setting may not have been read or written"));
}

TEST_F(CustomSettingTest, IsNotKeptInFlash) {
  this->pair_();
  this->expect_that_writing_works_();
  uint32_t hash = fnv1a_hash_extend(fnv1a_hash("homematicip setting"), DEVICE);
  for (int i = 0; i < 3; i++)
    hash = fnv1a_hash_extend(hash, uint8_t(0));  // Where the action creates it
  std::array<uint8_t, 10> stored;
  EXPECT_FALSE(global_preferences->make_preference(stored.size(), hash, true).load(stored.data(), stored.size()));
}

TEST_F(CustomSettingTest, WhatWasReadIsNotSentAfterAReset) {
  this->pair_();
  this->expect_that_writing_works_();
  this->memory_.memory[{3, 1, 0x91}] = 9;  // Someone else changed it
  this->device_->read_settings(3, 1);
  this->run_(3000);
  this->pair_again_();
  this->run_(10000);
  EXPECT_EQ(this->memory_.stored, 1);
}

class TwoDevicesSettingTest : public SettingTest {
 protected:
  void create() override {
    SettingTest::create();
    this->other_device_ = std::make_unique<Device>(DEVICE_2, 354, 3);
    this->other_time_ = std::make_unique<Setting>(this->other_device_.get(), 3, 1, 0x9D, 2);
    this->other_time_->set_value_publisher([](uint16_t value) { locks.push_back(value); });
    this->hub_->register_device(this->other_device_.get());
  }
  std::unique_ptr<Device> other_device_;
  std::unique_ptr<Setting> other_time_;
};

TEST_F(TwoDevicesSettingTest, EachHasItsOwnValues) {
  this->pair_();
  this->restart_();
  EXPECT_EQ(times, (std::vector<uint16_t>{0x40B0}));
  EXPECT_TRUE(locks.empty());  // The other one was never set
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
