#include <gtest/gtest.h>
#include "esphome/core/application.h"
#include "esphome/components/cia402/cia402.h"
#include "../canopen/fake_canbus.h"

namespace esphome::cia402::testing {

using canopen::testing::TestHub;

class ProbeDrive : public CiA402Drive {
 public:
  using CiA402Drive::CiA402Drive;
  void tick() {
    LoopBlockingGuard guard(nullptr, nullptr, millis());
    this->last_request_ms_ -= 50;
    this->loop();
  }
  void expire() { this->started_ms_ -= this->operation_timeout_ms_; }
};

class DriveTest : public ::testing::Test {
 public:
  class MockCANbus : public canbus::Canbus {
   public:
    std::vector<canbus::CanFrame> sent;
    canbus::Error result{canbus::ERROR_OK};

   protected:
    bool setup_internal() override { return true; }
    canbus::Error send_message(canbus::CanFrame *frame) override {
      // Record SDO requests to the fixture nodes, excluding hub heartbeat and EMCY traffic.
      if (frame->can_id == 0x620 || frame->can_id == 0x621)
        this->sent.push_back(*frame);
      return this->result;
    }
    canbus::Error read_message(canbus::CanFrame *) override { return canbus::ERROR_NOMSG; }
  } bus;
  class TimedHub : public TestHub {
   public:
    using TestHub::TestHub;
    void expire_heartbeats() {
      this->last_us_ -= 1501000;
      this->loop();
    }
  } client{&bus};
  ProbeDrive drive{&client, 32};
  std::vector<DriveResult> results;
  void SetUp() override {
    client.monitor_node(32, 1500);
    client.monitor_node(33, 1500);
    client.setup();
    ASSERT_FALSE(client.is_failed());
    client.loop();
    // The first operational heartbeat schedules a status poll. Complete it before
    // testing command frames so idle telemetry is outside the assertions.
    client.frame(0x720, {5});
    for (const uint8_t width : {2, 1, 4, 4}) {
      const auto sent = bus.sent.size();
      drive.tick();
      client.loop();
      ASSERT_EQ(bus.sent.size(), sent + 1);
      ASSERT_EQ(bus.sent.back().data[0], 0x40);
      reply(0, width);
    }
    bus.sent.clear();
    drive.add_on_result_callback([this](DriveResult result) { results.push_back(result); });
  }
  canbus::CanFrame next() {
    drive.tick();
    client.loop();
    return bus.sent.back();
  }
  void reply(uint32_t value = 0, uint8_t size = 2) {
    auto frame = bus.sent.back();
    const uint8_t command = frame.data[0] == 0x40 ? (0x43 | ((4 - size) << 2)) : 0x60;
    client.frame(0x5A0, {command, frame.data[1], frame.data[2], frame.data[3], static_cast<uint8_t>(value),
                         static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value >> 16),
                         static_cast<uint8_t>(value >> 24)});
  }
  static uint16_t index(const canbus::CanFrame &frame) { return frame.data[1] | (frame.data[2] << 8); }
};

TEST_F(DriveTest, EnableWaitsForAcknowledgedStateTransitions) {
  ASSERT_TRUE(drive.enable());
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x40);
  auto frame = next();
  EXPECT_EQ(index(frame), 0x6040);
  EXPECT_EQ(frame.data[4], 6);
  reply();
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x40);
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x21);
  EXPECT_EQ(next().data[4], 7);
  reply();
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x23);
  EXPECT_EQ(next().data[4], 15);
  reply();
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x27);
  drive.tick();
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_SUCCESS);
}

TEST_F(DriveTest, StopDrainsOutstandingReplyWithoutContinuingEnable) {
  ASSERT_TRUE(drive.enable());
  next();
  reply(0x40);
  next();
  drive.quick_stop();
  reply();
  const auto frame = next();
  EXPECT_EQ(index(frame), 0x6040);
  EXPECT_EQ(frame.data[4], 2);
  reply();
  drive.tick();
  ASSERT_EQ(results.size(), 2);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_CANCELLED);
  EXPECT_FALSE(drive.busy());
}

TEST_F(DriveTest, EnablingAnEnabledDriveDoesNotWriteControlword) {
  ASSERT_TRUE(drive.enable());
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x27);
  drive.tick();
  EXPECT_EQ(bus.sent.size(), 1);
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_SUCCESS);
}

TEST_F(DriveTest, QuickStopRecoveryFirstDisablesVoltage) {
  ASSERT_TRUE(drive.enable());
  next();
  reply(0x07);
  const auto frame = next();
  EXPECT_EQ(index(frame), 0x6040);
  EXPECT_EQ(frame.data[4], 0);
  reply();
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x40);
  EXPECT_EQ(next().data[4], 6);
}

TEST_F(DriveTest, HaltNeverEnablesASwitchedOnDrive) {
  ASSERT_TRUE(drive.enable());
  next();
  reply(0x21);
  EXPECT_EQ(next().data[4], 7);
  ASSERT_TRUE(drive.halt());
  reply();
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x23);
  const auto stop = next();
  EXPECT_EQ(index(stop), 0x6040);
  EXPECT_EQ(stop.data[4], 0);
  EXPECT_EQ(stop.data[5], 0);
}

TEST_F(DriveTest, TimedOutEnableDisablesIfEnableOperationWasSubmitted) {
  ASSERT_TRUE(drive.enable());
  next();
  reply(0x23);
  EXPECT_EQ(next().data[4], 15);
  drive.expire();
  drive.tick();
  reply();
  const auto stop = next();
  EXPECT_EQ(index(stop), 0x6040);
  EXPECT_EQ(stop.data[4], 0);
}

TEST_F(DriveTest, LatePreflightReplyCannotAdvanceReplacementOperation) {
  ASSERT_TRUE(drive.move_to(100));
  EXPECT_EQ(index(next()), 0x6041);
  drive.expire();
  drive.tick();
  ASSERT_TRUE(drive.move_to(200));
  reply(0x27);
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x40);
  ASSERT_EQ(results.size(), 2);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_TIMEOUT);
  EXPECT_EQ(results[1], DriveResult::DRIVE_RESULT_REJECTED);
}

TEST_F(DriveTest, FirstOperationalHeartbeatUpdatesNodeBeforeNodeEvent) {
  ProbeDrive cold_drive(&client, 33);
  bool accepted = false;
  client.add_on_node_event_callback([&](uint8_t node_id, canopen::NodeEvent event, canopen::NMTState state) {
    if (node_id == 33 && event == canopen::NodeEvent::NODE_EVENT_ONLINE &&
        state == canopen::NMTState::NMT_STATE_OPERATIONAL)
      accepted = cold_drive.enable();
  });
  cold_drive.setup();
  client.frame(0x721, {5});
  EXPECT_TRUE(accepted);
}

TEST_F(DriveTest, OfflinePollingWaitsForOperationalHeartbeat) {
  ProbeDrive cold_drive(&client, 33);
  cold_drive.setup();
  cold_drive.tick();
  client.loop();
  EXPECT_TRUE(bus.sent.empty());
  client.frame(0x721, {5});
  cold_drive.tick();
  client.loop();
  ASSERT_EQ(bus.sent.size(), 1);
  EXPECT_EQ(index(bus.sent.back()), 0x6041);
}

TEST_F(DriveTest, WrongWidthStopsSequence) {
  ASSERT_TRUE(drive.enable());
  next();
  reply(0x40, 1);
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_INVALID_RESPONSE);
  drive.tick();
  client.loop();
  EXPECT_EQ(bus.sent.size(), 1);
  EXPECT_FALSE(drive.busy());
}

TEST_F(DriveTest, PreflightTimeoutDoesNotStopDrive) {
  ASSERT_TRUE(drive.move_to(100));
  next();
  reply(0x27);
  drive.expire();
  drive.tick();
  client.loop();
  EXPECT_EQ(bus.sent.size(), 1);
  EXPECT_FALSE(drive.busy());
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_TIMEOUT);
}

TEST_F(DriveTest, FaultNeverAutomaticallyResets) {
  ASSERT_TRUE(drive.enable());
  next();
  reply(8);
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_FAULT);
  drive.tick();
  client.loop();
  EXPECT_EQ(bus.sent.size(), 1);
  EXPECT_FALSE(drive.busy());
}

TEST_F(DriveTest, FaultResetLeavesDriveDisabled) {
  ASSERT_TRUE(drive.fault_reset());
  EXPECT_EQ(next().data[4], 0);
  reply();
  EXPECT_EQ(next().data[4], 0x80);
  reply();
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x40);
  EXPECT_EQ(next().data[4], 0);
  reply();
  drive.tick();
  EXPECT_FALSE(drive.busy());
}

TEST_F(DriveTest, RejectsOverlappingCommands) {
  ASSERT_TRUE(drive.enable());
  EXPECT_FALSE(drive.move_by(100));
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_REJECTED);
}

TEST_F(DriveTest, RequiresOperationalHeartbeat) {
  ProbeDrive offline(&client, 33);
  EXPECT_FALSE(offline.enable());
  EXPECT_FALSE(offline.move_to(100));
  EXPECT_TRUE(bus.sent.empty());
}

TEST_F(DriveTest, HeartbeatTimeoutPreventsMotion) {
  ASSERT_TRUE(client.is_node_online(32));
  client.expire_heartbeats();
  ASSERT_FALSE(client.is_node_online(32));
  EXPECT_FALSE(drive.move_to(100));
  EXPECT_TRUE(bus.sent.empty());
}

TEST_F(DriveTest, PollWarningClearsOnlyAfterACompleteSuccessfulCycle) {
  drive.update();
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x27, 1);
  EXPECT_EQ(index(next()), 0x6061);
  reply(1, 1);
  EXPECT_EQ(index(next()), 0x6064);
  reply(0, 4);
  EXPECT_EQ(index(next()), 0x606C);
  reply(0, 4);
  EXPECT_TRUE(drive.status_has_warning());

  drive.update();
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x27);
  EXPECT_EQ(index(next()), 0x6061);
  reply(1, 1);
  EXPECT_EQ(index(next()), 0x6064);
  reply(0, 4);
  EXPECT_TRUE(drive.status_has_warning());
  EXPECT_EQ(index(next()), 0x606C);
  reply(0, 4);
  EXPECT_FALSE(drive.status_has_warning());
}

TEST_F(DriveTest, SdoAbortCancelsSequence) {
  ASSERT_TRUE(drive.enable());
  auto frame = next();
  client.frame(0x5A0, {0x80, frame.data[1], frame.data[2], 0, 0, 0, 2, 6});
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_COMMUNICATION_ERROR);
  drive.tick();
  client.loop();
  EXPECT_EQ(bus.sent.size(), 1);
  EXPECT_FALSE(drive.busy());
}

TEST_F(DriveTest, NewDisableIsNotLostWhileQuickStopAcknowledgementIsPending) {
  drive.quick_stop();
  next();
  drive.disable();
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_CANCELLED);
  reply();
  EXPECT_TRUE(drive.busy());
  const auto frame = next();
  EXPECT_EQ(index(frame), 0x6040);
  EXPECT_EQ(frame.data[4], 0);
  reply();
  EXPECT_FALSE(drive.busy());
}

TEST_F(DriveTest, RelativeOverflowNeverWritesTarget) {
  ASSERT_TRUE(drive.move_by(1));
  uint16_t status = 0x27;
  for (unsigned i = 0; i < 30 && results.empty(); i++) {
    const auto frame = next();
    const auto object = index(frame);
    EXPECT_NE(object, 0x607A);
    if (frame.data[0] != 0x40) {
      reply();
      continue;
    }
    if (object == 0x6041) {
      reply(status, 2);
    } else if (object == 0x6061) {
      reply(1, 1);
    } else if (object == 0x6064) {
      reply(INT32_MAX, 4);
    } else {
      reply(0, 4);
    }
  }
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_REJECTED);
  const auto sent = bus.sent.size();
  drive.tick();
  client.loop();
  EXPECT_EQ(bus.sent.size(), sent);
  EXPECT_FALSE(drive.busy());
}

TEST_F(DriveTest, ProfilePositionCompletesAcknowledgementHandshake) {
  ASSERT_TRUE(drive.move_to(-100));
  uint16_t status = 0x27;
  bool started = false;
  bool wrote_target = false;
  for (unsigned i = 0; i < 40 && results.empty(); i++) {
    const auto frame = next();
    const auto object = index(frame);
    if (frame.data[0] != 0x40) {
      if (object == 0x607A) {
        wrote_target = true;
        EXPECT_EQ(encode_uint32(frame.data[7], frame.data[6], frame.data[5], frame.data[4]),
                  static_cast<uint32_t>(-100));
      }
      if (object == 0x6040 && frame.data[4] == 0x3F) {
        started = true;
        status = 0x1027;
      }
      if (object == 0x6040 && frame.data[4] == 15) {
        EXPECT_TRUE(started);
        status = 0x427;
      }
      reply();
    } else if (object == 0x6041) {
      reply(status, 2);
    } else if (object == 0x6061) {
      reply(1, 1);
    } else if (object == 0x6064) {
      reply(static_cast<uint32_t>(-100), 4);
    } else if (object == 0x606C) {
      reply(started ? 1 : UINT32_MAX, 4);
    } else {
      reply(0, 4);
    }
  }
  EXPECT_TRUE(wrote_target);
  EXPECT_TRUE(started);
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_SUCCESS);
}

TEST_F(DriveTest, CancelledMoveDropsQueuedStartBeforeStopping) {
  ASSERT_TRUE(drive.move_to(100));
  bool target_loaded = false;
  for (unsigned i = 0; i < 20 && !target_loaded; i++) {
    const auto frame = next();
    const auto object = index(frame);
    if (frame.data[0] != 0x40) {
      target_loaded = object == 0x607A;
      reply();
    } else if (object == 0x6041) {
      reply(0x27);
    } else if (object == 0x6061) {
      reply(1, 1);
    } else {
      reply(0, 4);
    }
  }
  ASSERT_TRUE(target_loaded);
  ASSERT_TRUE(client.read_sdo(33, 0x6041, 0, 2, nullptr, nullptr));
  client.loop();
  ASSERT_EQ(bus.sent.back().can_id, 0x621);
  drive.tick();  // The start SDO is queued behind node 33.
  ASSERT_TRUE(drive.quick_stop());
  client.frame(0x5A1, {0x4B, 0x41, 0x60, 0, 0x27, 0, 0, 0});
  const auto stop = next();
  EXPECT_EQ(index(stop), 0x6040);
  EXPECT_EQ(stop.data[4], 2);
  reply();
  ASSERT_EQ(results.size(), 2);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_CANCELLED);
  EXPECT_EQ(results[1], DriveResult::DRIVE_RESULT_SUCCESS);
}

TEST_F(DriveTest, TimeoutAfterSubmittingMoveSendsQuickStop) {
  ASSERT_TRUE(drive.move_to(100));
  bool submitted = false;
  for (unsigned i = 0; i < 20 && !submitted; i++) {
    const auto frame = next();
    const auto object = index(frame);
    if (frame.data[0] != 0x40) {
      submitted = object == 0x6040 && frame.data[4] == 0x3F;
      if (!submitted) {
        reply();
      }
    } else if (object == 0x6041) {
      reply(0x27);
    } else if (object == 0x6061) {
      reply(1, 1);
    } else {
      reply(0, 4);
    }
  }
  ASSERT_TRUE(submitted);
  drive.expire();
  drive.tick();
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_TIMEOUT);
  reply();
  const auto stop = next();
  EXPECT_EQ(index(stop), 0x6040);
  EXPECT_EQ(stop.data[4], 2);
  reply();
  EXPECT_FALSE(drive.busy());
}

TEST_F(DriveTest, AbsoluteLimitRejectionSendsNoTraffic) {
  drive.set_position_limits(-100, 100);
  EXPECT_FALSE(drive.move_to(101));
  EXPECT_FALSE(drive.move_to(-101));
  EXPECT_TRUE(bus.sent.empty());
  ASSERT_EQ(results.size(), 2);
  EXPECT_EQ(results.back(), DriveResult::DRIVE_RESULT_REJECTED);
}

TEST_F(DriveTest, RelativeLimitRejectionNeverWritesTarget) {
  drive.set_position_limits(-100, 100);
  ASSERT_TRUE(drive.move_by(20));
  for (unsigned i = 0; i < 30 && results.empty(); i++) {
    const auto frame = next();
    const auto object = index(frame);
    EXPECT_NE(object, 0x607A);
    if (frame.data[0] != 0x40) {
      reply();
    } else if (object == 0x6041) {
      reply(0x27, 2);
    } else if (object == 0x6061) {
      reply(1, 1);
    } else if (object == 0x6064) {
      reply(90, 4);
    } else {
      reply(0, 4);
    }
  }
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_REJECTED);
  const auto sent = bus.sent.size();
  drive.tick();
  client.loop();
  EXPECT_EQ(bus.sent.size(), sent);
  EXPECT_FALSE(drive.busy());
}

TEST_F(DriveTest, ConfigurationUsesIndependentQuickStopAndSignedLimits) {
  drive.set_quick_stop_deceleration(3000);
  drive.set_position_limits(-100, 100);
  ASSERT_TRUE(drive.apply_configuration());
  EXPECT_EQ(index(next()), 0x6041);
  reply(0x40);
  EXPECT_EQ(index(next()), 0x606C);
  reply(0, 4);
  for (const auto object : {0x6081, 0x6083, 0x6084, 0x6085, 0x607D, 0x607D}) {
    const auto frame = next();
    ASSERT_EQ(index(frame), object);
    const auto value = encode_uint32(frame.data[7], frame.data[6], frame.data[5], frame.data[4]);
    if (object == 0x6085) {
      EXPECT_EQ(value, 3000);
    }
    if (object == 0x607D) {
      EXPECT_EQ(value, frame.data[3] == 1 ? static_cast<uint32_t>(-100) : 100);
    }
    reply();
  }
  drive.tick();
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_SUCCESS);
}

TEST_F(DriveTest, ConfigurationIsRejectedWhileMoving) {
  ASSERT_TRUE(drive.apply_configuration());
  next();
  reply(0x27);
  next();
  reply(10, 4);
  ASSERT_EQ(results.size(), 1);
  EXPECT_EQ(results[0], DriveResult::DRIVE_RESULT_REJECTED);
  drive.tick();
  client.loop();
  EXPECT_EQ(bus.sent.size(), 2);
  EXPECT_FALSE(drive.busy());
}

TEST(DriveStateTest, IgnoresUnrelatedStatuswordBits) {
  EXPECT_EQ(CiA402Drive::state_from_statusword(0x1427), DriveState::DRIVE_STATE_OPERATION_ENABLED);
  EXPECT_EQ(CiA402Drive::state_from_statusword(0x440), DriveState::DRIVE_STATE_SWITCH_ON_DISABLED);
  EXPECT_EQ(CiA402Drive::state_from_statusword(0x421), DriveState::DRIVE_STATE_READY_TO_SWITCH_ON);
  EXPECT_EQ(CiA402Drive::state_from_statusword(0x423), DriveState::DRIVE_STATE_SWITCHED_ON);
  EXPECT_EQ(CiA402Drive::state_from_statusword(7), DriveState::DRIVE_STATE_QUICK_STOP_ACTIVE);
  EXPECT_EQ(CiA402Drive::state_from_statusword(0x80F), DriveState::DRIVE_STATE_FAULT_REACTION_ACTIVE);
  EXPECT_EQ(CiA402Drive::state_from_statusword(0x808), DriveState::DRIVE_STATE_FAULT);
  EXPECT_EQ(CiA402Drive::state_from_statusword(0), DriveState::DRIVE_STATE_NOT_READY);
  EXPECT_EQ(CiA402Drive::state_from_statusword(0x6F), DriveState::DRIVE_STATE_UNKNOWN);
}

}  // namespace esphome::cia402::testing
