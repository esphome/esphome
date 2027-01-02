#ifdef USE_HOST
#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "esphome/core/helpers.h"

#ifndef USE_TFLITE_MODEL_FILESYSTEM
#define USE_TFLITE_MODEL_FILESYSTEM
#endif
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise the production reader on the host.
#include "esphome/components/tflite_model_loader/file_model.cpp"

namespace esphome::tflite_model_loader::testing {

static std::string write_file(const std::vector<uint8_t> &bytes) {
  std::string path = std::string(::testing::TempDir()) + "tflite_file_model_test.bin";
  FILE *file = fopen(path.c_str(), "wb");
  EXPECT_NE(file, nullptr);
  if (!bytes.empty())
    fwrite(bytes.data(), 1, bytes.size(), file);
  fclose(file);
  return path;
}

TEST(FileModelTest, ReadsAnAlignedCopyOfTheFile) {
  std::vector<uint8_t> bytes(1000);
  for (size_t i = 0; i < bytes.size(); i++)
    bytes[i] = static_cast<uint8_t>(i * 7);
  const std::string path = write_file(bytes);
  FileModel model;
  ASSERT_TRUE(model.read(path.c_str(), bytes.size()));
  ASSERT_NE(model.data(), nullptr);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(model.data()) % 16, 0u);
  EXPECT_EQ(memcmp(model.data(), bytes.data(), bytes.size()), 0);
  model.reset();
  EXPECT_EQ(model.data(), nullptr);
  remove(path.c_str());
}

TEST(FileModelTest, RejectsAFileOfAnotherSize) {
  const std::string path = write_file(std::vector<uint8_t>(100, 1));
  FileModel model;
  EXPECT_FALSE(model.read(path.c_str(), 99));
  EXPECT_FALSE(model.read(path.c_str(), 101));
  EXPECT_EQ(model.data(), nullptr);
  remove(path.c_str());
}

TEST(FileModelTest, FailsOnAMissingFileAndDropsAnEarlierModel) {
  const std::string path = write_file(std::vector<uint8_t>(64, 2));
  FileModel model;
  ASSERT_TRUE(model.read(path.c_str(), 64));
  remove(path.c_str());
  EXPECT_FALSE(model.read(path.c_str(), 64));
  EXPECT_EQ(model.data(), nullptr);
}

TEST(FileModelTest, ReadsAFileLargerThanOneChunkIntact) {
  std::vector<uint8_t> bytes(3 * 16 * 1024 + 123);  // not a multiple of the chunk size
  for (size_t i = 0; i < bytes.size(); i++)
    bytes[i] = static_cast<uint8_t>(i * 31 + (i >> 8));
  const std::string path = write_file(bytes);
  FileModel model;
  ASSERT_TRUE(model.read(path.c_str(), bytes.size()));
  ASSERT_NE(model.data(), nullptr);
  EXPECT_EQ(memcmp(model.data(), bytes.data(), bytes.size()), 0);
}

}  // namespace esphome::tflite_model_loader::testing
#endif  // USE_HOST
