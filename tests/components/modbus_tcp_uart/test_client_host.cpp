#include "common.h"

#ifdef USE_HOST

namespace esphome::modbus_tcp_uart::testing {
namespace {

const uint8_t RESPONSE_PDU[] = {0x03, 0x02, 0x12, 0x34};

TEST(ModbusTcpUartClient, MatchingResponseBecomesRtuWithTheRequestUnit) {
  // A device addressed directly may answer with unit 0xFF.
  for (const uint8_t unit : {0x01, 0xFF}) {
    Pipe pipe;
    ClientLink link(&pipe);
    link.write_array(RTU_READ_REG0, sizeof(RTU_READ_REG0));
    link.push(1, unit, RESPONSE_PDU, sizeof(RESPONSE_PDU));

    uint8_t taken[16];
    const size_t n = link.available();
    ASSERT_EQ(n, sizeof(RESPONSE_PDU) + 3) << "unit " << +unit;
    ASSERT_TRUE(link.read_array(taken, n));
    EXPECT_EQ(crc16(taken, n), 0) << "unit " << +unit;
    EXPECT_EQ(taken[0], 1) << "unit " << +unit;
    EXPECT_EQ(std::memcmp(taken + 1, RESPONSE_PDU, sizeof(RESPONSE_PDU)), 0) << "unit " << +unit;
    EXPECT_FALSE(link.pending()) << "unit " << +unit;
  }
}

TEST(ModbusTcpUartClient, StaleTransactionIsDropped) {
  Pipe pipe;
  ClientLink link(&pipe);
  link.arm(7);
  link.push(9, 1, RESPONSE_PDU, sizeof(RESPONSE_PDU));
  EXPECT_EQ(link.available(), 0u);
  EXPECT_TRUE(link.pending());
  EXPECT_EQ(link.txn(), 7);
}

TEST(ModbusTcpUartClient, HeldFrameIsReplaced) {
  Pipe pipe;
  pipe.room_ = 0;
  ClientLink link(&pipe);
  link.preload(RTU_READ_REG0, sizeof(RTU_READ_REG0));

  const uint8_t pdu[] = {0x03, 0x00, 0x01, 0x00, 0x02};
  uint8_t next[8];
  ASSERT_EQ(write_rtu(next, 0x01, pdu, sizeof(pdu)), sizeof(next));
  link.write_array(next, sizeof(next));

  EXPECT_EQ(link.held(), sizeof(next));
  EXPECT_EQ(std::memcmp(link.held_bytes(), next, sizeof(next)), 0);
  EXPECT_EQ(pipe.n_, 0u);
}

TEST(ModbusTcpUartClient, TransactionWrapsToOne) {
  Pipe pipe;
  ClientLink link(&pipe);
  link.set_txn(0xFFFF);
  link.write_array(RTU_READ_REG0, sizeof(RTU_READ_REG0));

  ASSERT_GE(pipe.n_, 2u);
  EXPECT_EQ(pipe.buf_[0], 0x00);
  EXPECT_EQ(pipe.buf_[1], 0x01);
  EXPECT_EQ(link.txn(), 1);
  EXPECT_TRUE(link.pending());
}

TEST(ModbusTcpUartClient, FlushTimeoutKeepsTheTransaction) {
  Pipe pipe;
  pipe.flushed_ = uart::UARTFlushResult::UART_FLUSH_RESULT_TIMEOUT;
  ClientLink link(&pipe);
  link.write_array(RTU_READ_REG0, sizeof(RTU_READ_REG0));
  EXPECT_TRUE(link.pending());
  EXPECT_EQ(link.txn(), 1);
  link.push(1, 1, RESPONSE_PDU, sizeof(RESPONSE_PDU));
  EXPECT_GT(link.available(), 0u);
}

TEST(ModbusTcpUartClient, FlushReportsAHeldPart) {
  // Still queued on a link that is up; a down link reports FAILED.
  struct Row {
    bool up;
    uart::UARTFlushResult result;
  };
  const Row rows[] = {
      {true, uart::UARTFlushResult::UART_FLUSH_RESULT_TIMEOUT},
      {false, uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED},
  };
  for (const Row &row : rows) {
    Pipe pipe;
    if (!row.up) {
      pipe.set_up(false);
    }
    ClientLink link(&pipe);
    link.write_array(RTU_READ_REG0, 5);
    ASSERT_EQ(link.held(), 5u) << "up " << row.up;
    EXPECT_EQ(link.flush(), row.result) << "up " << row.up;
    EXPECT_EQ(pipe.n_, 0u) << "up " << row.up;
  }
}

TEST(ModbusTcpUartClient, FlushReportsTimeoutWhileAFrameWaitsForRoom) {
  Pipe pipe;
  pipe.room_ = 0;
  ClientLink link(&pipe);
  link.write_array(RTU_READ_REG0, sizeof(RTU_READ_REG0));
  EXPECT_EQ(link.flush(), uart::UARTFlushResult::UART_FLUSH_RESULT_TIMEOUT);
  pipe.room_ = 1024;
  EXPECT_EQ(link.flush(), uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS);
  EXPECT_EQ(pipe.n_, MBAP_HEADER_SIZE + sizeof(RTU_READ_REG0) - 3);
}

TEST(ModbusTcpUartClient, BadProtocolIdSkipsOnlyThatFrame) {
  Pipe pipe;
  ClientLink link(&pipe);
  link.arm(7);
  // A reply with protocol id 1, split over two reads, then the valid reply.
  const uint8_t bad[] = {0x00, 0x07, 0x00, 0x01, 0x00, 0x05, 0x01, 0x03, 0x02, 0x99, 0x99};
  pipe.feed(bad, 8);
  link.loop();
  pipe.feed(bad + 8, sizeof(bad) - 8);
  pipe.feed_mbap(7, 1, RESPONSE_PDU, sizeof(RESPONSE_PDU));
  link.loop();

  uint8_t taken[16];
  ASSERT_EQ(link.available(), sizeof(RESPONSE_PDU) + 3);
  ASSERT_TRUE(link.read_array(taken, sizeof(RESPONSE_PDU) + 3));
  EXPECT_EQ(taken[3], 0x12);
  EXPECT_FALSE(link.pending());
}

// 02 03 00 00 00 01 84 39, a request to unit 2.
const uint8_t RTU_UNIT2[] = {0x02, 0x03, 0x00, 0x00, 0x00, 0x01, 0x84, 0x39};

TEST(ModbusTcpUartClient, PiecesOfARequestAreJoined) {
  Pipe pipe;
  ClientLink link(&pipe);
  link.write_array(RTU_READ_REG0, 3);
  EXPECT_EQ(link.held(), 3u);
  EXPECT_EQ(link.available_for_write(), 256u - 3u);
  EXPECT_EQ(pipe.n_, 0u);
  link.write_array(RTU_READ_REG0 + 3, sizeof(RTU_READ_REG0) - 3);
  const uint8_t want[] = {0x00, 0x01, 0, 0, 0, 6, 1, 0x03, 0x00, 0x00, 0x00, 0x01};
  EXPECT_THAT(pipe.sent(), ::testing::ElementsAreArray(want));
  EXPECT_EQ(link.held(), 0u);
  EXPECT_TRUE(link.pending());
}

TEST(ModbusTcpUartClient, TwoRequestsInOneWriteAreSplit) {
  Pipe pipe;
  ClientLink link(&pipe);
  uint8_t both[sizeof(RTU_READ_REG0) + sizeof(RTU_UNIT2)];
  std::memcpy(both, RTU_READ_REG0, sizeof(RTU_READ_REG0));
  std::memcpy(both + sizeof(RTU_READ_REG0), RTU_UNIT2, sizeof(RTU_UNIT2));
  link.write_array(both, sizeof(both));
  const uint8_t want[] = {0x00, 0x01, 0, 0, 0, 6, 1, 0x03, 0x00, 0x00, 0x00, 0x01,
                          0x00, 0x02, 0, 0, 0, 6, 2, 0x03, 0x00, 0x00, 0x00, 0x01};
  EXPECT_THAT(pipe.sent(), ::testing::ElementsAreArray(want));
  EXPECT_EQ(link.held(), 0u);
}

TEST(ModbusTcpUartClient, PartThatTheNextWriteCannotContinueIsDropped) {
  Pipe pipe;
  ClientLink link(&pipe);
  link.write_array(RTU_READ_REG0, 5);
  link.write_array(RTU_UNIT2, sizeof(RTU_UNIT2));
  ASSERT_EQ(pipe.n_, 12u);
  EXPECT_EQ(pipe.buf_[6], 2);
  EXPECT_EQ(link.held(), 0u);
}

TEST(ModbusTcpUartClient, PartIsJoinedEvenWhenTheNextWriteLooksLikeAFrame) {
  Pipe pipe;
  ClientLink link(&pipe);
  // A write of 4 registers whose data starts with 02 03 00 00 00 01 84 39, a request to unit 2, split after 7 bytes.
  const uint8_t write[] = {0x01, 0x10, 0x00, 0x00, 0x00, 0x04, 0x08, 0x02, 0x03,
                           0x00, 0x00, 0x00, 0x01, 0x84, 0x39, 0xF6, 0x71};
  ASSERT_EQ(crc16(write, sizeof(write)), 0);
  link.write_array(write, 7);
  link.write_array(write + 7, sizeof(write) - 7);
  ASSERT_EQ(pipe.n_, MBAP_HEADER_SIZE + sizeof(write) - 3);
  EXPECT_EQ(pipe.buf_[6], 1);
  EXPECT_EQ(pipe.buf_[7], 0x10);
  EXPECT_EQ(link.held(), 0u);
}

TEST(ModbusTcpUartClient, WriteThatIsNotAFrameIsDropped) {
  Pipe pipe;
  ClientLink link(&pipe);
  uint8_t bad[sizeof(RTU_READ_REG0)];
  std::memcpy(bad, RTU_READ_REG0, sizeof(RTU_READ_REG0));
  bad[sizeof(bad) - 1] ^= 0xFF;
  link.write_array(bad, sizeof(bad));
  EXPECT_EQ(link.held(), 0u);
  EXPECT_EQ(pipe.n_, 0u);
  EXPECT_FALSE(link.pending());
  link.write_array(RTU_READ_REG0, sizeof(RTU_READ_REG0));
  EXPECT_EQ(pipe.n_, 12u);
}

TEST(ModbusTcpUartClient, UnknownFunctionCodeIsFramedByItsCrc) {
  Pipe pipe;
  ClientLink link(&pipe);
  const uint8_t pdu[] = {0x41, 0xAA, 0xBB};
  uint8_t custom[6];
  ASSERT_EQ(write_rtu(custom, 0x01, pdu, sizeof(pdu)), sizeof(custom));
  link.write_array(custom, 3);
  EXPECT_EQ(pipe.n_, 0u);
  link.write_array(custom + 3, 3);
  const uint8_t want[] = {0x00, 0x01, 0, 0, 0, 4, 1, 0x41, 0xAA, 0xBB};
  EXPECT_THAT(pipe.sent(), ::testing::ElementsAreArray(want));
}

TEST(ModbusTcpUartClient, FrameInTwoPiecesTakesTheStrayZerosBehindIt) {
  Pipe pipe;
  ClientLink link(&pipe);
  // Frame 02 49 02 AA BB has CRC 0x8FD4, sent low byte first: D4 8F. It comes in two writes, and two stray 0x00
  // follow it in the second.
  const uint8_t first[] = {0x02, 0x49, 0x02, 0xAA};
  const uint8_t second[] = {0xBB, 0xD4, 0x8F, 0x00, 0x00};
  link.write_array(first, sizeof(first));
  EXPECT_EQ(pipe.n_, 0u);
  link.write_array(second, sizeof(second));
  // Both 0x00 keep the CRC at 0, so they end the frame: the PDU carries both CRC bytes, and no byte stays held.
  // MBAP header: transaction 1, protocol 0, length 7 for unit 2 and the 6 PDU bytes 49 02 AA BB D4 8F.
  const uint8_t want[] = {0x00, 0x01, 0, 0, 0, 7, 2, 0x49, 0x02, 0xAA, 0xBB, 0xD4, 0x8F};
  EXPECT_THAT(pipe.sent(), ::testing::ElementsAreArray(want));
  EXPECT_EQ(link.held(), 0u);
}

TEST(ModbusTcpUartClient, NoRoomWhileAWholeFrameWaitsForTheTransport) {
  Pipe pipe;
  pipe.room_ = 0;
  ClientLink link(&pipe);
  link.write_array(RTU_READ_REG0, sizeof(RTU_READ_REG0));
  EXPECT_EQ(link.held(), sizeof(RTU_READ_REG0));
  EXPECT_EQ(link.available_for_write(), 0u);
  pipe.room_ = 1024;
  link.loop();
  EXPECT_EQ(pipe.n_, 12u);
  EXPECT_EQ(link.available_for_write(), 256u);
}

// Why the next request is still held when the reply to the old one arrives.
enum class NextHeld : uint8_t { NEXT_HELD_WAITS_FOR_ROOM, NEXT_HELD_INCOMPLETE };

class ModbusTcpUartLateClientReply : public ::testing::TestWithParam<NextHeld> {};

TEST_P(ModbusTcpUartLateClientReply, ReplyToTheOldRequestIsDropped) {
  Pipe pipe;
  ClientLink link(&pipe);
  link.write_array(RTU_READ_REG0, sizeof(RTU_READ_REG0));
  ASSERT_TRUE(link.pending());
  ASSERT_EQ(link.txn(), 1);

  if (GetParam() == NextHeld::NEXT_HELD_WAITS_FOR_ROOM) {
    pipe.room_ = 0;
    link.write_array(RTU_READ_REG0, sizeof(RTU_READ_REG0));
    ASSERT_EQ(link.held(), sizeof(RTU_READ_REG0));
  } else {
    link.write_array(RTU_READ_REG0, 3);
    ASSERT_EQ(link.held(), 3u);
  }

  link.push(1, 1, RESPONSE_PDU, sizeof(RESPONSE_PDU));
  EXPECT_EQ(link.available(), 0u);
  EXPECT_FALSE(link.pending());
}

INSTANTIATE_TEST_SUITE_P(NextHeld, ModbusTcpUartLateClientReply,
                         ::testing::Values(NextHeld::NEXT_HELD_WAITS_FOR_ROOM, NextHeld::NEXT_HELD_INCOMPLETE));

TEST(ModbusTcpUartClient, AResponseTheReaderHasStartedIsReadWholeAfterADisconnect) {
  // No hub: the reader takes 3 of the 7 response bytes, then the link drops.
  Pipe pipe;
  ClientLink link(&pipe);
  link.write_array(RTU_READ_REG0, sizeof(RTU_READ_REG0));
  link.push(1, 1, RESPONSE_PDU, sizeof(RESPONSE_PDU));
  uint8_t taken[16];
  ASSERT_TRUE(link.read_array(taken, 3));
  pipe.set_up(false);
  link.loop();

  // The reader still gets the other 4 bytes, so its first 3 bytes never join the next response.
  ASSERT_EQ(link.available(), 4u);
  ASSERT_TRUE(link.read_array(taken + 3, 4));
  EXPECT_EQ(crc16(taken, 7), 0);
}

TEST(ModbusTcpUartClient, AResponseTheReaderHasNotStartedIsDroppedAfterADisconnect) {
  Pipe pipe;
  ClientLink link(&pipe);
  link.write_array(RTU_READ_REG0, sizeof(RTU_READ_REG0));
  link.push(1, 1, RESPONSE_PDU, sizeof(RESPONSE_PDU));
  ASSERT_EQ(link.available(), sizeof(RESPONSE_PDU) + 3);
  pipe.set_up(false);
  link.loop();
  EXPECT_EQ(link.available(), 0u);
}

TEST(ModbusTcpUartClient, AnEmptyWriteKeepsTheFrameThatWaitsForRoom) {
  Pipe pipe;
  pipe.room_ = 0;
  ClientLink link(&pipe);
  link.preload(RTU_READ_REG0, sizeof(RTU_READ_REG0));
  link.write_array(RTU_READ_REG0, 0);
  EXPECT_EQ(link.held(), sizeof(RTU_READ_REG0));
}

TEST(ModbusTcpUartClient, AResponseForAnotherFunctionIsDropped) {
  // The request reads holding registers (0x03).
  Pipe pipe;
  ClientLink link(&pipe);
  link.write_array(RTU_READ_REG0, sizeof(RTU_READ_REG0));

  const uint8_t input_registers[] = {0x04, 0x02, 0x12, 0x34};
  link.push(1, 1, input_registers, sizeof(input_registers));
  EXPECT_EQ(link.available(), 0u);
  EXPECT_TRUE(link.pending());

  const uint8_t exception[] = {0x83, 0x02};
  link.push(1, 1, exception, sizeof(exception));
  EXPECT_EQ(link.available(), sizeof(exception) + 3);
  EXPECT_FALSE(link.pending());
}

TEST(ModbusTcpUartClient, AResponseWhoseCrcEndsInZeroReachesTheHubWhole) {
  Pipe pipe;
  ClientLink link(&pipe);
  const uint8_t request[] = {0x41, 0xAA, 0xBB};
  uint8_t rtu[sizeof(request) + 3];
  link.write_array(rtu, write_rtu(rtu, 1, request, sizeof(request)));
  // Unit 1 and 41 00 10 have CRC 0x0050: the frame also checks without its last byte, 0x00.
  const uint8_t response[] = {0x41, 0x00, 0x10};
  link.push(1, 1, response, sizeof(response));
  EXPECT_FALSE(link.pending());
  const size_t n = link.available();
  ASSERT_EQ(n, sizeof(response) + 3);
  uint8_t taken[sizeof(response) + 3];
  ASSERT_TRUE(link.read_array(taken, n));
  // The hub ends a frame whose function code gives no length at the last CRC that checks.
  EXPECT_EQ(modbus_base::helpers::find_frame_end_by_crc(taken, n), n);
}

TEST(ModbusTcpUartClient, AReplyLongerThanItsByteCountIsDropped) {
  const uint8_t too_long[] = {0x03, 0x02, 0x12, 0x34, 0x56};
  Pipe pipe;
  ClientLink link(&pipe);
  link.arm(1);
  link.push(1, 1, too_long, sizeof(too_long));
  EXPECT_EQ(link.available(), 0u);
  EXPECT_TRUE(link.pending());
}

}  // namespace
}  // namespace esphome::modbus_tcp_uart::testing

#endif  // USE_HOST
