#include "common.h"

#include <set>

#include "esphome/core/hal.h"

namespace esphome::nextion::testing {

/// A sensor whose value the display sends back as its own number, which records every value it gets
class NumberedSensor : public MockComponent {
 public:
  explicit NumberedSensor(int number) : MockComponent(std::string{"n"} + char('0' + number)), number_(number) {}
  void set_state_from_int(int state_value, bool publish, bool send_to_nextion) override {
    if (state_value == this->number_) {
      this->right++;
    } else {
      this->wrong++;
      this->last_wrong_ms = App.get_loop_component_start_time();
    }
  }

  int right{0};
  int wrong{0};
  uint32_t last_wrong_ms{0};

 protected:
  int number_;
};

/// Queues commands on the display; the sensors are those of the fixture
using QueueFn = void (*)(Nextion &nextion, NumberedSensor &sensor, WaveformSensor &waveform);

/// The fixture display has a command_spacing of 1 ms
class CommandPacer : public NextionTest {
 protected:
  void SetUp() override {
    NextionTest::SetUp();
    mark_setup(this->nextion_);
    this->nextion_.set_command_spacing(1);
  }

  void TearDown() override {
    clear_queue(this->nextion_);
    NextionTest::TearDown();
  }

  /// In how many ms the planned wake-up is due, if one is planned
  static auto next_wake_in() {
    App.scheduler.process_to_add();
    return App.scheduler.next_schedule_in(millis());
  }

  static bool wake_up_planned() { return next_wake_in().has_value(); }

  /// Waits for the planned wake-up and runs only the scheduler, as a main loop pass without component loops does
  static void run_wake_up() {
    const auto wake_in = next_wake_in();
    ASSERT_TRUE(wake_in.has_value());
    delay(*wake_in);
    App.scheduler.call(millis());
  }

  /// A loop pass at now_ms that sends what may go out
  void pass_at_(uint32_t now_ms) {
    set_loop_time(now_ms);
    process_pending(this->nextion_);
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
    for (uint32_t now = from_ms; now < to_ms; now++)
      this->pass_at_(now);
  }

  /// At now_ms a waveform with one value queues its addt
  void queue_addt_at_(uint32_t now_ms) {
    this->waveform_.add_value(20);
    set_loop_time(now_ms);
    this->nextion_.add_addt_command_to_queue(&this->waveform_);
  }

  /// At 1000 ms an addt goes out, and 20 queries wait behind it
  void hold_20_queries_behind_addt_() {
    this->queue_addt_at_(1000);
    for (int i = 0; i < 20; i++)
      this->nextion_.add_to_get_queue(&this->numbered_[0]);
  }

  /// From 1000 ms on, one of the 4 numbered sensors is queried every 400 ms in turn, except from pause_from_ms to
  /// pause_to_ms, until end_ms. Loop passes follow 1 ms apart. The display answers each query late_ms after it went
  /// out, in order, except the queries counted in `lost` (0 is the first one that went out).
  void query_every_400ms_(uint32_t late_ms, const std::set<size_t> &lost, uint32_t end_ms, uint32_t pause_from_ms = 0,
                          uint32_t pause_to_ms = 0) {
    this->nextion_.set_command_spacing(10);
    std::vector<uint32_t> sent_ms;
    std::vector<int> numbers;
    size_t next_answer = 0;
    size_t queried = 0;
    for (uint32_t now = 1000; now < end_ms; now++) {
      set_loop_time(now);
      for (; next_answer < sent_ms.size() && sent_ms[next_answer] + late_ms <= now; next_answer++) {
        if (!lost.contains(next_answer))
          numeric_return(this->nextion_, numbers[next_answer]);
      }
      if ((now - 1000) % 400 == 0 && (now < pause_from_ms || now >= pause_to_ms))
        this->nextion_.add_to_get_queue(&this->numbered_[queried++ % 4]);
      process_pending(this->nextion_);
      for (size_t i = sent_ms.size(); i < this->uart_.commands.size(); i++) {
        sent_ms.push_back(now);
        numbers.push_back(this->uart_.commands[i].back() - '0');  // "get n2.val" asks n2 for 2
      }
    }
  }

  int right_values_() const {
    int right = 0;
    for (const auto &sensor : this->numbered_)
      right += sensor.right;
    return right;
  }
  int wrong_values_() const {
    int wrong = 0;
    for (const auto &sensor : this->numbered_)
      wrong += sensor.wrong;
    return wrong;
  }
  uint32_t last_wrong_ms_() const {
    uint32_t last = 0;
    for (const auto &sensor : this->numbered_)
      last = std::max(last, sensor.last_wrong_ms);
    return last;
  }

  // These outlive the queue, which TearDown() clears
  NumberedSensor numbered_[4]{NumberedSensor(0), NumberedSensor(1), NumberedSensor(2), NumberedSensor(3)};
  WaveformSensor waveform_{0};
};

struct WakeUpCase {
  const char *name;
  uint8_t spacing_ms;
  uint16_t max_commands_per_loop;
  uint16_t max_queue_age_ms;
  QueueFn queue_held;
  size_t wake_ups;
  std::vector<std::string> sent;
  size_t queued;
};

class CommandPacerWakeUp : public CommandPacer, public ::testing::WithParamInterface<WakeUpCase> {};

// command_spacing sets the minimum time between two commands. A command the pacer holds back must go out when that time
// has passed, not only at the next loop pass, which can be up to loop_interval (16 ms) later. Each wake-up runs the
// steps of loop() and sends one command, and plans the next one while more wait, also when max_commands_per_loop stops
// it after that one command.
TEST_P(CommandPacerWakeUp, HeldBackCommandsGoOutWhenTheSpacingHasPassed) {
  const WakeUpCase &param = GetParam();
  this->nextion_.set_command_spacing(param.spacing_ms);
  this->nextion_.set_max_commands_per_loop(param.max_commands_per_loop);
  this->nextion_.set_max_queue_age(param.max_queue_age_ms);

  // The first command goes out, the ones queued in the same pass wait for the spacing
  set_loop_time(millis());
  this->nextion_.send_command("page 1");
  param.queue_held(this->nextion_, this->numbered_[0], this->waveform_);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"page 1"});

  // A loop pass 1 ms later still holds them back, and the wake-up stays due when the spacing has passed
  delay(1);
  this->pass_at_(millis());
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"page 1"});
  const auto wake_in = next_wake_in();
  ASSERT_TRUE(wake_in.has_value());
  EXPECT_GT(*wake_in, 0u);
  EXPECT_LT(*wake_in, param.spacing_ms);

  // Only the scheduler runs, no component loop
  for (size_t i = 0; i < param.wake_ups; i++)
    run_wake_up();
  EXPECT_EQ(this->uart_.commands, param.sent);
  EXPECT_EQ(this->nextion_.queue_size(), param.queued);
  EXPECT_FALSE(wake_up_planned());
}

static void queue_two_commands(Nextion &nextion, NumberedSensor & /*sensor*/, WaveformSensor & /*waveform*/) {
  nextion.send_command("vis b0,1");
  nextion.send_command("vis b1,1");
}

INSTANTIATE_TEST_SUITE_P(
    Cases, CommandPacerWakeUp,
    ::testing::Values(
        WakeUpCase{"Spacing100", 100, 1000, 8000, queue_two_commands, 2, {"page 1", "vis b0,1", "vis b1,1"}, 3},
        WakeUpCase{"MaxCommandsPerLoop1", 10, 1, 8000, queue_two_commands, 2, {"page 1", "vis b0,1", "vis b1,1"}, 3},
        // A held-back command older than max_queue_age is dropped before anything is sent
        WakeUpCase{"ExpiredCommandIsDropped", 200, 1000, 100, queue_two_commands, 1, {"page 1"}, 0},
        // The addt that starts a waveform transfer waits for the pacer too: component 1, channel 0
        WakeUpCase{"Waveform",
                   10,
                   1000,
                   8000,
                   [](Nextion &nextion, NumberedSensor &, WaveformSensor &waveform) {
                     waveform.add_value(20);
                     nextion.add_addt_command_to_queue(&waveform);
                   },
                   1,
                   {"page 1", "addt 1,0,1"},
                   1}),
    [](const ::testing::TestParamInfo<WakeUpCase> &info) { return std::string(info.param.name); });

// While the display builds a page it reads nothing, so every command sent then waits in its serial buffer of
// about 1 KB. The wake-ups stop at 16 unanswered commands, and each answer lets one more out.
TEST_F(CommandPacer, BusyDisplayGetsAtMost16UnansweredCommands) {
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
  this->pass_at_(millis());
  EXPECT_EQ(this->uart_.commands.size(), 17u);
}

struct LimitCase {
  const char *name;
  QueueFn queue_next;
  const char *next;
};

class CommandPacerLimit : public CommandPacer, public ::testing::WithParamInterface<LimitCase> {};

// A new command, query or addt also waits while 16 commands are unanswered, even when the pacer would let it out, and
// goes out once one is answered
TEST_P(CommandPacerLimit, NewCommandWaitsWhile16AreUnanswered) {
  this->send_burst_(1000, 16);
  set_loop_time(1016);
  GetParam().queue_next(this->nextion_, this->numbered_[0], this->waveform_);
  this->run_passes_(1017, 1100);
  EXPECT_EQ(this->uart_.commands.size(), 16u);
  EXPECT_FALSE(wake_up_planned());

  remove_from_q(this->nextion_, true);
  this->pass_at_(1100);
  EXPECT_EQ(this->uart_.commands.size(), 17u);
  EXPECT_EQ(this->uart_.commands.back(), GetParam().next);
}

INSTANTIATE_TEST_SUITE_P(Kinds, CommandPacerLimit,
                         ::testing::Values(LimitCase{"Command",
                                                     [](Nextion &nextion, NumberedSensor &, WaveformSensor &) {
                                                       nextion.send_command("vis b1,1");
                                                     },
                                                     "vis b1,1"},
                                           LimitCase{"Query",
                                                     [](Nextion &nextion, NumberedSensor &sensor, WaveformSensor &) {
                                                       nextion.add_to_get_queue(&sensor);
                                                     },
                                                     "get n0"},
                                           LimitCase{"Addt",
                                                     [](Nextion &nextion, NumberedSensor &, WaveformSensor &waveform) {
                                                       waveform.add_value(20);
                                                       nextion.add_addt_command_to_queue(&waveform);
                                                     },
                                                     "addt 1,0,1"}),
                         [](const ::testing::TestParamInfo<LimitCase> &info) { return std::string(info.param.name); });

// What fills the 16 unanswered slots, and how the display answers the first of them
struct LostAnswerCase {
  const char *name;
  QueueFn queue_one;
  void (*answer_first)(Nextion &nextion);
};

class CommandPacerLostAnswer : public CommandPacer, public ::testing::WithParamInterface<LostAnswerCase> {};

// An answer can be lost, for example when the display reports a full buffer (0x24) or restarts on its own. A command
// still unanswered 1 s after it went out is taken as lost and leaves the queue, so it no longer counts toward the 16.
// Answers to other commands meanwhile do not change that. A value the display sends after a query is an answer too.
// Each pass that drops commands logs one warning with their number; their names are logged at verbose level only.
TEST_P(CommandPacerLostAnswer, LostAnswersAreDroppedAfter1s) {
  WarningLog log;

  // From 1000 ms on, 16 commands or queries go out 1 ms apart, and two more commands wait
  for (uint32_t i = 0; i < 16; i++) {
    set_loop_time(1000 + i);
    GetParam().queue_one(this->nextion_, this->numbered_[0], this->waveform_);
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

  // At 2000 ms the second one went out 999 ms ago, so "vis b2,1" still waits
  this->pass_at_(2000);
  EXPECT_EQ(this->uart_.commands.size(), 17u);
  EXPECT_EQ(this->nextion_.queue_size(), 17u);

  // At 2001 ms it is taken as lost, and "vis b2,1" goes out
  this->pass_at_(2001);
  EXPECT_EQ(this->uart_.commands.size(), 18u);
  EXPECT_EQ(this->uart_.commands.back(), "vis b2,1");

  // A pass at 2015 ms drops the other 14 unanswered ones of the burst; the two that went out later stay
  this->pass_at_(2015);
  EXPECT_EQ(this->nextion_.queue_size(), 2u);

  EXPECT_EQ(log.count("No answer after 1 s, dropped 1 commands"), 1u);
  EXPECT_EQ(log.count("No answer after 1 s, dropped 14 commands"), 1u);
  EXPECT_EQ(log.count("No answer"), 2u);
}

INSTANTIATE_TEST_SUITE_P(AnswerKinds, CommandPacerLostAnswer,
                         ::testing::Values(LostAnswerCase{"SuccessAnswer",
                                                          [](Nextion &nextion, NumberedSensor &, WaveformSensor &) {
                                                            nextion.send_command("vis b0,1");
                                                          },
                                                          [](Nextion &nextion) { remove_from_q(nextion, true); }},
                                           LostAnswerCase{"ValueAnswer",
                                                          [](Nextion &nextion, NumberedSensor &sensor,
                                                             WaveformSensor &) { nextion.add_to_get_queue(&sensor); },
                                                          [](Nextion &nextion) { numeric_return(nextion, 0); }}),
                         [](const ::testing::TestParamInfo<LostAnswerCase> &info) {
                           return std::string(info.param.name);
                         });

// An ESP that was busy for more than 1 s has not yet read what the display sent meanwhile. No command is taken
// as lost while an answer still waits to be read or handled, because that answer may be its own.
TEST_F(CommandPacer, UnreadAnswerKeepsItsCommand) {
  // From 1000 ms on, 16 commands go out 1 ms apart, and one more waits
  this->send_burst_(1000, 16);
  set_loop_time(1016);
  this->nextion_.send_command("vis b1,1");

  // The display answered the first command, but at 2500 ms the answer is still in the UART
  this->uart_.send_success_answer();
  this->pass_at_(2500);
  EXPECT_EQ(this->nextion_.queue_size(), 17u);

  // loop() has read the answer but not handled it yet, so still nothing is taken as lost
  read_answers(this->nextion_);
  process_pending(this->nextion_);
  EXPECT_EQ(this->nextion_.queue_size(), 17u);

  // Handling the answer removes the first command. The other 15 are older than 1 s and taken as lost, and
  // "vis b1,1" goes out.
  handle_answers(this->nextion_);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 17u);
  EXPECT_EQ(this->nextion_.queue_size(), 1u);
}

class CommandPacerNoSpacing : public CommandPacer, public ::testing::WithParamInterface<uint8_t> {};

// A display without command_spacing, or with 0ms, is not held to 16 unanswered commands, and no command is taken as
// lost. set_command_spacing() can also switch a running display to 0ms, and the commands that wait then go out. The
// test build defines USE_NEXTION_COMMAND_SPACING, as a firmware does when another display uses it.
TEST_P(CommandPacerNoSpacing, NoLimitOfUnansweredCommands) {
  // From 1000 ms on, 20 commands are queued 1 ms apart and the display answers none of them. With a spacing of 1 ms,
  // 4 wait behind 16 unanswered ones until the spacing is switched to 0ms.
  this->nextion_.set_command_spacing(GetParam());
  this->send_burst_(1000, 20);
  this->nextion_.set_command_spacing(0);
  this->pass_at_(1020);
  EXPECT_EQ(this->uart_.commands.size(), 20u);

  // At 3000 ms, 2 s later, a new command and a query go out at once
  set_loop_time(3000);
  this->nextion_.send_command("vis b1,1");
  this->nextion_.add_to_get_queue(&this->numbered_[0]);
  EXPECT_EQ(this->uart_.commands.size(), 22u);

  // A pass over the queue takes none of the 22 as lost and plans no wake-up
  process_pending(this->nextion_);
  EXPECT_EQ(this->nextion_.queue_size(), 22u);
  EXPECT_FALSE(wake_up_planned());
}

INSTANTIATE_TEST_SUITE_P(InitialSpacing, CommandPacerNoSpacing, ::testing::Values(0, 1));

// Of two displays in one firmware, only the one with a command_spacing above 0 is held to 16 unanswered commands
TEST_F(CommandPacer, DisplayWithoutSpacingIsNotLimitedByAnotherDisplaysSpacing) {
  RecordingUART other_uart;
  Nextion other;
  other.set_uart_parent(&other_uart);
  mark_setup(other);
  other.set_command_spacing(1);
  this->nextion_.set_command_spacing(0);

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

struct LongBurstCase {
  const char *name;
  uint8_t spacing_ms;
  uint32_t commands;
};

class CommandPacerLongBurst : public CommandPacer, public ::testing::WithParamInterface<LongBurstCase> {
 protected:
  /// Loop passes 1 ms apart from from_ms up to, not including, to_ms. Every 50 ms the display answers the oldest
  /// command first. A command leaves the queue only through its answer, so `queued` are left less the answers.
  void run_answered_passes_(uint32_t from_ms, uint32_t to_ms, size_t queued) {
    for (uint32_t now = from_ms; now < to_ms; now++) {
      set_loop_time(now);
      if (now % 50 == 0)
        this->answered_ += remove_from_q(this->nextion_, true);
      process_pending(this->nextion_);
      ASSERT_EQ(this->nextion_.queue_size(), queued - this->answered_) << "at " << now << " ms";
    }
  }

  size_t answered_{0};
};

// A page that takes longer than 1 s to go out is answered as usual, one command every 50 ms, each within 1 s of when
// it went out. No command is taken as lost, although the last ones were queued more than 1 s before their answer, and
// each answer removes its own command. A new command during it waits behind the page's commands.
TEST_P(CommandPacerLongBurst, SlowAnswersRemoveNothing) {
  const LongBurstCase &param = GetParam();
  this->nextion_.set_command_spacing(param.spacing_ms);

  // At 1000 ms a page queues its commands. With 1 ms, 16 go out by 1015 ms and each answer lets one more out; the
  // last goes out at 1700 ms. With 50 ms, one goes out every 50 ms, and 17 still wait at 2100 ms.
  set_loop_time(1000);
  for (uint32_t i = 0; i < param.commands; i++)
    this->nextion_.send_command("vis b0,1");
  this->run_answered_passes_(1001, 2101, param.commands);

  // At 2100 ms, 1.1 s after the page was queued, a new command arrives
  this->nextion_.send_command("vis b1,1");
  this->run_answered_passes_(2101, 1051 + 50 * param.commands, param.commands + 1);

  // All commands of the page went out and the new one after them, and the last answer emptied the queue
  EXPECT_EQ(this->uart_.commands.size(), param.commands + 1);
  EXPECT_EQ(this->uart_.commands.back(), "vis b1,1");
  EXPECT_EQ(this->nextion_.queue_size(), 0u);
}

INSTANTIATE_TEST_SUITE_P(Pages, CommandPacerLongBurst,
                         ::testing::Values(LongBurstCase{"Spacing1", 1, 30}, LongBurstCase{"Spacing50", 50, 40}),
                         [](const ::testing::TestParamInfo<LongBurstCase> &info) {
                           return std::string(info.param.name);
                         });

// An answer lost earlier must not switch the limit off for the next page: its entry counts toward the 16 until it is
// 1 s old, and is then removed
TEST_F(CommandPacer, LostAnswerFromEarlierKeepsTheLimit) {
  // At 1000 ms one command goes out, and its answer is lost
  set_loop_time(1000);
  this->nextion_.send_command("dim=50");

  // At 1500 ms a page queues 30 commands, and the display answers none of them while it builds the page.
  // Loop passes follow 1 ms apart up to 2000 ms.
  set_loop_time(1500);
  for (int i = 0; i < 30; i++)
    this->nextion_.send_command("vis b0,1");
  this->run_passes_(1501, 2000);

  // With the lost one, 16 are unanswered: 15 of the page's commands went out
  EXPECT_EQ(this->uart_.commands.size(), 1u + 15u);
  EXPECT_EQ(this->nextion_.queue_size(), 31u);

  // At 2000 ms the lost one is 1 s old and leaves the queue, and one more of the page's commands goes out
  this->pass_at_(2000);
  EXPECT_EQ(this->uart_.commands.size(), 1u + 16u);
  EXPECT_EQ(this->nextion_.queue_size(), 30u);
}

// The display is busy and answers each query late, while new queries go out every 400 ms. An answer up to 1 s late
// still reaches the sensor that asked for it; none is taken as lost.
class CommandPacerLateAnswers : public CommandPacer, public ::testing::WithParamInterface<uint32_t> {};

TEST_P(CommandPacerLateAnswers, LateAnswersReachTheRightSensors) {
  // 30 queries from 1000 ms to 12600 ms, answered GetParam() ms after each went out
  this->query_every_400ms_(GetParam(), {}, 13000);

  EXPECT_EQ(this->wrong_values_(), 0);
  // All but the ones whose answer is still due at 13000 ms
  EXPECT_GE(this->right_values_(), 30 - static_cast<int>(GetParam() / 400) - 1);
}

INSTANTIATE_TEST_SUITE_P(Late, CommandPacerLateAnswers, ::testing::Values(500u, 950u));

// The answers to 3 queries are lost. While queries keep going out every 400 ms, each answer goes to the oldest entry
// and the lost ones never reach 1 s: a number answer carries no name, so this cannot be told from late answers. Once
// the queries pause for longer than 1 s, the entries left over are taken as lost, and the values are right again.
TEST_F(CommandPacer, ShiftAfterLostAnswersEndsWhenQueriesPause) {
  // Queries from 1000 ms on, a pause from 4000 ms to 5600 ms, and queries again up to 13000 ms
  this->query_every_400ms_(50, {3, 4, 5}, 13000, 4000, 5600);

  EXPECT_GT(this->wrong_values_(), 0);
  EXPECT_LT(this->last_wrong_ms_(), 5600u);
  // The 19 queries from 5600 ms on all get their own value
  EXPECT_GE(this->right_values_(), 19);
}

// When the waveform ends: either the display answers the addt with 0xFE, or it never does and the waveform is dropped
struct AddtEndCase {
  const char *name;
  uint32_t first_pass_ms;
  uint32_t end_ms;
  void (*end_waveform)(RecordingUART &uart, Nextion &nextion);
  size_t waveform_commands;  // the addt, and the filler for its values when the waveform is dropped
};

class CommandPacerBehindAddt : public CommandPacer, public ::testing::WithParamInterface<AddtEndCase> {};

// Queries that waited behind an addt were queued long ago, and the display had nothing to answer meanwhile. When they
// go out, their 1 s count from then. A query taken as lost earlier would put each later value on the next sensor.
TEST_P(CommandPacerBehindAddt, CommandsGetTheirFull1s) {
  this->hold_20_queries_behind_addt_();
  GetParam().end_waveform(this->uart_, this->nextion_);

  // Loop passes follow 1 ms apart. 16 queries go out within about 5 ms of the end, then sending waits for the first
  // answer.
  this->run_passes_(GetParam().first_pass_ms, GetParam().end_ms);

  // The first query went out about 0.1 s ago, so all 20 are still queued
  EXPECT_EQ(this->uart_.commands.size(), GetParam().waveform_commands + 16u);
  EXPECT_EQ(this->nextion_.queue_size(), 20u);
}

INSTANTIATE_TEST_SUITE_P(
    AddtEnds, CommandPacerBehindAddt,
    ::testing::Values(
        // 10 ms before the second runs out the display sends 0xFE, so the values go out and the queries may follow
        AddtEndCase{"Ready", 1990, 2100,
                    [](RecordingUART &uart, Nextion &nextion) {
                      set_loop_time(1990);
                      uart.send_from_display("\xFE");
                      read_answers(nextion);
                      handle_answers(nextion);
                    },
                    1},
        // The display never sends 0xFE, and the waveform is dropped 5 s after the addt, at 6000 ms. Its filler goes
        // out then, and the queries 100 ms later.
        AddtEndCase{"Dropped", 5001, 6200, [](RecordingUART &, Nextion &) {}, 2}),
    [](const ::testing::TestParamInfo<AddtEndCase> &info) { return std::string(info.param.name); });

// The display sent its 0xFE, but an ESP that was busy for more than 5 s has not read it yet. The waveform is kept, and
// its value goes out once the 0xFE is handled.
TEST_F(CommandPacer, UnreadReadyKeepsTheWaveform) {
  this->queue_addt_at_(1000);

  this->uart_.send_from_display("\xFE");
  this->pass_at_(6500);
  read_answers(this->nextion_);
  handle_answers(this->nextion_);

  // Only a command ends with 0xFF, so the recorder sees the value and the command as one entry
  this->nextion_.send_command("vis b0,1");
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20} + "vis b0,1"}));
}

// 15 commands and an addt go out, and the display answers nothing. The display reaches the addt only after the
// commands, so the waveform waits until they are taken as lost 1 s after they went out. Then it waits for the rest of
// its 5 s and is dropped.
TEST_F(CommandPacer, WaveformWaitsForTheCommandsAheadOfIt) {
  this->send_burst_(1000, 15);
  this->queue_addt_at_(1015);
  this->nextion_.send_command("vis b1,1");

  // From 2000 ms on the burst is taken as lost, one each ms. Until its last one goes at 2014 ms, "vis b1,1" waits.
  this->run_passes_(1016, 2014);
  EXPECT_EQ(this->uart_.commands.size(), 16u);
  EXPECT_EQ(this->nextion_.queue_size(), 2u);

  // At 2014 ms the last of the burst is taken as lost. The addt is kept until 6015 ms, 5 s after it went out.
  this->run_passes_(2014, 6015);
  EXPECT_EQ(this->uart_.commands.size(), 16u);
  EXPECT_EQ(this->nextion_.queue_size(), 1u);

  // At 6015 ms the waveform is dropped, and "vis b1,1" goes out next
  this->run_passes_(6015, 6017);
  EXPECT_EQ(this->uart_.commands.size(), 17u);
  EXPECT_EQ(this->nextion_.queue_size(), 1u);
}

// A query waits because the one ahead of it is 1 s old, but an answer not handled yet keeps that one queued. The
// query still waits: if the old answer was lost, the next one would go to the old query.
TEST_F(CommandPacer, QueryWaitsWhileLostOneIsKept) {
  this->nextion_.set_command_spacing(10);
  this->nextion_.set_max_commands_per_loop(1);
  set_loop_time(1000);
  this->nextion_.add_to_get_queue(&this->numbered_[0]);

  set_loop_time(2000);
  this->nextion_.add_to_get_queue(&this->numbered_[1]);
  // Two touch events: with max_commands_per_loop: 1, the second one waits unhandled for the next pass
  this->uart_.send_from_display(std::string("\x65\x00\x01\x01", 4));
  this->uart_.send_from_display(std::string("\x65\x00\x01\x01", 4));
  read_answers(this->nextion_);
  handle_answers(this->nextion_);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"get n0"});

  // Once it is handled, the lost query is dropped and the next one goes out
  set_loop_time(2010);
  read_answers(this->nextion_);
  handle_answers(this->nextion_);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"get n0", "get n1"}));
}

}  // namespace esphome::nextion::testing
