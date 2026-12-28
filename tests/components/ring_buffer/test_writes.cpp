#ifdef USE_HOST
#include "common.h"
#include <numeric>

// Keep host allocation/logging, and compile the actual ESP32-only implementation
// in this translation unit against the FreeRTOS API double.
#define USE_ESP32
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise production code with the host FreeRTOS double.
#include "esphome/components/ring_buffer/ring_buffer.cpp"

namespace esphome::ring_buffer {
class RingBufferWrites : public ::testing::Test {
 protected:
  void SetUp() override { ringbuf_test::reset(); }
  // A full buffer holding 0, 1, 2, ...
  static std::unique_ptr<RingBuffer> filled(size_t capacity) {
    auto buffer = RingBuffer::create(capacity);
    std::vector<uint8_t> initial(capacity);
    std::iota(initial.begin(), initial.end(), 0);
    EXPECT_EQ(buffer->write_without_replacement(initial.data(), initial.size()), initial.size());
    ringbuf_test::reset();
    return buffer;
  }
  std::unique_ptr<RingBuffer> filled_() { return filled(48); }
};

TEST_F(RingBufferWrites, OversizedFullWriteReachesTheWaitPath) {
  auto buffer = this->filled_();
  const uint8_t data[96]{};
  EXPECT_EQ(buffer->write_without_replacement(data, sizeof(data), 20), 0);
  EXPECT_EQ(ringbuf_test::waits, std::vector<TickType_t>{20});
  // ESP-IDF rejects the whole write without waiting, so the capped send still gets the whole wait
  ASSERT_EQ(ringbuf_test::sends.size(), 2);
  EXPECT_EQ(ringbuf_test::sends[0].length, 96);
  EXPECT_EQ(ringbuf_test::sends[1].length, 48);
  EXPECT_EQ(buffer->available(), 48);
}

TEST_F(RingBufferWrites, ReaderReleaseAllowsOversizedWriterToProgress) {
  auto buffer = this->filled_();
  ringbuf_test::on_wait = [&]() {
    uint8_t output[24];
    EXPECT_EQ(buffer->read(output, sizeof(output)), 24);
  };
  std::vector<uint8_t> data(96);
  std::iota(data.begin(), data.end(), 48);
  EXPECT_EQ(buffer->write_without_replacement(data.data(), data.size(), 20), 24);
  // One wait budget: the write of what fits after the wait does not wait again
  EXPECT_EQ(ringbuf_test::waits, std::vector<TickType_t>{20});
  EXPECT_EQ(ringbuf_test::sends.back().ticks, 0);
  std::vector<uint8_t> output(48), expected(48);
  ASSERT_EQ(buffer->read(output.data(), output.size()), 48);
  std::iota(expected.begin(), expected.end(), 24);
  EXPECT_EQ(output, expected);
}

struct FallbackCase {
  size_t capacity;
  size_t freed;
  size_t length;
  uint8_t alignment;
  size_t written;
  std::vector<size_t> sends;
};

class RingBufferFallback : public RingBufferWrites, public ::testing::WithParamInterface<FallbackCase> {};

TEST_P(RingBufferFallback, SpentWaitWritesWhatFitsInWholeFrames) {
  const auto &param = GetParam();
  auto buffer = filled(param.capacity);
  buffer->set_write_alignment(param.alignment);
  std::vector<uint8_t> discarded(param.freed);
  ASSERT_EQ(buffer->read(discarded.data(), discarded.size()), param.freed);
  ringbuf_test::reset();
  std::vector<uint8_t> data(param.length);
  std::iota(data.begin(), data.end(), 0);
  EXPECT_EQ(buffer->write_without_replacement(data.data(), data.size(), 20), param.written);
  EXPECT_EQ(ringbuf_test::waits, std::vector<TickType_t>{20});
  std::vector<size_t> lengths;
  for (const auto &send : ringbuf_test::sends)
    lengths.push_back(send.length);
  EXPECT_EQ(lengths, param.sends);
  std::vector<uint8_t> output(param.capacity);
  ASSERT_EQ(buffer->read(output.data(), output.size()), param.capacity - param.freed + param.written);
  EXPECT_EQ(std::vector<uint8_t>(output.end() - param.freed, output.end() - param.freed + param.written),
            std::vector<uint8_t>(data.begin(), data.begin() + param.written));
}

INSTANTIATE_TEST_SUITE_P(Writes, RingBufferFallback,
                         ::testing::Values(
                             // A write that fits one send waits in that send, then writes what fits
                             FallbackCase{4096, 1000, 3000, 1, 1000, {3000, 1000}},
                             FallbackCase{4096, 1000, 3000, 6, 996, {3000, 996}},
                             // Byte writers, such as a file reader, get every free byte. A write larger than the
                             // buffer is rejected at once and then sent capped at the capacity.
                             FallbackCase{8, 3, 10, 1, 3, {10, 8, 3}}, FallbackCase{48, 30, 96, 1, 30, {96, 48, 30}},
                             FallbackCase{48, 10, 96, 1, 10, {96, 48, 10}},
                             // Free space that is not whole frames is rounded down
                             FallbackCase{48, 24, 96, 24, 24, {96, 48, 24}},
                             FallbackCase{48, 30, 96, 24, 24, {96, 48, 24}}, FallbackCase{48, 10, 96, 24, 0, {96, 48}},
                             FallbackCase{48, 10, 96, 6, 6, {96, 48, 6}},
                             // 22.05 kHz 24-bit stereo, 100 ms: half the buffer freed is 1102.5 frames of 6 bytes,
                             // the write stops at 1102
                             FallbackCase{13230, 6615, 30000, 6, 6612, {3840, 3840, 2772}},
                             FallbackCase{13230, 6615, 30000, 24, 6600, {3840, 3840, 2760}}));

TEST_F(RingBufferWrites, AtomicOversizedWriteStillFailsWithoutConsumingData) {
  auto buffer = this->filled_();
  const uint8_t data[96]{};
  EXPECT_EQ(buffer->write_without_replacement(data, sizeof(data), 20, false), 0);
  EXPECT_TRUE(ringbuf_test::waits.empty());
  ASSERT_EQ(ringbuf_test::sends.size(), 1);
  EXPECT_EQ(ringbuf_test::sends.front().length, sizeof(data));
  EXPECT_EQ(buffer->available(), 48);
}

TEST_F(RingBufferWrites, NormalWriteKeepsTheFastPath) {
  auto buffer = RingBuffer::create(8);
  const uint8_t data[]{1, 2, 3};
  EXPECT_EQ(buffer->write_without_replacement(data, sizeof(data), 20), sizeof(data));
  EXPECT_EQ(ringbuf_test::free_queries, 0);
  EXPECT_EQ(ringbuf_test::capacity_queries, 0);
  EXPECT_EQ(ringbuf_test::tick_queries, 0);
  EXPECT_TRUE(ringbuf_test::waits.empty());
  ASSERT_EQ(ringbuf_test::sends.size(), 1);
  EXPECT_EQ(ringbuf_test::sends.front().ticks, 20);
}

TEST_F(RingBufferWrites, NonblockingAndEmptyWritesDoNotWait) {
  auto buffer = this->filled_();
  const uint8_t data[96]{};
  EXPECT_EQ(buffer->write_without_replacement(data, sizeof(data), 0), 0);
  EXPECT_EQ(buffer->write_without_replacement(nullptr, 0, 20), 0);
  EXPECT_TRUE(ringbuf_test::waits.empty());
  EXPECT_EQ(buffer->available(), 48);
}

TEST_F(RingBufferWrites, PartialWritesAndWrapPreserveEveryByte) {
  auto buffer = RingBuffer::create(72);
  std::vector<uint8_t> input(512), output;
  for (size_t i = 0; i < input.size(); ++i)
    input[i] = i;
  size_t position = 0;
  for (unsigned attempt = 0; attempt < 64 && (position < input.size() || buffer->available()); ++attempt) {
    position += buffer->write_without_replacement(input.data() + position, input.size() - position, 0);
    uint8_t chunk[30];
    const size_t count = buffer->read(chunk, sizeof(chunk));
    output.insert(output.end(), chunk, chunk + count);
  }
  EXPECT_EQ(output, input);
}

struct ChunkCase {
  size_t capacity;
  size_t length;
  uint8_t alignment;
  size_t written;
  std::vector<size_t> sends;
};

class RingBufferChunks : public RingBufferWrites, public ::testing::WithParamInterface<ChunkCase> {};

TEST_P(RingBufferChunks, LargeWriteIsSentInCappedChunks) {
  const auto &param = GetParam();
  auto buffer = RingBuffer::create(param.capacity);
  buffer->set_write_alignment(param.alignment);
  std::vector<uint8_t> input(param.length);
  for (size_t i = 0; i < input.size(); ++i)
    input[i] = i * 7;
  EXPECT_EQ(buffer->write_without_replacement(input.data(), input.size()), param.written);
  std::vector<size_t> lengths;
  for (const auto &send : ringbuf_test::sends)
    lengths.push_back(send.length);
  EXPECT_EQ(lengths, param.sends);
  std::vector<uint8_t> output(param.written);
  ASSERT_EQ(buffer->read(output.data(), output.size()), param.written);
  EXPECT_EQ(output, std::vector<uint8_t>(input.begin(), input.begin() + param.written));
}

INSTANTIATE_TEST_SUITE_P(Writes, RingBufferChunks,
                         ::testing::Values(ChunkCase{16384, 3840, 1, 3840, {3840}},
                                           ChunkCase{16384, 10000, 1, 10000, {3840, 3840, 2320}},
                                           ChunkCase{16384, 16384, 1, 16384, {3840, 3840, 3840, 3840, 1024}},
                                           // Full after two chunks: the third is cut to the free space, in
                                           // whole frames
                                           ChunkCase{8192, 10000, 1, 8192, {3840, 3840, 2320, 512}},
                                           ChunkCase{8192, 10000, 6, 8190, {3840, 3840, 2320, 510}},
                                           ChunkCase{8192, 10000, 24, 8184, {3840, 3840, 2320, 504}},
                                           // A buffer smaller than the cap sends at most its capacity at a time,
                                           // in whole frames
                                           ChunkCase{8, 20, 1, 8, {20, 8, 8}}, ChunkCase{8, 20, 6, 6, {20, 6, 6}},
                                           // Not even one frame fits: nothing more is written, and the write
                                           // returns
                                           ChunkCase{8, 20, 24, 0, {20}}));

TEST_F(RingBufferWrites, ChunksShareOneWaitBudget) {
  auto buffer = RingBuffer::create(8192);
  std::vector<uint8_t> drained(RingBuffer::MAX_SEND_CHUNK);
  ringbuf_test::on_wait = [&]() {
    ringbuf_test::now += 5;
    EXPECT_EQ(buffer->read(drained.data(), drained.size()), drained.size());
  };
  const std::vector<uint8_t> data(16000);
  EXPECT_EQ(buffer->write_without_replacement(data.data(), data.size(), 20), data.size());
  EXPECT_EQ(ringbuf_test::waits, (std::vector<TickType_t>{20, 15, 10}));
}

struct SpentBudgetCase {
  uint8_t alignment;
  size_t written;
};

class RingBufferSpentBudget : public RingBufferWrites, public ::testing::WithParamInterface<SpentBudgetCase> {};

TEST_P(RingBufferSpentBudget, WritesWhatFits) {
  auto buffer = RingBuffer::create(8192);
  buffer->set_write_alignment(GetParam().alignment);
  std::vector<uint8_t> drained(RingBuffer::MAX_SEND_CHUNK);
  ringbuf_test::on_wait = [&]() {
    ringbuf_test::now += 25;
    EXPECT_EQ(buffer->read(drained.data(), drained.size()), drained.size());
  };
  const std::vector<uint8_t> data(16000);
  // 7680 fit at once; the wait frees 3840 for the third chunk, then the spent budget writes whole frames of the 512
  // free
  EXPECT_EQ(buffer->write_without_replacement(data.data(), data.size(), 20), 7680 + 3840 + GetParam().written);
  EXPECT_EQ(ringbuf_test::waits, std::vector<TickType_t>{20});
  EXPECT_EQ(ringbuf_test::sends.back().ticks, 0);
}

INSTANTIATE_TEST_SUITE_P(Writes, RingBufferSpentBudget,
                         ::testing::Values(SpentBudgetCase{1, 512}, SpentBudgetCase{6, 510}, SpentBudgetCase{24, 504}));
}  // namespace esphome::ring_buffer
#endif  // USE_HOST
