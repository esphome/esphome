#include "../common.h"
#include "esphome/core/optional.h"

namespace esphome::mitsubishi_cn105::testing {

struct MitsubishiCN105TestsContext {
  MockUARTComponent uart;
  uart::UARTDevice device{&uart};
  TestableMitsubishiCN105 sut{device};

  MitsubishiCN105TestsContext() { this->sut.set_current_time(0); }
};

TEST(MitsubishiCN105Tests, InitSendsConnectPacket) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.set_current_time(123);
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::NOT_CONNECTED);
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.operation_start_ms_, 0);

  ctx.sut.initialize();

  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::CONNECTING);
  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x5A, 0x01, 0x30, 0x02, 0xCA, 0x01, 0xA8));
  EXPECT_EQ(ctx.sut.operation_start_ms_, 123);
}

TEST(MitsubishiCN105Tests, ConnectAndUpdateStatus) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.initialize();
  ctx.uart.tx.clear();  // Remove first connect packet bytes

  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::CONNECTING);
  EXPECT_EQ(ctx.sut.operation_start_ms_, 0);

  // Connect response
  ctx.uart.push_rx({0xFC, 0x7A, 0x01, 0x30, 0x00, 0x55});

  ctx.sut.set_current_time(200);
  ASSERT_FALSE(ctx.sut.update());

  // All bytes from UART should be consumed
  EXPECT_TRUE(ctx.uart.rx.empty());
  // Defer the first settings request (0x02) until the next update.
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::DEFERRED_STATUS_REQUEST);
  EXPECT_TRUE(ctx.uart.tx.empty());

  ctx.sut.set_current_time(201);
  ASSERT_FALSE(ctx.sut.update());

  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::UPDATING_STATUS);
  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x42, 0x01, 0x30, 0x10, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7B));
  EXPECT_EQ(ctx.sut.operation_start_ms_, 201);

  // Clear TX bytes.
  ctx.uart.tx.clear();

  // Settings response
  ctx.uart.push_rx({0xFC, 0x62, 0x01, 0x30, 0x10, 0x02, 0x00, 0x00, 0x00, 0x08, 0x07,
                    0x00, 0x04, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3C});

  // Settings should still have initial values
  EXPECT_FALSE(ctx.sut.status().power_on);
  EXPECT_THAT(ctx.sut.status().target_temperature, ::testing::IsNan());
  EXPECT_EQ(ctx.sut.status().mode, MitsubishiCN105::Mode::UNKNOWN);
  EXPECT_EQ(ctx.sut.status().fan_mode, MitsubishiCN105::FanMode::UNKNOWN);
  EXPECT_EQ(ctx.sut.status().vane_mode, MitsubishiCN105::VaneMode::UNKNOWN);
  EXPECT_EQ(ctx.sut.status().wide_vane_mode, MitsubishiCN105::WideVaneMode::UNKNOWN);

  ctx.sut.set_current_time(300);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_TRUE(ctx.uart.rx.empty());

  // Check settings that we just read from received package
  EXPECT_FALSE(ctx.sut.status().power_on);
  EXPECT_EQ(ctx.sut.status().target_temperature, 24.0f);
  EXPECT_EQ(ctx.sut.status().mode, MitsubishiCN105::Mode::AUTO);
  EXPECT_EQ(ctx.sut.status().fan_mode, MitsubishiCN105::FanMode::AUTO);
  EXPECT_EQ(ctx.sut.status().vane_mode, MitsubishiCN105::VaneMode::POSITION_4);
  EXPECT_EQ(ctx.sut.status().wide_vane_mode, MitsubishiCN105::WideVaneMode::SWING);

  // Defer the telemetry request (0x03) until the next update.
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::DEFERRED_STATUS_REQUEST);
  EXPECT_TRUE(ctx.uart.tx.empty());

  ctx.sut.set_current_time(301);
  ASSERT_FALSE(ctx.sut.update());

  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::UPDATING_STATUS);
  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x42, 0x01, 0x30, 0x10, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7A));
  EXPECT_EQ(ctx.sut.operation_start_ms_, 301);

  // Clear TX bytes.
  ctx.uart.tx.clear();

  // Queue a setting while waiting for telemetry.
  ctx.sut.set_power(true);

  // Telemetry response
  ctx.uart.push_rx({0xFC, 0x62, 0x01, 0x30, 0x10, 0x03, 0x00, 0x00, 0x0B, 0x00, 0x00,
                    0xAA, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA5});

  // Room temperature from telemetry should still have initial value
  EXPECT_THAT(ctx.sut.status().room_temperature, ::testing::IsNan());

  ctx.sut.set_current_time(400);
  EXPECT_FALSE(ctx.sut.is_status_initialized());
  ASSERT_TRUE(ctx.sut.update());
  EXPECT_TRUE(ctx.uart.rx.empty());
  EXPECT_TRUE(ctx.sut.is_status_initialized());

  // Check room temperature we just read from telemetry package
  EXPECT_EQ(ctx.sut.status().room_temperature, 21.0f);

  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  EXPECT_EQ(ctx.sut.operation_start_ms_, 400);

  // Apply the pending setting on the next update, outside RX processing.
  ctx.sut.set_current_time(401);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::APPLYING_SETTINGS);
  EXPECT_FALSE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.operation_start_ms_, 401);
}

// Sends the deferred status request and returns its message type.
static uint8_t send_deferred_status_request(MitsubishiCN105TestsContext &ctx, uint32_t now) {
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::DEFERRED_STATUS_REQUEST);
  ctx.uart.tx.clear();
  ctx.sut.set_current_time(now);
  EXPECT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::UPDATING_STATUS);
  return ctx.uart.tx.size() > 5 ? ctx.uart.tx[5] : 0;
}

// Answers the pending 0x02 request at `now` and the 0x03 request, leaving the 0x06 request sent at now + 3 ms.
static void answer_until_operating_status_request(MitsubishiCN105TestsContext &ctx, uint32_t now, bool power_on = false,
                                                  uint8_t raw_mode = RAW_MODE_AUTO) {
  push_settings_response(ctx.uart, power_on, raw_mode);
  ctx.sut.set_current_time(now);
  ASSERT_FALSE(ctx.sut.update());
  ASSERT_EQ(send_deferred_status_request(ctx, now + 1), 0x03);
  push_room_temperature_response(ctx.uart);
  ctx.sut.set_current_time(now + 2);
  // Initialized, but the publish waits for the end of the chain.
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_TRUE(ctx.sut.is_status_initialized());
  ASSERT_EQ(send_deferred_status_request(ctx, now + 3), 0x06);
  ctx.uart.tx.clear();
}

// Connects and answers 0x02 and 0x03, leaving the 0x06 request sent at 105 ms.
static void run_until_operating_status_request(MitsubishiCN105TestsContext &ctx, bool power_on = false,
                                               uint8_t raw_mode = RAW_MODE_AUTO) {
  ctx.sut.initialize();
  ctx.uart.push_rx({0xFC, 0x7A, 0x01, 0x30, 0x00, 0x55});
  ctx.sut.set_current_time(100);
  ASSERT_FALSE(ctx.sut.update());
  ASSERT_EQ(send_deferred_status_request(ctx, 101), 0x02);
  answer_until_operating_status_request(ctx, 102, power_on, raw_mode);
}

// Completes the first chain with operating = true, publishing at 106 ms.
static void run_until_status_published(MitsubishiCN105TestsContext &ctx, bool power_on = false,
                                       uint8_t raw_mode = RAW_MODE_AUTO) {
  run_until_operating_status_request(ctx, power_on, raw_mode);
  push_operating_status_response(ctx.uart, true);
  ctx.sut.set_current_time(106);
  ASSERT_TRUE(ctx.sut.update());
}

static void test_installer_read(bool page2_received, bool status_received, bool power_on = false,
                                bool reset_power = false, bool newer_off = false, uint8_t mode = RAW_MODE_AUTO) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, power_on, mode);
  if (power_on) {
    ASSERT_TRUE(ctx.sut.status().power_on);
    ASSERT_TRUE(ctx.sut.status().operating);
  }
  ctx.uart.tx.clear();
  ASSERT_TRUE(ctx.sut.request_installer_settings());
  ctx.sut.set_current_time(107);
  EXPECT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::STATE_READING_INSTALLER_SETTINGS);
  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x42, 0x01, 0x30, 0x10, 0x20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                  0, 0, 0, 0, 0x5D));
  ctx.uart.tx.clear();
  // Synthetic read response; no assumptions about the settings encoding.
  push_frame(ctx.uart, std::array<uint8_t, 21>{0xFC, 0x62, 0x01, 0x30, 0x10, 0x20});
  ctx.sut.set_current_time(110);
  EXPECT_FALSE(ctx.sut.update());
  EXPECT_TRUE(ctx.uart.tx.empty());
  ctx.sut.set_current_time(111);
  EXPECT_FALSE(ctx.sut.update());
  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x42, 0x01, 0x30, 0x10, 0x22, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                                  0, 0, 0, 0, 0x5B));
  ctx.uart.tx.clear();
  if (page2_received) {
    push_frame(ctx.uart, std::array<uint8_t, 21>{0xFC, 0x62, 0x01, 0x30, 0x10, 0x22});
    ctx.sut.set_current_time(112);
    EXPECT_FALSE(ctx.sut.update());
    ctx.sut.set_current_time(113);
    EXPECT_FALSE(ctx.sut.update());
    EXPECT_EQ(ctx.sut.installer_result(), MitsubishiCN105::InstallerResult::INSTALLER_RESULT_READ);
    ASSERT_EQ(send_deferred_status_request(ctx, 114), 0x02);
    ctx.uart.tx.clear();
    if (status_received) {
      if (newer_off)
        ctx.sut.set_power(false);
      push_settings_response(ctx.uart, power_on && !reset_power, mode);
      ctx.sut.set_current_time(115);
      ctx.sut.update();
      EXPECT_TRUE(ctx.uart.rx.empty());
      EXPECT_TRUE(ctx.uart.tx.empty());
      if (reset_power) {
        EXPECT_EQ(ctx.sut.status().power_on, !newer_off);
        EXPECT_TRUE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::POWER));
        ctx.sut.set_current_time(116);
        ctx.sut.update();
        ASSERT_EQ(ctx.uart.tx.size(), 22);
        EXPECT_EQ(ctx.uart.tx[1], 0x41);
        EXPECT_EQ(ctx.uart.tx[5], 0x01);
        EXPECT_EQ(ctx.uart.tx[6], 0x01);  // Only power is written.
        EXPECT_EQ(ctx.uart.tx[8], newer_off ? 0 : 1);
      }
      return;
    }
    ctx.sut.set_current_time(2114);
  } else {
    ctx.sut.set_current_time(2111);
    EXPECT_FALSE(ctx.sut.update());
    EXPECT_EQ(ctx.sut.installer_result(), MitsubishiCN105::InstallerResult::INSTALLER_RESULT_FAILED);
    ASSERT_EQ(send_deferred_status_request(ctx, 2112), 0x02);
    ctx.uart.tx.clear();
    ctx.sut.set_current_time(4112);
  }
  EXPECT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::CONNECTING);
  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x5A, 0x01, 0x30, 0x02, 0xCA, 0x01, 0xA8));
}

TEST(MitsubishiCN105Tests, InstallerReadResumesPollingWithoutReconnect) { test_installer_read(true, true); }
TEST(MitsubishiCN105Tests, InstallerReadRestoresPower) { test_installer_read(true, true, true, true); }
TEST(MitsubishiCN105Tests, InstallerReadPreservesNewerOffCommand) { test_installer_read(true, true, true, true, true); }
TEST(MitsubishiCN105Tests, InstallerReadStatusTimeoutReconnects) { test_installer_read(true, false); }
TEST(MitsubishiCN105Tests, InstallerReadPageTimeoutReconnects) { test_installer_read(false, false); }

enum class InstallerFault : uint8_t {
  INSTALLER_FAULT_NONE,
  INSTALLER_FAULT_CHANGED,
  INSTALLER_FAULT_ABSENT,
  INSTALLER_FAULT_ZERO,
  INSTALLER_FAULT_DUPLICATE,
  INSTALLER_FAULT_TARGET_READBACK,
  INSTALLER_FAULT_UNRELATED_READBACK,
  INSTALLER_FAULT_PAGE1_TIMEOUT,
  INSTALLER_FAULT_PAGE2_TIMEOUT,
};

struct InstallerWriteCase {
  uint8_t code{125};
  bool ack{true};
  InstallerFault fault{InstallerFault::INSTALLER_FAULT_NONE};
  uint8_t mode{RAW_MODE_AUTO};
  uint8_t current_value{2};
  bool remote_temperature_update{false};
};

class MitsubishiCN105InstallerWriteTests : public ::testing::TestWithParam<InstallerWriteCase> {};

TEST_P(MitsubishiCN105InstallerWriteTests, FreshReadModifyWriteAndVerify) {
  const auto param = GetParam();
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, true, param.mode);
  ctx.uart.tx.clear();
  ASSERT_TRUE(ctx.sut.request_installer_setting(param.code, 1));
  auto tick = [&](uint32_t time) {
    ctx.sut.set_current_time(time);
    EXPECT_FALSE(ctx.sut.update());
  };
  tick(107);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x42);
  EXPECT_EQ(ctx.uart.tx[5], 0x20);
  ctx.uart.tx.clear();

  auto pages = INSTALLER_PAGES;
  const uint8_t page = param.code == 101 ? 0 : 1;
  const uint8_t slot = param.code == 101 ? 1 : 11;
  if (param.code == 163)
    pages[page][slot] = 0xFE;
  pages[page][slot] = (pages[page][slot] & 0xFC) | param.current_value;
  switch (param.fault) {
    case InstallerFault::INSTALLER_FAULT_CHANGED:
      pages[page][slot] = (pages[page][slot] & 0xFC) | 3;
      break;
    case InstallerFault::INSTALLER_FAULT_ABSENT:
      pages[page][slot] = 0;
      break;
    case InstallerFault::INSTALLER_FAULT_ZERO:
      pages[page][slot] &= 0xFC;
      break;
    case InstallerFault::INSTALLER_FAULT_DUPLICATE:
      pages[1 - page][14] = pages[page][slot];
      break;
    default:
      break;
  }
  if (param.remote_temperature_update)
    ctx.sut.set_remote_temperature(28.5f);
  push_installer_page(ctx.uart, pages[0]);
  tick(110);
  EXPECT_TRUE(ctx.uart.tx.empty());
  tick(111);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[5], 0x22);
  ctx.uart.tx.clear();
  push_installer_page(ctx.uart, pages[1]);
  tick(112);
  EXPECT_TRUE(ctx.uart.tx.empty());
  tick(113);

  const bool refused =
      param.fault == InstallerFault::INSTALLER_FAULT_ABSENT || param.fault == InstallerFault::INSTALLER_FAULT_DUPLICATE;
  if (refused) {
    EXPECT_EQ(ctx.sut.installer_result(), MitsubishiCN105::InstallerResult::INSTALLER_RESULT_REFUSED);
    EXPECT_TRUE(ctx.uart.tx.empty());
    EXPECT_EQ(send_deferred_status_request(ctx, 114), 0x02);
    return;
  }
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::STATE_WRITING_INSTALLER_SETTINGS);
  EXPECT_EQ(ctx.uart.tx[1], 0x41);
  EXPECT_EQ(ctx.uart.tx[5], page == 0 ? 0x1F : 0x21);
  pages[page][slot] = (pages[page][slot] & 0xFC) | 1;  // The requested value; every other bit stays unchanged.
  EXPECT_TRUE(std::equal(ctx.uart.tx.begin() + 6, ctx.uart.tx.begin() + 21, pages[page].begin() + 1));
  if (param.code == 125)
    EXPECT_EQ(ctx.uart.tx.back(), 0x95);  // Captured page-2 write checksum.
  ctx.uart.tx.clear();
  if (param.ack) {
    push_write_settings_response(ctx.uart);
    tick(114);
  }
  const uint32_t readback_start = param.ack ? 115 : 2113;
  tick(readback_start);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x42);
  EXPECT_EQ(ctx.uart.tx[5], 0x20);
  ctx.uart.tx.clear();
  tick(readback_start + 1);
  EXPECT_TRUE(ctx.uart.tx.empty());  // An ACK cannot stand in for a page response.
  if (param.fault == InstallerFault::INSTALLER_FAULT_TARGET_READBACK)
    pages[page][slot]++;
  if (param.fault == InstallerFault::INSTALLER_FAULT_UNRELATED_READBACK)
    pages[1 - page][2] ^= 1;
  if (param.fault != InstallerFault::INSTALLER_FAULT_PAGE1_TIMEOUT)
    push_installer_page(ctx.uart, pages[0]);
  tick(readback_start + 2);
  tick(readback_start + 2000);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x42);
  EXPECT_EQ(ctx.uart.tx[5], 0x22);
  ctx.uart.tx.clear();
  if (param.fault != InstallerFault::INSTALLER_FAULT_PAGE2_TIMEOUT)
    push_installer_page(ctx.uart, pages[1]);
  tick(readback_start + 2001);
  tick(readback_start + 4000);
  const bool verified = param.fault == InstallerFault::INSTALLER_FAULT_NONE ||
                        param.fault == InstallerFault::INSTALLER_FAULT_CHANGED ||
                        param.fault == InstallerFault::INSTALLER_FAULT_ZERO;
  EXPECT_EQ(ctx.sut.installer_result(), verified ? MitsubishiCN105::InstallerResult::INSTALLER_RESULT_VERIFIED
                                                 : MitsubishiCN105::InstallerResult::INSTALLER_RESULT_FAILED);
  if (verified) {
    EXPECT_THAT(ctx.sut.installer_setting(param.code), ::testing::Optional(1));
  } else {
    EXPECT_EQ(ctx.sut.installer_setting(param.code), nullopt);
  }
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(send_deferred_status_request(ctx, readback_start + 4001), 0x02);
  if (param.remote_temperature_update) {
    ctx.uart.tx.clear();
    push_settings_response(ctx.uart, true, param.mode);
    ctx.sut.set_current_time(readback_start + 4002);
    ctx.sut.update();
    EXPECT_TRUE(ctx.uart.tx.empty());
    ctx.sut.set_current_time(readback_start + 4003);
    ctx.sut.update();
    ASSERT_EQ(ctx.uart.tx.size(), 22);
    EXPECT_EQ(ctx.uart.tx[1], 0x41);
    EXPECT_EQ(ctx.uart.tx[5], 0x07);  // Send the remote temperature after installer readback.
    EXPECT_EQ(ctx.uart.tx[8], 0xB9);  // 28.5 °C.
  }
}

INSTANTIATE_TEST_SUITE_P(
    InstallerFunctions, MitsubishiCN105InstallerWriteTests,
    ::testing::Values(InstallerWriteCase{101}, InstallerWriteCase{125}, InstallerWriteCase{163},
                      InstallerWriteCase{125, false},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_NONE, RAW_MODE_AUTO, 0},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_NONE, RAW_MODE_AUTO, 2, true},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_CHANGED},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_ABSENT},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_ZERO},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_DUPLICATE},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_TARGET_READBACK},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_UNRELATED_READBACK},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_PAGE1_TIMEOUT},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_PAGE2_TIMEOUT},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_NONE, 1},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_NONE, 2},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_NONE, 3},
                      InstallerWriteCase{125, true, InstallerFault::INSTALLER_FAULT_NONE, 7}));

TEST(MitsubishiCN105Tests, InstallerWriteQueuedDuringStatusPoll) {
  MitsubishiCN105TestsContext ctx;
  run_until_operating_status_request(ctx, true, RAW_MODE_AUTO);
  ASSERT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::UPDATING_STATUS);
  ASSERT_TRUE(ctx.sut.request_installer_setting(125, 1));
  EXPECT_EQ(ctx.sut.installer_result(), MitsubishiCN105::InstallerResult::INSTALLER_RESULT_PENDING);
  EXPECT_FALSE(ctx.sut.request_installer_setting(127, 1));
  EXPECT_TRUE(ctx.uart.tx.empty());
  push_operating_status_response(ctx.uart, true);
  ctx.sut.set_current_time(106);
  ctx.sut.update();
  ASSERT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  EXPECT_TRUE(ctx.uart.tx.empty());
  ctx.sut.set_current_time(107);
  EXPECT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::STATE_READING_INSTALLER_SETTINGS);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x42);
  EXPECT_EQ(ctx.uart.tx[5], 0x20);
  EXPECT_FALSE(ctx.sut.request_installer_settings());
}

TEST(MitsubishiCN105Tests, InstallerRejectsInvalidArguments) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx);
  struct Request {
    int code;
    int value;
  };
  const std::array requests{
      Request{-1, 1},     Request{100, 1}, Request{164, 1}, Request{256, 1},   Request{381, 1},   Request{125, -1},
      Request{125, -255}, Request{125, 0}, Request{125, 4}, Request{125, 255}, Request{125, 256}, Request{125, 257},
  };
  for (const auto &request : requests) {
    SCOPED_TRACE(::testing::Message() << request.code << ", " << request.value);
    EXPECT_FALSE(ctx.sut.request_installer_setting(request.code, request.value));
    EXPECT_EQ(ctx.sut.installer_result(), MitsubishiCN105::InstallerResult::INSTALLER_RESULT_IDLE);
  }
  EXPECT_TRUE(ctx.sut.request_installer_setting(125, 1));
  EXPECT_FALSE(ctx.sut.request_installer_settings());
}

TEST(MitsubishiCN105Tests, InstallerReadWhileOperating) { test_installer_read(true, true, true); }

TEST(MitsubishiCN105Tests, InstallerWriteReadTimeoutDoesNotWrite) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx);
  ctx.uart.tx.clear();
  ASSERT_TRUE(ctx.sut.request_installer_setting(125, 1));
  ctx.sut.set_current_time(107);
  EXPECT_FALSE(ctx.sut.update());
  ctx.uart.tx.clear();
  ctx.sut.set_current_time(2107);
  EXPECT_FALSE(ctx.sut.update());
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x42);
  EXPECT_EQ(ctx.uart.tx[5], 0x22);
  ctx.uart.tx.clear();
  ctx.sut.set_current_time(4107);
  EXPECT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.installer_result(), MitsubishiCN105::InstallerResult::INSTALLER_RESULT_FAILED);
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(send_deferred_status_request(ctx, 4108), 0x02);
}

class MitsubishiCN105InstallerModeTests : public ::testing::TestWithParam<uint8_t> {};

TEST_P(MitsubishiCN105InstallerModeTests, RestorePowerAcrossOperatingModes) {
  test_installer_read(true, true, true, true, false, GetParam());
}

TEST_P(MitsubishiCN105InstallerModeTests, NewerCommandsOverrideSnapshotAndSnapshotIsConsumedOnce) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, true, GetParam());
  ctx.uart.tx.clear();
  ASSERT_TRUE(ctx.sut.request_installer_settings());
  auto tick = [&](uint32_t time) {
    ctx.sut.set_current_time(time);
    ctx.sut.update();
  };
  tick(107);
  ctx.uart.tx.clear();
  push_installer_page(ctx.uart, INSTALLER_PAGES[0]);
  tick(108);
  tick(109);
  ctx.uart.tx.clear();
  push_installer_page(ctx.uart, INSTALLER_PAGES[1]);
  tick(110);
  tick(111);
  // Do not replace a snapshot still waiting for restoration with another installer request.
  EXPECT_FALSE(ctx.sut.request_installer_settings());
  ctx.sut.set_power(false);
  ctx.sut.set_mode(MitsubishiCN105::Mode::FAN_ONLY);
  ctx.sut.set_target_temperature(22);
  ctx.sut.set_fan_mode(MitsubishiCN105::FanMode::SPEED_4);
  tick(112);
  ctx.uart.tx.clear();
  // Equipment changed every writable property during the transaction.
  push_frame(ctx.uart, std::array<uint8_t, 21>{0xFC, 0x62, 1, 0x30, 0x10, 2, 0, 0, 0, 3, 0x0A, 2, 2, 0, 0, 1});
  tick(113);
  tick(114);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x41);
  EXPECT_EQ(ctx.uart.tx[5], 1);
  EXPECT_EQ(ctx.uart.tx[6], 0x1F);
  EXPECT_EQ(ctx.uart.tx[7], 1);
  EXPECT_EQ(ctx.uart.tx[8], 0);    // New power-off wins.
  EXPECT_EQ(ctx.uart.tx[9], 7);    // New fan-only mode wins.
  EXPECT_EQ(ctx.uart.tx[10], 9);   // New 22°C target wins.
  EXPECT_EQ(ctx.uart.tx[11], 6);   // New speed 4 wins.
  EXPECT_EQ(ctx.uart.tx[12], 4);   // Original vertical vane is restored.
  EXPECT_EQ(ctx.uart.tx[18], 12);  // Original horizontal swing is restored.
  ctx.uart.tx.clear();
  push_write_settings_response(ctx.uart);
  tick(115);
  // A later, legitimate remote power change is not restored a second time.
  tick(1115);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[5], 2);
  ctx.uart.tx.clear();
  push_settings_response(ctx.uart, true, RAW_MODE_COOL);
  tick(1116);
  EXPECT_TRUE(ctx.sut.status().power_on);
  EXPECT_EQ(ctx.sut.status().mode, MitsubishiCN105::Mode::COOL);
  EXPECT_FALSE(ctx.sut.pending_updates_.any());
  EXPECT_TRUE(ctx.uart.tx.empty());
}

INSTANTIATE_TEST_SUITE_P(OperatingModes, MitsubishiCN105InstallerModeTests, ::testing::Values(1, 2, 3, 7, 8));

class MitsubishiCN105InstallerMalformedTests : public ::testing::TestWithParam<unsigned> {};

TEST_P(MitsubishiCN105InstallerMalformedTests, InvalidRepliesCannotAuthorizeAWrite) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx);
  ctx.uart.tx.clear();
  ASSERT_TRUE(ctx.sut.request_installer_setting(125, 1));
  ctx.sut.set_current_time(107);
  ctx.sut.update();
  ctx.uart.tx.clear();
  std::array<uint8_t, 21> frame{0xFC, 0x62, 1, 0x30, 16};
  std::copy(INSTALLER_PAGES[0].begin(), INSTALLER_PAGES[0].end(), frame.begin() + 5);
  switch (GetParam()) {
    case 0:
      frame[1] = 0x61;
      break;
    case 1:
      frame[5] = 0x22;
      break;
    case 2:
      frame[2] = 2;
      break;
    case 3:
      frame[4] = 15;
      break;
    case 4:
      frame[4] = 17;
      break;
    case 5:
      frame[4] = 0;
      break;
    default:
      break;
  }
  if (GetParam() == 3) {
    std::array<uint8_t, 20> short_frame{};
    std::copy_n(frame.begin(), short_frame.size(), short_frame.begin());
    push_frame(ctx.uart, short_frame);
  } else if (GetParam() == 4) {
    std::array<uint8_t, 22> long_frame{};
    std::copy(frame.begin(), frame.end(), long_frame.begin());
    push_frame(ctx.uart, long_frame);
  } else if (GetParam() == 5) {
    push_frame(ctx.uart, std::array<uint8_t, 5>{0xFC, 0x62, 1, 0x30, 0});
  } else {
    push_frame(ctx.uart, frame);
  }
  if (GetParam() == 6)
    ctx.uart.rx.back() ^= 1;
  if (GetParam() == 7)
    ctx.uart.rx.resize(12);
  ctx.sut.set_current_time(108);
  ctx.sut.update();
  ctx.sut.set_current_time(109);
  ctx.sut.update();
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::STATE_READING_INSTALLER_SETTINGS);
  ctx.sut.set_current_time(2107);
  ctx.sut.update();
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x42);
  EXPECT_EQ(ctx.uart.tx[5], 0x22);
  ctx.uart.tx.clear();
  push_installer_page(ctx.uart, INSTALLER_PAGES[1]);
  ctx.sut.set_current_time(2108);
  ctx.sut.update();
  ctx.sut.set_current_time(2109);
  ctx.sut.update();
  EXPECT_EQ(ctx.sut.installer_result(), MitsubishiCN105::InstallerResult::INSTALLER_RESULT_FAILED);
  EXPECT_EQ(ctx.sut.installer_setting(125), nullopt);
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(send_deferred_status_request(ctx, 2110), 0x02);
}

INSTANTIATE_TEST_SUITE_P(ProtocolValidation, MitsubishiCN105InstallerMalformedTests, ::testing::Range(0u, 8u));

TEST(MitsubishiCN105Tests, InstallerReadsAcceptFragmentedFramesAndAllEncodingBoundaries) {
  MitsubishiCN105TestsContext ctx;
  EXPECT_EQ(ctx.sut.installer_setting(105), nullopt);
  run_until_status_published(ctx);
  ctx.uart.tx.clear();
  ASSERT_TRUE(ctx.sut.request_installer_settings());
  EXPECT_EQ(ctx.sut.installer_setting(105), nullopt);
  ctx.sut.set_current_time(107);
  ctx.sut.update();
  ctx.uart.tx.clear();
  push_installer_page(ctx.uart, INSTALLER_PAGES[0]);
  auto remainder = ctx.uart.rx;
  ctx.uart.rx.resize(10);
  ctx.sut.set_current_time(108);
  ctx.sut.update();
  EXPECT_TRUE(ctx.uart.tx.empty());
  ctx.uart.rx.insert(ctx.uart.rx.end(), remainder.begin() + 10, remainder.end());
  ctx.sut.set_current_time(109);
  ctx.sut.update();
  ctx.sut.set_current_time(110);
  ctx.sut.update();
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[5], 0x22);
  ctx.uart.tx.clear();
  auto page = INSTALLER_PAGES[1];
  page[13] = page[1];  // Duplicate function 107, replacing function 127.
  page[14] = 0xFF;     // Function 163, value 3.
  push_installer_page(ctx.uart, page);
  ctx.sut.set_current_time(111);
  ctx.sut.update();
  ctx.sut.set_current_time(112);
  ctx.sut.update();
  EXPECT_EQ(ctx.sut.installer_setting(101), 2);
  EXPECT_EQ(ctx.sut.installer_setting(125), 2);
  EXPECT_EQ(ctx.sut.installer_setting(163), 3);
  EXPECT_THAT(ctx.sut.installer_setting(105), ::testing::Optional(0));  // A reported zero is a value.
  EXPECT_EQ(ctx.sut.installer_setting(107), nullopt);                   // Duplicate function codes are ambiguous.
  EXPECT_EQ(ctx.sut.installer_setting(127), nullopt);                   // Absent from the returned pages.
  EXPECT_EQ(ctx.sut.installer_setting(100), nullopt);
  EXPECT_EQ(ctx.sut.installer_setting(164), nullopt);
}

TEST(MitsubishiCN105Tests, InstallerQueuedRequestSurvivesConnectionRecovery) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx);
  const auto tick = [&](uint32_t now) {
    ctx.sut.set_current_time(now);
    ctx.sut.update();
  };
  tick(1106);  // A normal settings poll is already outstanding when the request arrives.
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[5], 2);
  ctx.uart.tx.clear();
  ASSERT_TRUE(ctx.sut.request_installer_setting(125, 1));
  tick(3106);
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::CONNECTING);
  ctx.uart.tx.clear();
  tick(31106);
  EXPECT_EQ(ctx.sut.installer_result(), MitsubishiCN105::InstallerResult::INSTALLER_RESULT_PENDING);
  ASSERT_EQ(ctx.uart.tx.size(), 8);
  EXPECT_EQ(ctx.uart.tx[1], 0x5A);
  ctx.uart.tx.clear();
  ctx.uart.push_rx({0xFC, 0x7A, 1, 0x30, 0, 0x55});
  tick(31107);
  tick(31108);
  ctx.uart.tx.clear();
  push_settings_response(ctx.uart);
  tick(31109);
  tick(31110);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x42);
  EXPECT_EQ(ctx.uart.tx[5], 0x20);
}

TEST(MitsubishiCN105Tests, InstallerSnapshotIsDiscardedOnConnectionRecovery) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, true);
  ctx.uart.tx.clear();
  ASSERT_TRUE(ctx.sut.request_installer_settings());
  const auto tick = [&](uint32_t now) {
    ctx.sut.set_current_time(now);
    ctx.sut.update();
  };
  tick(107);
  ctx.uart.tx.clear();
  tick(2107);
  ctx.uart.tx.clear();
  tick(4107);
  EXPECT_EQ(ctx.sut.installer_result(), MitsubishiCN105::InstallerResult::INSTALLER_RESULT_FAILED);
  ASSERT_EQ(send_deferred_status_request(ctx, 4108), 0x02);
  ctx.uart.tx.clear();
  tick(6108);
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::CONNECTING);
  ctx.uart.tx.clear();
  tick(30108);
  ctx.uart.tx.clear();
  ctx.uart.push_rx({0xFC, 0x7A, 1, 0x30, 0, 0x55});
  tick(30109);
  tick(30110);
  ctx.uart.tx.clear();
  push_settings_response(ctx.uart, false);
  tick(30111);
  EXPECT_FALSE(ctx.sut.status().power_on);
  EXPECT_FALSE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::POWER));
  tick(30112);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x42);  // A status poll rather than a write from the old snapshot.
}

enum class RestoreOutcome : uint8_t {
  RESTORE_ACK,
  RESTORE_TIMEOUT,
  RESTORE_SUPERSEDED,
  RESTORE_WITH_FAN,
  RESTORE_REJECTED
};

class MitsubishiCN105RestoreTests : public ::testing::TestWithParam<RestoreOutcome> {};

TEST_P(MitsubishiCN105RestoreTests, RetryOnlyWhileTheRestoreIsCurrent) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, true);
  ctx.sut.set_telemetry_request_min_interval(SCHEDULER_DONT_RUN);
  ctx.uart.tx.clear();
  ASSERT_TRUE(ctx.sut.request_installer_settings());
  const auto tick = [&](uint32_t now) {
    ctx.sut.set_current_time(now);
    ctx.sut.update();
  };
  tick(107);
  push_installer_page(ctx.uart, INSTALLER_PAGES[0]);
  tick(108);
  tick(109);
  push_installer_page(ctx.uart, INSTALLER_PAGES[1]);
  tick(110);
  tick(111);
  ASSERT_EQ(send_deferred_status_request(ctx, 112), 0x02);
  ctx.uart.tx.clear();
  push_settings_response(ctx.uart, false);
  tick(113);
  tick(114);
  const auto restore_packet = ctx.uart.tx;
  ASSERT_EQ(restore_packet.size(), 22);
  ASSERT_EQ(restore_packet[1], 0x41);
  ASSERT_EQ(restore_packet[8], 1);  // Restore power.
  ctx.uart.tx.clear();

  if (GetParam() == RestoreOutcome::RESTORE_REJECTED) {
    push_frame(ctx.uart, std::array<uint8_t, 21>{0xFC, 0x61, 1, 0x30, 0x10, 0x01});
    tick(115);
    EXPECT_TRUE(ctx.sut.installer_restore_failed());
    EXPECT_EQ(send_deferred_status_request(ctx, 116), 0x02);
    return;
  }

  tick(2113);
  EXPECT_TRUE(ctx.uart.tx.empty());
  if (GetParam() == RestoreOutcome::RESTORE_SUPERSEDED)
    ctx.sut.set_power(false);
  if (GetParam() == RestoreOutcome::RESTORE_WITH_FAN)
    ctx.sut.set_fan_mode(MitsubishiCN105::FanMode::SPEED_1);
  tick(2114);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  ASSERT_EQ(ctx.uart.tx[1], 0x41);
  if (GetParam() == RestoreOutcome::RESTORE_SUPERSEDED) {
    EXPECT_EQ(ctx.uart.tx[6], 0x01);
    EXPECT_EQ(ctx.uart.tx[8], 0);
  } else if (GetParam() == RestoreOutcome::RESTORE_WITH_FAN) {
    EXPECT_EQ(ctx.uart.tx[6], 0x09);
    EXPECT_EQ(ctx.uart.tx[8], 1);
    EXPECT_EQ(ctx.uart.tx[11], 0x02);
  } else {
    EXPECT_EQ(ctx.uart.tx, restore_packet);
  }
  ctx.uart.tx.clear();

  if (GetParam() != RestoreOutcome::RESTORE_TIMEOUT) {
    push_write_settings_response(ctx.uart);
    tick(2115);
    EXPECT_FALSE(ctx.sut.installer_restore_failed());
    tick(4114);
    ASSERT_EQ(ctx.uart.tx.size(), 22);
    EXPECT_EQ(ctx.uart.tx[1], 0x42);
    EXPECT_EQ(ctx.uart.tx[5], 0x02);
    return;
  }

  tick(4114);
  EXPECT_EQ(ctx.uart.tx, restore_packet);
  ctx.uart.tx.clear();
  tick(6114);
  ASSERT_EQ(ctx.uart.tx.size(), 8);
  EXPECT_EQ(ctx.uart.tx[1], 0x5A);
  EXPECT_TRUE(ctx.sut.installer_restore_failed());
  ctx.uart.push_rx({0xFC, 0x7A, 0x01, 0x30, 0x00, 0x55});
  tick(6115);
  ASSERT_EQ(send_deferred_status_request(ctx, 6116), 0x02);
  ctx.uart.tx.clear();
  push_settings_response(ctx.uart, false);
  tick(6117);
  EXPECT_FALSE(ctx.sut.status().power_on);
  tick(6118);
  EXPECT_TRUE(ctx.uart.tx.empty());
}

INSTANTIATE_TEST_SUITE_P(ClimateRestore, MitsubishiCN105RestoreTests,
                         ::testing::Values(RestoreOutcome::RESTORE_ACK, RestoreOutcome::RESTORE_TIMEOUT,
                                           RestoreOutcome::RESTORE_SUPERSEDED, RestoreOutcome::RESTORE_WITH_FAN,
                                           RestoreOutcome::RESTORE_REJECTED));

TEST(MitsubishiCN105Tests, InstallerRequestDuringClimateWritePreservesLocalStateWithoutPreflightRead) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx);
  ctx.sut.set_telemetry_request_min_interval(SCHEDULER_DONT_RUN);
  ctx.sut.set_power(true);
  ctx.sut.set_target_temperature(22);
  const auto tick = [&](uint32_t now) {
    ctx.sut.set_current_time(now);
    ctx.sut.update();
  };
  tick(107);
  ASSERT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::APPLYING_SETTINGS);
  ctx.uart.tx.clear();
  ASSERT_TRUE(ctx.sut.request_installer_settings());
  EXPECT_TRUE(ctx.uart.tx.empty());
  push_write_settings_response(ctx.uart);
  tick(108);
  EXPECT_TRUE(ctx.uart.tx.empty());
  tick(109);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x42);
  EXPECT_EQ(ctx.uart.tx[5], 0x20);  // Start directly with installer pages, not an extra 0x02 read.
  ctx.uart.tx.clear();
  push_installer_page(ctx.uart, INSTALLER_PAGES[0]);
  tick(110);
  tick(111);
  ctx.uart.tx.clear();
  push_installer_page(ctx.uart, INSTALLER_PAGES[1]);
  tick(112);
  tick(113);
  tick(114);
  ctx.uart.tx.clear();
  push_settings_response(ctx.uart, false);  // Equipment reports OFF and 24°C after installer work.
  tick(115);
  EXPECT_TRUE(ctx.sut.status().power_on);
  EXPECT_EQ(ctx.sut.status().target_temperature, 22);
  tick(116);
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x41);
  EXPECT_EQ(ctx.uart.tx[6], 0x05);  // Restore local power and temperature through the normal encoder.
  EXPECT_EQ(ctx.uart.tx[8], 1);
  EXPECT_EQ(ctx.uart.tx[10], 9);  // Encoding A: 31 - 22.
}

TEST(MitsubishiCN105Tests, InstallerDoesNotRestoreInvalidClimateProperties) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, true);
  ctx.uart.tx.clear();
  ctx.sut.status_.mode = MitsubishiCN105::Mode::UNKNOWN;
  ctx.sut.status_.fan_mode = MitsubishiCN105::FanMode::UNKNOWN;
  ctx.sut.status_.vane_mode = MitsubishiCN105::VaneMode::UNKNOWN;
  ctx.sut.status_.wide_vane_mode = MitsubishiCN105::WideVaneMode::UNKNOWN;
  ctx.sut.status_.target_temperature = NAN;
  // Room temperature still initializes the driver while the writable properties are unavailable.
  ASSERT_TRUE(ctx.sut.request_installer_settings());
  uint32_t now = 107;
  const auto tick = [&]() {
    ctx.sut.set_current_time(now++);
    ctx.sut.update();
  };
  tick();
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[5], 0x20);
  ctx.uart.tx.clear();
  push_installer_page(ctx.uart, INSTALLER_PAGES[0]);
  tick();
  tick();
  ctx.uart.tx.clear();
  push_installer_page(ctx.uart, INSTALLER_PAGES[1]);
  tick();
  tick();
  tick();
  ctx.uart.tx.clear();
  push_settings_response(ctx.uart, true, RAW_MODE_HEAT);
  tick();
  tick();
  EXPECT_EQ(ctx.sut.status().mode, MitsubishiCN105::Mode::HEAT);
  EXPECT_EQ(ctx.sut.status().target_temperature, 24);
  EXPECT_EQ(ctx.sut.status().fan_mode, MitsubishiCN105::FanMode::AUTO);
  EXPECT_FALSE(ctx.sut.pending_updates_.any());
  ASSERT_EQ(ctx.uart.tx.size(), 22);
  EXPECT_EQ(ctx.uart.tx[1], 0x42);
  EXPECT_EQ(ctx.uart.tx[5], 0x06);  // The observed mode change requests ordinary operating telemetry.
  ctx.uart.tx.clear();
  push_operating_status_response(ctx.uart, true);
  tick();
  tick();
  EXPECT_TRUE(ctx.uart.tx.empty());
}

// Runs the next scheduled cycle from `now` (telemetry due), leaving the 0x06 request sent at now + 4 ms.
static void run_cycle_until_operating_status_request(MitsubishiCN105TestsContext &ctx, uint32_t now) {
  ASSERT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  ctx.sut.set_current_time(now);
  ASSERT_FALSE(ctx.sut.update());
  ASSERT_EQ(ctx.uart.tx[5], 0x02);
  answer_until_operating_status_request(ctx, now + 1);
}

// Times out the pending 0x06 request sent at `sent`, which ends the chain without reconnecting.
static void miss_operating_status(MitsubishiCN105TestsContext &ctx, uint32_t sent) {
  ctx.sut.set_current_time(sent + 1999);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::UPDATING_STATUS);
  ctx.sut.set_current_time(sent + 2000);
  ctx.sut.update();
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
}

static constexpr uint32_t CYCLE_MS = 1010;

// Runs `cycles` scheduled cycles CYCLE_MS apart from `now`, answering every request with the unit reporting
// `power_on`, `raw_mode` and `running`. Returns the cycle times at which 0x06 was read; `now` moves past the last one.
static std::vector<uint32_t> run_cycles(MitsubishiCN105TestsContext &ctx, uint32_t &now, int cycles, bool power_on,
                                        uint8_t raw_mode, bool running) {
  std::vector<uint32_t> reads;
  for (int i = 0; i < cycles; ++i, now += CYCLE_MS) {
    EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
    ctx.uart.tx.clear();
    ctx.sut.set_current_time(now);
    ctx.sut.update();
    if (ctx.uart.tx.size() <= 5 || ctx.uart.tx[5] != 0x02) {
      ADD_FAILURE() << "no settings request at " << now;
      return reads;
    }
    push_settings_response(ctx.uart, power_on, raw_mode);
    uint32_t t = now + 1;
    ctx.sut.set_current_time(t);
    ctx.sut.update();
    while (ctx.sut.state_ == TestableMitsubishiCN105::State::DEFERRED_STATUS_REQUEST) {
      if (send_deferred_status_request(ctx, ++t) == 0x03) {
        push_room_temperature_response(ctx.uart);
      } else {
        reads.push_back(now);
        push_operating_status_response(ctx.uart, running);
      }
      ctx.sut.set_current_time(++t);
      ctx.sut.update();
    }
  }
  return reads;
}

TEST(MitsubishiCN105Tests, OperatingStatusEndsTelemetryChainWithOnePublish) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx);
  EXPECT_TRUE(ctx.sut.status().operating);
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);

  // Telemetry is not due on the next cycle, so it ends after the unchanged settings.
  ctx.sut.set_current_time(1106);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.uart.tx[5], 0x02);
  push_settings_response(ctx.uart);
  ctx.sut.set_current_time(1107);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
}

TEST(MitsubishiCN105Tests, UnitWithoutOperatingStatusInitializesAndStopsRequestingItAfterThreeMisses) {
  MitsubishiCN105TestsContext ctx;
  ctx.sut.set_telemetry_request_min_interval(0);
  run_until_operating_status_request(ctx);

  // The first miss publishes the initial status instead of reconnecting.
  ctx.sut.set_current_time(2104);
  ASSERT_FALSE(ctx.sut.update());
  ctx.sut.set_current_time(2105);
  ASSERT_TRUE(ctx.sut.update());
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_FALSE(ctx.sut.is_operating_status_unsupported_());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);

  run_cycle_until_operating_status_request(ctx, 3105);
  miss_operating_status(ctx, 3109);
  EXPECT_FALSE(ctx.sut.is_operating_status_unsupported_());

  run_cycle_until_operating_status_request(ctx, 6109);
  miss_operating_status(ctx, 6113);
  EXPECT_TRUE(ctx.sut.is_operating_status_unsupported_());

  // After the third miss the telemetry chain ends after 0x03.
  ctx.sut.set_current_time(9113);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.uart.tx[5], 0x02);
  push_settings_response(ctx.uart);
  ctx.sut.set_current_time(9114);
  ASSERT_FALSE(ctx.sut.update());
  ASSERT_EQ(send_deferred_status_request(ctx, 9115), 0x03);
  ctx.uart.tx.clear();
  push_room_temperature_response(ctx.uart);
  ctx.sut.set_current_time(9116);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  EXPECT_TRUE(ctx.uart.tx.empty());

  // A mode change does not request an early refresh either.
  ctx.sut.set_telemetry_request_min_interval(60000);
  ctx.sut.set_current_time(10116);
  ASSERT_FALSE(ctx.sut.update());
  ctx.uart.tx.clear();
  push_settings_response(ctx.uart, false, RAW_MODE_HEAT);
  ctx.sut.set_current_time(10117);
  ASSERT_TRUE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  EXPECT_TRUE(ctx.uart.tx.empty());

  // Power and mode changes never start the faster wind-down reads.
  uint32_t now = 11117;
  EXPECT_TRUE(run_cycles(ctx, now, 15, true, RAW_MODE_COOL, true).empty());
  EXPECT_TRUE(run_cycles(ctx, now, 15, false, RAW_MODE_HEAT, true).empty());
  EXPECT_FALSE(ctx.sut.status().operating);
}

TEST(MitsubishiCN105Tests, OperatingStatusAnswerResetsMissCount) {
  MitsubishiCN105TestsContext ctx;
  ctx.sut.set_telemetry_request_min_interval(0);
  run_until_operating_status_request(ctx);
  miss_operating_status(ctx, 105);
  run_cycle_until_operating_status_request(ctx, 3105);
  miss_operating_status(ctx, 3109);

  run_cycle_until_operating_status_request(ctx, 6109);
  push_operating_status_response(ctx.uart, true);
  ctx.sut.set_current_time(6114);
  ASSERT_TRUE(ctx.sut.update());
  EXPECT_TRUE(ctx.sut.status().operating);

  // Two more misses are not three in a row, and do not reconnect either.
  run_cycle_until_operating_status_request(ctx, 7114);
  miss_operating_status(ctx, 7118);
  run_cycle_until_operating_status_request(ctx, 10118);
  miss_operating_status(ctx, 10122);
  EXPECT_FALSE(ctx.sut.is_operating_status_unsupported_());
  run_cycle_until_operating_status_request(ctx, 13122);
}

TEST(MitsubishiCN105Tests, ModeChangeRefreshesOperatingStatusOncePerInterval) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx);

  // The unit reports HEAT instead of AUTO: 0x06 is read again right away, without 0x03.
  ctx.sut.set_current_time(1106);
  ASSERT_FALSE(ctx.sut.update());
  ctx.uart.tx.clear();
  push_settings_response(ctx.uart, false, RAW_MODE_HEAT);
  ctx.sut.set_current_time(1107);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.status().mode, MitsubishiCN105::Mode::HEAT);
  ASSERT_EQ(send_deferred_status_request(ctx, 1108), 0x06);
  ctx.uart.tx.clear();
  push_operating_status_response(ctx.uart, true);
  ctx.sut.set_current_time(1109);
  ASSERT_TRUE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);

  // Another change within the same interval does not trigger a second early read.
  ctx.sut.set_current_time(2109);
  ASSERT_FALSE(ctx.sut.update());
  ctx.uart.tx.clear();
  push_settings_response(ctx.uart);
  ctx.sut.set_current_time(2110);
  ASSERT_TRUE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.status().mode, MitsubishiCN105::Mode::AUTO);
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  EXPECT_TRUE(ctx.uart.tx.empty());

  // The regular read at the interval clears the limit.
  run_cycle_until_operating_status_request(ctx, 60106);
}

TEST(MitsubishiCN105Tests, LocalModeChangeRefreshesOperatingStatus) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx);

  ctx.sut.set_mode(MitsubishiCN105::Mode::COOL);
  ctx.sut.set_current_time(107);
  ASSERT_FALSE(ctx.sut.update());
  ASSERT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::APPLYING_SETTINGS);
  ctx.uart.tx.clear();
  push_write_settings_response(ctx.uart);
  ctx.sut.set_current_time(108);
  ASSERT_FALSE(ctx.sut.update());
  ASSERT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);

  // The next cycle reads 0x06 although the telemetry interval has not elapsed.
  ctx.sut.set_current_time(1108);
  ASSERT_FALSE(ctx.sut.update());
  ASSERT_EQ(ctx.uart.tx[5], 0x02);
  ctx.uart.tx.clear();
  push_settings_response(ctx.uart, false, RAW_MODE_COOL);
  ctx.sut.set_current_time(1109);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(send_deferred_status_request(ctx, 1110), 0x06);
}

TEST(MitsubishiCN105Tests, ModeChangeWhileRunningHoldsWindDownUntilStopped) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, true, RAW_MODE_HEAT);
  ASSERT_TRUE(ctx.sut.status().operating);

  // HEAT -> COOL: "running" is wind-down from heating, and 0x06 is read every 10 cycles instead of once a minute.
  uint32_t now = 1106;
  EXPECT_THAT(run_cycles(ctx, now, 24, true, RAW_MODE_COOL, true), ::testing::ElementsAre(1106, 11206, 21306));
  EXPECT_FALSE(ctx.sut.status().operating);

  // A "stopped" report ends the hold.
  EXPECT_THAT(run_cycles(ctx, now, 7, true, RAW_MODE_COOL, false), ::testing::ElementsAre(31406));
  EXPECT_FALSE(ctx.sut.status().operating);

  // Back to the regular schedule, where "running" is cooling.
  EXPECT_TRUE(run_cycles(ctx, now, 28, true, RAW_MODE_COOL, true).empty());
  EXPECT_THAT(run_cycles(ctx, now, 1, true, RAW_MODE_COOL, true), ::testing::ElementsAre(60696));
  EXPECT_TRUE(ctx.sut.status().operating);
}

TEST(MitsubishiCN105Tests, WindDownHoldEndsAfterNineReads) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, true, RAW_MODE_HEAT);

  // Nine held reads, the regular one at 60 s among them, then the tenth is trusted.
  uint32_t now = 1106;
  EXPECT_THAT(run_cycles(ctx, now, 81, true, RAW_MODE_COOL, true),
              ::testing::ElementsAre(1106, 11206, 21306, 31406, 41506, 51606, 60696, 70796, 80896));
  EXPECT_FALSE(ctx.sut.status().operating);
  EXPECT_THAT(run_cycles(ctx, now, 10, true, RAW_MODE_COOL, true), ::testing::ElementsAre(90996));
  EXPECT_TRUE(ctx.sut.status().operating);

  // The regular schedule follows.
  EXPECT_TRUE(run_cycles(ctx, now, 20, true, RAW_MODE_COOL, true).empty());
}

TEST(MitsubishiCN105Tests, PowerOffWhileRunningHoldsWindDownAfterPowerOn) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, true, RAW_MODE_HEAT);

  uint32_t now = 1106;
  EXPECT_THAT(run_cycles(ctx, now, 3, false, RAW_MODE_HEAT, true), ::testing::ElementsAre(1106));
  EXPECT_FALSE(ctx.sut.status().operating);

  // Turned back on within the hold: the leftover run is still not reported, and the faster reads go on.
  EXPECT_THAT(run_cycles(ctx, now, 10, true, RAW_MODE_HEAT, true), ::testing::ElementsAre(11206));
  EXPECT_FALSE(ctx.sut.status().operating);
  EXPECT_THAT(run_cycles(ctx, now, 10, true, RAW_MODE_HEAT, false), ::testing::ElementsAre(21306));
  EXPECT_TRUE(run_cycles(ctx, now, 10, true, RAW_MODE_HEAT, true).empty());
  EXPECT_FALSE(ctx.sut.status().operating);
}

// Sends the queued local settings at `now` and acknowledges them. Returns whether sending them published a change.
static bool send_local_settings(MitsubishiCN105TestsContext &ctx, uint32_t now) {
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  ctx.sut.set_current_time(now);
  const bool published = ctx.sut.update();
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::APPLYING_SETTINGS);
  push_write_settings_response(ctx.uart);
  ctx.sut.set_current_time(now + 1);
  EXPECT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  return published;
}

TEST(MitsubishiCN105Tests, LocalModeChangeWhileRunningHoldsWindDownOnceSent) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, true, RAW_MODE_HEAT);

  ctx.sut.set_mode(MitsubishiCN105::Mode::COOL);
  EXPECT_TRUE(ctx.sut.status().operating);
  EXPECT_TRUE(send_local_settings(ctx, 107));
  EXPECT_FALSE(ctx.sut.status().operating);

  uint32_t now = 1108;
  EXPECT_THAT(run_cycles(ctx, now, 11, true, RAW_MODE_COOL, true), ::testing::ElementsAre(1108, 11208));
  EXPECT_FALSE(ctx.sut.status().operating);
}

TEST(MitsubishiCN105Tests, LocalChangeRevertedBeforeSendStartsNoHold) {
  using Mode = MitsubishiCN105::Mode;
  // Off then on, and HEAT -> COOL -> HEAT, send no change of power or mode.
  for (const bool power_cycle : {true, false}) {
    MitsubishiCN105TestsContext ctx;
    run_until_status_published(ctx, true, RAW_MODE_HEAT);

    if (power_cycle) {
      ctx.sut.set_power(false);
      ctx.sut.set_power(true);
    } else {
      ctx.sut.set_mode(Mode::COOL);
      ctx.sut.set_mode(Mode::HEAT);
    }
    EXPECT_FALSE(send_local_settings(ctx, 107));
    EXPECT_TRUE(ctx.sut.status().operating);

    // Only the early read after a power or mode write, and "running" still counts.
    uint32_t now = 1108;
    EXPECT_THAT(run_cycles(ctx, now, 20, true, RAW_MODE_HEAT, true), ::testing::ElementsAre(1108))
        << "power cycle " << power_cycle;
    EXPECT_TRUE(ctx.sut.status().operating);
    EXPECT_EQ(ctx.sut.run_direction(), MitsubishiCN105::RunDirection::RUN_DIRECTION_HEATING);
  }
}

TEST(MitsubishiCN105Tests, AutoAndHeatOrCoolSwitchesKeepTheRun) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, true, RAW_MODE_HEAT);

  // HEAT -> AUTO and back keep heating; only the one early read follows.
  uint32_t now = 1106;
  EXPECT_THAT(run_cycles(ctx, now, 1, true, RAW_MODE_AUTO, true), ::testing::ElementsAre(1106));
  EXPECT_TRUE(ctx.sut.status().operating);
  EXPECT_TRUE(run_cycles(ctx, now, 1, true, RAW_MODE_HEAT, true).empty());
  EXPECT_TRUE(run_cycles(ctx, now, 20, true, RAW_MODE_AUTO, true).empty());
  EXPECT_TRUE(ctx.sut.status().operating);
  EXPECT_EQ(ctx.sut.run_direction(), MitsubishiCN105::RunDirection::RUN_DIRECTION_HEATING);

  // The same holds for local changes, until one ends the run.
  ctx.sut.set_mode(MitsubishiCN105::Mode::HEAT);
  EXPECT_FALSE(send_local_settings(ctx, now));
  EXPECT_TRUE(ctx.sut.status().operating);
  ctx.sut.set_mode(MitsubishiCN105::Mode::COOL);
  EXPECT_TRUE(send_local_settings(ctx, now + 2));
  EXPECT_FALSE(ctx.sut.status().operating);
}

TEST(MitsubishiCN105Tests, SwitchFromAutoDependsOnTheRunningDirection) {
  // Heating in AUTO: room 21°C, target 24°C. COOL ends the run and starts the hold, HEAT continues it.
  struct Case {
    uint8_t raw_mode;
    std::vector<uint32_t> reads;
    bool operating;
  };
  const std::array cases{Case{RAW_MODE_COOL, {1106, 11206}, false}, Case{RAW_MODE_HEAT, {1106}, true}};
  for (const auto &[raw_mode, reads, operating] : cases) {
    MitsubishiCN105TestsContext ctx;
    run_until_status_published(ctx, true, RAW_MODE_AUTO);
    ASSERT_EQ(ctx.sut.run_direction(), MitsubishiCN105::RunDirection::RUN_DIRECTION_HEATING);

    uint32_t now = 1106;
    EXPECT_EQ(run_cycles(ctx, now, 11, true, raw_mode, true), reads) << "raw mode " << static_cast<int>(raw_mode);
    EXPECT_EQ(ctx.sut.status().operating, operating) << "raw mode " << static_cast<int>(raw_mode);
  }
}

TEST(MitsubishiCN105Tests, ModeChangeWhileNotRunningStartsNoHold) {
  MitsubishiCN105TestsContext ctx;
  run_until_operating_status_request(ctx, true, RAW_MODE_HEAT);
  push_operating_status_response(ctx.uart, false);
  ctx.sut.set_current_time(106);
  ASSERT_TRUE(ctx.sut.update());

  uint32_t now = 1106;
  EXPECT_THAT(run_cycles(ctx, now, 1, true, RAW_MODE_COOL, true), ::testing::ElementsAre(1106));
  EXPECT_TRUE(ctx.sut.status().operating);
  EXPECT_TRUE(run_cycles(ctx, now, 20, true, RAW_MODE_COOL, true).empty());
}

TEST(MitsubishiCN105Tests, WindDownHoldEndsWhenOperatingStatusStopsAnswering) {
  MitsubishiCN105TestsContext ctx;
  run_until_status_published(ctx, true, RAW_MODE_HEAT);

  // HEAT -> COOL starts the hold; its reads go unanswered until 0x06 counts as unsupported.
  for (const uint32_t now : {1106u, 4110u, 7114u}) {
    ASSERT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
    ctx.sut.set_current_time(now);
    ASSERT_FALSE(ctx.sut.update());
    push_settings_response(ctx.uart, true, RAW_MODE_COOL);
    ctx.sut.set_current_time(now + 1);
    ctx.sut.update();
    ASSERT_EQ(send_deferred_status_request(ctx, now + 2), 0x06);
    ctx.uart.tx.clear();
    miss_operating_status(ctx, now + 2);
  }
  ASSERT_TRUE(ctx.sut.is_operating_status_unsupported_());

  uint32_t now = 10116;
  EXPECT_TRUE(run_cycles(ctx, now, 20, true, RAW_MODE_COOL, true).empty());
  EXPECT_FALSE(ctx.sut.status().operating);
}

TEST(MitsubishiCN105Tests, NoResponseTriggersReconnect) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.initialize();
  ctx.uart.tx.clear();  // Remove first connect packet bytes

  // No response (no RX data), no retry yet
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::CONNECTING);
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.operation_start_ms_, 0);

  // Still no response after 1999ms, no retry yet
  ctx.sut.set_current_time(1999);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::CONNECTING);
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.operation_start_ms_, 0);

  // Stop waiting after 2s and retry connect
  ctx.sut.set_current_time(2000);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::CONNECTING);
  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x5A, 0x01, 0x30, 0x02, 0xCA, 0x01, 0xA8));
  EXPECT_EQ(ctx.sut.operation_start_ms_, 2000);
}

TEST(MitsubishiCN105Tests, RxNoiseIsDrainedWithoutStateChange) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.initialize();
  ctx.uart.tx.clear();  // Remove first connect packet bytes

  // RX noise/unexpected traffic
  ctx.uart.push_rx({0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E,
                    0x0F, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C,
                    0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A,
                    0x2B, 0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38,
                    0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46});

  // No valid response, no state change expected
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::CONNECTING);
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_TRUE(ctx.uart.rx.empty());
}

TEST(MitsubishiCN105Tests, ResponseAfterStrayPreambleIsFound) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.initialize();

  // A stray preamble byte right before the real connect response
  ctx.uart.push_rx({0xFC});
  push_frame(ctx.uart, std::array<uint8_t, 5>{0xFC, 0x7A, 0x01, 0x30, 0x00});

  ctx.sut.set_current_time(200);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_TRUE(ctx.uart.rx.empty());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::DEFERRED_STATUS_REQUEST);
}

TEST(MitsubishiCN105Tests, ParserHandlesMixedRxStream) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.initialize();
  ctx.uart.tx.clear();  // Remove first connect packet bytes

  // Mixed RX stream with partial, malformed, and oversized frames to test parser robustness
  ctx.uart.push_rx({// ─────────────────────────────
                    // Noise (no 0xFC) -> should be ignored via preamble reset
                    // ────────────────────────────
                    0x01, 0x02, 0x03, 0x04, 0x05,

                    // ─────────────────────────────
                    // Partial frame (declares payload len=5, but we cut it short)
                    // Later bytes will eventually force checksum mismatch and reset
                    // ─────────────────────────────
                    0xFC, 0x62, 0x01, 0x30, 0x05, 0xAA, 0xBB,

                    // ─────────────────────────────
                    // Invalid header (header byte 3 should be 0x01, header byte 4 should be 0x30)
                    // Should reset quickly on header mismatch
                    // ─────────────────────────────
                    0xFC, 0x62, 0xFF, 0xFF, 0x02, 0x01, 0x02, 0x00,

                    // ─────────────────────────────
                    // Oversized length field (rejected by payload-too-large check at HEADER_LEN)
                    // ─────────────────────────────
                    0xFC, 0x62, 0x01, 0x30, 0xFE, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A,
                    0x1B, 0x1C, 0x1D, 0x1E, 0x1F,

                    // ─────────────────────────────
                    // Valid unknown-type frame (type=0x62), should be parsed successfully then ignored
                    // Frame: FC 62 01 30 02 AA BB 30
                    // ─────────────────────────────
                    0xFC, 0x62, 0x01, 0x30, 0x02, 0xAA, 0xBB, 0x30,

                    // ─────────────────────────────
                    // Invalid checksum (should be rejected at checksum check)
                    // ─────────────────────────────
                    0xFC, 0x62, 0x01, 0x30, 0x02, 0x10, 0x20, 0xFF,

                    // ─────────────────────────────
                    // Back-to-back VALID frames (unknown type=0x62) to stress boundary handling.
                    // Frame A: FC 62 01 30 01 02 6C
                    // Frame B: FC 62 01 30 01 03 6B
                    // ─────────────────────────────
                    0xFC, 0x62, 0x01, 0x30, 0x01, 0x02, 0x6C, 0xFC, 0x62, 0x01, 0x30, 0x01, 0x03, 0x6B,

                    // ─────────────────────────────
                    // Trailing noise
                    // ─────────────────────────────
                    0x55, 0x66, 0x77, 0x88});

  // Drain RX - no valid response, no state change expected
  int iterations = 0;
  while (!ctx.uart.rx.empty() && iterations++ < 10) {
    ASSERT_FALSE(ctx.sut.update());
    EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::CONNECTING);
    EXPECT_TRUE(ctx.uart.tx.empty());
  }

  EXPECT_TRUE(ctx.uart.rx.empty());
}

TEST(MitsubishiCN105Tests, NextStatusUpdateAfterUpdateIntervalMilliseconds) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.set_update_interval(2000);
  ctx.sut.set_current_time(80000);

  // Status update completed, schedule next status update
  ctx.sut.state_ = TestableMitsubishiCN105::State::STATUS_UPDATED;
  ctx.sut.set_state(TestableMitsubishiCN105::State::SCHEDULE_NEXT_STATUS_UPDATE);

  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  EXPECT_EQ(ctx.sut.operation_start_ms_, 80000);

  // Wait for update_interval (ms) before doing another status update
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);

  ctx.sut.set_current_time(81999);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);

  ctx.sut.set_current_time(82000);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_FALSE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::UPDATING_STATUS);
  EXPECT_EQ(ctx.sut.operation_start_ms_, 82000);
}

TEST(MitsubishiCN105Tests, DecodeStatusSettingsPackageTempEncodedA) {
  MitsubishiCN105TestsContext ctx;

  ctx.uart.push_rx(
      {0xFC, 0x62, 0x01, 0x30, 0x0C, 0x02, 0x00, 0x00, 0x01, 0x03, 0x05, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x55});

  ctx.sut.update();

  EXPECT_TRUE(ctx.sut.status().power_on);
  EXPECT_FALSE(ctx.sut.property_context_.use_temperature_encoding_b);
  EXPECT_EQ(ctx.sut.status().target_temperature, 26.0f);
  EXPECT_EQ(ctx.sut.status().mode, MitsubishiCN105::Mode::COOL);
  EXPECT_EQ(ctx.sut.status().fan_mode, MitsubishiCN105::FanMode::QUIET);
}

TEST(MitsubishiCN105Tests, DecodeStatusSettingsPackageTempEncodedB) {
  MitsubishiCN105TestsContext ctx;

  ctx.uart.push_rx(
      {0xFC, 0x62, 0x01, 0x30, 0x0C, 0x02, 0x00, 0x00, 0x00, 0x07, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0xA5, 0xAD});

  ctx.sut.update();

  EXPECT_FALSE(ctx.sut.status().power_on);
  EXPECT_TRUE(ctx.sut.property_context_.use_temperature_encoding_b);
  EXPECT_EQ(ctx.sut.status().target_temperature, 18.5f);
  EXPECT_EQ(ctx.sut.status().mode, MitsubishiCN105::Mode::FAN_ONLY);
  EXPECT_EQ(ctx.sut.status().fan_mode, MitsubishiCN105::FanMode::SPEED_4);
}

TEST(MitsubishiCN105Tests, DecodeStatusRoomTempPackageTempEncodedA) {
  MitsubishiCN105TestsContext ctx;

  ctx.uart.push_rx({0xFC, 0x62, 0x01, 0x30, 0x07, 0x03, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x5D});

  ctx.sut.update();

  EXPECT_EQ(ctx.sut.status().room_temperature, 16.0f);
}

TEST(MitsubishiCN105Tests, DecodeStatusRoomTempPackageTempEncodedB) {
  MitsubishiCN105TestsContext ctx;

  ctx.uart.push_rx({0xFC, 0x62, 0x01, 0x30, 0x07, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0xBC, 0xA7});

  ctx.sut.update();

  EXPECT_EQ(ctx.sut.status().room_temperature, 30.0f);
}

TEST(MitsubishiCN105Tests, DecodeStatusOperatingPackage) {
  MitsubishiCN105TestsContext ctx;

  ctx.uart.push_rx({0xFC, 0x62, 0x01, 0x30, 0x05, 0x06, 0x00, 0x00, 0x00, 0x01, 0x61});
  ctx.sut.update();
  EXPECT_TRUE(ctx.sut.status().operating);

  ctx.uart.push_rx({0xFC, 0x62, 0x01, 0x30, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00, 0x62});
  ctx.sut.update();
  EXPECT_FALSE(ctx.sut.status().operating);
}

TEST(MitsubishiCN105Tests, DecodeWideVanePackageHighBitNotSet) {
  MitsubishiCN105TestsContext ctx;

  ctx.uart.push_rx({0xFC, 0x62, 0x01, 0x30, 0x10, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
                    0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x58});

  ctx.sut.update();

  EXPECT_EQ(ctx.sut.status().wide_vane_mode, MitsubishiCN105::WideVaneMode::POSITION_3);
  EXPECT_FALSE(ctx.sut.property_context_.set_wide_vane_high_bit);
}

TEST(MitsubishiCN105Tests, DecodeWideVanePackageHighBitSet) {
  MitsubishiCN105TestsContext ctx;

  ctx.uart.push_rx({0xFC, 0x62, 0x01, 0x30, 0x10, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
                    0x00, 0x00, 0x00, 0x00, 0x83, 0x00, 0x00, 0x00, 0x00, 0x00, 0xD8});

  ctx.sut.update();

  EXPECT_EQ(ctx.sut.status().wide_vane_mode, MitsubishiCN105::WideVaneMode::POSITION_3);
  EXPECT_TRUE(ctx.sut.property_context_.set_wide_vane_high_bit);
}

TEST(MitsubishiCN105Tests, ApplySettingsPowerOn) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.set_power(true);
  ctx.sut.apply_settings();

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x01, 0x00, 0x01, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7B));
}

TEST(MitsubishiCN105Tests, ApplySettingsTemperatureEncodedA) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.set_target_temperature(23.0f);
  ctx.sut.apply_settings();

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x04, 0x00, 0x00, 0x00, 0x08,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x71));
}

TEST(MitsubishiCN105Tests, ApplySettingsTemperatureEncodedB) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.property_context_.use_temperature_encoding_b = true;
  ctx.sut.set_target_temperature(26.0f);
  ctx.sut.apply_settings();

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x04, 0x00, 0x00, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xB4, 0x00, 0xC5));
}

TEST(MitsubishiCN105Tests, ApplySettingsHalfDegreeTemperatureEncodedB) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.property_context_.use_temperature_encoding_b = true;
  ctx.sut.set_target_temperature(26.5f);
  ctx.sut.apply_settings();

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x04, 0x00, 0x00, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xB5, 0x00, 0xC4));
}

TEST(MitsubishiCN105Tests, ApplyModeCool) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.set_mode(MitsubishiCN105::Mode::COOL);
  ctx.sut.apply_settings();

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x02, 0x00, 0x00, 0x03, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x78));
}

TEST(MitsubishiCN105Tests, ApplyFanModeSpeed1) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.set_fan_mode(MitsubishiCN105::FanMode::SPEED_1);
  ctx.sut.apply_settings();

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x08, 0x00, 0x00, 0x00, 0x00,
                                                  0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x73));
}

TEST(MitsubishiCN105Tests, ApplyVaneModeSwing) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.set_vane_mode(MitsubishiCN105::VaneMode::SWING);
  ctx.sut.apply_settings();

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x10, 0x00, 0x00, 0x00, 0x00,
                                                  0x00, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66));
}

TEST(MitsubishiCN105Tests, ApplyWideVaneModePosition2AndHighBitNotSet) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.set_wide_vane_mode(MitsubishiCN105::WideVaneMode::POSITION_2);
  ctx.sut.apply_settings();

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x7A));
}

TEST(MitsubishiCN105Tests, ApplyWideVaneModePosition2AndHighBitSet) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.property_context_.set_wide_vane_high_bit = true;
  ctx.sut.set_wide_vane_mode(MitsubishiCN105::WideVaneMode::POSITION_2);
  ctx.sut.apply_settings();

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x82, 0x00, 0x00, 0xFA));
}

TEST(MitsubishiCN105Tests, WriteInterruptsWaitingForNextStatusUpdate) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.set_update_interval(2000);
  ctx.sut.set_current_time(5000);

  // Waiting for next scheduled status update
  ctx.sut.state_ = TestableMitsubishiCN105::State::STATUS_UPDATED;
  ctx.sut.set_state(TestableMitsubishiCN105::State::SCHEDULE_NEXT_STATUS_UPDATE);
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  EXPECT_EQ(ctx.sut.operation_start_ms_, 5000);
  EXPECT_EQ(ctx.sut.status_update_wait_credit_ms_, 0);

  // Nothing to do in update (rx empty, no timeout)
  ctx.sut.set_current_time(5500);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.operation_start_ms_, 5000);
  EXPECT_EQ(ctx.sut.status_update_wait_credit_ms_, 0);

  // Write new values
  ctx.sut.property_context_.use_temperature_encoding_b = true;
  ctx.sut.set_power(false);
  ctx.sut.set_target_temperature(25.0f);
  ctx.sut.set_mode(MitsubishiCN105::Mode::HEAT);
  ctx.sut.set_fan_mode(MitsubishiCN105::FanMode::AUTO);
  ctx.sut.set_vane_mode(MitsubishiCN105::VaneMode::AUTO);

  // Waiting for next status update must be interrupted and new values send to AC
  ctx.sut.set_current_time(6000);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.status_update_wait_credit_ms_, 1000);
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::APPLYING_SETTINGS);
  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x1F, 0x00, 0x00, 0x01, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xB2, 0x00, 0xAB));
  // Write ACK response
  push_write_settings_response(ctx.uart);
  ctx.sut.set_current_time(6500);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  EXPECT_EQ(ctx.sut.operation_start_ms_, 6500 - 1000);
  EXPECT_EQ(ctx.sut.status_update_wait_credit_ms_, 0);
}

TEST(MitsubishiCN105Tests, PendingSettingsTakePriorityOverDueTelemetry) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.status_.target_temperature = 24.0f;
  ctx.sut.status_.room_temperature = 21.0f;
  ASSERT_TRUE(ctx.sut.is_status_initialized());

  ctx.sut.state_ = TestableMitsubishiCN105::State::STATUS_UPDATED;
  ctx.sut.set_state(TestableMitsubishiCN105::State::SCHEDULE_NEXT_STATUS_UPDATE);
  ctx.sut.set_current_time(1000);
  ASSERT_FALSE(ctx.sut.update());
  ASSERT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::UPDATING_STATUS);
  ctx.uart.tx.clear();

  ctx.sut.set_power(true);
  ctx.uart.push_rx({0xFC, 0x62, 0x01, 0x30, 0x10, 0x02, 0x00, 0x00, 0x00, 0x08, 0x07,
                    0x00, 0x04, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3C});

  ctx.sut.set_current_time(1001);
  ASSERT_TRUE(ctx.sut.update());
  EXPECT_TRUE(ctx.uart.tx.empty());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);

  ctx.sut.set_current_time(1002);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::APPLYING_SETTINGS);
  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x01, 0x00, 0x01, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7B));
}

TEST(MitsubishiCN105Tests, SetAndClearRemoteRoomTemp) {
  MitsubishiCN105TestsContext ctx;

  // Set remote temperature
  ctx.sut.set_remote_temperature(28.5f);

  ctx.sut.state_ = TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE;
  ctx.sut.set_state(TestableMitsubishiCN105::State::APPLYING_SETTINGS);

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x07, 0x01, 0x29, 0xB9, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x94));

  // Write ACK response
  push_write_settings_response(ctx.uart);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);

  ctx.uart.tx.clear();

  // Clear remote temperature
  ctx.sut.clear_remote_temperature();

  ctx.sut.set_state(TestableMitsubishiCN105::State::APPLYING_SETTINGS);

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x07, 0x00, 0x00, 0x80, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF7));

  // Write ACK response
  push_write_settings_response(ctx.uart);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
}

TEST(MitsubishiCN105Tests, ApplyQueuedSettingsThenRemoteRoomTempInSecondWrite) {
  MitsubishiCN105TestsContext ctx;

  // Queue normal settings plus remote temperature together.
  ctx.sut.property_context_.use_temperature_encoding_b = true;
  ctx.sut.set_power(false);
  ctx.sut.set_target_temperature(25.0f);
  ctx.sut.set_mode(MitsubishiCN105::Mode::HEAT);
  ctx.sut.set_fan_mode(MitsubishiCN105::FanMode::AUTO);
  ctx.sut.set_remote_temperature(28.5f);

  // First apply sends only the normal settings write.
  ctx.sut.state_ = TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE;
  ctx.sut.set_state(TestableMitsubishiCN105::State::APPLYING_SETTINGS);

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x01, 0x0F, 0x00, 0x00, 0x01, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xB2, 0x00, 0xBB));
  EXPECT_TRUE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::REMOTE_TEMPERATURE));
  EXPECT_FALSE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::POWER));
  EXPECT_FALSE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::TEMPERATURE));
  EXPECT_FALSE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::MODE));
  EXPECT_FALSE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::FAN));

  // ACK the first write. Remote temperature should still be pending afterward.
  ctx.uart.tx.clear();
  push_write_settings_response(ctx.uart);
  ASSERT_FALSE(ctx.sut.update());

  EXPECT_TRUE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::REMOTE_TEMPERATURE));

  // The next apply sends the remote-temperature packet and clears the last pending flag.
  ctx.uart.tx.clear();
  ctx.sut.set_state(TestableMitsubishiCN105::State::APPLYING_SETTINGS);

  EXPECT_THAT(ctx.uart.tx, ::testing::ElementsAre(0xFC, 0x41, 0x01, 0x30, 0x10, 0x07, 0x01, 0x29, 0xB9, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x94));
  EXPECT_FALSE(ctx.sut.pending_updates_.any());
}

TEST(MitsubishiCN105Tests, WriteTimeoutClearsStatusUpdateWaitCreditOnReconnect) {
  MitsubishiCN105TestsContext ctx;
  ctx.sut.set_update_interval(2000);
  ctx.sut.set_current_time(5000);

  // Start in the scheduled status update wait state.
  ctx.sut.state_ = TestableMitsubishiCN105::State::STATUS_UPDATED;
  ctx.sut.set_state(TestableMitsubishiCN105::State::SCHEDULE_NEXT_STATUS_UPDATE);
  ASSERT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::WAITING_FOR_SCHEDULED_STATUS_UPDATE);
  ASSERT_EQ(ctx.sut.operation_start_ms_, 5000);
  ASSERT_EQ(ctx.sut.status_update_wait_credit_ms_, 0);

  // Interrupt that wait with a write so credit is accumulated.
  ctx.sut.property_context_.use_temperature_encoding_b = true;
  ctx.sut.set_power(false);
  ctx.sut.set_target_temperature(25.0f);
  ctx.sut.set_mode(MitsubishiCN105::Mode::HEAT);
  ctx.sut.set_fan_mode(MitsubishiCN105::FanMode::AUTO);
  ctx.sut.set_current_time(6000);
  ASSERT_FALSE(ctx.sut.update());
  ASSERT_EQ(ctx.sut.state_, TestableMitsubishiCN105::State::APPLYING_SETTINGS);
  ASSERT_EQ(ctx.sut.operation_start_ms_, 6000);
  ASSERT_EQ(ctx.sut.status_update_wait_credit_ms_, 1000);

  // Do not ACK the write. Advance time far enough to force timeout/reconnect
  // handling and verify that stale wait credit is cleared during recovery.
  ctx.sut.set_current_time(36000);
  ASSERT_FALSE(ctx.sut.update());
  EXPECT_NE(ctx.sut.state_, TestableMitsubishiCN105::State::APPLYING_SETTINGS);
  ASSERT_EQ(ctx.sut.operation_start_ms_, 36000);
  EXPECT_EQ(ctx.sut.status_update_wait_credit_ms_, 0);
}

TEST(MitsubishiCN105Tests, SetOutOfRangeRemoteRoomTempIsIgnored) {
  MitsubishiCN105TestsContext ctx;

  ctx.sut.set_remote_temperature(7.0f);
  EXPECT_FALSE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::REMOTE_TEMPERATURE));

  ctx.sut.set_remote_temperature(40.0f);
  EXPECT_FALSE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::REMOTE_TEMPERATURE));

  ctx.sut.set_remote_temperature(NAN);
  EXPECT_FALSE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::REMOTE_TEMPERATURE));
}

TEST(MitsubishiCN105Tests, SetMinRemoteRoomTemp) {
  MitsubishiCN105TestsContext ctx;
  ctx.sut.set_remote_temperature(8.0f);
  EXPECT_TRUE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::REMOTE_TEMPERATURE));
}

TEST(MitsubishiCN105Tests, SetMaxRemoteRoomTemp) {
  MitsubishiCN105TestsContext ctx;
  ctx.sut.set_remote_temperature(39.5f);
  EXPECT_TRUE(ctx.sut.pending_updates_.contains(TestableMitsubishiCN105::PropertyId::REMOTE_TEMPERATURE));
}

}  // namespace esphome::mitsubishi_cn105::testing
