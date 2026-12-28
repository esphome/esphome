#include "common.h"

#include <set>

#include "esphome/components/logger/logger.h"
#include "esphome/core/hal.h"

namespace esphome::nextion::testing {

/// A sensor whose value the display sends back as its own number, which records every value it gets
class NumberedSensor : public NextionComponentBase {
 public:
  explicit NumberedSensor(int number) : number_(number) {
    this->set_variable_name(std::string{"n"} + char('0' + number));
  }
  NextionQueueType get_queue_type() const override { return NextionQueueType::SENSOR; }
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

/// Collects what the component logs at warning level and above
class WarningLog {
 public:
  WarningLog() : previous_(logger::global_logger) {
    this->logger_.pre_setup();
    this->logger_.set_log_level(ESPHOME_LOG_LEVEL_WARN);
    this->logger_.add_log_callback([this](uint8_t /*level*/, const char * /*tag*/, const char *message, size_t len) {
      this->lines.emplace_back(message, len);
    });
  }
  ~WarningLog() { logger::global_logger = this->previous_; }

  /// The logged lines that contain `text`
  size_t count(const std::string &text) const {
    size_t found = 0;
    for (const auto &line : this->lines)
      found += line.find(text) != std::string::npos;
    return found;
  }

  std::vector<std::string> lines;

 protected:
  logger::Logger *previous_;
  logger::Logger logger_{0};
};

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

  NumberedSensor numbered_[4]{NumberedSensor(0), NumberedSensor(1), NumberedSensor(2), NumberedSensor(3)};  // the same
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
  this->waveform_.add_value(20);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"page 1"});

  // Component 1, channel 0, one value
  run_wake_up();
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"page 1", "addt 1,0,1"}));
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

// An addt is a command too: it waits while 16 commands are unanswered, and goes out once one is answered
TEST_F(CommandPacer, AddtWaitsWhile16AreUnanswered) {
  this->nextion_.set_command_spacing(1);
  this->send_burst_(1000, 16);
  this->waveform_.add_value(20);
  set_loop_time(1016);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->run_passes_(1017, 1100);
  EXPECT_EQ(this->uart_.commands.size(), 16u);

  remove_from_q(this->nextion_, true);
  set_loop_time(1100);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.back(), "addt 1,0,1");
}

// What fills the 16 unanswered slots, and how the display answers the first of them
struct LostAnswerCase {
  const char *name;
  void (*queue_one)(Nextion &nextion, QueriedSensor &sensor);
  void (*answer_first)(Nextion &nextion);
};

class CommandPacerLostAnswer : public CommandPacer, public ::testing::WithParamInterface<LostAnswerCase> {};

// An answer can be lost, for example when the display reports a full buffer (0x24) or restarts on its own. A command
// still unanswered 3 s after it went out is taken as lost and leaves the queue, so it no longer counts toward the 16.
// Answers to other commands meanwhile do not change that. A value the display sends after a query is an answer too.
TEST_P(CommandPacerLostAnswer, LostAnswersAreDroppedAfter3s) {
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

  // At 4000 ms the second one went out 2999 ms ago, so "vis b2,1" still waits
  set_loop_time(4000);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 17u);
  EXPECT_EQ(this->nextion_.queue_size(), 17u);

  // At 4001 ms it is taken as lost, and "vis b2,1" goes out
  set_loop_time(4001);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 18u);
  EXPECT_EQ(this->uart_.commands.back(), "vis b2,1");

  // By 4015 ms all 15 unanswered ones of the burst are gone; the two that went out later stay
  this->run_passes_(4002, 4016);
  EXPECT_EQ(this->nextion_.queue_size(), 2u);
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

// An ESP that was busy for more than 3 s has not yet read what the display sent meanwhile. No command is taken
// as lost while an answer still waits to be read or handled, because that answer may be its own.
TEST_F(CommandPacer, UnreadAnswerKeepsItsCommand) {
  this->nextion_.set_command_spacing(1);

  // From 1000 ms on, 16 commands go out 1 ms apart, and one more waits
  this->send_burst_(1000, 16);
  set_loop_time(1016);
  this->nextion_.send_command("vis b1,1");

  // The display answered the first command, but at 4500 ms the answer is still in the UART
  this->uart_.send_success_answer();
  set_loop_time(4500);
  process_pending(this->nextion_);
  EXPECT_EQ(this->nextion_.queue_size(), 17u);

  // loop() has read the answer but not handled it yet, so still nothing is taken as lost
  read_answers(this->nextion_);
  process_pending(this->nextion_);
  EXPECT_EQ(this->nextion_.queue_size(), 17u);

  // Handling the answer removes the first command. The other 15 are older than 3 s and taken as lost, and
  // "vis b1,1" goes out.
  handle_answers(this->nextion_);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 17u);
  EXPECT_EQ(this->nextion_.queue_size(), 1u);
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

// A slow display answers a long burst one command at a time, each within 3 s of when it went out, so no command is
// taken as lost, although the oldest ones were queued more than 1 s ago, and each answer removes its own command.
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
// page's commands and removes none of them.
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

// An answer lost earlier must not switch the limit off for the next page: its entry counts toward the 16 until it is
// 3 s old, and is then removed
TEST_F(CommandPacer, LostAnswerFromEarlierKeepsTheLimit) {
  this->nextion_.set_command_spacing(1);

  // At 1000 ms one command goes out, and its answer is lost
  set_loop_time(1000);
  this->nextion_.send_command("dim=50");

  // At 3000 ms a page queues 30 commands, and the display answers none of them while it builds the page.
  // Loop passes follow 1 ms apart up to 4000 ms.
  set_loop_time(3000);
  for (int i = 0; i < 30; i++)
    this->nextion_.send_command("vis b0,1");
  this->run_passes_(3001, 4000);

  // With the lost one, 16 are unanswered: 15 of the page's commands went out
  EXPECT_EQ(this->uart_.commands.size(), 1u + 15u);
  EXPECT_EQ(this->nextion_.queue_size(), 31u);

  // At 4000 ms the lost one is 3 s old and leaves the queue, and one more of the page's commands goes out
  set_loop_time(4000);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands.size(), 1u + 16u);
  EXPECT_EQ(this->nextion_.queue_size(), 30u);
}

// A display that stays silent: each pass drops the commands that went out at least 3 s ago, and logs one warning
// with their number. Their names are logged at verbose level only.
TEST_F(CommandPacer, SilentDisplayLogsOneWarningPerDrop) {
  WarningLog log;
  this->nextion_.set_command_spacing(1);

  // From 1000 ms on, 16 commands go out 1 ms apart, and the display answers none of them
  this->send_burst_(1000, 16);

  // A pass at 4007 ms drops the 8 that went out by 1007 ms, and one at 4100 ms the other 8
  set_loop_time(4007);
  process_pending(this->nextion_);
  EXPECT_EQ(this->nextion_.queue_size(), 8u);
  set_loop_time(4100);
  process_pending(this->nextion_);
  EXPECT_EQ(this->nextion_.queue_size(), 0u);

  EXPECT_EQ(log.count("No answer after 3 s, dropped 8 commands"), 2u);
  EXPECT_EQ(log.count("No answer"), 2u);
}

// The display is busy and answers each query late, while new queries go out every 400 ms. An answer up to 3 s late
// still reaches the sensor that asked for it; none is taken as lost.
class CommandPacerLateAnswers : public CommandPacer, public ::testing::WithParamInterface<uint32_t> {};

TEST_P(CommandPacerLateAnswers, LateAnswersReachTheRightSensors) {
  // 30 queries from 1000 ms to 12600 ms, answered GetParam() ms after each went out
  this->query_every_400ms_(GetParam(), {}, 13000);

  EXPECT_EQ(this->wrong_values_(), 0);
  // All but the ones whose answer is still due at 13000 ms
  EXPECT_GE(this->right_values_(), 30 - static_cast<int>(GetParam() / 400) - 1);
}

INSTANTIATE_TEST_SUITE_P(Late, CommandPacerLateAnswers, ::testing::Values(1500u, 2500u));

// The answers to 3 queries are lost. While queries keep going out every 400 ms, each answer goes to the oldest entry
// and the lost ones never reach 3 s: a number answer carries no name, so this cannot be told from late answers. Once
// the queries pause for longer than 3 s, the entries left over are taken as lost, and the values are right again.
TEST_F(CommandPacer, ShiftAfterLostAnswersEndsWhenQueriesPause) {
  // Queries from 1000 ms on, a pause from 4000 ms to 8000 ms, and queries again up to 13000 ms
  this->query_every_400ms_(50, {3, 4, 5}, 13000, 4000, 8000);

  EXPECT_LT(this->last_wrong_ms_(), 8000u);
  // The 13 queries from 8000 ms on all get their own value
  EXPECT_GE(this->right_values_(), 13);
}

// When the waveform ends: either the display answers the addt with 0xFE, or it never does and the waveform is dropped
struct AddtEndCase {
  const char *name;
  uint32_t first_pass_ms;
  void (*end_waveform)(RecordingUART &uart, Nextion &nextion);
};

class CommandPacerBehindAddt : public CommandPacer, public ::testing::WithParamInterface<AddtEndCase> {};

// Queries that waited behind an addt were queued long ago, and the display had nothing to answer meanwhile. When they
// go out, their 3 s count from then. A query taken as lost earlier would put each later value on the next sensor.
TEST_P(CommandPacerBehindAddt, CommandsGetTheirFull3s) {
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

// 15 commands and an addt go out, and the display answers nothing. The display reaches the addt only after the
// commands, so the waveform waits until they are taken as lost 3 s after they went out, and is dropped with them.
TEST_F(CommandPacer, WaveformWaitsForTheCommandsAheadOfIt) {
  this->nextion_.set_command_spacing(1);
  this->send_burst_(1000, 15);
  this->waveform_.add_value(20);
  set_loop_time(1015);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.send_command("vis b1,1");

  // From 4000 ms on the burst is taken as lost, one each ms. Until its last one goes at 4014 ms, "vis b1,1" waits.
  this->run_passes_(1016, 4014);
  EXPECT_EQ(this->uart_.commands.size(), 16u);
  EXPECT_EQ(this->nextion_.queue_size(), 2u);

  // At 4014 ms the last of the burst is taken as lost and the waveform is dropped, and "vis b1,1" goes out next
  this->run_passes_(4014, 4016);
  EXPECT_EQ(this->uart_.commands.size(), 17u);
  EXPECT_EQ(this->nextion_.queue_size(), 1u);
}

// A query waits because the one ahead of it is 3 s old, but an answer not handled yet keeps that one queued. The
// query still waits: if the old answer was lost, the next one would go to the old query.
TEST_F(CommandPacer, QueryWaitsWhileLostOneIsKept) {
  this->nextion_.set_command_spacing(10);
  this->nextion_.set_max_commands_per_loop(1);
  set_loop_time(1000);
  this->nextion_.add_to_get_queue(&this->numbered_[0]);

  set_loop_time(4000);
  this->nextion_.add_to_get_queue(&this->numbered_[1]);
  // Two touch events: with max_commands_per_loop: 1, the second one waits unhandled for the next pass
  this->uart_.send_from_display(std::string("\x65\x00\x01\x01", 4));
  this->uart_.send_from_display(std::string("\x65\x00\x01\x01", 4));
  read_answers(this->nextion_);
  handle_answers(this->nextion_);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"get n0"});

  // Once it is handled, the lost query is dropped and the next one goes out
  set_loop_time(4010);
  read_answers(this->nextion_);
  handle_answers(this->nextion_);
  process_pending(this->nextion_);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"get n0", "get n1"}));
}

}  // namespace esphome::nextion::testing
