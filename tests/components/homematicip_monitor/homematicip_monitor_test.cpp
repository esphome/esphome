#ifdef USE_HOST
#include <gmock/gmock.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <span>
#include <string>
#include <vector>

#include "esphome/components/homematicip_monitor/homematicip_monitor.h"
#include "esphome/components/logger/logger.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::homematicip_monitor::testing {

using homematicip::Content;
using homematicip::Frame;
using homematicip::Key;
using ::testing::AllOf;
using ::testing::HasSubstr;
using ::testing::IsEmpty;
using ::testing::Not;

using Bytes = std::vector<uint8_t>;

// Made up
static constexpr Key NETWORK_KEY{0x7E, 0x1C, 0x93, 0xA0, 0x5B, 0xD2, 0x46, 0x8F,
                                 0x0E, 0x39, 0xC7, 0x61, 0x4D, 0xB8, 0xF2, 0x25};
static constexpr uint32_t ACCESS_POINT = 0x123456;
static constexpr uint32_t DEVICE = ACCESS_POINT + 1;
static const char *const QR_CODE = "XX01SG3014F711A000000000000001DLK00112233445566778899AABBCCDDEEFF";
static constexpr uint32_t UNPAIRED_ADDRESS = 0x1ED165;
static constexpr uint32_t ONE_DAY_MS = 24 * 60 * 60 * 1000;
static const char *const NETWORK_KEY_TEXT = "7e1c93a05bd2468f0e39c7614db8f225";
static constexpr size_t LIST_SIZE = 32;
static const Bytes STATUS{0x85, 1, 0, 0x4C, 2, 1, 0xC8};
static const Bytes COMMAND{0x86, 9, 2, 1, 0xC8};

struct Link : public packet_interface::PacketInterface {
  Link() : PacketInterface(Frame::MAX_SIZE) {}
  bool send_to_interface(const packet_interface::PacketBuffer & /*data*/,
                         const packet_interface::PacketMetaData & /*meta_data*/) override {
    ADD_FAILURE() << "The monitor must never send";
    return false;
  }
  void hear(std::span<const uint8_t> packet) {
    packet_interface::PacketMetaData meta_data;
    meta_data.rssi = this->rssi;
    this->on_receive_from_interface_({packet.data(), packet.size()}, meta_data);
  }
  void hear(const Frame &frame) {
    uint8_t buffer[Frame::MAX_SIZE];
    this->hear(frame.encode(buffer));
  }

  float rssi{NAN};
};

class MonitorTest : public ::testing::Test {
 protected:
  void TearDown() override { this->monitor_.stop(); }
  static void pass_(uint32_t ms) {
    delay(ms);
    App.scheduler.call(millis());
  }
  /// What the log shows while this runs. Without a baud rate, the logger writes nothing.
  template<typename F> std::string log_of_(F &&run) {
    const uint32_t baud_rate = logger::global_logger->get_baud_rate();
    logger::global_logger->set_baud_rate(115200);
    ::testing::internal::CaptureStdout();
    run();
    logger::global_logger->set_baud_rate(baud_rate);
    return ::testing::internal::GetCapturedStdout();
  }
  std::string log_of_frame_(const Frame &frame) {
    return this->log_of_([&] { this->link_.hear(frame); });
  }
  static Frame from_device_(const Bytes &message, uint32_t counter = 1001, const Key &key = NETWORK_KEY) {
    return Frame::encrypted(DEVICE, ACCESS_POINT, Content::CONTENT_APPLICATION, message, counter, key);
  }
  static Frame from_(uint32_t source) {
    return Frame::encrypted(source, ACCESS_POINT, Content::CONTENT_APPLICATION, STATUS, 1, NETWORK_KEY);
  }
  static Frame to_device_(const Bytes &message, uint32_t counter = 5000, uint32_t device = DEVICE) {
    return Frame::encrypted(ACCESS_POINT, device, Content::CONTENT_APPLICATION, message, counter, NETWORK_KEY);
  }
  static Frame request_(uint8_t serial = 1, uint8_t nonce = 9) {
    Bytes payload{0x10, 0x30, 0x14, 0xF7, 0x11, 0xA0, 0, 0, 0, 0, 0, 0, serial, 0, 1, 0, 0, 2, 0x50, 0x81, 6, 12, 0, 3};
    payload.resize(40, nonce);
    return Frame::plain(UNPAIRED_ADDRESS, 0xF00000, Content::CONTENT_NETWORK_MANAGEMENT, payload);
  }
  static Frame plain_to_(uint32_t destination, const Bytes &payload) {
    return Frame::plain(ACCESS_POINT, destination, Content::CONTENT_NETWORK_MANAGEMENT, payload);
  }
  /// What the controller replies to this request
  static Bytes accept_(const Frame &request) {
    const std::array<uint8_t, 12> random{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const auto accept =
        make_pairing_accept(*homematicip::Label::parse(QR_CODE), *homematicip::PairingRequest::parse(request),
                            NETWORK_KEY, DEVICE, 1000, random);
    return {accept.begin(), accept.end()};
  }
  void pair_() {
    this->monitor_.start(QR_CODE);
    this->link_.hear(request_());
    this->link_.hear(plain_to_(UNPAIRED_ADDRESS, accept_(request_())));
  }

  std::string list_() {
    return this->log_of_([this] { this->monitor_.list(); });
  }

  Link link_;
  HomematicIPMonitor monitor_{&this->link_};
};

// People send us this log
TEST_F(MonitorTest, ShowsWhatTheDeviceIsAndBothDirections) {
  this->monitor_.start(QR_CODE);
  EXPECT_THAT(this->log_of_frame_(request_()), HasSubstr("Device is of type 592, firmware 1.6.12, mode 0003"));
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept_(request_()))), HasSubstr("Device was accepted"));
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), HasSubstr("Device sent 8501004c0201c8"));
  EXPECT_THAT(this->log_of_frame_(to_device_(COMMAND)), HasSubstr("Device is to get 86090201c8"));
  EXPECT_THAT(this->log_of_([this] { this->pass_(2000); }), Not(HasSubstr("No reply that can be read")));
}

TEST_F(MonitorTest, ShowsARepeatedFrameOnce) {
  this->pair_();
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), HasSubstr("Device sent"));
  this->link_.hear(Frame::encrypted(DEVICE, ACCESS_POINT, Content::CONTENT_COUNTER, COMMAND, 1002, NETWORK_KEY));
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), IsEmpty());
  // Each side has its own counter, also another device that is linked with this one
  EXPECT_THAT(this->log_of_frame_(to_device_(COMMAND, 1001)), HasSubstr("Device is to get"));
  const Frame from_linked =
      Frame::encrypted(DEVICE + 1, DEVICE, Content::CONTENT_APPLICATION, COMMAND, 1001, NETWORK_KEY);
  EXPECT_THAT(this->log_of_frame_(from_linked), HasSubstr("Device is to get"));
  EXPECT_THAT(this->log_of_frame_(from_linked), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS, 1002)), HasSubstr("Device sent"));
}

TEST_F(MonitorTest, IgnoresWhatIsNotAMessageOfTheDevice) {
  this->pair_();
  Key other_key = NETWORK_KEY;
  other_key[0]++;
  EXPECT_THAT(this->log_of_frame_(to_device_(COMMAND, 5000, DEVICE + 1)), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS, 1001, other_key)), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), HasSubstr("Device sent"));  // The intact one still counts
  EXPECT_THAT(
      this->log_of_frame_(Frame::encrypted(ACCESS_POINT, DEVICE, Content::CONTENT_COUNTER, COMMAND, 4998, NETWORK_KEY)),
      IsEmpty());
  EXPECT_THAT(this->log_of_frame_(Frame::encrypted(DEVICE, ACCESS_POINT, Content::CONTENT_NETWORK_MANAGEMENT,
                                                   Bytes{0x30}, 999, NETWORK_KEY)),
              IsEmpty());  // Confirms that it is paired
  EXPECT_THAT(this->log_of_frame_(Frame::acknowledgement(from_device_(STATUS))), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(to_device_({0x23, 1, 2, 3}, 5001)), IsEmpty());  // The time
  EXPECT_THAT(this->log_of_frame_(to_device_({0xBF, 1, 2, 3}, 5002)), IsEmpty());  // Part of an update
  EXPECT_THAT(this->log_of_([this] { this->link_.hear(Bytes{1, 2, 3}); }), IsEmpty());
}

// Otherwise, this looks as if nothing was received
TEST_F(MonitorTest, TellsOfOtherContent) {
  this->pair_();
  const Frame frame = Frame::encrypted(ACCESS_POINT, DEVICE, Content::CONTENT_NETWORK_MANAGEMENT,
                                       Bytes{0x40, 0xAB, 0xCD}, 4999, NETWORK_KEY);
  const std::string log = this->log_of_frame_(frame);
  EXPECT_THAT(log, HasSubstr("Device is to get something of content type 1, which starts with 40"));
  EXPECT_THAT(log, Not(HasSubstr("abcd")));  // Could be a key
  EXPECT_THAT(this->log_of_frame_(frame), IsEmpty());
}

struct Format {
  uint8_t first;
  uint8_t second;
};

struct OtherFrame : public Frame {
  OtherFrame(const Frame &frame, const Format &format) : Frame(frame) {
    this->data_[0] = format.first;
    this->data_[1] = format.second;
  }
};

class MonitorFormatTest : public MonitorTest, public ::testing::WithParamInterface<Format> {
 protected:
  std::string log_of_format_(uint32_t source, uint32_t destination) {
    const Frame frame = Frame::plain(source, destination, Content::CONTENT_APPLICATION, Bytes{1, 2, 3, 4, 5});
    return this->log_of_frame_(OtherFrame(frame, GetParam()));
  }
};

TEST_P(MonitorFormatTest, IsToldOfOnce) {
  for (const bool is_from_device : {true, false}) {
    this->pair_();
    const uint32_t source = is_from_device ? DEVICE : ACCESS_POINT;
    const uint32_t destination = is_from_device ? ACCESS_POINT : DEVICE;
    EXPECT_THAT(this->log_of_format_(ACCESS_POINT, DEVICE + 1), IsEmpty());  // Another device
    EXPECT_THAT(this->log_of_format_(source, destination), HasSubstr("a format that is not supported"));
    EXPECT_THAT(this->log_of_format_(source, destination), IsEmpty());
  }
}

// In parts, cyclic, with a longer integrity code, and over a router
INSTANTIATE_TEST_SUITE_P(Formats, MonitorFormatTest,
                         ::testing::Values(Format{0x50, 0}, Format{0x90, 0}, Format{0x20, 0}, Format{0x10, 8}));

TEST_F(MonitorTest, IgnoresOtherFormatsUntilTheDeviceIsPaired) {
  this->monitor_.start(QR_CODE);
  this->link_.hear(request_());
  EXPECT_THAT(this->log_of_([this] { this->link_.hear(Bytes{1, 2, 3}); }), IsEmpty());
  // Would stop it in the usual format
  EXPECT_THAT(this->log_of_frame_(OtherFrame(plain_to_(UNPAIRED_ADDRESS, {0x20, 1}), {0x41, 0})), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept_(request_()))), HasSubstr("Device was accepted"));
}

struct Configuration {
  Bytes message;
  const char *shown;
};

class MonitorConfigurationTest : public MonitorTest, public ::testing::WithParamInterface<Configuration> {};

TEST_P(MonitorConfigurationTest, HidesOnlyTheAddressesOfLinkedDevices) {
  this->pair_();
  const auto &[message, shown] = GetParam();
  EXPECT_THAT(this->log_of_frame_(to_device_(message)), HasSubstr(std::string("Device is to get ") + shown));
}

INSTANTIATE_TEST_SUITE_P(Messages, MonitorConfigurationTest,
                         ::testing::Values(Configuration{{0x81, 9, 1, 1, 0x12, 0x34, 0x56, 0, 0, 0x80},
                                                         "81090101xxxxxx000080"},
                                           Configuration{{0xC1, 9, 1, 4, 0, 0, 0, 0, 1, 0}, "c1090104000000000100"},
                                           Configuration{{0xC1, 9, 1, 8, 0x12, 0x34, 0x56}, "c1090108123456"},
                                           Configuration{{0x01, 9, 1, 10, 2, 0xAA, 0xBB, 0xCC, 1, 0xDD, 0xEE, 0xF1, 2},
                                                         "0109010axxxxxxxxxxxxxxxxxx"},
                                           Configuration{{0x81, 9, 1, 14, 0, 0, 0x56}, "8109010exxxxxx"},
                                           Configuration{{0xC1, 9, 1, 6}, "c1090106"},
                                           Configuration{{0xC1, 9, 1, 4, 1, 2}, "c10901040102"}));

TEST_F(MonitorTest, ShowsNothingBeforeTheStart) {
  EXPECT_THAT(this->log_of_frame_(request_()), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept_(request_()))), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), IsEmpty());
}

TEST_F(MonitorTest, ATextThatIsNoCodeStopsIt) {
  this->pair_();
  EXPECT_THAT(this->log_of_([this] { this->monitor_.start("XX01"); }), HasSubstr("not the text of a QR code"));
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(request_()), IsEmpty());
  EXPECT_THAT(this->log_of_([this] { this->pass_(ONE_DAY_MS); }), IsEmpty());  // It has stopped already
}

TEST_F(MonitorTest, SaysThatAnotherDeviceAsks) {
  this->monitor_.start(QR_CODE);
  EXPECT_THAT(this->log_of_frame_(request_(2)), HasSubstr("Another device asks to be paired, or the code is wrong"));
  EXPECT_THAT(this->log_of_frame_(request_(2)), IsEmpty());
  // Its reply must not lead to another advice
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept_(request_(2)))), IsEmpty());
  // But one to the right device must, if its request was missed
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS + 1, accept_(request_()))), HasSubstr("no request heard"));
  this->pair_();
  EXPECT_THAT(this->log_of_frame_(request_(2)), IsEmpty());
}

TEST_F(MonitorTest, IgnoresAReplyToAnotherDevice) {
  this->monitor_.start(QR_CODE);
  this->link_.hear(request_());
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS + 1, accept_(request_()))), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), IsEmpty());
}

TEST_F(MonitorTest, SaysThatTheRequestIsMissing) {
  this->monitor_.start(QR_CODE);
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept_(request_()))), HasSubstr("no request heard"));
}

// The controller replies only once
TEST_F(MonitorTest, SaysThatTheReplyIsMissing) {
  this->monitor_.start(QR_CODE);
  this->link_.hear(request_());
  EXPECT_THAT(this->log_of_([this] { this->pass_(1000); }), HasSubstr("No reply that can be read"));
  // The next time it works, without another start
  this->link_.hear(request_());
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept_(request_()))), HasSubstr("Device was accepted"));
}

TEST_F(MonitorTest, SaysThatTheReplyCannotBeRead) {
  this->monitor_.start(QR_CODE);
  this->link_.hear(request_());
  Bytes changed = accept_(request_());
  changed[20] ^= 1;
  Bytes longer = accept_(request_());
  longer.push_back(0);
  const Bytes for_another_request = accept_(request_(1, 8));
  for (const Bytes &accept : {changed, longer, for_another_request, Bytes{0x20, 2}, Bytes{0x20}})
    EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept)), IsEmpty());
  EXPECT_THAT(this->log_of_([this] { this->pass_(1000); }), HasSubstr("No reply that can be read"));
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept_(request_()))), HasSubstr("Device was accepted"));
}

// The monitor misses the next request, and hears only the reply to it
TEST_F(MonitorTest, SaysThatALaterReplyCannotBeRead) {
  this->monitor_.start(QR_CODE);
  for (const bool is_paired : {false, true}) {
    SCOPED_TRACE(is_paired);
    this->link_.hear(request_());
    if (is_paired)
      this->link_.hear(plain_to_(UNPAIRED_ADDRESS, accept_(request_())));
    this->pass_(1000);
    this->link_.hear(plain_to_(UNPAIRED_ADDRESS, accept_(request_(1, 8))));
    EXPECT_THAT(this->log_of_([this] { this->pass_(1000); }), HasSubstr("No reply that can be read"));
  }
}

TEST_F(MonitorTest, OnlyAReplyStopsIt) {
  this->monitor_.start(QR_CODE);
  this->link_.hear(request_());
  EXPECT_THAT(
      this->log_of_frame_(Frame::plain(ACCESS_POINT, UNPAIRED_ADDRESS, Content::CONTENT_APPLICATION, Bytes{0x20, 1})),
      IsEmpty());
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, {0x21, 1})), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept_(request_()))), HasSubstr("Device was accepted"));
}

TEST_F(MonitorTest, StopsIfTheKeyOnTheLabelIsNotUsed) {
  this->monitor_.start(QR_CODE);
  this->link_.hear(request_());
  Bytes accept = accept_(request_());
  accept[1] = 1;
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept)), HasSubstr("(kind 1)"));
  EXPECT_THAT(this->log_of_frame_(request_()), IsEmpty());
}

TEST_F(MonitorTest, StopsAfterADay) {
  this->pair_();
  this->pass_(ONE_DAY_MS - 60000);
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), HasSubstr("Device sent"));
  EXPECT_THAT(this->log_of_([this] { this->pass_(60000); }), HasSubstr("Stopped after a day"));
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS, 1002)), IsEmpty());
}

TEST_F(MonitorTest, AnotherStartForgetsTheDevice) {
  this->pair_();
  this->link_.hear(request_(2));
  this->link_.hear(request_());
  this->monitor_.start(QR_CODE);
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), IsEmpty());
  EXPECT_THAT(this->log_of_([this] { this->pass_(1000); }), IsEmpty());  // Nothing about the earlier request
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept_(request_()))), HasSubstr("no request heard"));
}

TEST_F(MonitorTest, ShowsTheKeyOnRequestAndListensAgainWithIt) {
  this->monitor_.start(QR_CODE, true);
  this->link_.hear(request_());
  const std::string log = this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept_(request_())));
  EXPECT_THAT(log, HasSubstr(std::string("listen again without pairing: ") + NETWORK_KEY_TEXT + "\033"));
  // People publish the lines with this word
  EXPECT_THAT(log.substr(log.find("Never share")), Not(HasSubstr("Device")));
  EXPECT_THAT(log, HasSubstr("controller. Its messages follow, for a day or until the board restarts\033[0m\n"));
  this->monitor_.stop();
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), IsEmpty());

  EXPECT_THAT(this->log_of_([this] { this->monitor_.resume(NETWORK_KEY_TEXT); }), Not(HasSubstr(NETWORK_KEY_TEXT)));
  // It knows the key, but not yet which device to show
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)),
              AllOf(HasSubstr("Number 1 is new in the list"), Not(HasSubstr("Device"))));
  EXPECT_THAT(this->log_of_([this] { this->monitor_.select(1); }), HasSubstr("shows the messages of number 1"));
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), HasSubstr("Device sent 8501004c0201c8"));
  EXPECT_THAT(this->log_of_frame_(to_device_(COMMAND)), HasSubstr("Device is to get 86090201c8"));
  EXPECT_THAT(this->log_of_([this] { this->pass_(ONE_DAY_MS); }), HasSubstr("Stopped after a day"));
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS, 1002)), IsEmpty());

  // The next start does not show it
  this->pair_();
  EXPECT_THAT(this->log_of_([this] { this->pair_(); }), Not(HasSubstr(NETWORK_KEY_TEXT)));
}

// Without the code, no advice about it can be right
TEST_F(MonitorTest, SaysNothingAboutPairingWithoutACode) {
  this->monitor_.resume(NETWORK_KEY_TEXT);
  EXPECT_THAT(this->log_of_frame_(request_()), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, accept_(request_()))), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(plain_to_(UNPAIRED_ADDRESS, {0x20, 1})), IsEmpty());
  EXPECT_THAT(this->log_of_([this] { this->pass_(1000); }), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), HasSubstr("Number 1 is new"));  // Still listens
}

TEST_F(MonitorTest, ListsTheLastDeviceFirst) {
  this->monitor_.resume(NETWORK_KEY_TEXT);
  this->link_.rssi = -71;
  this->link_.hear(from_device_(STATUS));
  this->pass_(5000);
  this->link_.rssi = NAN;
  EXPECT_THAT(this->log_of_frame_(from_(DEVICE + 1)), HasSubstr("Number 2 is new"));
  std::string log = this->list_();
  EXPECT_THAT(log, HasSubstr("No device is selected"));
  EXPECT_THAT(log, HasSubstr("Heard 2 packets, 2 of them with this network key"));
  EXPECT_THAT(log, HasSubstr("Number 1: 5 s ago, -71 dBm"));
  EXPECT_THAT(log, HasSubstr("Number 2: 0 s ago\033"));  // The signal strength is not known
  EXPECT_LT(log.find("Number 2:"), log.find("Number 1:"));

  // A device keeps its number
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), IsEmpty());
  this->monitor_.select(1);
  log = this->list_();
  EXPECT_THAT(log, HasSubstr("Number 1 is selected"));
  EXPECT_THAT(log, HasSubstr("Number 2:"));
  EXPECT_LT(log.find("Number 1:"), log.find("Number 2:"));

  this->link_.hear(from_(DEVICE + 2));
  log = this->list_();
  EXPECT_LT(log.find("Number 3:"), log.find("Number 1:"));
  EXPECT_LT(log.find("Number 1:"), log.find("Number 2:"));
  EXPECT_THAT(log, HasSubstr("Number 2:"));
}

TEST_F(MonitorTest, ListsOnlyWhoSendsWithTheKey) {
  this->monitor_.resume(NETWORK_KEY_TEXT);
  Key other_key = NETWORK_KEY;
  other_key[0]++;
  this->link_.hear(from_device_(STATUS, 1001, other_key));
  this->link_.hear(Frame::acknowledgement(from_device_(STATUS)));  // Cannot tell which key it belongs to
  this->link_.hear(to_device_(COMMAND));
  const std::string log = this->list_();
  EXPECT_THAT(log, HasSubstr("Heard 2 packets, 1 of them"));
  EXPECT_THAT(log, HasSubstr("Number 1:"));
  EXPECT_THAT(log, Not(HasSubstr("Number 2:")));
}

TEST_F(MonitorTest, TheListSaysWhatIsWrong) {
  static constexpr const char *RADIO_ADVICE = "check the radio settings";
  static constexpr const char *KEY_ADVICE = "the network key is wrong, or";
  EXPECT_THAT(this->list_(), AllOf(HasSubstr("Not started"), Not(HasSubstr("packets"))));

  this->monitor_.start(QR_CODE);
  EXPECT_THAT(this->list_(), AllOf(HasSubstr("not paired yet"), HasSubstr(RADIO_ADVICE)));
  this->link_.hear(from_device_(STATUS));
  EXPECT_THAT(this->list_(),
              AllOf(HasSubstr("Heard 1 packets\033"), Not(HasSubstr(RADIO_ADVICE)), Not(HasSubstr(KEY_ADVICE))));

  std::string wrong_key = NETWORK_KEY_TEXT;
  wrong_key[0] = '8';
  this->monitor_.resume(wrong_key);
  EXPECT_THAT(this->list_(), AllOf(HasSubstr("Heard 0 packets"), HasSubstr(RADIO_ADVICE), Not(HasSubstr(KEY_ADVICE))));
  this->link_.hear(from_device_(STATUS));
  EXPECT_THAT(this->list_(),
              AllOf(HasSubstr("Heard 1 packets, 0 of them"), HasSubstr(KEY_ADVICE), Not(HasSubstr(RADIO_ADVICE))));

  // These say nothing about the key
  this->monitor_.resume(NETWORK_KEY_TEXT);
  this->link_.hear(request_(2));
  this->link_.hear(Bytes{1, 2, 3});
  this->link_.hear(OtherFrame(from_device_(STATUS), {0x10, 8}));
  EXPECT_THAT(this->list_(),
              AllOf(HasSubstr("Heard 3 packets, 0 of them"), HasSubstr(RADIO_ADVICE), Not(HasSubstr(KEY_ADVICE))));
  this->link_.hear(from_device_(STATUS));
  EXPECT_THAT(this->list_(), AllOf(Not(HasSubstr(KEY_ADVICE)), Not(HasSubstr(RADIO_ADVICE))));
}

TEST_F(MonitorTest, TellsOnceThatTheListIsFull) {
  this->monitor_.resume(NETWORK_KEY_TEXT);
  for (size_t i = 0; i < LIST_SIZE; i++)
    EXPECT_THAT(this->log_of_frame_(from_(DEVICE + i)), HasSubstr("is new in the list"));
  EXPECT_THAT(this->log_of_frame_(from_(DEVICE + LIST_SIZE)), HasSubstr("The list is full"));
  EXPECT_THAT(this->log_of_frame_(from_(DEVICE + LIST_SIZE + 1)), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(from_(DEVICE)), IsEmpty());
  const std::string log = this->list_();
  EXPECT_THAT(log, HasSubstr("Heard 35 packets, 35 of them"));
  EXPECT_THAT(log, AllOf(HasSubstr("Number 32:"), Not(HasSubstr("Number 33:"))));
  EXPECT_LT(log.find("Number 1:"), log.find("Number 32:"));

  // Also of the list after pairing, and of the next one
  for (const bool is_paired : {true, false}) {
    SCOPED_TRACE(is_paired);
    if (is_paired) {
      this->pair_();
      for (size_t i = 0; i < LIST_SIZE; i++)
        this->link_.hear(from_(DEVICE + 1 + i));
      this->link_.hear(request_());
      this->link_.hear(plain_to_(UNPAIRED_ADDRESS, accept_(request_())));
      EXPECT_THAT(this->list_(), HasSubstr(", 1 of them"));
    } else {
      this->monitor_.resume(NETWORK_KEY_TEXT);
      this->link_.hear(from_(DEVICE));
    }
    for (size_t i = 1; i < LIST_SIZE; i++)
      this->link_.hear(from_(DEVICE + i));
    EXPECT_THAT(this->log_of_frame_(from_(DEVICE + LIST_SIZE)), HasSubstr("The list is full"));
  }
}

TEST_F(MonitorTest, ShowsOnlyTheSelectedDevice) {
  this->monitor_.resume(NETWORK_KEY_TEXT);
  this->link_.hear(from_device_(STATUS));
  this->link_.hear(from_(DEVICE + 1));
  this->monitor_.select(2);
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), IsEmpty());
  EXPECT_THAT(this->log_of_frame_(to_device_(COMMAND, 5000, DEVICE + 1)), HasSubstr("Device is to get 86090201c8"));
  EXPECT_THAT(this->log_of_frame_(from_(DEVICE + 2)), IsEmpty());  // Only in the list

  EXPECT_THAT(this->log_of_([this] { this->monitor_.select(0); }), HasSubstr("The list has no number 0"));
  EXPECT_THAT(this->log_of_([this] { this->monitor_.select(-1); }), HasSubstr("The list has no number -1"));
  EXPECT_THAT(this->log_of_([this] { this->monitor_.select(5); }), HasSubstr("The list has no number 5"));
  EXPECT_THAT(this->log_of_([this] { this->monitor_.select(257); }), HasSubstr("The list has no number 257"));
  EXPECT_THAT(this->log_of_frame_(from_(DEVICE + 1)), HasSubstr("Device sent"));  // Still selected

  const OtherFrame other_format(from_(DEVICE + 1), {0x10, 8});
  EXPECT_THAT(this->log_of_frame_(other_format), HasSubstr("a format that is not supported"));
  this->monitor_.select(1);
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS, 1)), HasSubstr("Device sent"));  // Has its own counter
  EXPECT_THAT(this->log_of_frame_(OtherFrame(from_device_(STATUS), {0x10, 8})),
              HasSubstr("a format that is not supported"));
  EXPECT_THAT(this->log_of_frame_(from_(DEVICE + 1)), IsEmpty());
}

TEST_F(MonitorTest, SelectsTheDeviceThatWasPaired) {
  this->pair_();
  EXPECT_THAT(this->list_(), AllOf(HasSubstr("Number 1 is selected"), HasSubstr("Number 1: 0 s ago\033")));
  this->link_.hear(from_(DEVICE + 1));
  this->monitor_.select(2);
  // Pairing it again starts a new list, as the controller and its key can be another one
  this->link_.hear(request_());
  this->link_.hear(plain_to_(UNPAIRED_ADDRESS, accept_(request_())));
  EXPECT_THAT(this->list_(), AllOf(HasSubstr("Number 1 is selected"), Not(HasSubstr("Number 2:"))));
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), HasSubstr("Device sent"));
}

TEST_F(MonitorTest, AnotherStartForgetsTheList) {
  this->monitor_.resume(NETWORK_KEY_TEXT);
  this->link_.hear(from_device_(STATUS));
  this->monitor_.select(1);
  this->monitor_.resume(NETWORK_KEY_TEXT);
  EXPECT_THAT(this->list_(),
              AllOf(HasSubstr("No device is selected"), HasSubstr("Heard 0 packets"), Not(HasSubstr("Number 1"))));
  EXPECT_THAT(this->log_of_([this] { this->monitor_.select(1); }), HasSubstr("The list has no number 1"));
  this->monitor_.stop();
  EXPECT_THAT(this->list_(), HasSubstr("Not started"));
}

TEST_F(MonitorTest, ATextThatIsNoKeyStopsIt) {
  const std::string key = NETWORK_KEY_TEXT;
  for (const std::string &wrong : {std::string(), key.substr(1), key + "0", "x" + key.substr(1), key.substr(1) + "x"}) {
    SCOPED_TRACE(wrong);
    this->pair_();
    EXPECT_THAT(this->log_of_([&] { this->monitor_.resume(wrong); }), HasSubstr("not a network key"));
    EXPECT_THAT(this->list_(), HasSubstr("Not started"));
    EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), IsEmpty());
  }
}

TEST_F(MonitorTest, StopsOnRequest) {
  this->pair_();
  EXPECT_THAT(this->log_of_([this] { this->monitor_.stop(); }), HasSubstr("Stopped"));
  EXPECT_THAT(this->log_of_frame_(from_device_(STATUS)), IsEmpty());
  EXPECT_THAT(this->log_of_([this] { this->pass_(ONE_DAY_MS); }), IsEmpty());
}

// Everything that the log shows, also when something goes wrong
TEST_F(MonitorTest, KeepsKeysAndAddressesOutOfTheLog) {
  std::string log = this->log_of_([this] {
    this->monitor_.start(std::string(QR_CODE, 64));  // The last character is missing
    this->monitor_.start(QR_CODE);
    this->link_.hear(plain_to_(UNPAIRED_ADDRESS, accept_(request_())));  // No request was heard
    this->link_.hear(request_(2));
    this->link_.hear(request_());
    this->pass_(1000);  // No reply
    this->pair_();
    this->link_.hear(from_device_(STATUS));
    this->monitor_.stop();
    this->monitor_.resume(std::string(NETWORK_KEY_TEXT, 31));
    this->monitor_.resume(NETWORK_KEY_TEXT);
    this->link_.hear(from_device_(STATUS));
    this->link_.hear(to_device_(COMMAND));
    this->monitor_.list();
    this->monitor_.select(1);
    this->link_.hear(from_device_(STATUS));
    this->monitor_.list();
    this->pass_(ONE_DAY_MS);
    this->monitor_.start(QR_CODE);
    this->link_.hear(request_());
    Bytes accept = accept_(request_());
    accept[1] = 1;  // Another key
    this->link_.hear(plain_to_(UNPAIRED_ADDRESS, accept));
  });
  // In any format, such as with dots between the bytes
  std::erase(log, '.');
  std::ranges::transform(log, log.begin(), [](unsigned char c) { return std::toupper(c); });
  for (const char *const secret : {"7E1C93", "001122", "3014F7", "1ED165", "123456", "123457"})
    EXPECT_THAT(log, Not(HasSubstr(secret)));
}

}  // namespace esphome::homematicip_monitor::testing
#endif
