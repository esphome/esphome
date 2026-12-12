#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "esphome/components/nor_flash/nor_flash.h"
#include "fake_chip.h"

namespace esphome::nor_flash::testing {

using storage::StorageError;

static constexpr uint32_t SECTOR = 4096;

// Talks to a FakeChip instead of a real bus.
class TestNorFlash : public NorFlash {
 public:
  explicit TestNorFlash(FakeChip *chip) : chip_(chip) { this->set_cs_pin(&this->cs); }

  void spi_setup() override { this->delegate_ = this->chip_; }
  void spi_teardown() override {}

  FakePin cs;

 protected:
  FakeChip *chip_;
};

static std::vector<uint8_t> pattern(size_t len, uint8_t seed) {
  std::vector<uint8_t> buf(len);
  for (size_t i = 0; i != len; i++)
    buf[i] = static_cast<uint8_t>(seed + i * 13);
  return buf;
}

TEST(NorFlash, StartsFromPowerDownAndSizesFromJedecId) {
  FakeChip chip(23);
  TestNorFlash flash(&chip);
  flash.setup();
  ASSERT_FALSE(flash.is_failed());
  EXPECT_FALSE(chip.powered_down);
  EXPECT_EQ(chip.commands.front(), 0xAB);
  EXPECT_EQ(flash.get_capacity(), 8u * 1024 * 1024);
  EXPECT_EQ(flash.get_geometry().block_size, SECTOR);
  EXPECT_EQ(flash.get_geometry().block_count, 2048u);
  EXPECT_TRUE(flash.get_geometry().flags & storage::BLOCK_FLAG_NEEDS_ERASE);
}

TEST(NorFlash, FailsWithoutChip) {
  FakeChip chip;
  chip.present = false;
  TestNorFlash flash(&chip);
  flash.setup();
  EXPECT_TRUE(flash.is_failed());
  EXPECT_FALSE(flash.has_media());
}

TEST(NorFlash, FailsOnImplausibleSize) {
  FakeChip chip;
  chip.jedec_id[2] = 0x40;
  TestNorFlash flash(&chip);
  flash.setup();
  EXPECT_TRUE(flash.is_failed());
}

TEST(NorFlash, UsesOnlyFirst16MiB) {
  FakeChip chip(25);
  TestNorFlash flash(&chip);
  flash.setup();
  ASSERT_FALSE(flash.is_failed());
  EXPECT_EQ(flash.get_capacity(), 16u * 1024 * 1024);
}

TEST(NorFlash, WaitsForChipStillBusyAtBoot) {
  FakeChip chip;
  chip.powered_down = false;
  chip.start_busy(20);
  TestNorFlash flash(&chip);
  flash.setup();
  ASSERT_FALSE(flash.is_failed());
  EXPECT_EQ(flash.get_capacity(), 1u << 20);
}

TEST(NorFlash, ProtectedChipIsReadOnly) {
  FakeChip chip;
  chip.status_bits = 0x1C;
  TestNorFlash flash(&chip);
  flash.setup();
  ASSERT_FALSE(flash.is_failed());
  EXPECT_TRUE(flash.get_geometry().flags & storage::BLOCK_FLAG_READ_ONLY);
  const uint8_t byte = 0x55;
  EXPECT_EQ(flash.program(0, 0, &byte, 1), StorageError::STORAGE_ERROR_READ_ONLY);
  EXPECT_EQ(flash.erase(0, 1), StorageError::STORAGE_ERROR_READ_ONLY);
}

TEST(NorFlash, UnprotectedChipIsWritable) {
  FakeChip chip;
  // Bit 6 is outside the block protect bits of most chips
  chip.status_bits = 0x40;
  TestNorFlash flash(&chip);
  flash.setup();
  EXPECT_FALSE(flash.get_geometry().flags & storage::BLOCK_FLAG_READ_ONLY);
}

TEST(NorFlash, SplitsLongReads) {
  FakeChip chip;
  const auto expected = pattern(10000, 5);
  std::copy(expected.begin(), expected.end(), chip.data.begin() + 100);
  TestNorFlash flash(&chip);
  flash.setup();
  std::vector<uint8_t> buf(expected.size());
  ASSERT_EQ(flash.read(0, 100, buf.data(), buf.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(buf, expected);
  EXPECT_EQ(std::count(chip.commands.begin(), chip.commands.end(), 0x0B), 3);
}

TEST(NorFlash, DrivesWriteProtectAndHoldHigh) {
  FakeChip chip;
  TestNorFlash flash(&chip);
  FakePin wp, hold;
  flash.set_wp_pin(&wp);
  flash.set_hold_pin(&hold);
  flash.setup();
  EXPECT_TRUE(wp.level);
  EXPECT_TRUE(hold.level);
}

TEST(NorFlash, ReadsAtOffset) {
  FakeChip chip;
  const auto expected = pattern(100, 7);
  std::copy(expected.begin(), expected.end(), chip.data.begin() + 3 * SECTOR + 10);
  TestNorFlash flash(&chip);
  flash.setup();
  std::vector<uint8_t> buf(expected.size());
  ASSERT_EQ(flash.read(3, 10, buf.data(), buf.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(buf, expected);
}

TEST(NorFlash, ProgramSplitsAtPageBoundaries) {
  FakeChip chip;
  TestNorFlash flash(&chip);
  flash.setup();
  const auto data = pattern(600, 3);
  ASSERT_EQ(flash.program(5, 200, data.data(), data.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(chip.wrapped_programs, 0u);
  EXPECT_EQ(std::count(chip.commands.begin(), chip.commands.end(), 0x02), 4);
  EXPECT_TRUE(std::equal(data.begin(), data.end(), chip.data.begin() + 5 * SECTOR + 200));
  // The bytes around the write are left erased
  EXPECT_EQ(chip.data[5 * SECTOR + 199], 0xFF);
  EXPECT_EQ(chip.data[5 * SECTOR + 800], 0xFF);
}

TEST(NorFlash, WaitsForEachWriteToFinish) {
  FakeChip chip;
  chip.busy_polls = 50;
  TestNorFlash flash(&chip);
  flash.setup();
  const auto data = pattern(SECTOR, 1);
  ASSERT_EQ(flash.erase(1, 2), StorageError::STORAGE_ERROR_NONE);
  ASSERT_EQ(flash.program(1, 0, data.data(), data.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(chip.busy_violations, 0u);
  EXPECT_EQ(chip.unlatched_writes, 0u);
  EXPECT_TRUE(std::equal(data.begin(), data.end(), chip.data.begin() + SECTOR));
}

TEST(NorFlash, EraseSetsOnlyTheGivenBlocks) {
  FakeChip chip;
  std::fill(chip.data.begin(), chip.data.end(), 0x00);
  TestNorFlash flash(&chip);
  flash.setup();
  ASSERT_EQ(flash.erase(2, 3), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(std::count(chip.data.begin(), chip.data.end(), 0xFF), static_cast<std::ptrdiff_t>(3 * SECTOR));
  EXPECT_TRUE(
      std::all_of(chip.data.begin() + 2 * SECTOR, chip.data.begin() + 5 * SECTOR, [](uint8_t b) { return b == 0xFF; }));
}

TEST(NorFlash, ReadsBackWhatWasProgrammed) {
  FakeChip chip;
  TestNorFlash flash(&chip);
  flash.setup();
  const auto data = pattern(300, 9);
  ASSERT_EQ(flash.program(255, 3000, data.data(), data.size()), StorageError::STORAGE_ERROR_NONE);
  std::vector<uint8_t> buf(data.size());
  ASSERT_EQ(flash.read(255, 3000, buf.data(), buf.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(buf, data);
}

TEST(NorFlash, ProgramReturnsWhileLastPageRuns) {
  FakeChip chip;
  chip.busy_polls = 5;
  TestNorFlash flash(&chip);
  flash.setup();
  const auto data = pattern(300, 4);
  ASSERT_EQ(flash.program(2, 0, data.data(), data.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_TRUE(chip.busy());
  std::vector<uint8_t> buf(data.size());
  ASSERT_EQ(flash.read(2, 0, buf.data(), buf.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(buf, data);
  EXPECT_EQ(chip.busy_violations, 0u);
}

TEST(NorFlash, EraseReturnsWhileLastSectorRuns) {
  FakeChip chip;
  chip.busy_polls = 5;
  TestNorFlash flash(&chip);
  flash.setup();
  ASSERT_EQ(flash.erase(0, 3), StorageError::STORAGE_ERROR_NONE);
  EXPECT_TRUE(chip.busy());
  ASSERT_EQ(flash.erase(3, 1), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(chip.busy_violations, 0u);
}

TEST(NorFlash, SyncWaitsForLastWrite) {
  FakeChip chip;
  chip.busy_polls = 5;
  TestNorFlash flash(&chip);
  flash.setup();
  const uint8_t byte = 0x55;
  ASSERT_EQ(flash.program(0, 0, &byte, 1), StorageError::STORAGE_ERROR_NONE);
  ASSERT_TRUE(chip.busy());
  ASSERT_EQ(flash.sync(), StorageError::STORAGE_ERROR_NONE);
  EXPECT_FALSE(chip.busy());
}

TEST(NorFlash, ProgramTimesOutOnStuckChip) {
  FakeChip chip;
  TestNorFlash flash(&chip);
  flash.setup();
  chip.stuck_busy = true;
  const auto data = pattern(2 * 256, 2);
  EXPECT_EQ(flash.program(0, 0, data.data(), data.size()), StorageError::STORAGE_ERROR_TIMEOUT);
  EXPECT_EQ(std::count(chip.commands.begin(), chip.commands.end(), 0x02), 1);
}

TEST(NorFlash, NextCallReportsTimeoutOfLastWrite) {
  FakeChip chip;
  // Busy for longer than the timeout
  chip.busy_polls = UINT32_MAX;
  TestNorFlash flash(&chip);
  flash.setup();
  const uint8_t byte = 0x55;
  ASSERT_EQ(flash.program(0, 0, &byte, 1), StorageError::STORAGE_ERROR_NONE);
  uint8_t buf;
  EXPECT_EQ(flash.read(0, 0, &buf, 1), StorageError::STORAGE_ERROR_TIMEOUT);
  // Still reported, without waiting again or sending the chip a command
  EXPECT_EQ(flash.sync(), StorageError::STORAGE_ERROR_TIMEOUT);
  EXPECT_EQ(chip.busy_violations, 0u);
  // A chip that recovers is used again
  chip.finish_write();
  EXPECT_EQ(flash.read(0, 0, &buf, 1), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(buf, byte);
}

TEST(NorFlash, ShutdownWaitsForLastWrite) {
  FakeChip chip;
  chip.busy_polls = 5;
  TestNorFlash flash(&chip);
  flash.setup();
  ASSERT_EQ(flash.erase(0, 1), StorageError::STORAGE_ERROR_NONE);
  flash.on_shutdown();
  EXPECT_TRUE(chip.powered_down);
  EXPECT_EQ(chip.busy_violations, 0u);
}

TEST(NorFlash, PowersDownAtShutdown) {
  FakeChip chip;
  TestNorFlash flash(&chip);
  flash.setup();
  flash.on_shutdown();
  EXPECT_TRUE(chip.powered_down);
}

TEST(NorFlashPartition, MapsBlocksIntoItsRange) {
  FakeChip chip;
  TestNorFlash flash(&chip);
  NorFlashPartition part(&flash, 2, 3);
  flash.register_partition(&part);
  flash.setup();
  ASSERT_TRUE(part.has_media());
  EXPECT_EQ(part.get_geometry().block_size, SECTOR);
  EXPECT_EQ(part.get_geometry().block_count, 3u);
  EXPECT_TRUE(part.get_geometry().flags & storage::BLOCK_FLAG_NEEDS_ERASE);

  const auto expected = pattern(300, 3);
  ASSERT_EQ(part.erase(1, 1), StorageError::STORAGE_ERROR_NONE);
  ASSERT_EQ(part.program(1, 10, expected.data(), expected.size()), StorageError::STORAGE_ERROR_NONE);
  ASSERT_EQ(part.sync(), StorageError::STORAGE_ERROR_NONE);
  EXPECT_TRUE(std::equal(expected.begin(), expected.end(), chip.data.begin() + 3 * SECTOR + 10));
  std::vector<uint8_t> buf(expected.size());
  ASSERT_EQ(part.read(1, 10, buf.data(), buf.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(buf, expected);
}

TEST(NorFlashPartition, RefusesAccessOutsideItsRange) {
  FakeChip chip;
  TestNorFlash flash(&chip);
  NorFlashPartition part(&flash, 2, 3);
  flash.register_partition(&part);
  flash.setup();
  uint8_t byte = 0;
  EXPECT_EQ(part.read(3, 0, &byte, 1), StorageError::STORAGE_ERROR_INVALID);
  EXPECT_EQ(part.read(2, SECTOR - 1, &byte, 2), StorageError::STORAGE_ERROR_INVALID);
  EXPECT_EQ(part.erase(2, 2), StorageError::STORAGE_ERROR_INVALID);
  EXPECT_EQ(std::count(chip.commands.begin(), chip.commands.end(), 0x20), 0);
}

TEST(NorFlashPartition, RunsToTheEndWithoutSize) {
  FakeChip chip;
  TestNorFlash flash(&chip);
  NorFlashPartition first(&flash, 0, 16);
  NorFlashPartition rest(&flash, 16, 0);
  flash.register_partition(&first);
  flash.register_partition(&rest);
  flash.setup();
  EXPECT_EQ(first.get_geometry().block_count, 16u);
  EXPECT_EQ(rest.get_geometry().block_count, 256u - 16);
}

TEST(NorFlashPartition, HasNoMediaWhenItDoesNotFit) {
  FakeChip chip;
  TestNorFlash flash(&chip);
  NorFlashPartition past_end(&flash, 200, 100);
  NorFlashPartition after_end(&flash, 256, 0);
  flash.register_partition(&past_end);
  flash.register_partition(&after_end);
  flash.setup();
  ASSERT_FALSE(flash.is_failed());
  EXPECT_FALSE(past_end.has_media());
  EXPECT_FALSE(after_end.has_media());
  uint8_t byte = 0;
  EXPECT_EQ(past_end.read(0, 0, &byte, 1), StorageError::STORAGE_ERROR_NO_MEDIA);
}

TEST(NorFlashPartition, HasNoMediaWithoutChip) {
  FakeChip chip;
  chip.present = false;
  TestNorFlash flash(&chip);
  NorFlashPartition part(&flash, 0, 1);
  flash.register_partition(&part);
  flash.setup();
  EXPECT_FALSE(part.has_media());
}

TEST(NorFlashPartition, IsReadOnlyOnProtectedChip) {
  FakeChip chip;
  chip.status_bits = 0x1C;
  TestNorFlash flash(&chip);
  NorFlashPartition part(&flash, 1, 1);
  flash.register_partition(&part);
  flash.setup();
  EXPECT_TRUE(part.get_geometry().flags & storage::BLOCK_FLAG_READ_ONLY);
  const uint8_t byte = 0x55;
  EXPECT_EQ(part.program(0, 0, &byte, 1), StorageError::STORAGE_ERROR_READ_ONLY);
}

}  // namespace esphome::nor_flash::testing
