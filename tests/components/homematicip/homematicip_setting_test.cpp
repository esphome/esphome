#ifdef USE_HOST
#include "fake_device.h"

namespace esphome::homematicip::testing {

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
  void pair_again_() {
    this->memory_.forget();
    this->memory_.memory.clear();
    this->hub_->pair(1, QR_CODE);
    this->memory_.next_request = this->radio_.now + 1;
    while (!this->memory_.paired)
      this->run_(1);
  }
  uint16_t stored_time_() { return this->memory_.memory[{3, 1, 0x9D}] << 8 | this->memory_.memory[{3, 1, 0x9E}]; }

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
    delay(60000);  // Otherwise the airtime would be used up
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
  while (this->memory_.not_stored.empty())
    this->run_(1);
  this->memory_.is_configured = this->memory_.knows_counter = false;
  this->memory_.not_stored.clear();
  this->memory_.report(this->memory_.status(), this->radio_.now + 2000);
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
    delay(60000);  // Otherwise the airtime would be used up
    this->lock_->set(pause % 2);
    this->run_(pause);
    this->lock_->set(pause % 2);
    this->run_(3000);
    ASSERT_EQ(this->memory_.memory[this->lock_address_], pause % 2) << pause;
    ASSERT_EQ(locks.back(), pause % 2) << pause;
  }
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

TEST_F(SettingTest, ANewInitialValueReplacesTheOldOne) {
  this->pair_();
  EXPECT_EQ(this->stored_time_(), 0x40B0);
  this->run_(10000);
  this->radio_.forget_listeners();
  this->create_();
  this->time_->set_initial(0x428A);  // Only the configuration is new
  this->start_();
  this->run_(10000);
  EXPECT_EQ(this->stored_time_(), 0x428A);
  this->pair_again_();
  this->run_(10000);
  EXPECT_EQ(this->stored_time_(), 0x428A);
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

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
