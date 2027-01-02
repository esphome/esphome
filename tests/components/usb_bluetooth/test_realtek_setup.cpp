#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "esphome/components/usb_bluetooth/realtek_setup.h"

namespace esphome::usb_bluetooth::testing {

using Result = VendorSetup::Result;

namespace {

constexpr uint16_t OP_DOWNLOAD = 0xFC20;
constexpr uint16_t OP_READ_ROM_VERSION = 0xFC6D;
constexpr size_t FRAGMENT = 252;
constexpr uint16_t ROM_LMP = 0x8761;

const HciVersion ROM_VERSION{0x0A, 0x000B, HCI_MANUFACTURER_REALTEK, ROM_LMP};

struct Command {
  uint16_t opcode;
  std::vector<uint8_t> params;
};

class FakeSender final : public HciCommandSender {
 public:
  void send_vendor_command(uint16_t opcode, const uint8_t *params, size_t len) override {
    this->commands.push_back({opcode, {params, params + len}});
  }
  std::vector<Command> commands;
};

// A RealtekSetup with one image of this size, for ROM version 1
struct Fixture {
  explicit Fixture(size_t size, uint16_t hci_revision = 0) : data(size), setup(hci_revision) {
    for (size_t i = 0; i < size; i++)
      this->data[i] = static_cast<uint8_t>(i * 7);
    this->setup.set_firmware_storage({reinterpret_cast<RealtekSetup::Image *>(this->storage), 1});
    this->setup.add_firmware(ROM_LMP, 1, this->data.data(), size);
  }

  // The answer to Read ROM Version
  Result rom_version(uint8_t version) { return this->setup.on_command_complete(this->sender, &version, 1); }

  // Acknowledge every fragment; the result after the last one
  Result download() {
    Result result = Result::RESULT_PENDING;
    while (result == Result::RESULT_PENDING) {
      const uint8_t index = this->sender.commands.back().params[0];
      result = this->setup.on_command_complete(this->sender, &index, 1);
    }
    return result;
  }

  // The bytes of all download fragments, and their index bytes
  std::vector<uint8_t> downloaded() const {
    std::vector<uint8_t> out;
    for (const auto &command : this->sender.commands) {
      if (command.opcode == OP_DOWNLOAD)
        out.insert(out.end(), command.params.begin() + 1, command.params.end());
    }
    return out;
  }
  std::vector<uint8_t> indexes() const {
    std::vector<uint8_t> out;
    for (const auto &command : this->sender.commands) {
      if (command.opcode == OP_DOWNLOAD)
        out.push_back(command.params[0]);
    }
    return out;
  }

  std::vector<uint8_t> data;
  alignas(RealtekSetup::Image) unsigned char storage[sizeof(RealtekSetup::Image)]{};
  RealtekSetup setup;
  FakeSender sender;
};

}  // namespace

TEST(RealtekSetup, ReadsTheRomVersionFirst) {
  Fixture f(100);
  EXPECT_EQ(f.setup.start(f.sender, ROM_VERSION), Result::RESULT_PENDING);
  ASSERT_EQ(f.sender.commands.size(), 1u);
  EXPECT_EQ(f.sender.commands[0].opcode, OP_READ_ROM_VERSION);
  EXPECT_TRUE(f.sender.commands[0].params.empty());
}

TEST(RealtekSetup, SkipsOtherManufacturers) {
  Fixture f(100);
  HciVersion version = ROM_VERSION;
  version.manufacturer = 10;
  EXPECT_EQ(f.setup.start(f.sender, version), Result::RESULT_SKIPPED);
  EXPECT_TRUE(f.sender.commands.empty());
}

TEST(RealtekSetup, SkipsTheRomOfAnotherChip) {
  // Firmware for another chip
  Fixture f(100);
  HciVersion version = ROM_VERSION;
  version.lmp_subversion = 0x8822;
  EXPECT_EQ(f.setup.start(f.sender, version), Result::RESULT_SKIPPED);
  EXPECT_TRUE(f.sender.commands.empty());
}

TEST(RealtekSetup, SkipsAControllerThatRunsFirmware) {
  // A controller that kept power across a restart reports the subversion of its firmware
  Fixture f(100);
  HciVersion version = ROM_VERSION;
  version.lmp_subversion = 0xDFC6;
  EXPECT_EQ(f.setup.start(f.sender, version), Result::RESULT_SKIPPED);
  EXPECT_TRUE(f.sender.commands.empty());
}

TEST(RealtekSetup, SkipsAnotherChipOfTheFamily) {
  // RTL8761B firmware (HCI revision 0x000B) on an RTL8761A, which has the same LMP subversion
  Fixture f(100, 0x000B);
  HciVersion version = ROM_VERSION;
  version.hci_revision = 0x000A;
  EXPECT_EQ(f.setup.start(f.sender, version), Result::RESULT_SKIPPED);
  EXPECT_TRUE(f.sender.commands.empty());
}

TEST(RealtekSetup, DownloadsWhenTheHciRevisionMatches) {
  Fixture f(100, 0x000B);
  EXPECT_EQ(f.setup.start(f.sender, ROM_VERSION), Result::RESULT_PENDING);
  ASSERT_EQ(f.sender.commands.size(), 1u);
  EXPECT_EQ(f.sender.commands[0].opcode, OP_READ_ROM_VERSION);
}

TEST(RealtekSetup, FailsWithoutAPatchForTheRomVersion) {
  Fixture f(100);
  f.setup.start(f.sender, ROM_VERSION);
  EXPECT_EQ(f.rom_version(2), Result::RESULT_FAILED);
  EXPECT_EQ(f.sender.commands.size(), 1u);
}

TEST(RealtekSetup, FailsOnAnEmptyAnswer) {
  Fixture f(100);
  f.setup.start(f.sender, ROM_VERSION);
  EXPECT_EQ(f.setup.on_command_complete(f.sender, nullptr, 0), Result::RESULT_FAILED);
}

class RealtekDownload : public ::testing::TestWithParam<size_t> {};

TEST_P(RealtekDownload, SendsTheImageInFragments) {
  const size_t size = GetParam();
  Fixture f(size);
  f.setup.start(f.sender, ROM_VERSION);
  ASSERT_EQ(f.rom_version(1), Result::RESULT_PENDING);
  EXPECT_EQ(f.download(), Result::RESULT_DONE);
  EXPECT_EQ(f.downloaded(), f.data);
  const auto indexes = f.indexes();
  // An image of a whole number of fragments ends with an empty one that carries the last flag
  ASSERT_EQ(indexes.size(), size / FRAGMENT + 1);
  for (size_t i = 0; i < indexes.size(); i++)
    EXPECT_EQ((indexes[i] & 0x80) != 0, i + 1 == indexes.size()) << "fragment " << i;
  for (const auto &command : f.sender.commands)
    EXPECT_LE(command.params.size(), 1 + FRAGMENT);
}

INSTANTIATE_TEST_SUITE_P(Sizes, RealtekDownload,
                         ::testing::Values(1, FRAGMENT - 1, FRAGMENT, FRAGMENT + 1, 3 * FRAGMENT, 300 * FRAGMENT + 5));

TEST(RealtekSetup, FragmentIndexWrapsToOne) {
  Fixture f(300 * FRAGMENT);
  f.setup.start(f.sender, ROM_VERSION);
  f.rom_version(1);
  ASSERT_EQ(f.download(), Result::RESULT_DONE);
  const auto indexes = f.indexes();
  EXPECT_EQ(indexes[0], 0);
  EXPECT_EQ(indexes[0x7F], 0x7F);
  EXPECT_EQ(indexes[0x80], 1);
  EXPECT_EQ(indexes[0x80 + 0x7E], 0x7F);
  EXPECT_EQ(indexes[0x80 + 0x7F], 1);
}

TEST(RealtekSetup, FailsOnAWrongAcknowledgement) {
  Fixture f(3 * FRAGMENT);
  f.setup.start(f.sender, ROM_VERSION);
  f.rom_version(1);
  const uint8_t wrong = 5;
  EXPECT_EQ(f.setup.on_command_complete(f.sender, &wrong, 1), Result::RESULT_FAILED);
  // Read ROM version and the first fragment
  EXPECT_EQ(f.sender.commands.size(), 2u);
}

TEST(RealtekSetup, StartsOverAfterAnAbandonedDownload) {
  Fixture f(3 * FRAGMENT);
  f.setup.start(f.sender, ROM_VERSION);
  f.rom_version(1);
  // The controller was unplugged here and plugged in again
  f.sender.commands.clear();
  EXPECT_EQ(f.setup.start(f.sender, ROM_VERSION), Result::RESULT_PENDING);
  ASSERT_EQ(f.rom_version(1), Result::RESULT_PENDING);
  EXPECT_EQ(f.indexes(), std::vector<uint8_t>{0});
  EXPECT_EQ(f.download(), Result::RESULT_DONE);
  EXPECT_EQ(f.downloaded(), f.data);
}

}  // namespace esphome::usb_bluetooth::testing
