#include "../common.h"
#include "esphome/components/button/button.h"
#include "esphome/components/mitsubishi_cn105/mitsubishi_cn105_number.h"

namespace esphome::mitsubishi_cn105::testing {

class MitsubishiCN105InstallerNumberTests : public ::testing::Test {
 protected:
  using Result = MitsubishiCN105::InstallerResult;
  MockUARTComponent uart_;
  MitsubishiCN105Component hub_;
  InstallerNumber setting_{&hub_, 125};
  InstallerNumber absent_{&hub_, 163};
  InstallerNumber zero_{&hub_, 105};
  InstallerNumber recovery_{&hub_, 125, true};
  uint32_t now_{0};
  unsigned setting_publications_{0};
  unsigned absent_publications_{0};
  unsigned zero_publications_{0};
  static inline MitsubishiCN105InstallerNumberTests *active;
  static void query_installer_settings(button::Button *);
  button::ApplyButton<query_installer_settings> query_;

  void SetUp() override {
    active = this;
    TestableMitsubishiCN105::test_loop_time_ms = 0;
    this->hub_.set_uart_parent(&this->uart_);
    this->hub_.set_telemetry_request_min_interval(SCHEDULER_DONT_RUN);
    this->hub_.set_installer_publisher([]() {
      active->setting_.publish_installer_setting();
      active->absent_.publish_installer_setting();
      active->zero_.publish_installer_setting();
    });
    for (auto *entity : {&this->setting_, &this->absent_, &this->zero_, &this->recovery_}) {
      entity->traits.set_min_value(1);
      entity->traits.set_max_value(3);
      entity->traits.set_step(1);
    }
    this->setting_.add_on_state_callback([this](float) { this->setting_publications_++; });
    this->absent_.add_on_state_callback([this](float) { this->absent_publications_++; });
    this->zero_.add_on_state_callback([this](float) { this->zero_publications_++; });
    this->hub_.setup();
    this->uart_.tx.clear();
  }

  void tick_(uint32_t advance = 1) {
    this->now_ += advance;
    TestableMitsubishiCN105::test_loop_time_ms = this->now_;
    this->hub_.loop();
  }

  void expect_request_(uint8_t command, uint8_t type = 0x42) {
    ASSERT_EQ(this->uart_.tx.size(), 22);
    EXPECT_EQ(this->uart_.tx[1], type);
    EXPECT_EQ(this->uart_.tx[5], command);
    this->uart_.tx.clear();
  }

  void connect_() {
    this->uart_.push_rx({0xFC, 0x7A, 1, 0x30, 0, 0x55});
    this->tick_();
    this->tick_();
    this->expect_request_(0x02);
    push_settings_response(this->uart_, true, RAW_MODE_HEAT);
    this->tick_();
    ASSERT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_PENDING);
  }

  void start_installer_read_() {
    this->tick_();
    this->expect_request_(0x20);
  }

  void pages_(const std::array<std::array<uint8_t, 16>, 2> &pages = INSTALLER_PAGES) {
    push_installer_page(this->uart_, pages[0]);
    this->tick_();
    EXPECT_TRUE(this->uart_.tx.empty());
    this->tick_();
    this->expect_request_(0x22);
    push_installer_page(this->uart_, pages[1]);
    this->tick_();
    this->tick_();
  }

  void finish_(bool power_on = true) {
    this->tick_();
    this->expect_request_(0x02);
    push_settings_response(this->uart_, power_on, RAW_MODE_HEAT);
    this->tick_();
  }

  void discover_() {
    this->connect_();
    this->start_installer_read_();
    this->pages_();
    EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_READ);
    EXPECT_EQ(this->setting_.state, 2);
    EXPECT_THAT(this->absent_.state, ::testing::IsNan());
    EXPECT_TRUE(this->zero_.has_state());
    EXPECT_EQ(this->zero_.state, 0);
    this->finish_();
  }

  void fail_write_() {
    this->setting_.make_call().set_value(1).perform();
    this->start_installer_read_();
    this->pages_();
    this->expect_request_(0x21, 0x41);
    this->tick_(2000);  // Missing acknowledgement: read back without repeating the write.
    this->expect_request_(0x20);
    this->pages_();  // Equipment still reports value 2.
    ASSERT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_FAILED);
  }
};

void MitsubishiCN105InstallerNumberTests::query_installer_settings(button::Button *) {
  active->hub_.query_installer_settings();
}

TEST_F(MitsubishiCN105InstallerNumberTests, InitialValuesAndNanAreDeduplicated) {
  this->discover_();
  EXPECT_EQ(this->setting_publications_, 1);
  EXPECT_EQ(this->absent_publications_, 1);
  EXPECT_EQ(this->zero_publications_, 1);
  for (unsigned i = 0; i < 3; i++) {
    this->setting_.publish_installer_setting();
    this->absent_.publish_installer_setting();
    this->zero_.publish_installer_setting();
  }
  EXPECT_EQ(this->setting_publications_, 1);
  EXPECT_EQ(this->absent_publications_, 1);
  EXPECT_EQ(this->zero_publications_, 1);
  ASSERT_TRUE(this->hub_.request_installer_settings());
  this->start_installer_read_();
  this->pages_();
  EXPECT_EQ(this->setting_publications_, 1);
  EXPECT_EQ(this->absent_publications_, 1);
  EXPECT_EQ(this->zero_publications_, 1);
}

TEST_F(MitsubishiCN105InstallerNumberTests, OnlyReadbackPublishesAndPowerIsRestoredAfterWrite) {
  this->discover_();
  this->setting_.make_call().set_value(1).perform();
  EXPECT_EQ(this->setting_.state, 2);
  EXPECT_EQ(this->setting_publications_, 1);
  this->start_installer_read_();
  auto fresh = INSTALLER_PAGES;
  fresh[1][11] = 0x67;  // Equipment changed function 125 from the cached 2 to 3.
  fresh[0][2] ^= 1;     // Preserve an unrelated change from the fresh read.
  this->pages_(fresh);
  this->expect_request_(0x21, 0x41);
  push_write_settings_response(this->uart_);
  this->tick_();
  this->tick_();
  this->expect_request_(0x20);
  auto changed = fresh;
  changed[1][11] = 0x65;
  this->pages_(changed);
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_VERIFIED);
  EXPECT_EQ(this->setting_.state, 1);
  EXPECT_EQ(this->setting_publications_, 2);
  EXPECT_EQ(this->absent_publications_, 1);
  this->finish_(false);  // The equipment stopped during the installer write.
  EXPECT_TRUE(this->hub_.status().power_on);
  this->tick_();
  ASSERT_EQ(this->uart_.tx.size(), 22);
  EXPECT_EQ(this->uart_.tx[1], 0x41);
  EXPECT_EQ(this->uart_.tx[6], 1);  // Restore only power, using the ordinary property encoder.
  EXPECT_EQ(this->uart_.tx[8], 1);
}

TEST_F(MitsubishiCN105InstallerNumberTests, InvalidUnavailableAndAlreadySatisfiedRequestsDoNotQueue) {
  this->discover_();
  for (float value : {NAN, INFINITY, -INFINITY, -1.0f, 0.0f, 4.0f, 255.0f, 256.0f, 257.0f, 1.5f, 2.0f}) {
    this->setting_.make_call().set_value(value).perform();
    EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_READ);
  }
  EXPECT_FALSE(this->hub_.request_installer_setting(381, 1));
  EXPECT_FALSE(this->hub_.request_installer_setting(125, 257));
  this->absent_.make_call().set_value(1).perform();
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_READ);
  EXPECT_TRUE(this->uart_.tx.empty());
}

TEST_F(MitsubishiCN105InstallerNumberTests, ReportedZeroCanBeChangedAndPublishedAfterReadback) {
  this->discover_();
  EXPECT_THAT(this->hub_.installer_setting(105), ::testing::Optional(0));
  EXPECT_FALSE(this->hub_.installer_setting(163).has_value());
  this->zero_.make_call().set_value(0).perform();
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_READ);
  this->zero_.make_call().set_value(1).perform();
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_PENDING);
  EXPECT_EQ(this->zero_.state, 0);
  EXPECT_EQ(this->zero_publications_, 1);
  this->start_installer_read_();
  this->pages_();
  ASSERT_EQ(this->uart_.tx.size(), 22);
  EXPECT_EQ(this->uart_.tx[10], 0x15);  // Function 105: change its encoded value from 0 to 1.
  this->expect_request_(0x1F, 0x41);
  push_write_settings_response(this->uart_);
  this->tick_();
  this->tick_();
  this->expect_request_(0x20);
  auto changed = INSTALLER_PAGES;
  changed[0][5] = 0x15;
  this->pages_(changed);
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_VERIFIED);
  EXPECT_THAT(this->hub_.installer_setting(105), ::testing::Optional(1));
  EXPECT_EQ(this->zero_.state, 1);
  EXPECT_EQ(this->zero_publications_, 2);
  EXPECT_EQ(this->setting_publications_, 1);
  EXPECT_EQ(this->absent_publications_, 1);
  this->finish_();
}

TEST_F(MitsubishiCN105InstallerNumberTests, ConcurrentInstallerRequestIsRefusedWithoutOptimisticPublication) {
  this->discover_();
  this->setting_.make_call().set_value(1).perform();
  this->setting_.make_call().set_value(3).perform();
  EXPECT_EQ(this->setting_.state, 2);
  this->start_installer_read_();
  this->pages_();
  ASSERT_EQ(this->uart_.tx.size(), 22);
  EXPECT_EQ(this->uart_.tx[16], 0x65);  // The first request owns the slot.
}

TEST_F(MitsubishiCN105InstallerNumberTests, FailedVerificationPublishesUnknownAndDoesNotRetryWrite) {
  this->discover_();
  this->fail_write_();
  EXPECT_THAT(this->setting_.state, ::testing::IsNan());
  EXPECT_EQ(this->setting_publications_, 2);
  EXPECT_TRUE(this->hub_.status_has_warning());
  this->finish_(false);
  EXPECT_TRUE(this->hub_.status().power_on);
  this->tick_();
  this->expect_request_(0x01, 0x41);
  push_write_settings_response(this->uart_);
  this->tick_();
  this->tick_(30000);
  this->expect_request_(0x02);  // Discovery succeeded earlier, so no automatic installer reread.
  push_settings_response(this->uart_, true, RAW_MODE_HEAT);
  this->tick_();
  this->tick_();
  EXPECT_TRUE(this->uart_.tx.empty());
}

TEST_F(MitsubishiCN105InstallerNumberTests, ExplicitQueryRecoversFailedWriteWithoutWritingInstallerSettings) {
  this->discover_();
  this->fail_write_();
  EXPECT_THAT(this->setting_.state, ::testing::IsNan());
  EXPECT_TRUE(this->hub_.status_has_warning());

  this->query_.press();  // Do not replace the snapshot before climate reconciliation.
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_FAILED);
  EXPECT_TRUE(this->uart_.tx.empty());
  this->finish_();
  EXPECT_TRUE(this->uart_.tx.empty());

  for (float value : {1.0f, 2.0f, 3.0f}) {
    this->setting_.make_call().set_value(value).perform();
    EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_FAILED);
  }
  this->query_.press();
  ASSERT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_PENDING);
  EXPECT_THAT(this->setting_.state, ::testing::IsNan());
  this->query_.press();  // A repeated press must not restart the active transaction.
  this->start_installer_read_();
  auto fresh = INSTALLER_PAGES;
  fresh[1][11] = 0x67;  // Observe value 3; do not repeat the earlier request for 1.
  this->pages_(fresh);
  ASSERT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_READ);
  EXPECT_TRUE(this->uart_.tx.empty());  // No installer write follows the two page reads.
  EXPECT_EQ(this->setting_.state, 3);
  EXPECT_EQ(this->setting_publications_, 3);
  EXPECT_FALSE(this->hub_.status_has_warning());

  this->finish_(false);  // A read-only query can still stop the unit.
  EXPECT_TRUE(this->hub_.status().power_on);
  this->tick_();
  ASSERT_EQ(this->uart_.tx.size(), 22);
  EXPECT_EQ(this->uart_.tx[1], 0x41);
  EXPECT_EQ(this->uart_.tx[5], 0x01);  // Restore through ordinary climate control.
  EXPECT_EQ(this->uart_.tx[6], 0x01);  // Only power is written.
  EXPECT_EQ(this->uart_.tx[8], 1);
}

TEST_F(MitsubishiCN105InstallerNumberTests, QueryBeforeInitializationDoesNotQueue) {
  this->query_.press();
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_IDLE);
  EXPECT_TRUE(this->uart_.tx.empty());
}

TEST_F(MitsubishiCN105InstallerNumberTests, OptInWriteRecoveryUsesFreshPagesAndVerifiesNewRequest) {
  this->discover_();
  this->fail_write_();

  this->recovery_.make_call().set_value(3).perform();
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_FAILED);  // Restoration still pending.
  this->finish_();
  this->setting_.make_call().set_value(3).perform();
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_FAILED);  // Default behavior is unchanged.
  this->recovery_.make_call().set_value(3).perform();
  ASSERT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_PENDING);
  this->start_installer_read_();
  auto fresh = INSTALLER_PAGES;
  fresh[0][2] ^= 1;
  this->pages_(fresh);
  this->expect_request_(0x21, 0x41);
  push_write_settings_response(this->uart_);
  this->tick_();
  this->tick_();
  this->expect_request_(0x20);
  fresh[1][11] = 0x67;
  this->pages_(fresh);
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_VERIFIED);
  EXPECT_EQ(this->setting_.state, 3);
  EXPECT_FALSE(this->hub_.status_has_warning());
}

TEST_F(MitsubishiCN105InstallerNumberTests, OptInRecoveryCannotWriteAFunctionMissingFromFreshPages) {
  this->discover_();
  this->fail_write_();
  this->finish_();
  this->recovery_.make_call().set_value(3).perform();
  ASSERT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_PENDING);
  this->start_installer_read_();
  auto fresh = INSTALLER_PAGES;
  fresh[1][11] = 0;  // Previously discovered function is now absent.
  this->pages_(fresh);
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_REFUSED);
  EXPECT_TRUE(this->hub_.status_has_warning());
  EXPECT_TRUE(this->uart_.tx.empty());
  this->finish_();
}

TEST_F(MitsubishiCN105InstallerNumberTests, CancelledWriteRetainsPreviouslyReadValues) {
  this->discover_();
  this->setting_.make_call().set_value(1).perform();
  this->start_installer_read_();
  this->hub_.set_target_temperature(23);
  auto fresh = INSTALLER_PAGES;
  fresh[0].fill(0);
  fresh[0][0] = 0x20;
  push_installer_page(this->uart_, fresh[0]);
  this->tick_();
  this->tick_();
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_REFUSED);
  EXPECT_EQ(this->setting_.state, 2);
  EXPECT_EQ(this->zero_.state, 0);
  EXPECT_TRUE(this->hub_.status_has_warning());
  EXPECT_TRUE(this->uart_.tx.empty());
  this->finish_();
  this->tick_();
  this->expect_request_(0x01, 0x41);
}

TEST_F(MitsubishiCN105InstallerNumberTests, ClimateWriteAcknowledgementClearsRestoreWarning) {
  this->connect_();
  this->start_installer_read_();
  this->pages_();
  this->finish_(false);
  this->tick_();
  this->expect_request_(0x01, 0x41);
  push_frame(this->uart_, std::array<uint8_t, 21>{0xFC, 0x61, 1, 0x30, 0x10, 0x01});
  this->tick_();
  ASSERT_TRUE(this->hub_.status_has_warning());
  this->tick_();
  this->expect_request_(0x02);
  push_settings_response(this->uart_, false, RAW_MODE_HEAT);
  this->tick_();

  this->hub_.set_remote_temperature(23);
  this->tick_();
  this->expect_request_(0x07, 0x41);
  push_write_settings_response(this->uart_);
  this->tick_();
  EXPECT_TRUE(this->hub_.status_has_warning());

  this->hub_.set_power(true);
  this->tick_();
  this->expect_request_(0x01, 0x41);
  push_write_settings_response(this->uart_);
  this->tick_();
  EXPECT_FALSE(this->hub_.status_has_warning());
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_READ);
}

TEST_F(MitsubishiCN105InstallerNumberTests, NonzeroWriteResponseStartsReadbackWithoutWaitingOrRetrying) {
  this->discover_();
  this->setting_.make_call().set_value(1).perform();
  this->start_installer_read_();
  this->pages_();
  this->expect_request_(0x21, 0x41);
  push_frame(this->uart_, std::array<uint8_t, 21>{0xFC, 0x61, 1, 0x30, 0x10, 0x01});
  this->tick_();
  this->tick_();  // Do not wait for the 2-second missing-ACK timeout.
  this->expect_request_(0x20);
  this->pages_();
  EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_FAILED);
  EXPECT_THAT(this->setting_.state, ::testing::IsNan());
  EXPECT_TRUE(this->hub_.status_has_warning());
  this->finish_();
}

TEST_F(MitsubishiCN105InstallerNumberTests, SuccessfulDiscoveryDoesNotRepeatOnClimateChangesOrPolling) {
  this->discover_();
  this->tick_(30000);
  this->expect_request_(0x02);
  push_settings_response(this->uart_, true, RAW_MODE_HEAT);
  this->tick_();
  this->hub_.set_target_temperature(23);
  this->hub_.set_mode(MitsubishiCN105::Mode::COOL);
  this->hub_.set_fan_mode(MitsubishiCN105::FanMode::SPEED_1);
  this->tick_();
  this->expect_request_(0x01, 0x41);
  push_write_settings_response(this->uart_);
  this->tick_();
  this->tick_(30000);
  this->expect_request_(0x02);
  push_settings_response(this->uart_, true, RAW_MODE_COOL);
  this->tick_();
  this->tick_();
  EXPECT_TRUE(this->uart_.tx.empty());
  EXPECT_EQ(this->setting_publications_, 1);
}

TEST_F(MitsubishiCN105InstallerNumberTests, DiscoveryRetriesAreBoundedAndRestoreAfterReadFailure) {
  this->connect_();
  for (unsigned attempt = 0; attempt < 3; attempt++) {
    SCOPED_TRACE(attempt);
    if (attempt != 0) {
      this->tick_(30000);
      this->expect_request_(0x02);  // Ordinary polling and queueing the retry.
      push_settings_response(this->uart_, true, RAW_MODE_HEAT);
      this->tick_();
      this->tick_();
      this->expect_request_(0x20);  // Resume the queued installer read after the normal status response.
    } else {
      this->start_installer_read_();
    }
    this->tick_(2000);
    this->expect_request_(0x22);
    this->tick_(2000);
    EXPECT_EQ(this->hub_.installer_result(), Result::INSTALLER_RESULT_FAILED);
    EXPECT_TRUE(this->uart_.tx.empty());
    this->finish_(false);
    EXPECT_TRUE(this->hub_.status().power_on);
    this->tick_();
    this->expect_request_(0x01, 0x41);
    push_write_settings_response(this->uart_);
    this->tick_();
  }
  this->tick_(30000);
  this->expect_request_(0x02);
  push_settings_response(this->uart_, true, RAW_MODE_HEAT);
  this->tick_();
  this->tick_();
  EXPECT_TRUE(this->uart_.tx.empty());
  EXPECT_EQ(this->setting_publications_, 1);  // Repeated unknown values are deduplicated.
}

}  // namespace esphome::mitsubishi_cn105::testing
