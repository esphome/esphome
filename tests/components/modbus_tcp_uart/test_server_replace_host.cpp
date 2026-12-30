#include <algorithm>
#include <vector>

#include "common.h"

#ifdef USE_HOST

namespace esphome::modbus_tcp_uart::testing {
namespace {

const uint8_t PDU[] = {0x03, 0x00, 0x00, 0x00, 0x01};
const uint8_t PDU_REG1[] = {0x03, 0x00, 0x01, 0x00, 0x01};

TEST(ModbusTcpUartServer, UnansweredRequestIsReplacedWhenOverdue) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(7, 1, PDU, sizeof(PDU));
  ASSERT_TRUE(link.pending());
  EXPECT_EQ(link.txn(), 7);
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  EXPECT_EQ(taken[0], 1);

  link.hold_reply(4);
  link.push(8, 1, PDU, sizeof(PDU));
  EXPECT_EQ(link.txn(), 7);
  EXPECT_EQ(link.available(), 0u);
  link.expire();
  link.deliver();
  EXPECT_EQ(link.txn(), 8);
  EXPECT_TRUE(link.pending());
  EXPECT_EQ(link.held(), 0);
  EXPECT_EQ(link.available(), sizeof(PDU) + 3);
}

TEST(ModbusTcpUartServer, RequestWithNoReplyIsLoggedWhenReplaced) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(7, 1, PDU, sizeof(PDU));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  // The hub never answers, not even in part.
  EXPECT_EQ(link.held(), 0);
  link.expire();
  link.push(8, 1, PDU, sizeof(PDU));
  EXPECT_EQ(link.txn(), 8);
  EXPECT_TRUE(link.drop_logged());
}

TEST(ModbusTcpUartServer, UnreadRequestIsKept) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(7, 1, PDU, sizeof(PDU));
  uint16_t waiting = link.available();
  link.push(8, 1, PDU, sizeof(PDU));
  EXPECT_EQ(link.txn(), 7);
  EXPECT_EQ(link.available(), waiting);
  // Request 8 waits in tcp_uart, not in a copy.
  EXPECT_EQ(pipe.available(), MBAP_HEADER_SIZE + sizeof(PDU));
}

TEST(ModbusTcpUartServer, UnreadRequestIsReplacedWhenOverdue) {
  // No hub: nothing reads the request.
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(7, 1, PDU, sizeof(PDU));
  link.expire();
  link.push(8, 1, PDU_REG1, sizeof(PDU_REG1));
  EXPECT_EQ(link.txn(), 8);
  EXPECT_TRUE(link.drop_logged());
  uint8_t taken[16];
  ASSERT_EQ(link.available(), sizeof(PDU_REG1) + 3);
  ASSERT_TRUE(link.read_array(taken, link.available()));
  EXPECT_EQ(taken[3], 0x01);
}

TEST(ModbusTcpUartServer, ARequestTheReaderHasStartedIsReadWholeBeforeItIsReplaced) {
  // The reader takes 3 bytes of request 7 (01 03 00 00 00 01 84 0A), then request 7 is overdue.
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(7, 1, PDU, sizeof(PDU));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, 3));
  link.expire();
  link.push(1, 1, PDU_REG1, sizeof(PDU_REG1));

  // The reader gets the other 5 bytes of request 7, not request 1 behind its first 3 bytes.
  ASSERT_EQ(link.available(), 5u);
  ASSERT_TRUE(link.read_array(taken + 3, 5));
  const uint8_t request_7[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x01, 0x84, 0x0A};
  EXPECT_EQ(std::memcmp(taken, request_7, sizeof(request_7)), 0);

  // Then request 1 replaces it and comes whole.
  link.deliver();
  EXPECT_EQ(link.txn(), 1);
  ASSERT_EQ(link.available(), 8u);
  ASSERT_TRUE(link.read_array(taken, 8));
  const uint8_t request_1[] = {0x01, 0x03, 0x00, 0x01, 0x00, 0x01, 0xD5, 0xCA};
  EXPECT_EQ(std::memcmp(taken, request_1, sizeof(request_1)), 0);
}

TEST(ModbusTcpUartServer, PipelinedRequestsAreAnsweredInOrder) {
  Pipe pipe;
  ServerLink link(&pipe);
  pipe.feed_mbap(0x0B01, 1, PDU, sizeof(PDU));
  pipe.feed_mbap(0x0B02, 1, PDU_REG1, sizeof(PDU_REG1));
  link.loop();
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  // Read but not answered yet. The second request waits.
  link.loop();
  EXPECT_EQ(link.available(), 0u);
  link.answer({0x01, 0x03, 0x02, 0x12, 0x34});
  link.loop();
  ASSERT_EQ(link.available(), sizeof(PDU_REG1) + 3);
  ASSERT_TRUE(link.read_array(taken, link.available()));
  EXPECT_EQ(taken[3], 0x01);
  link.answer({0x01, 0x03, 0x02, 0xBE, 0xEF});

  const uint8_t want[] = {0x0B, 0x01, 0, 0, 0, 5, 1, 0x03, 0x02, 0x12, 0x34,
                          0x0B, 0x02, 0, 0, 0, 5, 1, 0x03, 0x02, 0xBE, 0xEF};
  ASSERT_EQ(pipe.n_, sizeof(want));
  EXPECT_EQ(std::memcmp(pipe.buf_, want, sizeof(want)), 0);
}

// How the turn passes between a request and the hub's late reply.
enum class TurnChange : uint8_t { TURN_CHANGE_RECONNECT, TURN_CHANGE_OTHER_CONNECTION };

class ModbusTcpUartLateReply : public ::testing::TestWithParam<TurnChange> {};

TEST_P(ModbusTcpUartLateReply, ReplyAfterTheTurnChangedIsDropped) {
  // 7 = the old turn's request, 1 = the new turn's first id.
  Pipe pipe;
  ServerLink link(&pipe);
  pipe.feed_mbap(7, 1, PDU, sizeof(PDU));
  link.loop();
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));

  // Before the hub answers, the client reconnects or another connection gets the turn.
  if (GetParam() == TurnChange::TURN_CHANGE_RECONNECT) {
    pipe.set_up(false);
    link.loop();
    pipe.set_up(true);
  } else {
    pipe.pass_turn();
  }
  pipe.feed_mbap(1, 1, PDU, sizeof(PDU));
  link.loop();
  // Request 1 waits for the old one's reply.
  EXPECT_EQ(link.available(), 0u);

  // The hub's late reply to 7 must not go out as the reply to 1.
  link.answer({0x01, 0x03, 0x02, 0x12, 0x34});
  EXPECT_EQ(pipe.n_, 0u);
  EXPECT_FALSE(link.pending());

  link.loop();
  ASSERT_EQ(link.available(), sizeof(PDU) + 3);
  ASSERT_TRUE(link.read_array(taken, link.available()));
  link.answer({0x01, 0x03, 0x02, 0xBE, 0xEF});
  const uint8_t want[] = {0x00, 0x01, 0, 0, 0, 5, 1, 0x03, 0x02, 0xBE, 0xEF};
  ASSERT_EQ(pipe.n_, sizeof(want));
  EXPECT_EQ(std::memcmp(pipe.buf_, want, sizeof(want)), 0);
}

INSTANTIATE_TEST_SUITE_P(TurnChanges, ModbusTcpUartLateReply,
                         ::testing::Values(TurnChange::TURN_CHANGE_RECONNECT,
                                           TurnChange::TURN_CHANGE_OTHER_CONNECTION));

// How the server's hold on the turn ends.
enum class HoldEnd : uint8_t { HOLD_END_REPLY, HOLD_END_BAD_REPLY, HOLD_END_REPLY_TIMEOUT };

class ModbusTcpUartHold : public ::testing::TestWithParam<HoldEnd> {};

TEST_P(ModbusTcpUartHold, ARequestHoldsTheTurnUntilItsReplyOrItsTimeout) {
  Pipe pipe;
  ServerLink link(&pipe);
  pipe.feed_mbap(7, 1, PDU, sizeof(PDU));
  link.loop();
  EXPECT_TRUE(pipe.held());
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  link.loop();
  EXPECT_TRUE(pipe.held());
  if (GetParam() == HoldEnd::HOLD_END_REPLY) {
    link.answer({0x01, 0x03, 0x02, 0x12, 0x34});
  } else if (GetParam() == HoldEnd::HOLD_END_BAD_REPLY) {
    // A reply whose CRC does not check is dropped, and still ends the request.
    const uint8_t bad[] = {0x01, 0x03, 0x02, 0x12, 0x34, 0xB5, 0x00};
    link.write_array(bad, sizeof(bad));
    EXPECT_EQ(pipe.n_, 0u);
    EXPECT_FALSE(link.pending());
  } else {
    link.expire();
    link.loop();
  }
  EXPECT_FALSE(pipe.held());
}

INSTANTIATE_TEST_SUITE_P(HoldEnds, ModbusTcpUartHold,
                         ::testing::Values(HoldEnd::HOLD_END_REPLY, HoldEnd::HOLD_END_BAD_REPLY,
                                           HoldEnd::HOLD_END_REPLY_TIMEOUT));

// A broadcast the hub has not read yet keeps its connection's turn.
TEST(ModbusTcpUartServer, ABroadcastHoldsTheTurnUntilTheHubReadsIt) {
  Pipe pipe;
  ServerLink link(&pipe);
  pipe.feed_mbap(5, 0, PDU, sizeof(PDU));
  link.loop();
  EXPECT_EQ(link.available(), sizeof(PDU) + 3);
  EXPECT_FALSE(link.pending());
  link.loop();
  EXPECT_TRUE(pipe.held());
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  link.loop();
  EXPECT_FALSE(pipe.held());
}

TEST(ModbusTcpUartServer, AnUnreadBroadcastReleasesTheTurnAfterTheReplyTimeout) {
  Pipe pipe;
  ServerLink link(&pipe);
  pipe.feed_mbap(5, 0, PDU, sizeof(PDU));
  link.loop();
  EXPECT_TRUE(pipe.held());
  link.expire();
  link.loop();
  EXPECT_FALSE(pipe.held());
}

TEST(ModbusTcpUartServer, ARequestTheReaderHasStartedIsReadWholeAfterTheConnectionCloses) {
  // No hub: the reader takes 3 bytes of request 7 (01 03 00 00 00 01 84 0A), then the client closes.
  Pipe pipe;
  ServerLink link(&pipe);
  pipe.feed_mbap(7, 1, PDU, sizeof(PDU));
  link.loop();
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, 3));
  pipe.set_up(false);
  link.loop();

  // A new client sends request 1 (01 03 00 01 00 01 D5 CA).
  pipe.set_up(true);
  pipe.feed_mbap(1, 1, PDU_REG1, sizeof(PDU_REG1));
  link.loop();

  // The reader gets the other 5 bytes of request 7, not request 1 behind its first 3 bytes.
  ASSERT_EQ(link.available(), 5u);
  ASSERT_TRUE(link.read_array(taken + 3, 5));
  const uint8_t request_7[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x01, 0x84, 0x0A};
  EXPECT_EQ(std::memcmp(taken, request_7, sizeof(request_7)), 0);

  // The reply to 7 is dropped, then request 1 comes whole.
  link.answer({0x01, 0x03, 0x02, 0x12, 0x34});
  EXPECT_EQ(pipe.n_, 0u);
  link.loop();
  ASSERT_EQ(link.available(), 8u);
  ASSERT_TRUE(link.read_array(taken, 8));
  const uint8_t request_1[] = {0x01, 0x03, 0x00, 0x01, 0x00, 0x01, 0xD5, 0xCA};
  EXPECT_EQ(std::memcmp(taken, request_1, sizeof(request_1)), 0);
}

TEST(ModbusTcpUartServer, RequestTheHubHasNotReadIsForgottenWhenTheConnectionCloses) {
  // 7 = the old connection's request, 1 = the new client's first id.
  Pipe pipe;
  ServerLink link(&pipe);
  pipe.feed_mbap(7, 1, PDU, sizeof(PDU));
  link.loop();

  // The client closes before the hub reads 7, and a new client connects.
  pipe.set_up(false);
  link.loop();
  pipe.set_up(true);
  pipe.feed_mbap(1, 1, PDU, sizeof(PDU));
  link.loop();
  // The hub never read 7, so request 1 goes to it at once.
  EXPECT_EQ(link.available(), sizeof(PDU) + 3);
  EXPECT_EQ(link.txn(), 1);
}

TEST(ModbusTcpUartServer, AReplyHeldWhenTheConnectionClosesDoesNotHoldUpTheNextClient) {
  // 7 = the old connection's request, 1 = the new client's first id.
  Pipe pipe;
  ServerLink link(&pipe);
  pipe.feed_mbap(7, 1, PDU, sizeof(PDU));
  link.loop();
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));

  // The socket has no room, so the hub's reply to 7 waits in the link.
  pipe.room_ = 0;
  link.answer({0x01, 0x03, 0x02, 0x12, 0x34});

  // The client closes, and a new client connects.
  pipe.set_up(false);
  link.loop();
  pipe.set_up(true);
  pipe.room_ = 1024;
  pipe.feed_mbap(1, 1, PDU, sizeof(PDU));
  link.loop();
  // The hub has answered 7, so request 1 goes to it at once.
  EXPECT_EQ(link.available(), sizeof(PDU) + 3);
  EXPECT_EQ(link.txn(), 1);
}

TEST(ModbusTcpUartServer, OnlyAFrameFromTheRequestUnitAndFunctionIsTheReply) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(0x0C02, 4, PDU_REG1, sizeof(PDU_REG1));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  // A late reply from unit 3, then a frame from unit 4 with another function.
  link.answer({0x03, 0x03, 0x02, 0x12, 0x34});
  link.answer({0x04, 0x06, 0x00, 0x01, 0x00, 0x55});
  EXPECT_EQ(pipe.n_, 0u);
  EXPECT_TRUE(link.pending());
  // An exception reply keeps the function with its top bit set.
  link.answer({0x04, 0x83, 0x02});
  const uint8_t want[] = {0x0C, 0x02, 0, 0, 0, 3, 4, 0x83, 0x02};
  ASSERT_EQ(pipe.n_, sizeof(want));
  EXPECT_EQ(std::memcmp(pipe.buf_, want, sizeof(want)), 0);
}

TEST(ModbusTcpUartServer, ABadFrameFromAnotherUnitDoesNotEndTheRequest) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(0x0C02, 4, PDU_REG1, sizeof(PDU_REG1));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  link.loop();
  ASSERT_TRUE(pipe.held());
  // A late reply from unit 3 whose CRC does not check.
  const uint8_t bad[] = {0x03, 0x03, 0x02, 0x12, 0x34, 0x00, 0x00};
  link.write_array(bad, sizeof(bad));
  EXPECT_TRUE(link.pending());
  EXPECT_TRUE(pipe.held());
  link.answer({0x04, 0x03, 0x02, 0x12, 0x34});
  const uint8_t want[] = {0x0C, 0x02, 0, 0, 0, 5, 4, 0x03, 0x02, 0x12, 0x34};
  ASSERT_EQ(pipe.n_, sizeof(want));
  EXPECT_EQ(std::memcmp(pipe.buf_, want, sizeof(want)), 0);
}

// 01 03 02 12 34 B5 33, the reply to a one-register read.
const uint8_t REPLY_1234[] = {0x01, 0x03, 0x02, 0x12, 0x34, 0xB5, 0x33};

TEST(ModbusTcpUartServer, ReplyWhileTheNewRequestIsBufferedIsDropped) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(7, 1, PDU, sizeof(PDU));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  link.expire();
  link.push(8, 1, PDU, sizeof(PDU));
  ASSERT_GT(link.available(), 0u);

  // The late reply to 7 arrives while 8 is still unread: nothing goes out.
  link.write_array(REPLY_1234, sizeof(REPLY_1234));
  EXPECT_EQ(pipe.n_, 0u);
  EXPECT_TRUE(link.pending());
  EXPECT_EQ(link.txn(), 8);
  EXPECT_EQ(link.held(), 0);

  ASSERT_TRUE(link.read_array(taken, link.available()));
  link.write_array(REPLY_1234, sizeof(REPLY_1234));
  const uint8_t want[] = {0x00, 0x08, 0, 0, 0, 5, 1, 0x03, 0x02, 0x12, 0x34};
  ASSERT_EQ(pipe.n_, sizeof(want));
  EXPECT_EQ(std::memcmp(pipe.buf_, want, sizeof(want)), 0);
  EXPECT_FALSE(link.pending());
}

TEST(ModbusTcpUartServer, PiecesOfAReplyAreJoined) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(7, 1, PDU, sizeof(PDU));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));

  link.write_array(REPLY_1234, 4);
  EXPECT_EQ(pipe.n_, 0u);
  EXPECT_TRUE(link.pending());
  link.write_array(REPLY_1234 + 4, sizeof(REPLY_1234) - 4);
  const uint8_t want[] = {0x00, 0x07, 0, 0, 0, 5, 1, 0x03, 0x02, 0x12, 0x34};
  ASSERT_EQ(pipe.n_, sizeof(want));
  EXPECT_EQ(std::memcmp(pipe.buf_, want, sizeof(want)), 0);
  EXPECT_FALSE(link.pending());
}

TEST(ModbusTcpUartServer, LongReplyFromAWriterThatKeepsToTheRoom) {
  // 125 registers: a 255-byte reply, written the way uart_tcp writes, at most 128 bytes and never more than the room.
  Pipe pipe;
  ServerLink link(&pipe);
  const uint8_t read_125[] = {0x03, 0x00, 0x00, 0x00, 125};
  link.push(9, 1, read_125, sizeof(read_125));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));

  uint8_t reply[255] = {0x01, 0x03, 250};
  for (size_t i = 3; i < 253; i++) {
    reply[i] = static_cast<uint8_t>(i);
  }
  put_le16(reply + 253, crc16(reply, 253));
  for (size_t sent = 0; sent < sizeof(reply);) {
    const size_t n = std::min<size_t>({sizeof(reply) - sent, 128, link.available_for_write()});
    ASSERT_GT(n, 0u);
    link.write_array(reply + sent, n);
    sent += n;
  }
  ASSERT_EQ(pipe.n_, 7u + 252u);
  EXPECT_EQ(pipe.buf_[1], 9);
  EXPECT_EQ(std::memcmp(pipe.buf_ + 7, reply + 1, 252), 0);
  EXPECT_EQ(link.held(), 0u);
}

TEST(ModbusTcpUartServer, ReplyUsesTheRequestTransaction) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(0x1234, 1, PDU, sizeof(PDU));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  link.write_array(REPLY_1234, sizeof(REPLY_1234));
  ASSERT_GE(pipe.n_, 7u);
  EXPECT_EQ(pipe.buf_[0], 0x12);
  EXPECT_EQ(pipe.buf_[1], 0x34);
  EXPECT_EQ(pipe.buf_[6], 1);
  EXPECT_FALSE(link.pending());
}

TEST(ModbusTcpUartServer, BroadcastIsNotAnswered) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(5, 0, PDU, sizeof(PDU));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  link.write_array(REPLY_1234, sizeof(REPLY_1234));
  EXPECT_EQ(pipe.n_, 0u);
  EXPECT_FALSE(link.pending());
}

TEST(ModbusTcpUartServer, ARequestAfterABroadcastWaitsForTheTurnaroundDelay) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(5, 0, PDU, sizeof(PDU));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  // A bridge would still be collecting the broadcast and send both as one frame.
  link.push(6, 1, PDU_REG1, sizeof(PDU_REG1));
  EXPECT_EQ(link.available(), 0u);
  EXPECT_FALSE(link.pending());
  link.expire();
  link.deliver();
  EXPECT_EQ(link.txn(), 6);
  EXPECT_EQ(link.available(), sizeof(PDU_REG1) + 3);
}

TEST(ModbusTcpUartServer, ARequestAfterABroadcastAlsoWaitsForTheBridgedLine) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.set_broadcast_wait(BROADCAST_TURNAROUND_MS + 1000);
  link.push(5, 0, PDU, sizeof(PDU));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  // 1000 ms on: the bridge is still sending the broadcast.
  link.push(6, 1, PDU_REG1, sizeof(PDU_REG1));
  link.expire();
  link.deliver();
  EXPECT_EQ(link.available(), 0u);
  EXPECT_FALSE(link.pending());
  // 2000 ms on: past the line time and the turnaround delay.
  link.expire();
  link.deliver();
  EXPECT_EQ(link.txn(), 6);
  EXPECT_EQ(link.available(), sizeof(PDU_REG1) + 3);
}

TEST(ModbusTcpUartServer, ARequestAfterABroadcastReadLateWaitsFromTheRead) {
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(5, 0, PDU, sizeof(PDU));
  // The hub reads the broadcast only after the turnaround delay; a bridge sends it on from then.
  link.age(BROADCAST_TURNAROUND_MS);
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  link.push(6, 1, PDU_REG1, sizeof(PDU_REG1));
  EXPECT_EQ(link.available(), 0u);
  EXPECT_FALSE(link.pending());
  link.age(BROADCAST_TURNAROUND_MS);
  link.deliver();
  EXPECT_EQ(link.txn(), 6);
  EXPECT_EQ(link.available(), sizeof(PDU_REG1) + 3);
}

TEST(ModbusTcpUartServer, RequestToAUnitNoServerAnswersGetsAGatewayException) {
  static const uint8_t UNITS[] = {1};
  const uint8_t write[] = {0x06, 0x00, 0x01, 0x00, 0x55};
  Pipe pipe;
  ServerLink link(&pipe);
  link.set_units(UNITS, sizeof(UNITS));
  // A broadcast still reaches the hub.
  link.push(3, 0, write, sizeof(write));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, link.available()));
  EXPECT_FALSE(link.drop_logged());
  EXPECT_EQ(pipe.n_, 0u);
  link.expire();
  link.push(4, 5, PDU, sizeof(PDU));
  EXPECT_EQ(link.available(), 0u);
  EXPECT_FALSE(link.pending());
  EXPECT_TRUE(link.drop_logged());
  // Transaction 4, protocol 0, length 3, unit 5, then function 0x03 | 0x80 and exception 0x0B.
  const uint8_t exception[] = {0x00, 0x04, 0x00, 0x00, 0x00, 0x03, 0x05, 0x83, 0x0B};
  ASSERT_EQ(pipe.n_, sizeof(exception));
  EXPECT_TRUE(std::equal(exception, exception + sizeof(exception), pipe.buf_));
  link.push(5, 1, write, sizeof(write));
  EXPECT_EQ(link.txn(), 5);
  EXPECT_EQ(link.available(), sizeof(write) + 3);
}

TEST(ModbusTcpUartServer, AGatewayExceptionThatFailsToSendIsLoggedAsAFault) {
  static const uint8_t UNITS[] = {1};
  Pipe pipe;
  pipe.flushed_ = uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED;
  ServerLink link(&pipe);
  link.set_units(UNITS, sizeof(UNITS));
  link.push(4, 5, PDU, sizeof(PDU));
  EXPECT_EQ(link.available(), 0u);
  EXPECT_FALSE(link.pending());
  EXPECT_TRUE(link.fault_logged());
  EXPECT_FALSE(link.drop_logged());
}

TEST(ModbusTcpUartServer, RequestsBehindAGatewayExceptionThatFailsToSendAreDropped) {
  static const uint8_t UNITS[] = {1};
  const uint8_t write[] = {0x06, 0x00, 0x01, 0x00, 0x55};
  Pipe pipe;
  pipe.flushed_ = uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED;
  ServerLink link(&pipe);
  link.set_units(UNITS, sizeof(UNITS));
  // A write to a served unit comes behind the request on the same, now closed, connection.
  pipe.feed_mbap(4, 5, PDU, sizeof(PDU));
  pipe.feed_mbap(5, 1, write, sizeof(write));
  link.deliver();
  EXPECT_EQ(link.available(), 0u);
  EXPECT_FALSE(link.pending());
  EXPECT_EQ(pipe.available(), 0u);
}

TEST(ModbusTcpUartServer, ARequestWaitsForRoomForItsGatewayException) {
  static const uint8_t UNITS[] = {1};
  Pipe pipe;
  pipe.room_ = 0;
  ServerLink link(&pipe);
  link.set_units(UNITS, sizeof(UNITS));
  link.push(4, 5, PDU, sizeof(PDU));
  EXPECT_EQ(pipe.n_, 0u);
  EXPECT_NE(pipe.available(), 0u);
  EXPECT_FALSE(link.fault_logged());
  pipe.room_ = 1024;
  link.deliver();
  EXPECT_EQ(pipe.available(), 0u);
  // Transaction 4, unit 5, function 0x03 | 0x80 and exception 0x0B.
  ASSERT_EQ(pipe.n_, MBAP_HEADER_SIZE + 2);
  EXPECT_EQ(pipe.buf_[1], 4);
  EXPECT_EQ(pipe.buf_[7], 0x83);
  EXPECT_EQ(pipe.buf_[8], 0x0B);
}

TEST(ModbusTcpUartServer, ARequestWhoseGatewayExceptionNeverFitsIsDropped) {
  static const uint8_t UNITS[] = {1};
  Pipe pipe;
  ServerLink link(&pipe);
  link.set_units(UNITS, sizeof(UNITS));
  // Long after the last request, the client stops reading its replies.
  link.age(EXCEPTION_ROOM_WAIT_MS);
  link.push(3, 5, PDU, sizeof(PDU));
  ASSERT_EQ(pipe.n_, MBAP_HEADER_SIZE + 2);
  pipe.room_ = 0;
  // The wait starts with the last answer, not the last request handed to the hub.
  link.push(4, 5, PDU, sizeof(PDU));
  link.age(EXCEPTION_ROOM_WAIT_MS - 1);
  link.deliver();
  EXPECT_NE(pipe.available(), 0u);
  EXPECT_FALSE(link.fault_logged());
  link.age(1);
  link.deliver();
  // Dropped unanswered: the turn can end, and no partial frame reaches the client.
  EXPECT_EQ(pipe.available(), 0u);
  EXPECT_EQ(pipe.n_, MBAP_HEADER_SIZE + 2);
  EXPECT_TRUE(link.fault_logged());
}

TEST(ModbusTcpUartServer, ExpectedDropDoesNotHideAFault) {
  Pipe pipe;
  ServerLink link(&pipe);
  static const uint8_t UNITS[] = {1};
  link.set_units(UNITS, sizeof(UNITS));
  link.push(4, 5, PDU, sizeof(PDU));
  ASSERT_TRUE(link.drop_logged());
  ASSERT_FALSE(link.fault_logged());
  // Length 0x0100 is over 254.
  const uint8_t bad[] = {0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x03};
  pipe.feed(bad, sizeof(bad));
  link.loop();
  EXPECT_TRUE(link.fault_logged());
}

TEST(ModbusTcpUartServer, BadProtocolIdSkipsOnlyThatFrame) {
  Pipe pipe;
  ServerLink link(&pipe);
  // Protocol id 1 with a usable length, then a valid request in the same segment.
  const uint8_t bad[] = {0x00, 0x01, 0x00, 0x01, 0x00, 0x06, 0x01, 0x03, 0x00, 0x00, 0x00, 0x01};
  pipe.feed(bad, sizeof(bad));
  pipe.feed_mbap(7, 1, PDU, sizeof(PDU));
  link.loop();
  EXPECT_EQ(link.txn(), 7);
  EXPECT_EQ(link.available(), sizeof(PDU) + 3);
}

TEST(ModbusTcpUartServer, BadLengthDropsTheConnection) {
  Pipe pipe;
  ServerLink link(&pipe);
  // Length 0x0100 is over 254, so nothing says where the frame ends.
  const uint8_t bad[] = {0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x03};
  pipe.feed(bad, sizeof(bad));
  pipe.feed_mbap(7, 1, PDU, sizeof(PDU));
  link.loop();
  // The bytes read with the bad header go with the closed connection.
  EXPECT_EQ(link.available(), 0u);
  EXPECT_EQ(pipe.available(), 0u);
  pipe.set_up(false);
  link.loop();
  pipe.set_up(true);
  link.loop();
  pipe.feed_mbap(8, 1, PDU, sizeof(PDU));
  link.loop();
  EXPECT_EQ(link.txn(), 8);
  EXPECT_EQ(link.available(), sizeof(PDU) + 3);
}

TEST(ModbusTcpUartServer, APduLongerThanItsFunctionIsSkipped) {
  // A register write followed by the CRC and a second write: each RTU frame would check on its own.
  const uint8_t two_writes[] = {0x06, 0x00, 0x01, 0x00, 0x05, 0x00, 0x00, 0x01, 0x06, 0x00, 0x02, 0x00, 0x07};
  Pipe pipe;
  ServerLink link(&pipe);
  link.push(7, 1, two_writes, sizeof(two_writes));
  EXPECT_FALSE(link.pending());
  EXPECT_EQ(link.available(), 0u);
  EXPECT_EQ(pipe.available(), 0u);
  EXPECT_TRUE(link.drop_logged());

  link.push(8, 1, two_writes, 5);
  EXPECT_TRUE(link.pending());
  EXPECT_EQ(link.available(), 5u + 3);
}

TEST(ModbusTcpUartServer, AnUnknownFunctionWithAnEarlierCrcMatchReachesTheHubWhole) {
  struct Case {
    uint8_t unit;
    std::vector<uint8_t> pdu;
  };
  const Case cases[] = {
      // A custom request with its CRC, then a register write to unit 2 with its CRC.
      {1, {0x41, 0xAA, 0xBB, 0x6F, 0x1F, 0x02, 0x06, 0x00, 0x01, 0x00, 0x05, 0x18, 0x3A}},
      // Unit 1 and 41 00 10 have CRC 0x0050: the frame also checks without its last byte, 0x00.
      {1, {0x41, 0x00, 0x10}},
      // Unit 2 and 3E have CRC 0x0081, shorter than any frame the hub checks.
      {2, {0x3E}},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.pdu.size());
    Pipe pipe;
    ServerLink link(&pipe);
    link.push(7, c.unit, c.pdu.data(), c.pdu.size());
    EXPECT_TRUE(link.pending());
    EXPECT_EQ(pipe.n_, 0u);
    const size_t n = link.available();
    ASSERT_EQ(n, c.pdu.size() + 3);
    uint8_t taken[32];
    ASSERT_TRUE(link.read_array(taken, n));
    // The hub ends a frame whose function code gives no length at the last CRC that checks.
    EXPECT_EQ(modbus_base::helpers::find_frame_end_by_crc(taken, n), n);
  }
}

}  // namespace
}  // namespace esphome::modbus_tcp_uart::testing

#endif  // USE_HOST
