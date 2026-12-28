#include <gtest/gtest.h>

#include <algorithm>
#include <deque>
#include <vector>

#include "esphome/components/st25r/iso_dep.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::st25r::testing {

using Bytes = std::vector<uint8_t>;

static constexpr uint32_t DEFAULT_WAIT_MS = 309;

static Bytes with_crc(Bytes frame) {
  const uint16_t crc = crc16(frame.data(), frame.size(), 0x6363, 0x8408);
  frame.push_back(crc & 0xFF);
  frame.push_back(crc >> 8);
  return frame;
}

static Bytes damaged(Bytes frame) {
  frame = with_crc(std::move(frame));
  frame.back() ^= 0xFF;
  return frame;
}

static const Bytes SILENCE{};

// Answers each frame with the next queued one
class FakeTag : public IsoDep {
 public:
  using IsoDep::activate_;

  Bytes send(const Bytes &apdu, size_t capacity = 256) {
    Bytes response(capacity);
    response.resize(this->exchange_(apdu, response));
    return response;
  }

  std::deque<Bytes> answers;
  std::vector<Bytes> sent;
  std::vector<uint32_t> timeouts;
  uint32_t answer_time_ms{0};

 protected:
  bool iso_dep_transceive(std::span<const uint8_t> frame, std::span<uint8_t> response, size_t &response_len,
                          uint32_t timeout_ms) override {
    this->sent.emplace_back(frame.begin(), frame.end());
    this->timeouts.push_back(timeout_ms);
    delay(this->answer_time_ms);
    response_len = 0;
    if (this->answers.empty())
      return false;
    const Bytes answer = this->answers.front();
    if (this->answers.size() > 1 || !this->repeat_last)
      this->answers.pop_front();
    response_len = std::min(answer.size(), response.size());
    std::copy_n(answer.begin(), response_len, response.begin());
    return response_len != 0;
  }

 public:
  bool repeat_last{false};
};

class IsoDepTest : public ::testing::Test {
 protected:
  // Frame size 16 leaves 13 bytes for data in each block
  void activate_(const Bytes &ats = {0x02, 0x00}) {
    this->tag_.answers = {with_crc(ats)};
    ASSERT_TRUE(this->tag_.activate_());
    this->tag_.sent.clear();
    this->tag_.timeouts.clear();
  }

  FakeTag tag_;
};

TEST_F(IsoDepTest, CrcMatchesPublishedFrames) {
  EXPECT_EQ(with_crc({0x50, 0x00}), (Bytes{0x50, 0x00, 0x57, 0xCD}));
  EXPECT_EQ(with_crc({0xE0, 0x50}), (Bytes{0xE0, 0x50, 0xBC, 0xA5}));
}

TEST_F(IsoDepTest, ActivationSendsRats) {
  this->tag_.answers = {with_crc({0x05, 0x78, 0x80, 0x70, 0x02})};
  EXPECT_TRUE(this->tag_.activate_());
  EXPECT_EQ(this->tag_.sent, (std::vector<Bytes>{{0xE0, 0x50}}));
}

TEST_F(IsoDepTest, ActivationFailsWithoutGoodAnswer) {
  for (const Bytes &answer : {SILENCE, damaged({0x02, 0x00}), with_crc({0x05, 0x78})}) {
    this->tag_.answers = {answer};
    EXPECT_FALSE(this->tag_.activate_());
  }
}

TEST_F(IsoDepTest, WaitingTimeComesFromAnswerToSelect) {
  // Waiting time exponent 12: 302 us * 2^12 = 1236 ms, rounded up
  this->activate_({0x05, 0x78, 0x80, 0xC0, 0x02});
  this->tag_.answers = {with_crc({0x02, 0x90, 0x00})};
  this->tag_.send({0x00});
  EXPECT_EQ(this->tag_.timeouts, (std::vector<uint32_t>{1237}));
}

TEST_F(IsoDepTest, StartUpGuardTimeIsKept) {
  // Guard time exponent 8: 302 us * 2^8 = 77 ms, rounded up
  this->tag_.answers = {with_crc({0x05, 0x78, 0x80, 0x78, 0x02})};
  const uint32_t start = millis();
  EXPECT_TRUE(this->tag_.activate_());
  EXPECT_EQ(millis() - start, 78u);
}

TEST_F(IsoDepTest, BlockNumberTogglesBetweenExchanges) {
  this->activate_();
  this->tag_.answers = {with_crc({0x02, 0x90, 0x00}), with_crc({0x03, 0x6A, 0x82})};
  EXPECT_EQ(this->tag_.send({0x01}), (Bytes{0x90, 0x00}));
  EXPECT_EQ(this->tag_.send({0x02}), (Bytes{0x6A, 0x82}));
  EXPECT_EQ(this->tag_.sent, (std::vector<Bytes>{{0x02, 0x01}, {0x03, 0x02}}));
}

TEST_F(IsoDepTest, LongCommandIsChained) {
  this->activate_();
  Bytes apdu(30);
  for (size_t i = 0; i < apdu.size(); i++)
    apdu[i] = i;
  this->tag_.answers = {with_crc({0xA2}), with_crc({0xA3}), with_crc({0x02, 0x90, 0x00})};
  EXPECT_EQ(this->tag_.send(apdu), (Bytes{0x90, 0x00}));

  ASSERT_EQ(this->tag_.sent.size(), 3u);
  EXPECT_EQ(this->tag_.sent[0][0], 0x12);
  EXPECT_EQ(this->tag_.sent[1][0], 0x13);
  EXPECT_EQ(this->tag_.sent[2][0], 0x02);
  Bytes joined;
  for (const Bytes &frame : this->tag_.sent)
    joined.insert(joined.end(), frame.begin() + 1, frame.end());
  EXPECT_EQ(joined, apdu);
}

TEST_F(IsoDepTest, ChainedResponseIsJoined) {
  this->activate_();
  this->tag_.answers = {with_crc({0x12, 0x01, 0x02}), with_crc({0x13, 0x03}), with_crc({0x02, 0x90, 0x00})};
  EXPECT_EQ(this->tag_.send({0x01}), (Bytes{0x01, 0x02, 0x03, 0x90, 0x00}));
  EXPECT_EQ(this->tag_.sent, (std::vector<Bytes>{{0x02, 0x01}, {0xA3}, {0xA2}}));
}

TEST_F(IsoDepTest, ResponseThatDoesNotFitFails) {
  this->activate_();
  this->tag_.answers = {with_crc({0x12, 0x01, 0x02}), with_crc({0x03, 0x90, 0x00})};
  EXPECT_TRUE(this->tag_.send({0x01}, 3).empty());
}

TEST_F(IsoDepTest, WaitingTimeExtensionIsGranted) {
  this->activate_();
  this->tag_.answers = {with_crc({0xF2, 0x03}), with_crc({0x02, 0x90, 0x00})};
  EXPECT_EQ(this->tag_.send({0x01}), (Bytes{0x90, 0x00}));
  EXPECT_EQ(this->tag_.sent[1], (Bytes{0xF2, 0x03}));
  EXPECT_EQ(this->tag_.timeouts, (std::vector<uint32_t>{DEFAULT_WAIT_MS, 3 * DEFAULT_WAIT_MS}));
}

TEST_F(IsoDepTest, EndlessWaitingIsCutOffByTime) {
  this->activate_();
  this->tag_.answers = {with_crc({0xF2, 0x01})};
  this->tag_.repeat_last = true;
  this->tag_.answer_time_ms = 40;
  EXPECT_TRUE(this->tag_.send({0x01}).empty());
  EXPECT_EQ(this->tag_.sent.size(), 125u);  // 5000 ms
}

TEST_F(IsoDepTest, DamagedAnswerIsAskedForAgain) {
  this->activate_();
  this->tag_.answers = {damaged({0x02, 0x90, 0x00}), with_crc({0x02, 0x90, 0x00})};
  EXPECT_EQ(this->tag_.send({0x01}), (Bytes{0x90, 0x00}));
  EXPECT_EQ(this->tag_.sent[1], (Bytes{0xB2}));
}

TEST_F(IsoDepTest, DamagedChainedAnswerIsAcknowledgedAgain) {
  this->activate_();
  this->tag_.answers = {with_crc({0x12, 0x01}), damaged({0x03, 0x90, 0x00}), with_crc({0x03, 0x90, 0x00})};
  EXPECT_EQ(this->tag_.send({0x01}), (Bytes{0x01, 0x90, 0x00}));
  EXPECT_EQ(this->tag_.sent, (std::vector<Bytes>{{0x02, 0x01}, {0xA3}, {0xA3}}));
}

TEST_F(IsoDepTest, LostCommandIsSentAgain) {
  this->activate_();
  this->tag_.answers = {SILENCE, with_crc({0xA3}), with_crc({0x02, 0x90, 0x00})};
  EXPECT_EQ(this->tag_.send({0x01}), (Bytes{0x90, 0x00}));
  EXPECT_EQ(this->tag_.sent, (std::vector<Bytes>{{0x02, 0x01}, {0xB2}, {0x02, 0x01}}));
}

TEST_F(IsoDepTest, GivesUpOnTagThatLeft) {
  this->activate_();
  EXPECT_TRUE(this->tag_.send({0x01}).empty());
  EXPECT_EQ(this->tag_.sent.size(), 2u);
}

TEST_F(IsoDepTest, GivesUpAfterRepeatedDamage) {
  this->activate_();
  this->tag_.answers = {damaged({0x02, 0x90, 0x00})};
  this->tag_.repeat_last = true;
  EXPECT_TRUE(this->tag_.send({0x01}).empty());
  EXPECT_EQ(this->tag_.sent.size(), 4u);
}

TEST_F(IsoDepTest, DeselectEndsExchange) {
  this->activate_();
  this->tag_.answers = {with_crc({0xC2})};
  EXPECT_TRUE(this->tag_.send({0x01}).empty());
  EXPECT_EQ(this->tag_.sent.size(), 1u);
}

}  // namespace esphome::st25r::testing
