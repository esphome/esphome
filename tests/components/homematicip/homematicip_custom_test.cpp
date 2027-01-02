#ifdef USE_HOST
#include "fake_device.h"

#include <gmock/gmock.h>

#include "esphome/components/logger/logger.h"

namespace esphome::homematicip::testing {

using ::testing::HasSubstr;
using ::testing::Not;

class CustomDeviceTest : public AccessPointTest {
 protected:
  void create() override {
    this->radio_.devices = {&this->switch_};
    this->device_ = std::make_unique<Device>(DEVICE, ANY_TYPE, this->switch_.state_channel);
    this->hub_->register_device(this->device_.get());
    this->device_->add_on_message_callback(
        [this](std::span<const uint8_t> message) { this->messages_.emplace_back(message.begin(), message.end()); });
  }
  /// Pairs it as device 255.
  void pair_second_(FakeDevice &device) {
    device.label_key = LABEL_KEY_2;
    device.sgtin = SGTIN_2;
    this->radio_.devices.push_back(&device);
    this->hub_->pair(255, QR_CODE_2);
    device.next_request = millis() + 1;
    this->run_(15000);
  }

  /// What the log shows while this runs. Without a baud rate, the logger writes nothing.
  template<typename F> std::string log_of_(F &&run) {
    const uint32_t baud_rate = logger::global_logger->get_baud_rate();
    logger::global_logger->set_baud_rate(115200);
    ::testing::internal::CaptureStdout();
    run();
    logger::global_logger->set_baud_rate(baud_rate);
    return ::testing::internal::GetCapturedStdout();
  }

  FakeSwitch switch_{this->radio_};
  FakeSwitch switch_2_{this->radio_};
  std::unique_ptr<Device> device_;
  std::unique_ptr<Device> known_;
  std::vector<Bytes> messages_;
};

TEST_F(CustomDeviceTest, PairsADeviceOfAnyType) {
  this->switch_.type = 592;
  this->pair_(this->switch_);
}

// People send us this log
TEST_F(CustomDeviceTest, ShowsWhatItIsAndAllMessages) {
  this->switch_.version = 0x81;
  const std::string pairing = this->log_of_([this] { this->pair_(this->switch_); });
  EXPECT_THAT(pairing, HasSubstr("Device 1 is of type 355, firmware 1.22.8, mode 0003"));
  EXPECT_THAT(pairing, HasSubstr("Device 1 is to get a1"));
  EXPECT_THAT(pairing, Not(HasSubstr("sleeps")));
  EXPECT_THAT(pairing, Not(HasSubstr("content type")));
  this->switch_.relay = true;
  const std::string report = this->log_of_([this] {
    this->switch_.report(this->switch_.status());
    this->run_(1000);
  });
  EXPECT_THAT(report, HasSubstr("Device 1 sent 05"));
  // After a restart, the hub cannot be sure yet
  this->restart_unverified_();
  this->messages_.clear();
  const std::string first = this->log_of_([this] {
    this->switch_.report(this->switch_.status());
    this->run_(100);
  });
  EXPECT_THAT(first, HasSubstr("Device 1 may have sent 05"));
  EXPECT_TRUE(this->messages_.empty());
}

// Or it would look as if the device sent nothing
TEST_F(CustomDeviceTest, ShowsWhatTheHubCannotUse) {
  this->pair_(this->switch_);
  this->messages_.clear();
  const std::string log = this->log_of_([this] {
    this->switch_.send(Content::CONTENT_APPLICATION, {0x05, 0x42}, 0);
    this->run_(1000);
    this->switch_.send(Content::CONTENT_NETWORK_MANAGEMENT, {0x77, 0x01}, 0);
    this->run_(1000);
    this->switch_.request_counter();
    this->run_(1000);
  });
  EXPECT_THAT(log, HasSubstr("Device 1 also sent 0542"));
  EXPECT_THAT(log, HasSubstr("Device 1 also sent something of content type 1, which starts with 77"));
  EXPECT_THAT(log, Not(HasSubstr("7701")));
  EXPECT_THAT(log, Not(HasSubstr("content type 4")));
  this->restart_unverified_();
  const std::string first = this->log_of_([this] {
    this->switch_.send(Content::CONTENT_NETWORK_MANAGEMENT, {0x77, 0x01}, 0);
    this->run_(100);
  });
  EXPECT_THAT(first, HasSubstr("Device 1 may have sent something of content type 1, which starts with 77"));
  EXPECT_TRUE(this->messages_.empty());
}

TEST_F(CustomDeviceTest, SaysThatADeviceSleeps) {
  this->switch_.mode = 4;
  EXPECT_THAT(this->log_of_([this] { this->pair_(this->switch_); }), HasSubstr("Device 1: it sleeps"));
}

// The number of a device that anyone could find in a published log
TEST_F(CustomDeviceTest, ShowsOnlyTheEndOfASerialNumber) {
  this->switch_.sgtin = {0x30, 0x14, 0xF7, 0x11, 0xA0, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE};
  this->start_();
  const std::string log = this->log_of_([this] {
    this->switch_.request_pairing();
    this->run_(1000);
  });
  EXPECT_THAT(log, HasSubstr("Device ...BCDE of type 355 wants to be paired"));
}

TEST_F(CustomDeviceTest, HandsOnEachMessageOnce) {
  this->pair_(this->switch_);
  this->messages_.clear();
  this->radio_.lose_from_access_point = 1;  // So the device sends it again
  this->switch_.switch_by_hand(true);
  this->run_(1000);
  ASSERT_EQ(this->messages_.size(), 1u);
  EXPECT_EQ(this->messages_[0][0] & 0x3F, 5);
  EXPECT_EQ(Bytes(this->messages_[0].begin() + 2, this->messages_[0].end()), this->switch_.status());
}

// With a lambda. The answers come here as well, as nothing else shows whether it was carried out.
TEST_F(CustomDeviceTest, CanBeControlledAndShowsTheAnswers) {
  this->pair_(this->switch_);
  this->messages_.clear();
  this->device_->send_command({COMMAND_SET_LEVEL, this->switch_.command_channel(), LEVEL_ON});
  this->run_(3000);
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_TRUE(std::ranges::any_of(this->messages_, [this](const Bytes &message) {
    const auto state = find_value(message, 8, this->switch_.command_channel());
    return !state.empty() && state[0] == 0x42;
  }));
}

TEST_F(CustomDeviceTest, SendsACommandAsTheLogShowsIt) {
  this->pair_(this->switch_);
  ASSERT_EQ(this->switch_.command_channel(), 4);
  const std::string log = this->log_of_([this] {
    this->device_->send_message("86090204c8");
    this->run_(3000);
  });
  EXPECT_TRUE(this->switch_.relay);
  EXPECT_THAT(log, HasSubstr("Device 1 is to get 86"));
  EXPECT_THAT(log, HasSubstr("0204c8"));
  // With all parameters, and other flags. It turns itself off again.
  this->device_->send_message("0600020400000000C8");
  this->run_(3000);
  EXPECT_EQ(this->switch_.last_command, (Bytes{2, 4, 0, 0, 0, 0, 0xC8}));
}

TEST_F(CustomDeviceTest, SaysThatACommandWasReplaced) {
  this->pair_(this->switch_);
  const int commands = this->switch_.commands;
  const std::string log = this->log_of_([this] {
    this->device_->send_message("860902040000000000");
    this->device_->send_message("86090204c8");
    this->run_(3000);
  });
  EXPECT_THAT(log, HasSubstr("This command replaces the last one"));
  EXPECT_EQ(this->switch_.commands, commands + 1);
  EXPECT_TRUE(this->switch_.relay);
}

// At any moment until the hub gives up. Once it was sent, the device may have carried it out.
TEST_F(CustomDeviceTest, SaysThatACommandWasReplacedOnlyIfItWasNotSent) {
  this->pair_(this->switch_);
  int sent = 0, not_sent = 0;
  for (uint32_t pause = 0; pause < 8000; pause += 100) {
    SCOPED_TRACE(pause);
    this->radio_.loss = 0;
    this->run_(20000);
    delay(5 * 60 * 1000);
    this->run_(1);
    this->radio_.loss = 1;
    if (pause % 200 == 0) {  // Then the hub first asks for the counter
      this->device_->request_status();
      this->run_(20000);
    }
    const std::string first = this->log_of_([&] {
      this->device_->send_message("86090204c8");
      this->run_(pause);
    });
    if (first.find("Device 1: no reply") != std::string::npos)
      continue;
    const bool was_sent = first.find("Device 1 is to get 86") != std::string::npos;
    (was_sent ? sent : not_sent)++;
    const std::string second = this->log_of_([this] { this->device_->send_message("860902040000000000"); });
    EXPECT_EQ(second.find("This command replaces") == std::string::npos, was_sent);
  }
  EXPECT_GT(sent, 0);
  EXPECT_GT(not_sent, 0);
}

TEST_F(CustomDeviceTest, SendsNothingElse) {
  this->pair_(this->switch_);
  const int commands = this->switch_.commands;
  // Empty, half a byte, no command, too long, no hexadecimal digits, a setting and a request
  for (const char *const message :
       {"", "86090204c", "8609", "860902040000000000c8", "8609020xc8", "c10903080111", "a10903"}) {
    SCOPED_TRACE(message);
    const std::string log = this->log_of_([&] {
      this->device_->send_message(message);
      this->run_(3000);
    });
    EXPECT_THAT(log, HasSubstr("Only a command can be sent"));
    EXPECT_THAT(log, Not(HasSubstr("is to get")));
  }
  EXPECT_EQ(this->switch_.commands, commands);
}

// The log of all others stays short
TEST_F(CustomDeviceTest, ShowsNoMessagesOfAKnownModel) {
  this->known_ = std::make_unique<Device>(DEVICE_2, this->switch_2_.type, this->switch_2_.state_channel);
  this->hub_->register_device(this->known_.get());
  this->pair_(this->switch_);
  const std::string log = this->log_of_([this] {
    this->pair_second_(this->switch_2_);
    this->known_->send_command({COMMAND_SET_LEVEL, this->switch_2_.command_channel(), LEVEL_ON});
    this->switch_2_.report(this->switch_2_.status());
    this->run_(3000);
    this->switch_2_.send(Content::CONTENT_APPLICATION, {0x05, 0x42}, 0);
    this->run_(1000);
  });
  EXPECT_TRUE(this->switch_2_.relay);
  EXPECT_THAT(log, HasSubstr("Device 255: paired"));
  EXPECT_THAT(log, Not(HasSubstr("Device 255 ")));
}

// Someone else could have recorded it
TEST_F(CustomDeviceTest, HandsOnNoRecording) {
  this->pair_(this->switch_);
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(1000);
  this->messages_.clear();
  this->radio_.waiting.emplace_back(0, recorded);
  this->run_(1000);
  EXPECT_TRUE(this->messages_.empty());
}

// Unlike that of other devices, it is not used afterwards, as it may start something
TEST_F(CustomDeviceTest, DoesNotHandOnTheFirstMessageOfADeviceThatIsBack) {
  this->pair_(this->switch_);
  this->radio_.loss = 1;
  this->device_->request_status();
  this->run_(20000);
  this->radio_.loss = 0;
  this->messages_.clear();
  this->switch_.switch_by_hand(true);
  this->run_(5000);
  EXPECT_FALSE(this->messages_.empty());  // The answer to the hub
  EXPECT_EQ(std::ranges::count_if(this->messages_, [](const Bytes &message) { return (message[2] & 0x20) == 0; }), 0);
}

// The hub does not know the counter then, and the next frame of the device has the one after that of the recording
TEST_F(CustomDeviceTest, HandsOnNoRecordingAfterARestart) {
  this->pair_(this->switch_);
  const Bytes recorded = this->switch_.switch_by_hand(true);
  this->run_(1000);
  ASSERT_FALSE(this->messages_.empty());
  this->restart_unverified_();
  this->messages_.clear();
  this->radio_.waiting.emplace_back(0, recorded);
  this->run_(5000);
  EXPECT_FALSE(this->messages_.empty());  // The answer to the hub
  EXPECT_EQ(std::ranges::count_if(this->messages_, [](const Bytes &message) { return (message[2] & 0x20) == 0; }), 0);
}

}  // namespace esphome::homematicip::testing
#endif
