#include <gtest/gtest.h>

#include <cstring>
#include <random>
#include <tuple>
#include <vector>

#include "esphome/core/hal.h"
#include "../fake_stick.h"

namespace esphome::usb_host::testing {

using storage::StorageError;

static std::vector<uint8_t> pattern(size_t size, uint32_t seed) {
  std::minstd_rand random(seed);
  std::vector<uint8_t> data(size);
  for (auto &byte : data)
    byte = random();
  return data;
}

class ScsiDiskShapeTest : public ::testing::TestWithParam<std::tuple<uint16_t, uint32_t>> {};

TEST_P(ScsiDiskShapeTest, ReadsWhatItWrote) {
  const auto [packet_size, block_size] = GetParam();
  FakeStick stick{packet_size, block_size};
  stick.plug_in();
  EXPECT_FALSE(stick.has_media());
  EXPECT_EQ(stick.run_probe(), 0u);
  ASSERT_TRUE(stick.has_media());
  EXPECT_EQ(stick.get_geometry().block_size, block_size);
  EXPECT_EQ(stick.get_geometry().block_count, 1024u);

  // More than one command, and not a whole number of transfers
  const auto data = pattern(300 * block_size, 1);
  std::vector<uint8_t> back(data.size());
  EXPECT_EQ(stick.program(5, 0, data.data(), data.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(memcmp(stick.block(5), data.data(), data.size()), 0);
  EXPECT_EQ(stick.read(5, 0, back.data(), back.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(back, data);
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(stick.syncs, 1);
  EXPECT_EQ(stick.read(1023, 0, back.data(), block_size), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(memcmp(stick.block(1023), back.data(), block_size), 0);
}

INSTANTIATE_TEST_SUITE_P(Shapes, ScsiDiskShapeTest,
                         ::testing::Combine(::testing::Values(8, 64, 512), ::testing::Values(512, 2048, 4096)));

class ScsiDiskFaultTest : public ::testing::TestWithParam<uint8_t> {};

// A single error is recovered from, for a read and for a write
TEST_P(ScsiDiskFaultTest, IsRetried) {
  const auto fault = static_cast<Fault>(GetParam());
  FakeStick stick;
  stick.plug_in();
  stick.run_probe();
  const auto data = pattern(65536, 2);
  std::vector<uint8_t> back(data.size());

  stick.fault = fault;
  // A device that does not answer uses up the time for the retries, and is set up again
  const bool gives_up = fault == Fault::FAULT_NO_ANSWER;
  EXPECT_EQ(stick.read(20, 0, back.data(), back.size()),
            gives_up ? StorageError::STORAGE_ERROR_TIMEOUT : StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(stick.warning, gives_up);
  if (gives_up) {
    EXPECT_EQ(stick.run_probe(), 0u);
  } else {
    EXPECT_EQ(memcmp(stick.block(20), back.data(), back.size()), 0);
  }

  stick.fault = fault;
  if (fault == Fault::FAULT_WRITE_PROTECT) {
    EXPECT_EQ(stick.program(20, 0, data.data(), data.size()), StorageError::STORAGE_ERROR_READ_ONLY);
  } else if (gives_up) {
    EXPECT_EQ(stick.program(20, 0, data.data(), data.size()), StorageError::STORAGE_ERROR_TIMEOUT);
    EXPECT_EQ(stick.run_probe(), 0u);
  }
  EXPECT_EQ(stick.program(20, 0, data.data(), data.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(memcmp(stick.block(20), data.data(), data.size()), 0);
  EXPECT_FALSE(stick.warning);
}

INSTANTIATE_TEST_SUITE_P(Faults, ScsiDiskFaultTest,
                         ::testing::Range<uint8_t>(1, static_cast<uint8_t>(Fault::FAULT_COUNT)));

TEST(ScsiDisk, NeverReportsSuccessForWrongData) {
  FakeStick stick;
  stick.plug_in();
  stick.run_probe();
  // NOLINTNEXTLINE(cert-msc32-c,cert-msc51-cpp,bugprone-random-generator-seed) -- the same run each time
  std::minstd_rand random(3);
  std::vector<uint8_t> back(256 * 512);
  int good = 0;
  for (uint32_t i = 0; i != 4000; i++) {
    if (!stick.has_media())
      ASSERT_EQ(stick.run_probe(), 0u);
    const uint32_t count = 1 + random() % 256;
    const uint32_t first = random() % (stick.block_count - count);
    if (random() % 2 == 0)
      stick.fault = static_cast<Fault>(random() % static_cast<uint8_t>(Fault::FAULT_COUNT));
    if (random() % 2 == 0) {
      const auto data = pattern(count * 512, i);
      if (stick.program(first, 0, data.data(), data.size()) != StorageError::STORAGE_ERROR_NONE)
        continue;
      ASSERT_EQ(memcmp(stick.block(first), data.data(), data.size()), 0) << "write " << i;
    } else {
      if (stick.read(first, 0, back.data(), count * 512) != StorageError::STORAGE_ERROR_NONE)
        continue;
      ASSERT_EQ(memcmp(stick.block(first), back.data(), count * 512), 0) << "read " << i;
    }
    good++;
  }
  EXPECT_GT(good, 3000);
}

TEST(ScsiDisk, GivesUpAfterThreeAttempts) {
  FakeStick stick;
  stick.plug_in();
  stick.run_probe();
  stick.broken = true;
  uint8_t data[512]{};
  EXPECT_EQ(stick.read(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_IO);
  EXPECT_EQ(stick.program(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_IO);
  EXPECT_TRUE(stick.warning);
  EXPECT_TRUE(stick.has_media());
}

TEST(ScsiDisk, LimitsTheTimeWithoutAnAnswer) {
  FakeStick stick;
  stick.plug_in();
  stick.run_probe();
  stick.silent = true;
  uint8_t data[512]{};
  uint32_t start = millis();
  EXPECT_EQ(stick.read(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_TIMEOUT);
  EXPECT_LT(millis() - start, 5500u);
  // The next call does not wait again
  start = millis();
  EXPECT_EQ(stick.read(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NO_MEDIA);
  EXPECT_LT(millis() - start, 100u);
  EXPECT_EQ(stick.media_lost, 1);
  stick.silent = false;
  EXPECT_EQ(stick.run_probe(), 0u);
  EXPECT_EQ(stick.read(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
}

TEST(ScsiDisk, WaitsForADeviceThatStarts) {
  FakeStick stick;
  stick.not_ready = 10;
  stick.attention = true;
  stick.plug_in();
  EXPECT_EQ(stick.run_probe(), 0u);
  EXPECT_TRUE(stick.has_media());
}

TEST(ScsiDisk, AsksLessOftenWithoutAnAnswer) {
  FakeStick stick;
  stick.silent = true;
  stick.plug_in();
  EXPECT_GE(stick.run_probe(1), 3000u);
  EXPECT_GE(stick.run_probe(), 10000u);
  stick.silent = false;
  EXPECT_EQ(stick.run_probe(), 0u);
  EXPECT_TRUE(stick.has_media());

  FakeStick no_capacity;
  no_capacity.silent_capacity = true;
  no_capacity.plug_in();
  EXPECT_GE(no_capacity.run_probe(1), 3000u);
}

TEST(ScsiDisk, RefusesWhatItDoesNotSupport) {
  FakeStick cd_drive;
  cd_drive.type = 5;
  cd_drive.plug_in();
  EXPECT_EQ(cd_drive.run_probe(1), FakeStick::PROBE_NOT_A_DISK);
  EXPECT_FALSE(cd_drive.has_media());

  FakeStick large_blocks{512, 8192, 16};
  large_blocks.plug_in();
  EXPECT_NE(large_blocks.run_probe(), 0u);
  EXPECT_FALSE(large_blocks.has_media());

  FakeStick too_large;
  too_large.last_block_offset = UINT32_MAX - 1023;
  too_large.plug_in();
  EXPECT_NE(too_large.run_probe(), 0u);
  EXPECT_FALSE(too_large.has_media());
}

TEST(ScsiDisk, SyncIsOptional) {
  FakeStick stick;
  stick.has_sync = false;
  stick.plug_in();
  stick.run_probe();
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_NONE);
  EXPECT_FALSE(stick.warning);
}

TEST(ScsiDisk, SyncReportsOtherRefusals) {
  FakeStick stick;
  stick.plug_in();
  stick.run_probe();
  stick.sync_error = 0x21;
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_IO);
  // It is not left out from then on
  stick.sync_error = 0;
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(stick.syncs, 1);
}

// Without the reason, a refused command can mean that there is another card
TEST(ScsiDisk, DoesNotRetryWithoutAReason) {
  FakeStick stick;
  stick.plug_in();
  stick.run_probe();
  stick.sense_length = 8;
  stick.swap_media();
  const auto before = stick.disk;
  uint8_t data[512]{};
  EXPECT_EQ(stick.program(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_IO);
  EXPECT_FALSE(stick.has_media());
  EXPECT_EQ(stick.media_lost, 1);
  EXPECT_EQ(stick.disk, before);
  EXPECT_EQ(stick.run_probe(), 0u);
  EXPECT_TRUE(stick.has_media());
}

TEST(ScsiDisk, ReportsDataThatWasLostLater) {
  FakeStick stick;
  stick.plug_in();
  stick.run_probe();
  uint8_t data[512]{};
  stick.deferred_error = true;
  EXPECT_EQ(stick.program(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_IO);
  stick.deferred_error = true;
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_IO);
  // A read of another file can be the one that gets the error, and the sync still reports it
  EXPECT_EQ(stick.program(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
  stick.deferred_error = true;
  EXPECT_EQ(stick.read(2, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_IO);
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_IO);
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_NONE);
}

// A device that was reset can have dropped writes that it reported as stored
TEST(ScsiDisk, SyncReportsWritesLostInAReset) {
  FakeStick stick;
  stick.plug_in();
  stick.run_probe();
  uint8_t data[512]{};
  EXPECT_EQ(stick.program(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
  stick.was_reset = true;
  EXPECT_EQ(stick.program(2, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_IO);
  // Once
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_NONE);
  // With everything stored before the reset, nothing is lost
  stick.was_reset = true;
  EXPECT_EQ(stick.read(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_NONE);
  // The sync itself can be the first command after the reset
  EXPECT_EQ(stick.program(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
  stick.was_reset = true;
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_IO);
  stick.was_reset = true;
  EXPECT_EQ(stick.read(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_NONE);
}

TEST(ScsiDisk, ReportsLostWritesWithoutASyncCommand) {
  FakeStick stick;
  stick.has_sync = false;
  stick.plug_in();
  stick.run_probe();
  uint8_t data[512]{};
  // The second time, the driver knows that the device does not have the command
  for (int i = 0; i != 2; i++) {
    EXPECT_EQ(stick.program(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
    stick.was_reset = true;
    EXPECT_EQ(stick.program(2, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
    EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_IO);
    EXPECT_EQ(stick.sync(), StorageError::STORAGE_ERROR_NONE);
  }
}

TEST(ScsiDisk, ReportsWriteProtection) {
  FakeStick reader;
  reader.write_protected = true;
  reader.plug_in();
  EXPECT_EQ(reader.run_probe(), 0u);
  EXPECT_TRUE(reader.get_geometry().flags & storage::BLOCK_FLAG_READ_ONLY);
  uint8_t data[512]{};
  EXPECT_EQ(reader.program(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_READ_ONLY);
  EXPECT_EQ(reader.read(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
  // The next card can be written
  reader.write_protected = false;
  reader.attention = true;
  EXPECT_EQ(reader.read(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NO_MEDIA);
  EXPECT_EQ(reader.run_probe(), 0u);
  EXPECT_EQ(reader.get_geometry().flags, storage::BLOCK_FLAG_REMOVABLE);
  EXPECT_EQ(reader.program(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
}

// A locked card that replaces another one just before the driver asks
TEST(ScsiDisk, ReportsWriteProtectionOfASwappedCard) {
  FakeStick reader;
  reader.write_protected = true;
  reader.swap_at_mode_sense = true;
  reader.plug_in();
  EXPECT_EQ(reader.run_probe(1), 0u);
  EXPECT_TRUE(reader.get_geometry().flags & storage::BLOCK_FLAG_READ_ONLY);
  EXPECT_EQ(reader.mode_senses, 1);
}

TEST(ScsiDisk, WorksWithoutTheWriteProtection) {
  uint8_t data[512]{};
  for (const bool silent : {false, true}) {
    FakeStick stick;
    stick.has_mode_sense = false;
    stick.silent_mode_sense = silent;
    stick.plug_in();
    EXPECT_EQ(stick.run_probe(), 0u);
    EXPECT_TRUE(stick.has_media());
    EXPECT_EQ(stick.get_geometry().flags, storage::BLOCK_FLAG_REMOVABLE);
    EXPECT_EQ(stick.program(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NONE);
    stick.swap_media();
    EXPECT_EQ(stick.read(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NO_MEDIA);
    EXPECT_EQ(stick.run_probe(), 0u);
    EXPECT_TRUE(stick.has_media());
  }
}

TEST(ScsiDisk, NoticesAnotherCard) {
  uint8_t data[512]{};
  for (int call = 0; call != 3; call++) {
    FakeStick stick;
    stick.plug_in();
    stick.run_probe();
    const uint16_t generation = stick.get_media_generation();
    stick.swap_media();
    const auto before = stick.disk;
    StorageError result;
    if (call == 0) {
      result = stick.read(1, 0, data, sizeof(data));
    } else if (call == 1) {
      result = stick.program(1, 0, data, sizeof(data));
    } else {
      result = stick.sync();
    }
    EXPECT_EQ(result, StorageError::STORAGE_ERROR_NO_MEDIA);
    // Nothing is written to the new card until its user has seen the change
    EXPECT_EQ(stick.program(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NO_MEDIA);
    EXPECT_EQ(stick.disk, before);
    EXPECT_EQ(stick.media_lost, 1);
    EXPECT_EQ(stick.run_probe(), 0u);
    EXPECT_TRUE(stick.has_media());
    EXPECT_NE(stick.get_media_generation(), generation);
  }
}

TEST(ScsiDisk, WaitsForACard) {
  FakeStick reader;
  reader.has_card = false;
  reader.plug_in();
  EXPECT_NE(reader.run_probe(), 0u);
  EXPECT_FALSE(reader.has_media());
  reader.has_card = true;
  reader.attention = true;
  EXPECT_EQ(reader.run_probe(), 0u);
  EXPECT_TRUE(reader.has_media());
}

TEST(ScsiDisk, AcceptsADeviceThatAlwaysReportsMissingData) {
  FakeStick stick;
  stick.bogus_residue = true;
  stick.plug_in();
  EXPECT_EQ(stick.run_probe(), 0u);
  std::vector<uint8_t> data(4096);
  EXPECT_EQ(stick.read(8, 0, data.data(), data.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(memcmp(stick.block(8), data.data(), data.size()), 0);
}

// A short name filled up to the full length is no reason to trust the rest of the replies less
TEST(ScsiDisk, ChecksMissingDataAfterAPaddedInquiry) {
  FakeStick stick;
  stick.padded_inquiry = true;
  stick.plug_in();
  stick.run_probe();
  std::vector<uint8_t> data(4096);
  stick.fault = Fault::FAULT_PADDED_DATA;
  EXPECT_EQ(stick.read(8, 0, data.data(), data.size()), StorageError::STORAGE_ERROR_NONE);
  EXPECT_EQ(memcmp(stick.block(8), data.data(), data.size()), 0);
}

TEST(ScsiDisk, UnpluggedDevice) {
  FakeStick stick;
  stick.plug_in();
  stick.run_probe();
  uint8_t data[512]{};
  stick.present = false;
  EXPECT_EQ(stick.read(1, 0, data, sizeof(data)), StorageError::STORAGE_ERROR_NO_MEDIA);
  stick.unplug();
  EXPECT_FALSE(stick.has_media());
}

}  // namespace esphome::usb_host::testing
