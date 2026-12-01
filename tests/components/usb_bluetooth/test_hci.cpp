#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <vector>

#include "esphome/components/usb_bluetooth/hci.h"

namespace esphome::usb_bluetooth::testing {

using Result = HciEventAssembler::Result;

namespace {

constexpr size_t MPS = 16;
constexpr uint16_t OP_RESET = 0x0C03;

// An event with this many parameter bytes, counting up
std::vector<uint8_t> make_event(size_t params) {
  std::vector<uint8_t> event{HCI_EVENT_COMMAND_COMPLETE, static_cast<uint8_t>(params)};
  for (size_t i = 0; i < params; i++)
    event.push_back(static_cast<uint8_t>(i));
  return event;
}

// Feed an event in packets of the endpoint's size; the results of all of them
std::vector<Result> feed(HciEventAssembler &assembler, const std::vector<uint8_t> &event, size_t mps = MPS) {
  std::vector<Result> results;
  for (size_t at = 0; at < event.size(); at += mps)
    results.push_back(assembler.add(event.data() + at, std::min(mps, event.size() - at), mps));
  return results;
}

std::vector<uint8_t> assembled(const HciEventAssembler &assembler) {
  return {assembler.data(), assembler.data() + assembler.size()};
}

}  // namespace

TEST(HciEventAssembler, OneShortPacketIsAnEvent) {
  HciEventAssembler assembler;
  const auto event = make_event(4);
  EXPECT_EQ(feed(assembler, event), std::vector<Result>{Result::RESULT_COMPLETE});
  EXPECT_EQ(assembled(assembler), event);
}

TEST(HciEventAssembler, EventOverSeveralPackets) {
  HciEventAssembler assembler;
  const auto event = make_event(38);  // 40 bytes: 16 + 16 + 8
  EXPECT_EQ(feed(assembler, event),
            (std::vector<Result>{Result::RESULT_INCOMPLETE, Result::RESULT_INCOMPLETE, Result::RESULT_COMPLETE}));
  EXPECT_EQ(assembled(assembler), event);
}

TEST(HciEventAssembler, EventOfAWholeNumberOfPacketsNeedsNoShortPacket) {
  HciEventAssembler assembler;
  const auto event = make_event(30);  // 32 bytes
  EXPECT_EQ(feed(assembler, event), (std::vector<Result>{Result::RESULT_INCOMPLETE, Result::RESULT_COMPLETE}));
  EXPECT_EQ(assembled(assembler), event);
}

TEST(HciEventAssembler, LongestEvent) {
  HciEventAssembler assembler;
  const auto event = make_event(255);
  const auto results = feed(assembler, event, 64);
  EXPECT_EQ(results.back(), Result::RESULT_COMPLETE);
  EXPECT_EQ(assembled(assembler), event);
  EXPECT_EQ(assembler.size(), HCI_EVENT_MAX);
}

TEST(HciEventAssembler, OneBytePacketsOfAHeaderOnlyEvent) {
  HciEventAssembler assembler;
  const std::vector<uint8_t> event{HCI_EVENT_COMMAND_COMPLETE, 0};
  EXPECT_EQ(feed(assembler, event, 1), (std::vector<Result>{Result::RESULT_INCOMPLETE, Result::RESULT_COMPLETE}));
  EXPECT_EQ(assembled(assembler), event);
}

TEST(HciEventAssembler, BytesBehindTheEventAreDropped) {
  HciEventAssembler assembler;
  auto packet = make_event(2);
  packet.push_back(0xAA);
  EXPECT_EQ(assembler.add(packet.data(), packet.size(), MPS), Result::RESULT_COMPLETE);
  EXPECT_EQ(assembled(assembler), make_event(2));
}

TEST(HciEventAssembler, ShortPacketEndsABrokenEventAndTheNextOneIsRead) {
  HciEventAssembler assembler;
  auto broken = make_event(38);
  broken.resize(20);  // 16 + 4, of 40
  EXPECT_EQ(feed(assembler, broken), (std::vector<Result>{Result::RESULT_INCOMPLETE, Result::RESULT_BROKEN}));
  EXPECT_EQ(assembler.size(), broken.size());
  const auto event = make_event(4);
  EXPECT_EQ(feed(assembler, event), std::vector<Result>{Result::RESULT_COMPLETE});
  EXPECT_EQ(assembled(assembler), event);
}

TEST(HciEventAssembler, EmptyPacket) {
  HciEventAssembler assembler;
  // Nothing was being read
  EXPECT_EQ(assembler.add(nullptr, 0, MPS), Result::RESULT_INCOMPLETE);
  // An event cut off after a full packet
  const auto event = make_event(30);
  EXPECT_EQ(assembler.add(event.data(), MPS, MPS), Result::RESULT_INCOMPLETE);
  EXPECT_EQ(assembler.add(nullptr, 0, MPS), Result::RESULT_BROKEN);
  EXPECT_EQ(assembler.size(), MPS);
}

TEST(HciEventAssembler, ResetForgetsAPartialEvent) {
  HciEventAssembler assembler;
  const auto first = make_event(30);
  EXPECT_EQ(assembler.add(first.data(), MPS, MPS), Result::RESULT_INCOMPLETE);
  assembler.reset();
  const auto event = make_event(4);
  EXPECT_EQ(feed(assembler, event), std::vector<Result>{Result::RESULT_COMPLETE});
  EXPECT_EQ(assembled(assembler), event);
}

TEST(HciCommandAnswer, CommandComplete) {
  // Command Complete for Reset: 1 packet allowed, status 0
  const uint8_t event[] = {0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00};
  HciCommandAnswer answer;
  ASSERT_TRUE(parse_command_answer(event, sizeof(event), OP_RESET, answer));
  EXPECT_EQ(answer.status, 0);
  EXPECT_EQ(answer.params_len, 0u);
}

TEST(HciCommandAnswer, CommandCompleteWithReturnParameters) {
  const uint8_t event[] = {0x0E, 0x06, 0x01, 0x03, 0x0C, 0x00, 0x11, 0x22};
  HciCommandAnswer answer;
  ASSERT_TRUE(parse_command_answer(event, sizeof(event), OP_RESET, answer));
  ASSERT_EQ(answer.params_len, 2u);
  EXPECT_EQ(answer.params[0], 0x11);
  EXPECT_EQ(answer.params[1], 0x22);
}

TEST(HciCommandAnswer, CommandCompleteWithAnError) {
  const uint8_t event[] = {0x0E, 0x04, 0x01, 0x03, 0x0C, 0x0C};
  HciCommandAnswer answer;
  ASSERT_TRUE(parse_command_answer(event, sizeof(event), OP_RESET, answer));
  EXPECT_EQ(answer.status, 0x0C);
}

TEST(HciCommandAnswer, CommandStatusWithAnErrorRefusesTheCommand) {
  // Command Status: unknown command
  const uint8_t event[] = {0x0F, 0x04, 0x01, 0x01, 0x03, 0x0C};
  HciCommandAnswer answer;
  ASSERT_TRUE(parse_command_answer(event, sizeof(event), OP_RESET, answer));
  EXPECT_EQ(answer.status, 0x01);
  EXPECT_EQ(answer.params_len, 0u);
}

TEST(HciCommandAnswer, CommandStatusWithoutAnErrorIsNotTheAnswer) {
  const uint8_t event[] = {0x0F, 0x04, 0x00, 0x01, 0x03, 0x0C};
  HciCommandAnswer answer;
  EXPECT_FALSE(parse_command_answer(event, sizeof(event), OP_RESET, answer));
}

TEST(HciCommandAnswer, OtherOpcodes) {
  const uint8_t complete[] = {0x0E, 0x04, 0x01, 0x01, 0x10, 0x00};
  const uint8_t refused[] = {0x0F, 0x04, 0x01, 0x01, 0x01, 0x10};
  HciCommandAnswer answer;
  EXPECT_FALSE(parse_command_answer(complete, sizeof(complete), OP_RESET, answer));
  EXPECT_FALSE(parse_command_answer(refused, sizeof(refused), OP_RESET, answer));
}

TEST(HciCommandAnswer, NothingPending) {
  // The "no operation" Command Complete some controllers send after power up
  const uint8_t event[] = {0x0E, 0x04, 0x01, 0x00, 0x00, 0x00};
  HciCommandAnswer answer;
  EXPECT_FALSE(parse_command_answer(event, sizeof(event), 0, answer));
}

TEST(HciCommandAnswer, TooShortAndOtherEvents) {
  const uint8_t short_event[] = {0x0E, 0x03, 0x01, 0x03, 0x0C};
  const uint8_t other_event[] = {0xFF, 0x04, 0x01, 0x03, 0x0C, 0x00};
  HciCommandAnswer answer;
  EXPECT_FALSE(parse_command_answer(short_event, sizeof(short_event), OP_RESET, answer));
  EXPECT_FALSE(parse_command_answer(other_event, sizeof(other_event), OP_RESET, answer));
}

TEST(HciVersion, ParsesTheReturnParameters) {
  // HCI 5.1, revision 0x000B, LMP 5.1, Realtek, LMP subversion 0x8761
  const uint8_t params[] = {0x0A, 0x0B, 0x00, 0x0A, 0x5D, 0x00, 0x61, 0x87};
  HciVersion version;
  ASSERT_TRUE(parse_local_version(params, sizeof(params), version));
  EXPECT_EQ(version.hci_version, 0x0A);
  EXPECT_EQ(version.hci_revision, 0x000B);
  EXPECT_EQ(version.manufacturer, HCI_MANUFACTURER_REALTEK);
  EXPECT_EQ(version.lmp_subversion, 0x8761);
}

TEST(HciVersion, RefusesShortParameters) {
  const uint8_t params[7]{};
  HciVersion version;
  EXPECT_FALSE(parse_local_version(params, sizeof(params), version));
}

TEST(HciCommandCredits, CommandComplete) {
  const uint8_t event[] = {0x0E, 0x04, 0x00, 0x03, 0x0C, 0x00};
  uint8_t credits = 0xFF;
  ASSERT_TRUE(parse_command_credits(event, sizeof(event), credits));
  EXPECT_EQ(credits, 0);
}

TEST(HciCommandCredits, CommandCompleteWithoutAnOpcode) {
  // Only says that the controller takes commands again: code, length, number of packets, opcode 0
  const uint8_t event[] = {0x0E, 0x03, 0x01, 0x00, 0x00};
  uint8_t credits = 0;
  ASSERT_TRUE(parse_command_credits(event, sizeof(event), credits));
  EXPECT_EQ(credits, 1);
}

TEST(HciCommandCredits, CommandStatus) {
  const uint8_t event[] = {0x0F, 0x04, 0x00, 0x02, 0x03, 0x0C};
  uint8_t credits = 0;
  ASSERT_TRUE(parse_command_credits(event, sizeof(event), credits));
  EXPECT_EQ(credits, 2);
}

TEST(HciCommandCredits, TooShortAndOtherEvents) {
  const uint8_t short_complete[] = {0x0E, 0x00};
  const uint8_t short_status[] = {0x0F, 0x01, 0x00};
  const uint8_t other_event[] = {0xFF, 0x04, 0x01, 0x03, 0x0C, 0x00};
  uint8_t credits = 7;
  EXPECT_FALSE(parse_command_credits(short_complete, sizeof(short_complete), credits));
  EXPECT_FALSE(parse_command_credits(short_status, sizeof(short_status), credits));
  EXPECT_FALSE(parse_command_credits(other_event, sizeof(other_event), credits));
  EXPECT_EQ(credits, 7);
}

}  // namespace esphome::usb_bluetooth::testing
