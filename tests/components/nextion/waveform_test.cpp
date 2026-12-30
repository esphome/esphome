#include "common.h"

#include <algorithm>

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
  QueriedSensor queried;
  queried.set_variable_name("n0.val");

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

// The display refuses an addt with 0x12 when the waveform does not exist, and the waiting command goes out
TEST_F(NextionWaveform, CommandsFollowAfterInvalidWaveform) {
  this->waveform_.add_value(20);
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.send_command("vis b0,1");
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,1"});

  this->uart_.send_from_display("\x12");
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", "vis b0,1"}));
}

// The display reports with 0xFD that it has all values. The next addt waits for it: on ESP8266, sending while the 0xFD
// comes in can damage it. It goes out once.
TEST_F(NextionWaveform, NextAddtWaitsForTransferDone) {
  this->queue_two_addts_();

  // The value 20 goes out, and the second addt waits
  this->send_ready_for_data_();
  this->loop_at_(2010);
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

  this->send_ready_for_data_();
  this->loop_at_(2010);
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

// At 2400 baud 255 values take about 1.06 s on the wire. The next addt waits 1 s for the 0xFD after that.
TEST_F(NextionWaveform, NextAddtWaitsForSlowValuesToGoOut) {
  this->uart_.set_baud_rate(2400);
  this->loop_at_(2000);
  for (int i = 0; i < 255; i++)
    this->waveform_.add_value(20);
  this->other_waveform_.add_value(40);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.add_addt_command_to_queue(&this->other_waveform_);

  this->send_ready_for_data_();
  this->loop_at_(2010);
  this->loop_at_(3500);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,255"});

  this->loop_at_(4080);
  EXPECT_EQ(this->uart_.commands.back(), std::string(255, 20) + "addt 1,1,1");
}

// With parity and 2 stop bits each value takes 12 bits, so 255 values take about 1.28 s at 2400 baud
TEST_F(NextionWaveform, NextAddtWaitsForParityAndStopBits) {
  this->uart_.set_baud_rate(2400);
  this->uart_.set_parity(uart::UART_CONFIG_PARITY_EVEN);
  this->uart_.set_stop_bits(2);
  this->loop_at_(2000);
  for (int i = 0; i < 255; i++)
    this->waveform_.add_value(20);
  this->other_waveform_.add_value(40);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.add_addt_command_to_queue(&this->other_waveform_);

  this->send_ready_for_data_();
  this->loop_at_(2010);
  this->loop_at_(4200);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,255"});

  this->loop_at_(4290);
  EXPECT_EQ(this->uart_.commands.back(), std::string(255, 20) + "addt 1,1,1");
}

// On ESP8266 the 0xFD can lose some of its 0xFF when a byte goes out while it comes in, and then the 0xFE of the next
// addt follows it in the same message. That 0xFE is taken, the values go out, and the next command is not eaten.
TEST_F(NextionWaveform, ReadyAfterDamagedTransferDoneIsTaken) {
  this->queue_two_addts_();
  this->send_ready_for_data_();
  this->loop_at_(2010);
  this->loop_at_(3010);
  ASSERT_EQ(this->uart_.commands.back(), std::string{20} + "addt 1,1,1");

  // FD FF FF FE FF FF FF: one 0xFF of the 0xFD is lost
  this->uart_.send_from_display(std::string("\xFD\xFF\xFF\xFE", 4));
  this->loop_at_(3020);
  this->nextion_.send_command("vis b0,1");
  EXPECT_EQ(this->uart_.commands.back(), std::string{40} + "vis b0,1");
}

// The display still answers commands sent before the addt. The addt waits for its 0xFE no longer than 5 s anyway.
TEST_F(NextionWaveform, AddtWaitsAtMost5sWhileDisplayAnswersEarlierCommands) {
  this->waveform_.add_value(20);
  this->loop_at_(2000);
  this->nextion_.send_command("page 1");
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.send_command("vis b0,1");

  // The display answers "page 1" at 6800 ms, and the addt still waits at 6990 ms
  this->uart_.send_success_answer();
  this->loop_at_(6800);
  this->loop_at_(6990);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"page 1", "addt 1,0,1"}));

  // At 7000 ms, 5 s after it went out, the addt is dropped, and the command goes out with the next pass
  this->loop_at_(7000);
  this->loop_at_(7010);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"page 1", "addt 1,0,1", "vis b0,1"}));
}

// What the display sends while it builds a page before it runs the addt: nothing, the answer to the page command, also
// just before the 5 s are up, a late answer to a query, or a touch event
struct DuringBuildCase {
  const char *name;
  void (*before_addt)(Nextion &nextion, QueriedSensor &queried);  // what goes out before the addt
  uint32_t at_ms;                                                 // when the display sends `message`; 0 for never
  std::string message;
};

class NextionWaveformDuringBuild : public NextionWaveform, public ::testing::WithParamInterface<DuringBuildCase> {
 protected:
  /// At 2000 ms the addt goes out, a command waits behind it, and the display sends the case's message during the build
  void send_addt_and_build_until_(uint32_t end_ms) {
    this->waveform_.add_value(20);
    this->queried_.set_variable_name("n0.val");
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

  QueriedSensor queried_;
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
// the values, so the addt goes out once.
TEST_P(NextionWaveformDuringBuild, LostReadyIsDroppedAfter5s) {
  this->send_addt_and_build_until_(7000);
  this->loop_at_(7000);
  EXPECT_NE(this->uart_.commands.back().find("addt"), std::string::npos);

  this->loop_at_(7010);
  EXPECT_EQ(this->uart_.commands.back(), "vis b0,1");
  EXPECT_EQ(std::count(this->uart_.commands.begin(), this->uart_.commands.end(), "addt 1,0,1"), 1);
  // The value stays in the sensor's buffer for its next update
  EXPECT_EQ(this->waveform_.get_wave_buffer_size(), 1u);
}

INSTANTIATE_TEST_SUITE_P(
    Messages, NextionWaveformDuringBuild,
    ::testing::Values(
        DuringBuildCase{"Silent", [](Nextion &, QueriedSensor &) {}, 0, ""},
        DuringBuildCase{"PageAnswer", [](Nextion &nextion, QueriedSensor &) { nextion.send_command("page 1"); }, 2010,
                        std::string(1, '\x01')},
        DuringBuildCase{"PageAnswerBefore5s", [](Nextion &nextion, QueriedSensor &) { nextion.send_command("page 1"); },
                        6800, std::string(1, '\x01')},
        DuringBuildCase{"LateQueryAnswer",
                        [](Nextion &nextion, QueriedSensor &queried) { nextion.add_to_get_queue(&queried); }, 2500,
                        std::string("\x71\x05\x00\x00\x00", 5)},
        DuringBuildCase{"Touch", [](Nextion &, QueriedSensor &) {}, 3000, std::string("\x65\x00\x01\x01", 4)}),
    [](const ::testing::TestParamInfo<DuringBuildCase> &info) { return std::string(info.param.name); });

// The display can still send the 0xFE of a dropped addt. The next addt waits one pass, and a 0xFE that comes before it
// is out does not send its values.
TEST_F(NextionWaveform, LateReadyDoesNotSendTheNextWaveform) {
  this->queue_two_addts_();

  // After 5 s without 0xFE the first addt is dropped, and the second does not go out in the same pass
  this->loop_at_(7000);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,1"});

  // The 0xFE for the first comes late. The second addt goes out, and its value waits for its own 0xFE.
  this->send_ready_for_data_();
  this->loop_at_(7010);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", "addt 1,1,1"}));
  EXPECT_EQ(this->other_waveform_.get_wave_buffer_size(), 1u);

  this->send_ready_for_data_();
  this->loop_at_(7020);
  EXPECT_EQ(this->other_waveform_.get_wave_buffer_size(), 0u);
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
  this->send_ready_for_data_();
  this->loop_at_(2010);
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

  this->send_ready_for_data_();
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands.size(), 1u + 5u);
  this->loop_at_(2020);
  EXPECT_EQ(this->uart_.commands.size(), 1u + 10u);
}

// The display can also refuse a dropped addt late, with 0x12. The next addt still goes out.
TEST_F(NextionWaveform, LateRefusalKeepsTheNextWaveform) {
  WarningLog log;
  this->queue_two_addts_();
  this->loop_at_(7000);  // drops the first addt, 5 s after it went out

  this->uart_.send_from_display("\x12");
  this->loop_at_(7010);
  EXPECT_EQ(log.count("Unexpected 0x12 ignored"), 1u);
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", "addt 1,1,1"}));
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

// One addt announces at most 255 values. With wave_max_length above 255, values that do not fit into the waiting addt
// get one of their own, so none are left behind without an addt.
TEST_F(NextionWaveform, ValuesBeyond255GetTheirOwnAddt) {
  this->nextion_.set_command_spacing(10);
  this->loop_at_(2000);
  this->nextion_.send_command("vis b0,1");
  for (int i = 0; i < 200; i++)
    this->waveform_.add_value(20);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  for (int i = 0; i < 100; i++)
    this->waveform_.add_value(40);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);

  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands.back(), "addt 1,0,255");
  this->send_ready_and_done_();
  this->loop_at_(2020);
  EXPECT_EQ(this->uart_.commands.back(), std::string(200, 20) + std::string(55, 40) + "addt 1,0,45");
}

// An addt that is out takes the values it announced. Values added meanwhile need one more entry, not one per update,
// so the four waveform slots stay free for other sensors.
TEST_F(NextionWaveform, ValuesAddedWhileAddtIsOutNeedOneEntry) {
  WaveformSensor third(2);
  this->nextion_.set_command_spacing(10);
  this->loop_at_(2000);
  for (int i = 0; i < 255; i++)
    this->waveform_.add_value(20);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands.back(), "addt 1,0,255");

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
  EXPECT_EQ(this->uart_.commands.back(), std::string(255, 20) + "addt 1,0,2");
  this->send_ready_and_done_();
  this->loop_at_(2030);
  EXPECT_EQ(this->uart_.commands.back(), std::string("\x1E\x28") + "addt 1,1,1");
  this->send_ready_and_done_();
  this->loop_at_(2040);
  EXPECT_EQ(this->uart_.commands.back(), std::string("\x32") + "addt 1,2,1");
}

// An addt that gets no 0xFE is removed, but values added while it was out still get an addt when the entries that
// wait cannot carry them all
TEST_F(NextionWaveform, DroppedAddtLeavesAnEntryForTheValuesAddedMeanwhile) {
  this->nextion_.set_command_spacing(10);
  this->loop_at_(2000);
  for (int i = 0; i < 255; i++)
    this->waveform_.add_value(20);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands.back(), "addt 1,0,255");
  for (int i = 0; i < 45; i++)
    this->waveform_.add_value(40);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);

  // Removed at 7010 ms, 5 s after it went out, and the waiting entry goes out with the next pass
  this->uart_.commands.clear();
  this->loop_at_(7010);
  EXPECT_TRUE(this->uart_.commands.empty());
  this->loop_at_(7020);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,255"});
  this->send_ready_and_done_();
  this->loop_at_(7030);
  EXPECT_EQ(this->uart_.commands.back(), std::string(255, 20) + "addt 1,0,45");
}

// The display refuses the addt with 0x12. Its entry waits again behind the one that carries only 255 of the 300 values,
// as after a lost 0xFE.
TEST_F(NextionWaveform, RefusedAddtLeavesAnEntryForTheValuesAddedMeanwhile) {
  this->nextion_.set_command_spacing(10);
  this->loop_at_(2000);
  for (int i = 0; i < 255; i++)
    this->waveform_.add_value(20);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->loop_at_(2010);
  EXPECT_EQ(this->uart_.commands.back(), "addt 1,0,255");
  for (int i = 0; i < 45; i++)
    this->waveform_.add_value(40);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);

  this->uart_.commands.clear();
  this->uart_.send_from_display("\x12");
  this->loop_at_(2020);
  EXPECT_EQ(this->uart_.commands, std::vector<std::string>{"addt 1,0,255"});
  this->send_ready_and_done_();
  this->loop_at_(2030);
  EXPECT_EQ(this->uart_.commands.back(), std::string(255, 20) + "addt 1,0,45");
}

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

// An entry whose values an earlier addt already took along sends no addt for 0 values
TEST_F(NextionWaveform, EntryWithoutValuesSendsNoAddt) {
  this->waveform_.add_value(20);
  this->loop_at_(2000);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);
  this->nextion_.add_addt_command_to_queue(&this->waveform_);

  this->send_ready_for_data_();
  this->loop_at_(2010);
  this->uart_.send_from_display("\xFD");
  this->loop_at_(2020);
  this->nextion_.send_command("vis b0,1");
  EXPECT_EQ(this->uart_.commands, (std::vector<std::string>{"addt 1,0,1", std::string{20} + "vis b0,1"}));
}

}  // namespace esphome::nextion::testing
