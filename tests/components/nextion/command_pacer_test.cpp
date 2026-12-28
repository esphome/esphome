#include "common.h"

#include "esphome/core/hal.h"

namespace esphome::nextion::testing {

class CommandPacer : public NextionTest {
 protected:
  void SetUp() override {
    NextionTest::SetUp();
    mark_setup(this->nextion_);
  }

  void TearDown() override {
    clear_queue(this->nextion_);
    NextionTest::TearDown();
  }

  /// Waits for the planned wake-up and runs only the scheduler, as a main loop pass without component loops does
  static void run_wake_up() {
    App.scheduler.process_to_add();
    const auto wake_in = App.scheduler.next_schedule_in(millis());
    ASSERT_TRUE(wake_in.has_value());
    delay(*wake_in);
    App.scheduler.call(millis());
  }

  static bool wake_up_planned() {
    App.scheduler.process_to_add();
    return App.scheduler.next_schedule_in(millis()).has_value();
  }

  /// From start_ms on, `count` commands are queued 1 ms apart, each in its own loop pass
  void send_burst_(uint32_t start_ms, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
      set_loop_time(start_ms + i);
      this->nextion_.send_command("vis b0,1");
    }
  }

  /// Loop passes 1 ms apart from from_ms up to, not including, to_ms, each sending what may go out
  void run_passes_(uint32_t from_ms, uint32_t to_ms) {
    for (uint32_t now = from_ms; now < to_ms; now++) {
      set_loop_time(now);
      process_pending(this->nextion_);
    }
  }

  /// The display answers every command sent since its last answer
  void answer_all_sent_() {
    for (; this->answered_ < this->uart_.commands.size(); this->answered_++)
      remove_from_q(this->nextion_, true);
  }

  /// A loop pass at now_ms that starts with the display answering every command sent before it
  void answer_and_send_at_(uint32_t now_ms) {
    set_loop_time(now_ms);
    this->answer_all_sent_();
    process_pending(this->nextion_);
  }

  /// At 1000 ms an addt goes out, and 20 queries wait behind it. command_spacing is 1 ms.
  void hold_20_queries_behind_addt_() {
    this->nextion_.set_command_spacing(1);
    this->waveform_.add_value(20);
    set_loop_time(1000);
    this->nextion_.add_addt_command_to_queue(&this->waveform_);
    for (int i = 0; i < 20; i++)
      this->nextion_.add_to_get_queue(&this->sensor_);
  }

  QueriedSensor sensor_;        // outlives the queue, which TearDown() clears
  WaveformSensor waveform_{0};  // the same
  size_t answered_{0};          // commands answered by answer_all_sent_()
};

// command_spacing sets the minimum time between two commands. A command the pacer holds back must go out
// when that time has passed, not only at the next loop pass, which can be up to loop_interval (16 ms) later.
TEST_F(CommandPacer, HeldBackCommandIsSentWhenSpacingHasPassed) {
  this->nextion_.set_command_spacing(100);

  // 0 ms: the first command goes out, the second has to wait 100 ms
  set_loop_time(millis());
  this->nextion_.send_command("page 1");
  this->nextion_.send_command("vis b0,1");
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"page 1"});

  // 10 ms: a loop pass still holds the command back, and the wake-up stays due at 100 ms
  delay(10);
  set_loop_time(millis());
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"page 1"});

  App.scheduler.process_to_add();
  const auto wake_in = App.scheduler.next_schedule_in(millis());
  ASSERT_TRUE(wake_in.has_value());
  EXPECT_GT(*wake_in, 0u);
  EXPECT_LE(*wake_in, 90u);

  // 100 ms: only the scheduler runs, no component loop, and the wake-up sends the command
  delay(*wake_in);
  App.scheduler.call(millis());
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"page 1", "vis b0,1"}));

  // Nothing waits any more, so no further wake-up is planned
  EXPECT_FALSE(App.scheduler.next_schedule_in(millis()).has_value());
}

class CommandPacerWakeUpChain : public CommandPacer, public ::testing::WithParamInterface<uint16_t> {};

// A command the pacer holds back right when it is queued, such as one from Home Assistant, plans the wake-up itself and
// goes out without waiting for a loop pass. Each wake-up sends one command and plans the next one while more wait,
// also when max_commands_per_loop stops it after that one command.
TEST_P(CommandPacerWakeUpChain, EachWakeUpSendsOneCommandAndPlansTheNext) {
  this->nextion_.set_command_spacing(10);
  this->nextion_.set_max_commands_per_loop(GetParam());

  set_loop_time(millis());
  this->nextion_.send_command("page 1");
  this->nextion_.send_command("vis b0,1");
  this->nextion_.send_command("vis b1,1");
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"page 1"});

  run_wake_up();
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"page 1", "vis b0,1"}));

  run_wake_up();
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"page 1", "vis b0,1", "vis b1,1"}));
  EXPECT_FALSE(App.scheduler.next_schedule_in(millis()).has_value());
}

INSTANTIATE_TEST_SUITE_P(MaxCommandsPerLoop, CommandPacerWakeUpChain, ::testing::Values(1000, 1));

// The wake-up runs the steps of loop() before it sends: a held-back command older than max_queue_age is dropped
TEST_F(CommandPacer, WakeUpDropsExpiredCommand) {
  this->nextion_.set_command_spacing(200);
  this->nextion_.set_max_queue_age(100);

  set_loop_time(millis());
  this->nextion_.send_command("page 1");
  this->nextion_.send_command("vis b0,1");

  run_wake_up();
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"page 1"});
  EXPECT_EQ(this->nextion_.queue_size(), 0u);
}

// The addt command that starts a waveform transfer waits for the pacer too, and the wake-up sends it
TEST_F(CommandPacer, HeldBackWaveformIsSentByWakeUp) {
  this->nextion_.set_command_spacing(10);

  set_loop_time(millis());
  this->nextion_.send_command("page 1");
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"page 1"});

  // Component 1, channel 0, no values yet
  run_wake_up();
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"page 1", "addt 1,0,0"}));
}

// While the display builds a page it reads nothing, so every command sent then waits in its serial buffer of
// about 1 KB. The wake-ups stop at 16 unanswered commands, and each answer lets one more out.
TEST_F(CommandPacer, BusyDisplayGetsAtMost16UnansweredCommands) {
  this->nextion_.set_command_spacing(1);

  // One loop pass queues 20 commands: the first goes out, 19 wait
  set_loop_time(millis());
  for (int i = 0; i < 20; i++)
    this->nextion_.send_command("vis b0,1");

  // 15 wake-ups send 1 ms apart until 16 are unanswered, then plan no further wake-up
  for (int i = 0; i < 15; i++)
    run_wake_up();
  EXPECT_EQ(this->uart_.commands.size(), 16u);
  EXPECT_FALSE(wake_up_planned());

  // The display answers the oldest command, and the next loop pass sends one more
  remove_from_q(this->nextion_, true);
  delay(1);
  set_loop_time(millis());
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 17u);
}

// A new command or query also waits while 16 commands are unanswered, even when the pacer would let it out
TEST_F(CommandPacer, NewCommandWaitsWhile16AreUnanswered) {
  this->nextion_.set_command_spacing(1);

  // 16 commands, each in its own loop pass 1 ms after the last, so each goes out right away
  for (int i = 0; i < 16; i++) {
    delay(1);
    set_loop_time(millis());
    this->nextion_.send_command("vis b0,1");
  }
  EXPECT_EQ(this->uart_.commands.size(), 16u);

  // The display has answered none of them, so the next command and the query wait
  delay(1);
  set_loop_time(millis());
  this->nextion_.send_command("vis b1,1");
  this->nextion_.add_to_get_queue(&this->sensor_);
  EXPECT_EQ(this->uart_.commands.size(), 16u);

  // The display answers the oldest command, and the next loop pass sends the command that waited longest
  remove_from_q(this->nextion_, true);
  delay(1);
  set_loop_time(millis());
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 17u);
  EXPECT_EQ(this->uart_.commands.back(), "vis b1,1");
}

// What fills the 16 unanswered slots, and how the display answers the first of them
struct LostAnswerCase {
  const char *name;
  void (*queue_one)(Nextion &nextion, QueriedSensor &sensor);
  void (*answer_first)(Nextion &nextion);
};

class CommandPacerLostAnswer : public CommandPacer, public ::testing::WithParamInterface<LostAnswerCase> {};

// An answer can be lost, for example when the display reports a full buffer (0x24) or restarts on its own.
// Sending then waits until the oldest unanswered command was queued 1 s ago and the display has answered nothing
// for 1 s. After that every unanswered command is taken as lost and leaves the queue, so the next answer cannot go to
// an entry whose answer was lost. A value the display sends after a query is an answer too, so it keeps the next
// command waiting the same way.
TEST_P(CommandPacerLostAnswer, LostAnswersHoldSendingAtMost1s) {
  this->nextion_.set_command_spacing(1);

  // From 1000 ms on, 16 commands or queries go out 1 ms apart, and two more commands wait
  for (uint32_t i = 0; i < 16; i++) {
    set_loop_time(1000 + i);
    GetParam().queue_one(this->nextion_, this->sensor_);
  }
  set_loop_time(1016);
  this->nextion_.send_command("vis b1,1");
  this->nextion_.send_command("vis b2,1");
  EXPECT_EQ(this->uart_.commands.size(), 16u);

  // At 1500 ms the display answers the first one and then nothing more, so "vis b1,1" goes out
  set_loop_time(1500);
  GetParam().answer_first(this->nextion_);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 17u);

  // At 2001 ms the second one was queued 1 s ago, but the display answered only 0.5 s ago, so "vis b2,1" waits
  set_loop_time(2001);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 17u);

  // At 2500 ms the display has answered nothing for 1 s, so all 16 unanswered ones are taken as lost and "vis b2,1"
  // goes out. Its entry is the only one left for the next answer.
  set_loop_time(2500);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 18u);
  EXPECT_EQ(this->uart_.commands.back(), "vis b2,1");
  EXPECT_EQ(this->nextion_.queue_size(), 1u);
}

INSTANTIATE_TEST_SUITE_P(
    AnswerKinds, CommandPacerLostAnswer,
    ::testing::Values(LostAnswerCase{"SuccessAnswer",
                                     [](Nextion &nextion, QueriedSensor &) { nextion.send_command("vis b0,1"); },
                                     [](Nextion &nextion) { remove_from_q(nextion, true); }},
                      LostAnswerCase{"ValueAnswer",
                                     [](Nextion &nextion, QueriedSensor &sensor) { nextion.add_to_get_queue(&sensor); },
                                     [](Nextion &nextion) { numeric_return(nextion, 5); }}),
    [](const ::testing::TestParamInfo<LostAnswerCase> &info) { return std::string(info.param.name); });

// An ESP that was busy for more than 1 s has not yet read what the display sent meanwhile. No command is taken
// as lost while an answer still waits to be read or handled, because that answer may be its own.
TEST_F(CommandPacer, UnreadAnswerKeepsItsCommand) {
  this->nextion_.set_command_spacing(1);

  // From 1000 ms on, 16 commands go out 1 ms apart, and one more waits
  this->send_burst_(1000, 16);
  set_loop_time(1016);
  this->nextion_.send_command("vis b1,1");

  // The display answered the first command, but at 2500 ms the answer is still in the UART
  this->uart_.send_success_answer();
  set_loop_time(2500);
  process_pending(this->nextion_);
  EXPECT_EQ(this->nextion_.queue_size(), 17u);

  // loop() has read the answer but not handled it yet, so still nothing is taken as lost
  read_answers(this->nextion_);
  process_pending(this->nextion_);
  EXPECT_EQ(this->nextion_.queue_size(), 17u);

  // Handling the answer removes the first command, and "vis b1,1" goes out
  handle_answers(this->nextion_);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 17u);
  EXPECT_EQ(this->nextion_.queue_size(), 16u);
}

// A display without command_spacing, or with 0ms, is not held to 16 unanswered commands, and no command is taken as
// lost. The test build defines USE_NEXTION_COMMAND_SPACING, as a firmware does when another display uses it.
TEST_F(CommandPacer, NoSpacingMeansNoLimitOfUnansweredCommands) {
  // This display has no command_spacing

  // From 1000 ms on, 20 commands go out 1 ms apart and the display answers none of them
  this->send_burst_(1000, 20);
  EXPECT_EQ(this->uart_.commands.size(), 20u);

  // At 3000 ms, 2 s later, a new command and a query go out at once
  set_loop_time(3000);
  this->nextion_.send_command("vis b1,1");
  this->nextion_.add_to_get_queue(&this->sensor_);
  EXPECT_EQ(this->uart_.commands.size(), 22u);

  // A pass over the queue takes none of the 22 as lost and plans no wake-up
  process_pending(this->nextion_);
  EXPECT_EQ(this->nextion_.queue_size(), 22u);
  EXPECT_FALSE(wake_up_planned());
}

// Of two displays in one firmware, only the one with a command_spacing above 0 is held to 16 unanswered commands
TEST_F(CommandPacer, DisplayWithoutSpacingIsNotLimitedByAnotherDisplaysSpacing) {
  RecordingUART other_uart;
  Nextion other;
  other.set_uart_parent(&other_uart);
  mark_setup(other);
  other.set_command_spacing(1);  // The display of the fixture has none

  // From 1000 ms on, both displays get 20 commands 1 ms apart and answer none of them
  for (uint32_t i = 0; i < 20; i++) {
    set_loop_time(1000 + i);
    this->nextion_.send_command("vis b0,1");
    other.send_command("vis b0,1");
  }

  // The display without spacing sends all 20, the one with 1 ms stops at 16
  EXPECT_EQ(this->uart_.commands.size(), 20u);
  EXPECT_EQ(other_uart.commands.size(), 16u);
  clear_queue(other);
}

// set_command_spacing() can switch a running display to 0ms. The commands that wait then all go out.
TEST_F(CommandPacer, SwitchingToNoSpacingLiftsTheLimitForWaitingCommands) {
  this->nextion_.set_command_spacing(1);

  // At 1000 ms one command goes out and 19 wait for the pacer
  set_loop_time(1000);
  for (int i = 0; i < 20; i++)
    this->nextion_.send_command("vis b0,1");
  EXPECT_EQ(this->uart_.commands.size(), 1u);

  // At 1001 ms the display has no spacing, so all 19 go out and 20 commands are unanswered
  this->nextion_.set_command_spacing(0);
  set_loop_time(1001);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 20u);
}

// A slow display answers a long burst one command at a time. While its answers keep coming, no command is taken
// as lost, although the oldest ones were queued more than 1 s ago, so each answer removes its own command.
TEST_F(CommandPacer, SlowAnswersDuringLongBurstRemoveNothing) {
  this->nextion_.set_command_spacing(1);

  // At 1000 ms a page queues 30 commands. Loop passes follow 1 ms apart, so 16 of them go out by 1015 ms.
  set_loop_time(1000);
  for (int i = 0; i < 30; i++)
    this->nextion_.send_command("vis b0,1");

  // The display answers one command every 100 ms, and each answer lets one more out. At 2000 ms 4 commands still
  // wait behind 16 unanswered ones that were queued 1 s ago. The last answer comes at 4000 ms.
  size_t answered = 0;
  for (uint32_t start = 1000; start < 4000; start += 100) {
    for (uint32_t now = start + 1; now < start + 100; now++) {
      set_loop_time(now);
      process_pending(this->nextion_);
      // A command leaves the queue only through its answer
      ASSERT_EQ(this->nextion_.queue_size(), 30u - answered) << "at " << now << " ms";
    }
    set_loop_time(start + 100);
    remove_from_q(this->nextion_, true);
    answered++;
    process_pending(this->nextion_);
    ASSERT_EQ(this->nextion_.queue_size(), 30u - answered) << "at " << start + 100 << " ms";
  }
  EXPECT_EQ(this->uart_.commands.size(), 30u);
}

// A page that takes longer than 1 s to go out is answered as usual. A new command during it waits behind the
// page's commands and removes none of them, although the oldest were queued more than 1 s ago.
TEST_F(CommandPacer, NewCommandDuringLongPageRemovesNothing) {
  this->nextion_.set_command_spacing(50);

  // At 1000 ms a page queues 40 commands. One goes out every 50 ms, so the last goes out at 2950 ms.
  set_loop_time(1000);
  for (int i = 0; i < 40; i++)
    this->nextion_.send_command("vis b0,1");

  // Loop passes follow 50 ms apart. At the start of each the display answers the command sent in the pass before.
  // At 2100 ms, 1.1 s after the page was queued, 23 of its commands went out and 17 wait, and a new command arrives.
  for (uint32_t now = 1050; now <= 2100; now += 50)
    this->answer_and_send_at_(now);
  this->nextion_.send_command("vis b1,1");
  for (uint32_t now = 2150; now <= 3050; now += 50)
    this->answer_and_send_at_(now);

  // All 40 commands of the page went out and the new one after them, and the last answer emptied the queue
  EXPECT_EQ(this->uart_.commands.size(), 41u);
  EXPECT_EQ(this->uart_.commands.back(), "vis b1,1");
  EXPECT_EQ(this->nextion_.queue_size(), 0u);
}

// An answer lost earlier must not switch the limit off for the next page: its entry is taken as lost and removed
TEST_F(CommandPacer, LostAnswerFromEarlierKeepsTheLimit) {
  this->nextion_.set_command_spacing(1);

  // At 1000 ms one command goes out, and its answer is lost
  set_loop_time(1000);
  this->nextion_.send_command("dim=50");

  // At 3000 ms a page queues 30 commands, and the display answers none of them while it builds the page.
  // Loop passes follow 1 ms apart for 300 ms.
  set_loop_time(3000);
  for (int i = 0; i < 30; i++)
    this->nextion_.send_command("vis b0,1");
  this->run_passes_(3001, 3301);

  // Only 16 of the page's commands went out. The queue holds them and the 14 that wait; the old entry is gone.
  EXPECT_EQ(this->uart_.commands.size(), 1u + 16u);
  EXPECT_EQ(this->nextion_.queue_size(), 30u);
}

// After a full buffer (0x24) the answers to 16 commands are lost. Once the display answers again, a page goes out
// as fast as without the loss instead of waiting 1 s for the lost answers.
TEST_F(CommandPacer, PageAfterLostAnswersIsNotSlowedDown) {
  this->nextion_.set_command_spacing(1);

  // From 1000 ms on, 16 commands go out 1 ms apart, and all their answers are lost
  this->send_burst_(1000, 16);

  // At 3000 ms a page queues 48 commands. Loop passes follow 1 ms apart, and at the start of each the display
  // answers every command sent before it.
  set_loop_time(3000);
  for (int i = 0; i < 48; i++)
    this->nextion_.send_command("vis b1,1");
  this->answered_ = 16;  // the 16 lost ones never get an answer
  for (uint32_t now = 3001; now <= 3048; now++)
    this->answer_and_send_at_(now);

  // One command per loop pass: the last of the 48 goes out by 3048 ms, not 1 s later
  EXPECT_EQ(this->uart_.commands.size(), 16u + 48u);
}

// A display that stays silent loses all unanswered commands at once, at most once per second, so a backlog queued
// before the first loss goes out at most 16 commands per second while the display answers nothing
TEST_F(CommandPacer, SilentDisplayLosesAllUnansweredCommandsAtOnce) {
  this->nextion_.set_command_spacing(1);

  // From 1000 ms on, 16 commands go out 1 ms apart. At 1016 ms 20 more are queued and wait. The display answers none.
  this->send_burst_(1000, 16);
  set_loop_time(1016);
  for (int i = 0; i < 20; i++)
    this->nextion_.send_command("vis b1,1");
  EXPECT_EQ(this->uart_.commands.size(), 16u);

  // From 2016 ms on, loop passes follow 1 ms apart. The first takes all 16 commands as lost, and 16 of the backlog go
  // out. The next loss is due 1 s later, at 3016 ms.
  this->run_passes_(2016, 3016);
  EXPECT_EQ(this->uart_.commands.size(), 32u);
  EXPECT_EQ(this->nextion_.queue_size(), 20u);

  set_loop_time(3016);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 33u);
  EXPECT_EQ(this->nextion_.queue_size(), 4u);
}

// When the waveform ends: either the display answers the addt with 0xFE, or it never does and the waveform is dropped
struct AddtEndCase {
  const char *name;
  uint32_t first_pass_ms;
  void (*end_waveform)(RecordingUART &uart, Nextion &nextion);
};

class CommandPacerBehindAddt : public CommandPacer, public ::testing::WithParamInterface<AddtEndCase> {};

// Queries that waited behind an addt were queued long ago, and the display had nothing to answer meanwhile. When they
// go out, it still gets its full second. A query taken as lost earlier would put each later value on the next sensor.
TEST_P(CommandPacerBehindAddt, CommandsGetTheirFullSecond) {
  this->hold_20_queries_behind_addt_();
  GetParam().end_waveform(this->uart_, this->nextion_);

  // Loop passes follow 1 ms apart. 16 queries go out by about 2005 ms, then sending waits for the first answer.
  this->run_passes_(GetParam().first_pass_ms, 2100);

  // The first query went out about 0.1 s ago, so all 20 are still queued
  EXPECT_EQ(this->uart_.commands.size(), 1u + 16u);
  EXPECT_EQ(this->nextion_.queue_size(), 20u);
}

INSTANTIATE_TEST_SUITE_P(
    AddtEnds, CommandPacerBehindAddt,
    ::testing::Values(
        // 10 ms before the second runs out the display sends 0xFE, so the values go out and the queries may follow
        AddtEndCase{"Ready", 1990,
                    [](RecordingUART &uart, Nextion &nextion) {
                      set_loop_time(1990);
                      uart.send_from_display("\xFE");
                      read_answers(nextion);
                      handle_answers(nextion);
                    }},
        // The display never sends 0xFE and the waveform is dropped at 2000 ms
        AddtEndCase{"Dropped", 1001, [](RecordingUART &, Nextion &) {}}),
    [](const ::testing::TestParamInfo<AddtEndCase> &info) { return std::string(info.param.name); });

// The display sent its 0xFE, but an ESP that was busy for more than 1 s has not read it yet. The waveform is kept, and
// its value goes out once the 0xFE is handled.
TEST_F(CommandPacer, UnreadReadyKeepsTheWaveform) {
  this->nextion_.set_command_spacing(1);
  this->waveform_.add_value(20);
  set_loop_time(1000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);

  this->uart_.send_from_display("\xFE");
  set_loop_time(2500);
  process_pending(this->nextion_);
  read_answers(this->nextion_);
  handle_answers(this->nextion_);

  // Only a command ends with 0xFF, so the recorder sees the value and the command as one entry
  this->nextion_.send_command("vis b0,1");
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20} + "vis b0,1"}));
}

// 16 commands and an addt go out, and the display answers nothing. When the waveform is dropped after 1 s, the
// commands are not taken as lost right behind it, only after another second.
TEST_F(CommandPacer, DroppedWaveformStartsANewSecond) {
  this->nextion_.set_command_spacing(1);
  this->send_burst_(1000, 16);
  set_loop_time(1016);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.send_command("vis b1,1");

  // The waveform is dropped at 2016 ms. At 3015 ms all 17 commands are still queued. At 3016 ms the 16 that went out
  // are removed, and "vis b1,1" goes out.
  this->run_passes_(1017, 3016);
  EXPECT_EQ(this->nextion_.queue_size(), 17u);
  set_loop_time(3016);
  process_pending(this->nextion_);
  EXPECT_EQ(this->nextion_.queue_size(), 1u);
}

}  // namespace esphome::nextion::testing
