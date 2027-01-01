#include "common.h"

#include <algorithm>
#include <utility>

namespace esphome::nextion::testing {

class NextionWaveform : public NextionTest {
 protected:
  void SetUp() override {
    NextionTest::SetUp();
    this->connect_display_();
    this->uart_.commands.clear();
  }

  /// The display is ready for the waveform values
  void send_ready_for_data_() { this->uart_.send_from_display("\xFE"); }
  /// At 2010 ms the display is ready for the values of the addt that is out, and they go out
  void send_first_values_() {
    this->send_ready_for_data_();
    this->loop_at_(2010);
  }
  /// The display is ready for the waveform values, and reports right after them that it has them all
  void send_ready_and_done_() {
    this->send_ready_for_data_();
    this->uart_.send_from_display("\xFD");
  }

  /// At 2000 ms the addt for one value 20 on channel 0 goes out, and one for a value 40 on channel 1 waits behind it
  void queue_two_addts_() {
    this->waveform_.add_value(20);
    this->other_waveform_.add_value(40);
    this->loop_at_(2000);
    this->nextion_.add_addt_command_to_queue(&this->waveform_);
    this->nextion_.add_addt_command_to_queue(&this->other_waveform_);
  }

  WaveformSensor waveform_{0};
  WaveformSensor other_waveform_{1};
};

// The display takes the bytes after its 0xFE as waveform values. Commands and queries queued after the addt wait until
// the values are out, so they cannot end up in the waveform.
TEST_F(NextionWaveform, CommandsWaitUntilValuesAreSent) {
  this->nextion_.set_command_spacing(10);
  this->waveform_.add_value(20);
  this->waveform_.add_value(40);
  MockComponent queried("n0.val");

  // At 2000 ms the addt for component 1, channel 0 and 2 values goes out
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);

  // 20 ms later the spacing has passed, but the display has not sent 0xFE yet, so a query and a command wait
  this->loop_at_(2020);
  this->nextion_.add_to_get_queue(&queried);
  this->nextion_.send_command("vis b0,1");
  this->loop_at_(2030);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,2"});

  // The display sends 0xFE: the values 20 and 40 go out, then the query. Only a command ends with 0xFF, so the
  // recorder sees the values and the query as one entry.
  this->send_ready_for_data_();
  this->loop_at_(2040);
  this->loop_at_(2050);
  EXPECT_EQ(this->uart_.commands,
            (std::vector<std::string>{"addt 1,0,2", std::string{20, 40} + "get n0.val", "vis b0,1"}));
}

// "rest" restarts the display, but not while it waits for waveform values: it waits until they are out
TEST_F(NextionWaveform, SoftResetWaitsUntilValuesAreSent) {
  this->waveform_.add_value(20);
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.soft_reset();
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,1"});

  this->send_ready_for_data_();
  this->loop_at_(2020);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20} + "rest"}));
}

// The display reports with 0xFD that it has all values. The next addt waits for it: on ESP8266, sending while the 0xFD
// comes in can damage it. It goes out once.
TEST_F(NextionWaveform, NextAddtWaitsForTransferDone) {
  this->queue_two_addts_();

  // The value 20 goes out, and the second addt waits
  this->send_first_values_();
  this->loop_at_(2500);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,1"});

  this->uart_.send_from_display("\xFD");
  this->loop_at_(2510);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20} + "addt 1,1,1"}));
  this->loop_at_(2520);
  EXPECT_EQ(this->uart_.commands.size(), 2u);
}

// Without 0xFD the next addt goes out 1 s after the values
TEST_F(NextionWaveform, NextAddtGoesOutWithoutTransferDoneAfter1s) {
  this->queue_two_addts_();

  this->send_first_values_();
  this->loop_at_(3000);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,1"});

  this->loop_at_(3010);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20} + "addt 1,1,1"}));
}

// After a display restart no 0xFD comes for the values sent before it, so the next addt does not wait for one
TEST_F(NextionWaveform, AddtAfterRestartDoesNotWaitForTransferDone) {
  this->queue_two_addts_();
  this->send_ready_for_data_();
  this->loop_at_(2010);

  this->uart_.send_from_display(std::string(3, '\0'));
  this->uart_.send_display_ready();
  this->loop_at_(2100);
  this->uart_.commands.clear();
  this->waveform_.add_value(30);
  this->loop_at_(2200);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,1"});
}

// A touch event read in the same pass as the 0xFE came in before the values went out, so it is not taken as their 0xFD
TEST_F(NextionWaveform, TouchAfterReadyIsNotTransferDone) {
  this->queue_two_addts_();

  this->send_ready_for_data_();
  this->uart_.send_from_display(std::string("\x65\x00\x01\x01", 4));
  this->loop_at_(2010);
  this->loop_at_(2500);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,1"});
}

// At 2400 baud 32 values take about 133 ms on the wire with 10 bits each, and 160 ms with parity and 2 stop bits.
// The next addt waits 1 s for the 0xFD after that.
struct SlowValuesCase {
  const char *name;
  uart::UARTParityOptions parity;
  uint8_t stop_bits;
  uint32_t still_waiting_ms;
  uint32_t sent_ms;
};

class NextionWaveformSlowValues : public NextionWaveform, public ::testing::WithParamInterface<SlowValuesCase> {};

TEST_P(NextionWaveformSlowValues, NextAddtWaitsForValuesToGoOut) {
  this->uart_.set_baud_rate(2400);
  this->uart_.set_parity(GetParam().parity);
  this->uart_.set_stop_bits(GetParam().stop_bits);
  this->loop_at_(2000);
  this->waveform_.add_values(32, 20);
  this->other_waveform_.add_value(40);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.add_addt_command_to_queue(&this->other_waveform_);

  this->send_first_values_();
  this->loop_at_(GetParam().still_waiting_ms);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,32"});

  this->loop_at_(GetParam().sent_ms);
  EXPECT_EQ(this->uart_.commands.back(), std::string(32, 20) + "addt 1,1,1");
}

INSTANTIATE_TEST_SUITE_P(
    Framing, NextionWaveformSlowValues,
    ::testing::Values(SlowValuesCase{"TenBits", uart::UART_CONFIG_PARITY_NONE, 1, 3140, 3150},
                      SlowValuesCase{"ParityAndStopBits", uart::UART_CONFIG_PARITY_EVEN, 2, 3160, 3170}),
    [](const ::testing::TestParamInfo<SlowValuesCase> &info) { return std::string(info.param.name); });

// On ESP8266 the 0xFD can lose some of its 0xFF when a byte goes out while it comes in, and then the 0xFE of the next
// addt follows it in the same message. That 0xFE is taken, the values go out, and the next command is not eaten.
TEST_F(NextionWaveform, ReadyAfterDamagedTransferDoneIsTaken) {
  this->queue_two_addts_();
  this->send_first_values_();
  this->loop_at_(3010);
  ASSERT_EQ(this->uart_.commands.back(), std::string{20} + "addt 1,1,1");

  // FD FF FF FE FF FF FF: one 0xFF of the 0xFD is lost
  this->uart_.send_from_display(std::string("\xFD\xFF\xFF\xFE", 4));
  this->loop_at_(3020);
  this->nextion_.send_command("vis b0,1");
  EXPECT_EQ(this->uart_.commands.back(), std::string{40} + "vis b0,1");
}

// What the display sends while it builds a page before it runs the addt: nothing, the answer to the page command, also
// just before the 5 s are up, a late answer to a query, or a touch event
struct DuringBuildCase {
  const char *name;
  void (*before_addt)(Nextion &nextion, MockComponent &queried);  // what goes out before the addt
  uint32_t at_ms;                                                 // when the display sends `message`; 0 for never
  std::string message;
};

class NextionWaveformDuringBuild : public NextionWaveform, public ::testing::WithParamInterface<DuringBuildCase> {
 protected:
  /// At 2000 ms the addt goes out, a command waits behind it, and the display sends the case's message during the build
  void send_addt_and_build_until_(uint32_t end_ms) {
    this->waveform_.add_value(20);
    this->loop_at_(2000);
    GetParam().before_addt(this->nextion_, this->queried_);
    this->nextion_.add_addt_command_to_queue(&this->waveform_);
    this->nextion_.send_command("vis b0,1");
    for (uint32_t now = 2010; now < end_ms; now += 10) {
      if (now == GetParam().at_ms)
        this->uart_.send_from_display(GetParam().message);
      this->loop_at_(now);
    }
  }

  MockComponent queried_{"n0.val"};
};

// The addt waits up to 5 s for its 0xFE, whatever else the display sends. The 0xFE comes at 6000 ms, and the command
// behind the addt goes out after the values, not into the waveform.
TEST_P(NextionWaveformDuringBuild, AddtWaitsForItsReady) {
  this->send_addt_and_build_until_(6000);
  EXPECT_NE(this->uart_.commands.back().find("addt"), std::string::npos);

  this->send_ready_for_data_();
  this->loop_at_(6000);
  this->loop_at_(6010);
  EXPECT_EQ(this->uart_.commands.back(), std::string{20} + "vis b0,1");
}

// A 0xFE that never comes still holds the command only for 5 s. A second addt would end up where the display expects
// the values, so the addt goes out once. Filler for the value goes out instead, and the command 100 ms after it.
TEST_P(NextionWaveformDuringBuild, LostReadyIsDroppedAfter5s) {
  this->send_addt_and_build_until_(7000);
  this->loop_at_(7000);
  EXPECT_EQ(this->uart_.commands.back(), std::string{20});

  this->loop_at_(7090);
  EXPECT_EQ(this->uart_.commands.back(), std::string{20});
  this->loop_at_(7100);
  EXPECT_EQ(this->uart_.commands.back(), "vis b0,1");
  EXPECT_EQ(std::count(this->uart_.commands.begin(), this->uart_.commands.end(), "addt 1,0,1"), 1);
  // The value stays in the sensor's buffer for its next update
  EXPECT_EQ(this->waveform_.get_wave_buffer_size(), 1u);
}

INSTANTIATE_TEST_SUITE_P(
    Messages, NextionWaveformDuringBuild,
    ::testing::Values(
        DuringBuildCase{"Silent", [](Nextion &, MockComponent &) {}, 0, ""},
        DuringBuildCase{"PageAnswer", [](Nextion &nextion, MockComponent &) { nextion.send_command("page 1"); }, 2010,
                        std::string(1, '\x01')},
        DuringBuildCase{"PageAnswerBefore5s", [](Nextion &nextion, MockComponent &) { nextion.send_command("page 1"); },
                        6800, std::string(1, '\x01')},
        DuringBuildCase{"LateQueryAnswer",
                        [](Nextion &nextion, MockComponent &queried) { nextion.add_to_get_queue(&queried); }, 2500,
                        std::string("\x71\x05\x00\x00\x00", 5)},
        DuringBuildCase{"Touch", [](Nextion &, MockComponent &) {}, 3000, std::string("\x65\x00\x01\x01", 4)}),
    [](const ::testing::TestParamInfo<DuringBuildCase> &info) { return std::string(info.param.name); });

// The display can still answer a dropped addt late, with 0xFE or a refusal with 0x12, and then answers the filler: with
// 0xFD when it took it as the values, or as a broken command. Such an answer that comes before the next addt is out
// neither sends its values nor drops it.
class NextionWaveformLateAnswer : public NextionWaveform,
                                  public ::testing::WithParamInterface<std::pair<const char *, const char *>> {};

TEST_P(NextionWaveformLateAnswer, NextWaveformIsKept) {
  WarningLog log;
  this->queue_two_addts_();

  // After 5 s without 0xFE the first addt is dropped and its filler goes out, and the second addt waits
  this->loop_at_(7000);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20}}));

  // The second addt goes out, and its value waits for its own 0xFE
  this->uart_.send_from_display(GetParam().first);
  this->uart_.send_from_display(GetParam().second);
  this->loop_at_(7010);
  this->loop_at_(7100);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20}, "addt 1,1,1"}));
  EXPECT_EQ(log.count("ignored"), 1u);
  EXPECT_EQ(this->other_waveform_.get_wave_buffer_size(), 1u);

  this->send_ready_for_data_();
  this->loop_at_(7110);
  EXPECT_EQ(this->other_waveform_.get_wave_buffer_size(), 0u);
}

INSTANTIATE_TEST_SUITE_P(Answers, NextionWaveformLateAnswer,
                         ::testing::Values(std::make_pair("\xFE", "\xFD"), std::make_pair("\x12", "\x1A")),
                         [](const ::testing::TestParamInfo<std::pair<const char *, const char *>> &info) {
                           return std::string(info.param.first[0] == '\xFE' ? "Ready" : "Refusal");
                         });

// After a lost 0xFE the filler goes out at once, even when no other command waits. A display that still waits takes it
// as the values and answers with 0xFD, and the next addt is answered normally instead of being taken as values too.
TEST_F(NextionWaveform, FillerLetsTheNextAddtThroughAfterALostReady) {
  this->waveform_.add_values(32, 20);
  this->other_waveform_.add_value(40);
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.add_addt_command_to_queue(&this->other_waveform_);

  this->loop_at_(7000);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,32", std::string(32, 20)}));

  // The next addt waits 100 ms and the filler's wire time
  this->uart_.send_from_display("\xFD");
  this->loop_at_(7010);
  this->loop_at_(7110);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,32", std::string(32, 20), "addt 1,1,1"}));

  this->send_ready_and_done_();
  this->loop_at_(7120);
  EXPECT_EQ(this->other_waveform_.get_wave_buffer_size(), 0u);
  // The values the filler stood in for go out with the next addt
  EXPECT_EQ(this->waveform_.get_wave_buffer_size(), 32u);
}

// A value of 255 would make the filler a row of 0xFF, which a display that was not waiting reads as many empty
// commands, each answered with its own error
TEST_F(NextionWaveform, FillerNeverUsesTheTerminatorByte) {
  this->waveform_.add_values(4, 255);
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->loop_at_(7000);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,4", std::string(4, '\xFE')}));
}

// What the display answers to the filler after a lost 0xFE, and to the queries that waited behind the addt
struct FillerCase {
  const char *name;
  std::vector<std::string> filler_answers;
  uint32_t first_get_ms;  // the queries wait for the filler's error, or 100 ms and its wire time without one
  std::vector<std::string> get_answers;
  std::vector<int> expected;  // the value each query receives, -1 for none
  std::string rest{};         // bytes without an end after the filler answers
};

class NextionWaveformFiller : public NextionWaveform, public ::testing::WithParamInterface<FillerCase> {};

// The display takes the bytes after a lost 0xFE as the values the addt announced. The filler for them goes out before
// the queries that waited, so they reach the display whole, and at most one error that answers the filler is ignored.
TEST_P(NextionWaveformFiller, QueriesGetTheirOwnAnswers) {
  this->nextion_.set_command_spacing(10);
  this->waveform_.add_values(32, 20);
  MockComponent first("n0.val");
  MockComponent second("n1.val");
  MockComponent third("n2.val");
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  for (auto *queried : {&first, &second, &third})
    this->nextion_.add_to_get_queue(queried);

  this->loop_at_(6990);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,32"});
  this->loop_at_(7000);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,32", std::string(32, 20)}));

  for (const auto &answer : GetParam().filler_answers)
    this->uart_.send_from_display(answer);
  this->uart_.send_raw_from_display(GetParam().rest);
  for (uint32_t now = 7010; now < GetParam().first_get_ms; now += 10)
    this->loop_at_(now);
  EXPECT_EQ(this->uart_.commands.size(), 2u);
  for (uint32_t now = GetParam().first_get_ms; now < GetParam().first_get_ms + 30; now += 10)
    this->loop_at_(now);
  EXPECT_EQ(this->uart_.commands,
            (std::vector<std::string>{"addt 1,0,32", std::string(32, 20), "get n0.val", "get n1.val", "get n2.val"}));

  for (const auto &answer : GetParam().get_answers)
    this->uart_.send_from_display(answer);
  this->loop_at_(GetParam().first_get_ms + 30);
  std::vector<int> received;
  for (const auto *queried : {&first, &second, &third})
    received.push_back(queried->received ? queried->int_value : -1);
  EXPECT_EQ(received, GetParam().expected);
}

static const std::vector<std::string> THREE_ANSWERS{std::string("\x71\x01\x00\x00\x00", 5),
                                                    std::string("\x71\x02\x00\x00\x00", 5),
                                                    std::string("\x71\x03\x00\x00\x00", 5)};

INSTANTIATE_TEST_SUITE_P(
    Answers, NextionWaveformFiller,
    ::testing::Values(
        // The display still waited for the values: it reports them done and refuses the empty command after them
        FillerCase{"WaitingWithError", {"\xFD", "\x1A"}, 7010, THREE_ANSWERS, {1, 2, 3}},
        // The addt was lost too: the filler is a broken command
        FillerCase{"NotWaiting", {"\x1A"}, 7010, THREE_ANSWERS, {1, 2, 3}},
        FillerCase{"NotWaitingInvalidInstruction", {std::string(1, '\x00')}, 7010, THREE_ANSWERS, {1, 2, 3}},
        // Without an error for the filler, the error for the first query is not taken as the filler's
        FillerCase{"WaitingWithoutError", {"\xFD"}, 7110, {"\x1A", THREE_ANSWERS[1], THREE_ANSWERS[2]}, {-1, 2, 3}},
        // A reply damaged while the filler went out (a software UART) leaves a byte that would shift every answer
        FillerCase{"DamagedReplyLeavesARest", {}, 7130, THREE_ANSWERS, {1, 2, 3}, "\xFF"}),
    [](const ::testing::TestParamInfo<FillerCase> &info) { return std::string(info.param.name); });

// A touch event half received when the wait after the filler ends is not cut: its rest would read as a success answer
// and take the first query's entry
TEST_F(NextionWaveform, TouchArrivingAtTheEndOfTheFillerWaitIsKept) {
  this->nextion_.set_command_spacing(10);
  this->waveform_.add_values(32, 20);
  MockComponent first("n0.val");
  MockComponent second("n1.val");
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  for (auto *queried : {&first, &second})
    this->nextion_.add_to_get_queue(queried);
  this->loop_at_(7000);
  this->uart_.send_from_display("\xFD");
  for (uint32_t now = 7010; now < 7110; now += 10)
    this->loop_at_(now);

  this->uart_.send_raw_from_display(std::string("\x65\x00\x05", 3));
  this->loop_at_(7110);
  this->uart_.send_from_display("\x01");
  for (uint32_t now = 7120; now < 7170; now += 10)
    this->loop_at_(now);
  EXPECT_EQ(this->uart_.commands,
            (std::vector<std::string>{"addt 1,0,32", std::string(32, 20), "get n0.val", "get n1.val"}));

  this->uart_.send_from_display(THREE_ANSWERS[0]);
  this->uart_.send_from_display(THREE_ANSWERS[1]);
  this->loop_at_(7170);
  EXPECT_TRUE(first.received);
  EXPECT_EQ(first.int_value, 1);
  EXPECT_EQ(second.int_value, 2);
}

// Without a spacing nothing paces the commands that waited behind an addt: all 200 go out in one pass, none before the
// values and in the order they were queued. Only max_commands_per_loop or a spacing spreads them, see the next test.
TEST_F(NextionWaveform, LargeBacklogBehindWaveformGoesOutInOnePass) {
  this->waveform_.add_value(20);
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  std::vector<std::string> expected{"addt 1,0,1"};
  for (int i = 0; i < 200; i++) {
    expected.push_back(std::string("n0.val=") + static_cast<char>('0' + i % 10));
    this->nextion_.send_command(expected.back().c_str());
  }
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,1"});

  // The recorder sees the value and the first command as one entry
  expected[1] = std::string{20} + expected[1];
  this->send_first_values_();
  EXPECT_EQ(this->uart_.commands, expected);
}

// A display without command_spacing, in a firmware where another display has it: nothing else holds back the commands
// that waited behind an addt, so max_commands_per_loop has to keep them from filling the display's buffer in one pass
TEST_F(NextionWaveform, BacklogBehindWaveformKeepsCommandsPerLoop) {
  this->nextion_.set_max_commands_per_loop(5);
  this->waveform_.add_value(20);
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  for (int i = 0; i < 20; i++)
    this->nextion_.send_command("vis b0,1");
  EXPECT_EQ(this->uart_.commands.size(), 1u);

  this->send_first_values_();
  EXPECT_EQ(this->uart_.commands.size(), 1u + 5u);
  this->loop_at_(2020);
  EXPECT_EQ(this->uart_.commands.size(), 1u + 10u);
}

// max_commands_per_loop leaves commands for the next pass. An addt queued after them must not overtake them, because
// one of them can open the page the waveform is on.
TEST_F(NextionWaveform, AddtGoesOutAfterOlderCommands) {
  this->nextion_.set_max_commands_per_loop(1);
  this->waveform_.add_value(20);
  this->other_waveform_.add_value(40);
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.send_command("vis b0,1");
  this->nextion_.send_command("page 1");
  this->nextion_.add_addt_command_to_queue(&this->other_waveform_);

  this->uart_.send_from_display("\x12");
  this->loop_at_(2010);
  this->loop_at_(2020);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", "vis b0,1", "page 1", "addt 1,1,1"}));
}

// With max_commands_per_loop: 1 a touch event can keep a 0xFE for the next pass. The waveform is not dropped meanwhile.
TEST_F(NextionWaveform, UnhandledReadyKeepsTheWaveform) {
  this->nextion_.set_max_commands_per_loop(1);
  this->waveform_.add_value(20);
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);

  this->uart_.send_from_display(std::string("\x65\x00\x01\x01", 4));
  this->send_ready_for_data_();
  // 5 s after the addt went out, the 0xFE still waits behind the touch event
  this->loop_at_(7000);
  EXPECT_EQ(this->waveform_.get_wave_buffer_size(), 1u);
  this->loop_at_(7010);
  EXPECT_EQ(this->waveform_.get_wave_buffer_size(), 0u);
}

// Each update of a waveform sensor asks for an addt. While one still waits behind commands, it takes the later values
// along, and no second addt follows for values that are already out.
TEST_F(NextionWaveform, WaitingAddtTakesLaterValuesAlong) {
  this->nextion_.set_command_spacing(10);
  this->loop_at_(2000);
  this->nextion_.send_command("vis b0,1");
  this->nextion_.send_command("vis b1,1");
  this->waveform_.add_value(20);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->waveform_.add_value(40);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);

  this->loop_at_(2010);
  this->loop_at_(2020);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"vis b0,1", "vis b1,1", "addt 1,0,2"}));

  this->send_ready_for_data_();
  this->loop_at_(2030);
  this->loop_at_(2040);
  EXPECT_EQ(this->uart_.commands.size(), 3u);
}

// One addt announces at most 32 values. The entry stays for the values left, and they go out with the next addt.
TEST_F(NextionWaveform, ValuesBeyond32GoOutWithTheNextAddt) {
  this->nextion_.set_command_spacing(10);
  this->loop_at_(2000);
  this->nextion_.send_command("vis b0,1");
  this->waveform_.add_values(20, 20);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->waveform_.add_values(20, 40);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);

  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands.back(), "addt 1,0,32");
  this->send_ready_and_done_();
  this->loop_at_(2020);
  EXPECT_EQ(this->uart_.commands.back(), std::string(20, 20) + std::string(12, 40) + "addt 1,0,8");
}

// A lost 0xFE makes the display take the bytes that follow as values. Values kept after several lost 0xFE in a row
// go out in addt blocks of at most 32 values, one per turn, so the next lost 0xFE costs no more. None is lost.
TEST_F(NextionWaveform, ValuesKeptAfterLostReadiesGoOutInSmallBlocks) {
  static constexpr size_t BLOCK = 32;
  this->nextion_.set_command_spacing(10);
  std::string added;
  auto update = [&](size_t count) {
    for (size_t i = 0; i < count; i++) {
      const auto value = static_cast<uint8_t>(added.size() % 200);
      this->waveform_.add_value(value);
      added += static_cast<char>(value);
    }
    this->nextion_.add_addt_command_to_queue(&this->waveform_);
  };
  uint32_t now = 2000;
  this->loop_at_(now);
  for (int lost = 0; lost < 3; lost++) {
    update(70);
    this->loop_at_(now += 5000);
    this->loop_at_(now += 10);
  }
  // The next addt waits for the 0xFD after the last filler, at most 1 s
  this->loop_at_(now += 1100);
  this->uart_.commands.clear();
  update(70);
  const size_t blocks = (added.size() + BLOCK - 1) / BLOCK;
  for (size_t turn = 0; turn < blocks; turn++) {
    this->send_ready_and_done_();
    this->loop_at_(now += 10);
  }
  // A command ends the last values for the recorder
  this->nextion_.send_command("vis b0,1");
  this->loop_at_(now + 10);

  std::vector<std::string> expected;
  std::string values;
  for (size_t sent = 0; sent < added.size(); sent += BLOCK) {
    const size_t count = std::min(BLOCK, added.size() - sent);
    char addt[24];
    snprintf(addt, sizeof(addt), "addt 1,0,%zu", count);
    expected.push_back(values + addt);
    values = added.substr(sent, count);
  }
  expected.push_back(values + "vis b0,1");
  EXPECT_EQ(this->uart_.commands, expected);
  EXPECT_EQ(this->waveform_.get_wave_buffer_size(), 0u);
}

// An addt that is out takes the values it announced. Values added meanwhile keep its entry for one more addt, behind
// the sensors that wait; a sensor never takes more than one of the four waveform slots.
TEST_F(NextionWaveform, ValuesAddedWhileAddtIsOutKeepTheEntry) {
  WaveformSensor third(2);
  this->nextion_.set_command_spacing(10);
  this->loop_at_(2000);
  this->waveform_.add_values(32, 20);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands.back(), "addt 1,0,32");

  this->waveform_.add_value(30);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->waveform_.add_value(40);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->other_waveform_.add_value(50);
  this->nextion_.add_addt_command_to_queue(&this->other_waveform_);
  third.add_value(60);
  this->nextion_.add_addt_command_to_queue(&third);

  this->send_ready_and_done_();
  this->loop_at_(2020);
  EXPECT_EQ(this->uart_.commands.back(), std::string(32, 20) + "addt 1,1,1");
  this->send_ready_and_done_();
  this->loop_at_(2030);
  EXPECT_EQ(this->uart_.commands.back(), std::string("\x32") + "addt 1,2,1");
  this->send_ready_and_done_();
  this->loop_at_(2040);
  EXPECT_EQ(this->uart_.commands.back(), std::string("\x3C") + "addt 1,0,2");
  this->send_ready_and_done_();
  this->loop_at_(2050);
  EXPECT_EQ(this->waveform_.get_wave_buffer_size(), 0u);
}

// Two sensors that both get new values before every 0xFE take turns: the entry of a sensor with values left goes
// behind the other one, so neither waits until the other stops getting values, and no value is lost.
TEST_F(NextionWaveform, BusySensorsTakeTurns) {
  static constexpr size_t VALUES_PER_UPDATE = 4;
  static constexpr int BUSY_ROUNDS = 6;
  WaveformSensor *sensors[] = {&this->waveform_, &this->other_waveform_};
  static constexpr uint8_t VALUES[] = {20, 40};
  auto update_both = [&]() {
    for (size_t i = 0; i < 2; i++) {
      sensors[i]->add_values(VALUES_PER_UPDATE, VALUES[i]);
      this->nextion_.add_addt_command_to_queue(sensors[i]);
    }
  };
  this->nextion_.set_command_spacing(10);
  this->loop_at_(2000);
  update_both();
  uint32_t now = 2010;
  this->loop_at_(now);
  for (int round = 0; round < BUSY_ROUNDS; round++) {
    update_both();
    this->send_ready_and_done_();
    this->loop_at_(now += 10);
  }
  for (int round = 0; round < 10; round++) {
    this->send_ready_and_done_();
    this->loop_at_(now += 10);
  }
  // A command ends the last values for the recorder
  this->nextion_.send_command("vis b0,1");
  this->loop_at_(now + 10);
  ASSERT_EQ(this->uart_.commands.back().substr(this->uart_.commands.back().size() - 8), "vis b0,1");

  std::string channels;
  std::string written;
  for (const auto &command : this->uart_.commands) {
    const size_t addt = command.find("addt 1,");
    if (addt != std::string::npos)
      channels += command[addt + 7];
    written += command.substr(0, addt);
  }
  EXPECT_EQ(channels.substr(0, BUSY_ROUNDS + 1), "0101010");
  for (size_t i = 0; i < 2; i++) {
    EXPECT_EQ(std::count(written.begin(), written.end(), static_cast<char>(VALUES[i])),
              static_cast<std::ptrdiff_t>(VALUES_PER_UPDATE * (BUSY_ROUNDS + 1)));
    EXPECT_EQ(sensors[i]->get_wave_buffer_size(), 0u);
  }
}

// An addt that gets no 0xFE in 5 s, here with only a touch event meanwhile, or that the display refuses with 0x12 is
// removed. Its values and those added while it was out stay in the sensor's buffer for the next update of the sensor.
struct DroppedAddtCase {
  const char *name;
  std::string message;  // what the display sends at 2020 ms
  uint32_t dropped_ms;
  std::vector<std::string> sent_on_drop;
  uint32_t next_addt_ms;
};

class NextionWaveformDroppedAddt : public NextionWaveform, public ::testing::WithParamInterface<DroppedAddtCase> {};

TEST_P(NextionWaveformDroppedAddt, ValuesWaitForTheNextUpdate) {
  this->nextion_.set_command_spacing(10);
  this->loop_at_(2000);
  this->waveform_.add_values(32, 20);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands.back(), "addt 1,0,32");
  this->waveform_.add_values(45, 40);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);

  this->uart_.commands.clear();
  this->uart_.send_from_display(GetParam().message);
  this->loop_at_(GetParam().dropped_ms);
  this->loop_at_(GetParam().dropped_ms + 10);
  EXPECT_EQ(this->uart_.commands, GetParam().sent_on_drop);
  EXPECT_EQ(this->waveform_.get_wave_buffer_size(), 77u);

  this->loop_at_(GetParam().next_addt_ms);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  EXPECT_EQ(this->uart_.commands.back(), "addt 1,0,32");
}

// After a lost 0xFE, its filler goes out, and the next addt waits 1 s and its wire time for the 0xFD after it
INSTANTIATE_TEST_SUITE_P(
    Drops, NextionWaveformDroppedAddt,
    ::testing::Values(
        DroppedAddtCase{"LostReady", std::string("\x65\x00\x01\x01", 4), 7010, {std::string(32, 20)}, 8020},
        DroppedAddtCase{"Refused", "\x12", 2020, {}, 2030}),
    [](const ::testing::TestParamInfo<DroppedAddtCase> &info) { return std::string(info.param.name); });

// After about 49.7 days the millisecond clock wraps to 0. An addt that goes out at 0 ms still holds the next command
// back until the display sends 0xFE.
TEST_F(NextionWaveform, AddtSentWhenClockWrapsHoldsCommands) {
  this->waveform_.add_value(20);
  this->loop_at_(0);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.send_command("vis b0,1");
  // Another pass in the same millisecond does not take the addt as sent long ago
  this->loop_at_(0);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,1"});

  this->send_ready_for_data_();
  this->loop_at_(10);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20} + "vis b0,1"}));
}

// A value added after the addt went out is not written with the values the addt announced: the display would take the
// extra byte as the start of the next command. It goes out with the next addt.
TEST_F(NextionWaveform, ValueAddedDuringHandshakeWaitsForTheNextAddt) {
  this->waveform_.add_value(20);
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->waveform_.add_value(40);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,1"});

  this->send_ready_and_done_();
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20} + "addt 1,0,1"}));

  this->send_ready_for_data_();
  this->nextion_.send_command("vis b0,1");
  this->loop_at_(2020);
  EXPECT_EQ(this->uart_.commands,
            (std::vector<std::string>{"addt 1,0,1", std::string{20} + "addt 1,0,1", std::string{40} + "vis b0,1"}));
}

// Without command_spacing a sensor can have more than one entry, and an earlier addt can take all its values along. An
// entry left with no values sends nothing, and the next one goes out.
TEST_F(NextionWaveform, EntryWithoutValuesSendsNoAddt) {
  this->other_waveform_.add_value(40);
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.add_addt_command_to_queue(&this->other_waveform_);
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,1,1"});
}

// A waveform that waits while the display goes to sleep stays queued: a sleeping display may not answer its addt, and
// the sleep=0 would wait 5 s behind it. The sleep=0 goes out at once, and the waveform after the display wakes.
TEST_F(NextionWaveform, WaitingWaveformGoesOutAfterWake) {
  this->nextion_.set_command_spacing(10);
  this->queue_two_addts_();
  this->send_first_values_();

  this->nextion_.sleep(true);
  this->uart_.send_from_display("\xFD");
  this->loop_at_(2020);
  this->uart_.send_success_answer();
  this->loop_at_(2030);
  this->loop_at_(2040);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20} + "sleep=1"}));

  this->nextion_.sleep(false);
  this->loop_at_(2050);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20} + "sleep=1", "sleep=0"}));

  this->uart_.send_success_answer();
  this->loop_at_(2060);
  this->loop_at_(2070);
  EXPECT_FALSE(this->nextion_.is_sleeping());
  EXPECT_EQ(this->uart_.commands,
            (std::vector<std::string>{"addt 1,0,1", std::string{20} + "sleep=1", "sleep=0", "addt 1,1,1"}));
}

}  // namespace esphome::nextion::testing
