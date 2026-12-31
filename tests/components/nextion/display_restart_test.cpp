#include "common.h"

#include <memory>

namespace esphome::nextion::testing {

class NextionDisplayRestart : public NextionTest {
 protected:
  /// What the display sends when it starts: 0x00 0x00 0x00, then 0x88 when it is ready
  void send_startup_() {
    this->uart_.send_from_display(std::string(3, '\0'));
    this->uart_.send_display_ready();
  }

  /// The display connects and is set up, and at 2000 ms nothing has gone out since, with this command_spacing
  void connect_with_spacing_(uint8_t spacing_ms) {
    this->nextion_.set_command_spacing(spacing_ms);
    this->connect_display_();
    this->uart_.commands.clear();
    this->loop_at_(2000);
  }

  /// The display starts with a brightness set, and answers all setup commands but the last
  void answer_setup_commands_but_last_() {
    this->nextion_.set_brightness(0.5f);
    this->start_display_();
    ASSERT_GT(this->nextion_.queue_size(), 1u);
    for (size_t i = this->nextion_.queue_size(); i > 1; i--)
      this->uart_.send_success_answer();
  }
};

// When the entry of a setup command whose answer was lost is dropped
struct LostSetupAnswerCase {
  const char *name;
  uint16_t command_spacing_ms;
  uint32_t drop_ms;
};

class NextionLostSetupAnswer : public NextionDisplayRestart,
                               public ::testing::WithParamInterface<LostSetupAnswerCase> {};

// The answer to one setup command is lost. Once its entry is dropped, the display is set up anyway; before, it stayed
// without updates until a restart.
TEST_P(NextionLostSetupAnswer, LostSetupAnswerStillEndsSetup) {
  WarningLog log;
  bool setup_done = false;
  this->nextion_.add_setup_state_callback([&setup_done]() { setup_done = true; });
  this->nextion_.set_command_spacing(GetParam().command_spacing_ms);
  this->answer_setup_commands_but_last_();
  this->loop_at_(1630);
  EXPECT_FALSE(this->nextion_.is_setup());

  this->loop_at_(GetParam().drop_ms - 10);
  EXPECT_FALSE(this->nextion_.is_setup());
  this->loop_at_(GetParam().drop_ms);
  EXPECT_EQ(this->nextion_.queue_size(), 0u);
  EXPECT_TRUE(this->nextion_.is_setup());
  EXPECT_TRUE(setup_done);
  // A setup the display did not confirm shows in the log
  EXPECT_EQ(log.count("No answer to 1 setup commands"), 1u);

  this->uart_.commands.clear();
  this->nextion_.send_command("vis b0,1");
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"vis b0,1"});
}

INSTANTIATE_TEST_SUITE_P(
    Drops, NextionLostSetupAnswer,
    ::testing::Values(
        // Without command_spacing it is dropped once it is older than max_queue_age, 8 s by default; it went out at
        // 1620 ms
        LostSetupAnswerCase{"MaxQueueAge", 0, 9621},
        // With a command_spacing above 0 it is dropped 1 s after it went out, without waiting for max_queue_age
        LostSetupAnswerCase{"After1s", 10, 2620}),
    [](const ::testing::TestParamInfo<LostSetupAnswerCase> &info) { return std::string(info.param.name); });

// After a display restart, setup commands that get no answer are reported like in the first setup. A command sent
// after the setup is not counted.
TEST_F(NextionDisplayRestart, LostSetupAnswerAfterRestartIsReported) {
  WarningLog log;
  this->nextion_.set_brightness(0.5f);
  this->connect_display_();

  this->send_startup_();
  this->loop_at_(2000);
  ASSERT_EQ(this->nextion_.queue_size(), 3u);
  // Only bkcmd=3 is answered
  this->uart_.send_success_answer();
  this->loop_at_(2010);
  this->nextion_.send_command("vis b0,1");
  ASSERT_EQ(this->nextion_.queue_size(), 3u);

  // The default max_queue_age is 8 s
  this->loop_at_(10100);
  EXPECT_EQ(this->nextion_.queue_size(), 0u);
  EXPECT_TRUE(this->nextion_.is_setup());
  EXPECT_EQ(log.count("No answer to 2 setup commands"), 1u);
}

// With a command_spacing above 0, the setup commands without an answer after a display restart are removed after 1 s
// and reported once, as setup commands only
TEST_F(NextionDisplayRestart, LostSetupAnswerAfterRestartWithSpacingIsReportedOnce) {
  WarningLog log;
  this->nextion_.set_command_spacing(20);
  this->nextion_.set_brightness(0.5f);
  this->connect_display_();

  this->send_startup_();
  this->loop_at_(2000);
  ASSERT_EQ(this->nextion_.queue_size(), 3u);
  // Only bkcmd=3 is answered
  this->uart_.send_success_answer();
  this->loop_at_(2010);

  this->loop_at_(3100);
  EXPECT_EQ(this->nextion_.queue_size(), 0u);
  EXPECT_TRUE(this->nextion_.is_setup());
  EXPECT_EQ(log.count("No answer to 2 setup commands"), 1u);
  EXPECT_EQ(log.count("No answer after"), 0u);
}

// With max_queue_age 0 nothing expires. An error answer to the last setup command still ends the setup.
TEST_F(NextionDisplayRestart, ErrorAnswerToLastSetupCommandEndsSetup) {
  this->nextion_.set_max_queue_age(0);
  this->answer_setup_commands_but_last_();
  this->uart_.send_from_display(std::string(1, '\x00'));
  this->loop_at_(1630);
  EXPECT_EQ(this->nextion_.queue_size(), 0u);
  EXPECT_TRUE(this->nextion_.is_setup());
}

// A display that restarts while the ESP keeps running falls back to its defaults: it no longer answers commands that
// succeed, brightness and touch settings are gone, and it shows the page its own program opens. It gets the setup
// commands again, with the start page.
TEST_F(NextionDisplayRestart, SetupCommandsAreSentAgain) {
  this->nextion_.set_brightness(0.5f);
  this->nextion_.set_start_up_page(2);
  this->connect_display_();
  this->uart_.commands.clear();

  this->send_startup_();
  this->loop_at_(2000);
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"bkcmd=3", "dim=50", "page 2", "thup=0"}));
}

// soft_reset() restarts the display. It ignores command_spacing: a "rest" that is held back would be lost.
TEST_F(NextionDisplayRestart, SoftResetIsNotHeldBack) {
  this->connect_with_spacing_(100);
  this->nextion_.send_command("page 1");
  this->nextion_.soft_reset();
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"page 1", "rest"}));
}

// Before the setup, soft_reset() sends nothing, and says so
TEST_F(NextionDisplayRestart, SoftResetBeforeSetupIsLogged) {
  WarningLog log;
  this->nextion_.soft_reset();
  EXPECT_TRUE(this->uart_.commands.empty());
  EXPECT_EQ(log.count("Not set up, reset ignored"), 1u);
}

// When the power of the display is switched, other bytes reach the line before its startup bytes. The first one can
// look like an event, here 0xFE.
TEST_F(NextionDisplayRestart, BytesBeforeStartupBytesAreAccepted) {
  this->connect_display_();
  uint32_t now = 2000;
  for (const std::string &noise : {std::string(1, '\0'), std::string("\xFE"), std::string("\x3F\xD7"),
                                   std::string("\xFF\xFF\xA5\xA5\x01\x00\xF7\x00\x01\x00", 10)}) {
    SCOPED_TRACE(::testing::PrintToString(noise));
    this->uart_.commands.clear();
    this->uart_.send_from_display(noise + std::string(3, '\0'));
    this->uart_.send_display_ready();
    this->loop_at_(now++);
    EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"bkcmd=3", "thup=0"}));
  }
}

// A value whose 0x71 was lost ends with 0x00 0x00 0x00 too, and so does a value that ran into a damaged end of the
// message before it. Without 0x88 right after it, it is no restart: no setup commands go out, and it answers the query.
struct NoRestartCase {
  const char *name;
  std::string message;
};

class NextionNoRestart : public NextionDisplayRestart, public ::testing::WithParamInterface<NoRestartCase> {};

TEST_P(NextionNoRestart, MessageAnswersTheQuery) {
  MockComponent waiting("n0.val");
  this->connect_display_();
  this->loop_at_(2000);
  this->nextion_.add_to_get_queue(&waiting);
  this->uart_.commands.clear();

  this->uart_.send_from_display(GetParam().message);
  this->loop_at_(2010);
  this->loop_at_(2020);
  EXPECT_TRUE(this->uart_.commands.empty());
  EXPECT_EQ(this->nextion_.queue_size(), 0u);
}

INSTANTIATE_TEST_SUITE_P(
    Messages, NextionNoRestart,
    ::testing::Values(NoRestartCase{"ValueWithoutHeader", std::string("\x05\x00\x00\x00", 4)},
                      NoRestartCase{"ValueAfterDamagedEnd", std::string("\x01\xFF\x00\xFF\x71\x05\x00\x00\x00", 9)}),
    [](const ::testing::TestParamInfo<NoRestartCase> &info) { return std::string(info.param.name); });

// One or two values in a row lost their 0x71. Each removes its own query, so the value after them reaches the sensor
// that asked for it.
class NextionValuesWithoutHeader : public NextionDisplayRestart, public ::testing::WithParamInterface<int> {};

TEST_P(NextionValuesWithoutHeader, ValueAfterThemAnswersItsQuery) {
  const int damaged = GetParam();
  std::vector<std::unique_ptr<MockComponent>> sensors;
  WarningLog log;
  this->connect_display_();
  this->loop_at_(2000);
  for (int i = 0; i <= damaged; i++) {
    sensors.push_back(std::make_unique<MockComponent>(std::string("n") + static_cast<char>('0' + i) + ".val"));
    this->nextion_.add_to_get_queue(sensors.back().get());
  }

  for (int i = 0; i < damaged; i++)
    this->uart_.send_from_display(std::string{static_cast<char>(5 + i), '\0', '\0', '\0'});
  this->uart_.send_from_display(std::string("\x71\x07\x00\x00\x00", 5));
  this->loop_at_(2010);
  EXPECT_EQ(log.count("Damaged message"), static_cast<size_t>(damaged));
  for (int i = 0; i < damaged; i++)
    EXPECT_FALSE(sensors[i]->received);
  EXPECT_EQ(sensors.back()->int_value, 7);
  EXPECT_EQ(this->nextion_.queue_size(), 0u);
}

INSTANTIATE_TEST_SUITE_P(Counts, NextionValuesWithoutHeader, ::testing::Values(1, 2));

// When the query of a value that lost its 0x71 is dropped before the value comes
struct LateDamagedAnswerCase {
  const char *name;
  uint16_t command_spacing_ms;
  uint32_t max_queue_age_ms;
  uint32_t dropped_ms;
};

class NextionLateDamagedAnswer : public NextionDisplayRestart,
                                 public ::testing::WithParamInterface<LateDamagedAnswerCase> {};

// A value lost its 0x71 and came in after its query was dropped. The next query still gets its answer.
TEST_P(NextionLateDamagedAnswer, LateDamagedAnswerKeepsTheNextQuery) {
  MockComponent damaged("n0.val");
  MockComponent next("n1.val");
  this->nextion_.set_command_spacing(GetParam().command_spacing_ms);
  this->nextion_.set_max_queue_age(GetParam().max_queue_age_ms);
  this->connect_display_();
  this->loop_at_(2000);
  this->nextion_.add_to_get_queue(&damaged);
  this->loop_at_(GetParam().dropped_ms);
  ASSERT_EQ(this->nextion_.queue_size(), 0u);

  this->uart_.send_from_display(std::string("\x05\x00\x00\x00", 4));
  this->loop_at_(GetParam().dropped_ms + 10);
  this->nextion_.add_to_get_queue(&next);
  this->uart_.send_from_display(std::string("\x71\x08\x00\x00\x00", 5));
  this->loop_at_(GetParam().dropped_ms + 20);
  EXPECT_FALSE(damaged.received);
  EXPECT_EQ(next.int_value, 8);
  EXPECT_EQ(this->nextion_.queue_size(), 0u);
}

INSTANTIATE_TEST_SUITE_P(Drops, NextionLateDamagedAnswer,
                         ::testing::Values(
                             // Without command_spacing the query is dropped once it is older than max_queue_age
                             LateDamagedAnswerCase{"MaxQueueAge", 0, 200, 2300},
                             // With a command_spacing above 0 it is dropped 1 s after it went out at 2000 ms
                             LateDamagedAnswerCase{"After1s", 10, 8000, 3010}),
                         [](const ::testing::TestParamInfo<LateDamagedAnswerCase> &info) {
                           return std::string(info.param.name);
                         });

// A value, a touch event and a custom sensor can end with 0x00 0x00 0x00 too
TEST_F(NextionDisplayRestart, DataThatEndsWithZerosIsNoRestart) {
  MockComponent zero("n0.val");
  this->connect_display_();
  this->loop_at_(2000);
  this->nextion_.add_to_get_queue(&zero);
  this->uart_.commands.clear();

  this->uart_.send_from_display(std::string("\x71\x00\x00\x00\x00", 5));
  this->uart_.send_from_display(std::string("\x65\x00\x00\x00", 4));
  this->uart_.send_from_display(std::string("\x91temp\x00\x05\x00\x00\x00", 10));
  this->loop_at_(2010);
  EXPECT_TRUE(zero.received);
  EXPECT_EQ(zero.int_value, 0);
  EXPECT_TRUE(this->uart_.commands.empty());
}

// The display received only part of a command while it started. bkcmd=3 must not become part of that command.
TEST_F(NextionDisplayRestart, SetupCommandsDoNotJoinACutCommand) {
  this->connect_display_();
  this->uart_.commands.clear();

  this->uart_.write_array(reinterpret_cast<const uint8_t *>("t0.txt=\"ab"), 10);
  this->send_startup_();
  this->loop_at_(2000);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"t0.txt=\"ab", "bkcmd=3", "thup=0"}));
}

// -5 is 0x71 0xFB and six 0xFF. When it is read in two parts, its last 0xFF stand before the next value.
TEST_F(NextionDisplayRestart, NegativeValueReadInTwoPartsIsNoRestart) {
  this->connect_display_();
  this->loop_at_(2000);
  this->uart_.commands.clear();

  this->uart_.send_from_display("\x71\xFB\xFF");
  this->loop_at_(2010);
  this->uart_.send_from_display(std::string("\xFF\xFF\x71\x05\x00\x00\x00", 7));
  this->loop_at_(2020);
  this->uart_.send_display_ready();
  this->loop_at_(2030);
  EXPECT_TRUE(this->uart_.commands.empty());
}

// Some pages send 0x88 when they open. That is no restart, so a brightness set meanwhile stays.
TEST_F(NextionDisplayRestart, ReadyAloneSendsNothing) {
  this->nextion_.set_brightness(0.5f);
  this->connect_display_();
  this->nextion_.set_backlight_brightness(0.8f);
  this->uart_.commands.clear();

  this->uart_.send_display_ready();
  this->loop_at_(2000);
  this->loop_at_(2010);
  EXPECT_TRUE(this->uart_.commands.empty());
}

// The display never answers the queries it received before the restart. The value it sends for a later query must
// reach the sensor that asked for it.
TEST_F(NextionDisplayRestart, ValueReachesTheSensorThatAsked) {
  MockComponent lost("n0.val");
  MockComponent also_lost("n1.val");
  MockComponent after("n2.val");
  WarningLog log;
  this->connect_display_();
  this->loop_at_(2000);
  this->nextion_.add_to_get_queue(&lost);
  this->nextion_.add_to_get_queue(&also_lost);

  this->send_startup_();
  this->loop_at_(2010);
  this->nextion_.add_to_get_queue(&after);

  // The display answers bkcmd=3 and thup=0 with success, and "get n2.val" with 7
  this->uart_.send_success_answer();
  this->uart_.send_success_answer();
  this->uart_.send_from_display(std::string("\x71\x07\x00\x00\x00", 5));
  this->loop_at_(2020);
  EXPECT_EQ(log.count("Display restarted, 1 queued commands dropped"), 1u);
  EXPECT_FALSE(lost.received);
  EXPECT_FALSE(also_lost.received);
  EXPECT_EQ(after.int_value, 7);
}

// The display has also forgotten an addt it received before the restart. Its waveform is dropped, and the addt does not
// go out again.
TEST_F(NextionDisplayRestart, WaveformIsDropped) {
  WaveformSensor waveform(0);
  waveform.add_value(10);
  waveform.add_value(20);
  this->connect_display_();
  this->loop_at_(2000);
  this->uart_.commands.clear();
  this->nextion_.add_addt_command_to_queue(&waveform);
  ASSERT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,2"});
  this->uart_.commands.clear();

  this->send_startup_();
  this->loop_at_(2010);
  this->loop_at_(2020);
  this->loop_at_(8000);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"bkcmd=3", "thup=0"}));
}

// At 19200 baud the setup commands take about 21 ms on the wire. A command that waits for command_spacing goes out
// 20 ms after they end, not 20 ms after the pass that sent them, so it does not start while the display answers them.
TEST_F(NextionDisplayRestart, WaitingCommandWaitsForTheSetupCommandsOnTheWire) {
  this->uart_.set_baud_rate(19200);
  this->nextion_.set_brightness(0.5f);
  this->nextion_.set_start_up_page(2);
  this->connect_with_spacing_(20);
  this->nextion_.send_command("vis b0,1");
  this->nextion_.send_command("vis b1,1");

  this->send_startup_();
  this->loop_at_(2010);
  this->loop_at_(2040);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"vis b0,1", "bkcmd=3", "dim=50", "page 2", "thup=0"}));
  this->loop_at_(2060);
  EXPECT_EQ(this->uart_.commands.back(), "vis b1,1");
}

// A restart also ends the wait for the error that answers a filler sent before it. An error answer to a setup command
// is then that command's own answer, and the answers after it are not shifted.
TEST_F(NextionDisplayRestart, ErrorAfterRestartIsNotTakenForTheFillers) {
  WaveformSensor waveform(0);
  waveform.add_value(20);
  this->connect_display_();
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&waveform);
  // No 0xFE: after 5 s the addt is dropped and its filler goes out
  this->loop_at_(7000);

  this->send_startup_();
  this->loop_at_(7010);
  ASSERT_EQ(this->nextion_.queue_size(), 2u);
  // bkcmd=3 is refused, thup=0 succeeds
  this->uart_.send_from_display("\x1A\xFF\xFF\xFF");
  this->uart_.send_success_answer();
  this->loop_at_(7020);
  EXPECT_EQ(this->nextion_.queue_size(), 0u);
}

// A command that still waits for command_spacing has not reached the display, so it stays queued. The display opens
// the page of its own program when it restarts, so the setup commands and the start page go out before it.
TEST_F(NextionDisplayRestart, WaitingCommandsGoOutOnTheStartPage) {
  WarningLog log;
  this->nextion_.set_start_up_page(2);
  this->connect_with_spacing_(100);
  this->nextion_.send_command("vis b0,1");
  this->nextion_.send_command("vis b1,1");

  this->send_startup_();
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"vis b0,1", "bkcmd=3", "page 2", "thup=0"}));
  EXPECT_EQ(log.count("Display restarted, 0 queued commands dropped"), 1u);

  this->loop_at_(2100);
  this->loop_at_(2200);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"vis b0,1", "bkcmd=3", "page 2", "thup=0", "vis b1,1"}));
}

// The setup commands go in front of a command that still waits, and its age for max_queue_age starts again at the
// restart, so it is not dropped for the time it waited before
TEST_F(NextionDisplayRestart, WaitingCommandAgesFromTheRestart) {
  this->nextion_.set_max_queue_age(300);
  this->connect_with_spacing_(250);
  this->nextion_.send_command("vis b0,1");
  this->nextion_.send_command("vis b1,1");

  // The display restarts at 2100 ms. At 2360 ms "vis b1,1" was queued 360 ms ago, and the spacing after the setup
  // commands lets it out.
  this->send_startup_();
  this->loop_at_(2100);
  // With the setup commands answered, the waiting command is at the front, where the purge checks its age
  this->uart_.send_success_answer();
  this->uart_.send_success_answer();
  this->loop_at_(2150);
  this->loop_at_(2310);
  this->loop_at_(2360);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"vis b0,1", "bkcmd=3", "thup=0", "vis b1,1"}));
}

// The setup commands go out even when commands that wait for command_spacing fill the queue up to max_queue_size
TEST_F(NextionDisplayRestart, FullQueueKeepsTheSetupCommands) {
  this->nextion_.set_max_queue_size(2);
  this->nextion_.set_brightness(0.5f);
  this->connect_with_spacing_(100);
  this->nextion_.send_command("vis b0,1");
  this->nextion_.send_command("vis b1,1");
  this->uart_.send_success_answer();
  this->loop_at_(2010);
  this->nextion_.send_command("vis b2,1");

  // b0 is out and answered, b1 and b2 wait: the queue is full
  this->send_startup_();
  for (uint32_t now = 2020; now <= 2500; now += 10)
    this->loop_at_(now);
  EXPECT_EQ(this->uart_.commands,
            (std::vector<std::string>{"vis b0,1", "bkcmd=3", "dim=50", "thup=0", "vis b1,1", "vis b2,1"}));
}

// A sleep=1 that still waits when the display restarts is dropped, so the display stays awake and gets its settings
TEST_F(NextionDisplayRestart, WaitingSleepCommandIsDropped) {
  WarningLog log;
  this->connect_with_spacing_(100);
  this->nextion_.send_command("vis b0,1");
  this->nextion_.sleep(true);

  this->send_startup_();
  this->loop_at_(2010);
  this->loop_at_(2100);
  this->loop_at_(2200);
  EXPECT_FALSE(this->nextion_.is_sleeping());
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"vis b0,1", "bkcmd=3", "thup=0"}));
  // The waiting sleep=1; the startup bytes already removed vis b0,1 that went out
  EXPECT_EQ(log.count("Display restarted, 1 queued commands dropped"), 1u);
}

// A display that slept before the restart is awake after it: it gets its settings, and the values that changed while
// it slept
TEST_F(NextionDisplayRestart, SleepingDisplayIsAwakeAfterRestart) {
  class WaitingSensor : public NextionComponentBase {
   public:
    WaitingSensor() { this->needs_to_send_update_ = true; }
    void send_state_to_nextion() override { this->sent++; }
    int sent{0};
  } waiting;
  int wakes = 0;
  this->nextion_.register_sensor_component(&waiting);
  this->nextion_.add_wake_state_callback([&wakes]() { wakes++; });
  this->nextion_.set_brightness(0.5f);
  this->connect_display_();
  this->nextion_.sleep(true);
  this->uart_.commands.clear();

  this->send_startup_();
  this->loop_at_(2000);
  EXPECT_FALSE(this->nextion_.is_sleeping());
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"bkcmd=3", "dim=50", "thup=0"}));
  EXPECT_EQ(waiting.sent, 1);
  EXPECT_EQ(wakes, 1);
}

// The display restarts after sleep=0 went out and before its answer. It slept, so it gets the values that changed
// meanwhile and on_wake runs.
TEST_F(NextionDisplayRestart, DisplayWakingUpGetsTheValuesThatWaited) {
  class WaitingSensor : public NextionComponentBase {
   public:
    WaitingSensor() { this->needs_to_send_update_ = true; }
    void send_state_to_nextion() override { this->sent++; }
    int sent{0};
  } waiting;
  int wakes = 0;
  this->nextion_.register_sensor_component(&waiting);
  this->nextion_.add_wake_state_callback([&wakes]() { wakes++; });
  this->connect_display_();
  this->nextion_.sleep(true);
  this->uart_.send_success_answer();
  this->loop_at_(1700);
  ASSERT_EQ(this->nextion_.queue_size(), 0u);
  this->nextion_.sleep(false);
  this->uart_.commands.clear();

  this->send_startup_();
  this->loop_at_(2000);
  EXPECT_FALSE(this->nextion_.is_sleeping());
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"bkcmd=3", "thup=0"}));
  EXPECT_EQ(waiting.sent, 1);
  EXPECT_EQ(wakes, 1);
}

}  // namespace esphome::nextion::testing
