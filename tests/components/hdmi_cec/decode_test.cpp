#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include "esphome/components/hdmi_cec/hdmi_cec.h"

namespace esphome::hdmi_cec::testing {

struct DecodeCase {
  const char *name;
  uint8_t initiator;
  uint8_t destination;
  std::vector<uint8_t> payload;
  const char *text;
};

class DecodeTest : public ::testing::TestWithParam<DecodeCase> {};

TEST_P(DecodeTest, WritesTheLine) {
  const auto &c = GetParam();
  const Frame frame(c.initiator, c.destination, c.payload);
  char line[Frame::TEXT_SIZE];
  frame.to_text(line);
  EXPECT_STREQ(line, c.text);
}

INSTANTIATE_TEST_SUITE_P(
    Frames, DecodeTest,
    ::testing::Values(
        DecodeCase{"Ping", 0x4, 0x4, {}, R"(44 "PlaybackDev1 to PlaybackDev1 Ping")"},
        DecodeCase{"UnknownOpcode", 0x4, 0x0, {0x01}, R"(40:01 "PlaybackDev1 to TV <?>")"},
        DecodeCase{"NoOperand", 0x0, 0xF, {0x36}, R"(0F:36 "TV to All <Standby>")"},
        DecodeCase{"FeatureAbort",
                   0x0,
                   0x4,
                   {0x00, 0x9F, 0x04},
                   R"(04:00:9F:04 "TV to PlaybackDev1 <Feature Abort>[Get CEC Version][Refused]")"},
        DecodeCase{"FeatureAbortWithoutReason",
                   0x0,
                   0x4,
                   {0x00, 0x9F},
                   R"(04:00:9F "TV to PlaybackDev1 <Feature Abort>[Get CEC Version][?]")"},
        DecodeCase{"ReportPhysicalAddress",
                   0x4,
                   0xF,
                   {0x84, 0x1A, 0x00, 0x04},
                   R"(4F:84:1A:00:04 "PlaybackDev1 to All <Report Physical Address>[1.A.0.0][Playback Device]")"},
        DecodeCase{"PhysicalAddressCut",
                   0x4,
                   0xF,
                   {0x84, 0x10},
                   R"(4F:84:10 "PlaybackDev1 to All <Report Physical Address>[?]")"},
        DecodeCase{"SystemAudioModeRequestOff",
                   0x0,
                   0x5,
                   {0x70},
                   R"(05:70 "TV to AudioSystem <System Audio Mode Request>[Off]")"},
        DecodeCase{"SystemAudioModeRequestOn",
                   0x0,
                   0x5,
                   {0x70, 0x20, 0x00},
                   R"(05:70:20:00 "TV to AudioSystem <System Audio Mode Request>[2.0.0.0]")"},
        DecodeCase{"SetSystemAudioMode",
                   0x5,
                   0xF,
                   {0x72, 0x01},
                   R"(5F:72:01 "AudioSystem to All <Set System Audio Mode>[On]")"},
        DecodeCase{"ReportAudioStatus",
                   0x5,
                   0x0,
                   {0x7A, 0x85},
                   R"(50:7A:85 "AudioSystem to TV <Report Audio Status>[Mute=1,Vol=5%]")"},
        DecodeCase{"CecVersion", 0x4, 0x0, {0x9E, 0x05}, R"(40:9E:05 "PlaybackDev1 to TV <CEC Version>[1.4]")"},
        DecodeCase{"CecVersionOldest", 0x4, 0x0, {0x9E, 0x00}, R"(40:9E:00 "PlaybackDev1 to TV <CEC Version>[1.1]")"},
        DecodeCase{"ReportAudioStatusUnknownVolume",
                   0x5,
                   0x0,
                   {0x7A, 0x7F},
                   R"(50:7A:7F "AudioSystem to TV <Report Audio Status>[Mute=0,Vol=?]")"},
        DecodeCase{"ReportPowerStatus",
                   0x4,
                   0x0,
                   {0x90, 0x01},
                   R"(40:90:01 "PlaybackDev1 to TV <Report Power Status>[Standby]")"},
        DecodeCase{"SetOsdString",
                   0x4,
                   0x0,
                   {0x64, 0x40, 'H', 'i'},
                   R"(40:64:40:48:69 "PlaybackDev1 to TV <Set OSD String>[Until cleared][Hi]")"},
        DecodeCase{"OsdNameControlBytes",
                   0x4,
                   0x0,
                   {0x47, 'A', 0x0A, 'B', 0x1B, '[', 0x00, 'C', 0x7F, '"'},
                   R"(40:47:41:0A:42:1B:5B:00:43:7F:22 "PlaybackDev1 to TV <Set OSD Name>[A.B.[.C..]")"},
        DecodeCase{
            "UiCommand", 0x4, 0x0, {0x44, 0x41}, R"(40:44:41 "PlaybackDev1 to TV <User Control Pressed>[Volume Up]")"},
        DecodeCase{"UiCommandAfterReserved",
                   0x4,
                   0x0,
                   {0x44, 0x2F},
                   R"(40:44:2F "PlaybackDev1 to TV <User Control Pressed>[Next Favorite]")"},
        DecodeCase{"UiCommandF1",
                   0x4,
                   0x0,
                   {0x44, 0x71},
                   R"(40:44:71 "PlaybackDev1 to TV <User Control Pressed>[F1 (Blue)]")"},
        DecodeCase{
            "UiCommandLast", 0x4, 0x0, {0x44, 0x76}, R"(40:44:76 "PlaybackDev1 to TV <User Control Pressed>[Data]")"},
        DecodeCase{"UiCommandReserved",
                   0x4,
                   0x0,
                   {0x44, 0x77},
                   R"(40:44:77 "PlaybackDev1 to TV <User Control Pressed>[Reserved]")"},
        DecodeCase{"UiCommandMissing", 0x4, 0x0, {0x44}, R"(40:44 "PlaybackDev1 to TV <User Control Pressed>[?]")"},
        DecodeCase{"VendorId",
                   0x5,
                   0xF,
                   {0x87, 0x00, 0x09, 0xB0},
                   R"(5F:87:00:09:B0 "AudioSystem to All <Device Vendor ID>[Onkyo]")"},
        DecodeCase{"UnknownVendorId",
                   0x5,
                   0xF,
                   {0x87, 0x12, 0x34, 0xAB},
                   R"(5F:87:12:34:AB "AudioSystem to All <Device Vendor ID>[ID=1234ab]")"},
        DecodeCase{
            "VendorIdCut", 0x5, 0xF, {0x87, 0x00, 0x09}, R"(5F:87:00:09 "AudioSystem to All <Device Vendor ID>[?]")"},
        DecodeCase{"VendorCommandWithId",
                   0x4,
                   0x0,
                   {0xA0, 0x00, 0x80, 0x45, 0x01},
                   R"(40:A0:00:80:45:01 "PlaybackDev1 to TV <Vendor Command With ID>[Panasonic][.]")"},
        DecodeCase{"Undecoded", 0x0, 0x4, {0x1A, 0x01}, R"(04:1A:01 "TV to PlaybackDev1 <Give Deck Status>[.]")"},
        DecodeCase{"RequestShortAudioDescriptor",
                   0x0,
                   0x5,
                   {0xA4, 0x01, 0x02},
                   R"(05:A4:01:02 "TV to AudioSystem <Request Short Audio Descriptor>[LPCM][AC3]")"},
        DecodeCase{
            "RequestShortAudioDescriptorTooMany",
            0x0,
            0x5,
            {0xA4, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06},
            R"(05:A4:01:02:03:04:05:06 "TV to AudioSystem <Request Short Audio Descriptor>[LPCM][AC3][MPEG-1][MP3]")"},
        DecodeCase{"ReportShortAudioDescriptor",
                   0x5,
                   0x0,
                   {0xA3, 0x09, 0x07, 0x07, 0x15, 0x07, 0x50, 0x67, 0x7F, 0x00, 0x3D, 0x06, 0x00},
                   R"(50:A3:09:07:07:15:07:50:67:7F:00:3D:06:00 "AudioSystem to TV <Report Short Audio Descriptor>)"
                   R"([LPCM 2ch 32/44.1/48kHz 16/20/24b][AC3 6ch 32/44.1/48kHz])"
                   R"([MAT/Dolby TrueHD 8ch 32/44.1/48/88.2/96/176.4/192kHz][DTS 6ch 44.1/48kHz]")"}),
    [](const ::testing::TestParamInfo<DecodeCase> &info) { return std::string(info.param.name); });

// The longest line: four descriptors with the longest format name and every rate, between the longest names
TEST(DecodeTest, LongestLineFits) {
  const std::vector<uint8_t> payload{0xA3, 0x67, 0xFF, 0x00, 0x67, 0xFF, 0x00, 0x67,
                                     0xFF, 0x00, 0x67, 0xFF, 0x00, 0xFF, 0xFF};
  const Frame frame(0x1, 0x9, payload);
  char line[Frame::TEXT_SIZE];
  frame.to_text(line);
  const std::string text(line);
  EXPECT_EQ(text.substr(text.size() - 2), "]\"") << text;
  // One under DECODED_TEXT_LENGTH: the longest opcode name is one character longer than this one
  EXPECT_EQ(text.size() - text.find('"') - 2, Frame::DECODED_TEXT_LENGTH - 1) << text;
  EXPECT_LE(text.size(), Frame::TEXT_SIZE - 1);
}

}  // namespace esphome::hdmi_cec::testing
