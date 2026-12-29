#include <gtest/gtest.h>

#include <cstdint>
#include <span>
#include <vector>

#include "common.h"
#include "esphome/components/modbus/modbus.h"

namespace esphome::modbus::testing {

namespace {

// Records custom-response dispatches so tests can assert an unknown-length frame reached the device.
class CustomRecordingDevice : public ModbusClientDevice {
 public:
  using ModbusClientDevice::ModbusClientDevice;
  void on_custom_response(std::span<const uint8_t> request_pdu, std::span<const uint8_t> response_pdu,
                          ResponseStatus status) override {
    this->requests.emplace_back(request_pdu.begin(), request_pdu.end());
    this->responses.emplace_back(response_pdu.begin(), response_pdu.end());
    this->statuses.push_back(status);
  }
  std::vector<std::vector<uint8_t>> requests;
  std::vector<std::vector<uint8_t>> responses;
  std::vector<ResponseStatus> statuses;
};

// Every handler keeps its ILLEGAL_FUNCTION default; the hub's dispatch is what is under test.
class SilentServerDevice : public ModbusServerDevice {};

// Records every response PDU, whatever its function code.
class RawRecordingDevice : public ModbusClientDevice {
 public:
  using ModbusClientDevice::ModbusClientDevice;
  void on_response(std::span<const uint8_t> request_pdu, std::span<const uint8_t> response_pdu) override {
    this->responses.push_back(vec(response_pdu));
  }
  std::vector<std::vector<uint8_t>> responses;
};

// Moves the last received byte far into the past, so the next loop finds the line quiet.
class TestClientHub : public ModbusClientHub {
 public:
  void go_quiet() { this->last_modbus_byte_ -= 1000000; }
  bool rx_buffer_empty() const { return this->rx_buffer_.empty(); }
};

// Drives full client frames through the server hub's receive path (same shape as the broadcast tests).
class TestServerHub : public ModbusServerHub {
 public:
  void go_quiet() { this->last_modbus_byte_ -= 1000000; }
  bool tx_blocked() override { return false; }

  // Builds a complete client frame (address + FC + data + CRC) and runs the full receive-side parser.
  // Returns true once the buffer has fully drained.
  bool run_receive_parser_for_test(uint8_t address, uint8_t function_code, std::span<const uint8_t> data) {
    this->rx_buffer_.clear();
    this->rx_buffer_.reserve(data.size() + 4);
    this->rx_buffer_.push_back(address);
    this->rx_buffer_.push_back(function_code);
    this->rx_buffer_.insert(this->rx_buffer_.end(), data.begin(), data.end());
    uint16_t crc = crc16(this->rx_buffer_.data(), this->rx_buffer_.size());
    this->rx_buffer_.push_back(crc & 0xFF);
    this->rx_buffer_.push_back(crc >> 8);
    this->last_modbus_byte_ = this->last_receive_check_ - 1000000;  // the line has gone quiet
    this->parse_modbus_frames();
    return this->rx_buffer_.empty();
  }
};

// Keeps the real tx_blocked(), so a reply waits while stray bytes are still in the receive buffer.
class QuietServerHub : public ModbusServerHub {
 public:
  void go_quiet() { this->last_modbus_byte_ -= 1000000; }
};

}  // namespace

// The frame-length parsers have explicit cases for exactly these 13 codes; every other value - the
// assigned-but-unimplemented management codes, both user-defined ranges, and all unassigned codes -
// must classify as unknown length. Exception replies are always the 2-byte spec shape, so every
// 0x80-set code is known length.
TEST(ModbusUnknownFunction, HelperMatchesParserCoverage) {
  for (uint8_t fc : {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x0F, 0x10, 0x14, 0x15, 0x16, 0x17, 0x18}) {
    EXPECT_FALSE(helpers::is_function_code_unknown_length(fc)) << "fc 0x" << std::hex << int(fc);
  }
  for (uint8_t fc : {0x07, 0x08, 0x0B, 0x0C, 0x11, 0x2A, 0x41, 0x48, 0x49, 0x64, 0x6E, 0x00, 0x7F}) {
    EXPECT_TRUE(helpers::is_function_code_unknown_length(fc)) << "fc 0x" << std::hex << int(fc);
  }
  // Every exception-flagged code is known length (the 2-byte spec exception shape), whatever its base.
  EXPECT_FALSE(helpers::is_function_code_unknown_length(0x83));
  EXPECT_FALSE(helpers::is_function_code_unknown_length(0x87));
  EXPECT_FALSE(helpers::is_function_code_unknown_length(0xC9));
  // Strictly wider than the user-defined ranges below 0x80: every non-exception custom code is
  // unknown-length, but not vice versa.
  for (int fc = 0; fc <= 0x7F; fc++) {
    if (helpers::is_function_code_custom(fc))
      EXPECT_TRUE(helpers::is_function_code_unknown_length(fc)) << "fc 0x" << std::hex << fc;
  }
  EXPECT_FALSE(helpers::is_function_code_custom(0x49));

  // Derived contract check: the helper must say "unknown" exactly when both length parsers fall
  // through to default. With a zero-filled max-size PDU every explicit case returns at least 2
  // (file records bottom out at 2, FIFO at 3) and only default returns MIN_PDU_SIZE, so comparing
  // against MIN_PDU_SIZE detects a case added to either switch without updating the helper. Both
  // parsers early-return the 2-byte exception shape above 0x7F, which the helper's own exception
  // early-return mirrors, so the whole byte range is covered.
  for (int fc = 0; fc <= 0xFF; fc++) {
    const uint8_t pdu[MAX_PDU_SIZE] = {static_cast<uint8_t>(fc)};  // zero header fields
    EXPECT_EQ(helpers::is_function_code_unknown_length(fc),
              helpers::client_pdu_length(pdu, sizeof(pdu)) == MIN_PDU_SIZE)
        << "client_pdu_length disagrees for fc 0x" << std::hex << fc;
    EXPECT_EQ(helpers::is_function_code_unknown_length(fc),
              helpers::server_pdu_length(pdu, sizeof(pdu)) == MIN_PDU_SIZE)
        << "server_pdu_length disagrees for fc 0x" << std::hex << fc;
  }
}

// Broadcastable = writes plus unknown codes (possible vendor writes); everything known to expect a
// reply is not. Classifies the underlying code: the exception bit masks off first (0x85 as 0x05).
TEST(ModbusUnknownFunction, BroadcastableClassification) {
  for (uint8_t fc : {0x05, 0x06, 0x0F, 0x10, 0x16, 0x49, 0x63, 0x6E, 0x85, 0xC9}) {
    EXPECT_TRUE(helpers::is_function_code_broadcastable(fc)) << "fc 0x" << std::hex << int(fc);
  }
  for (uint8_t fc : {0x01, 0x02, 0x03, 0x04, 0x14, 0x15, 0x17, 0x18, 0x83, 0x97}) {
    EXPECT_FALSE(helpers::is_function_code_broadcastable(fc)) << "fc 0x" << std::hex << int(fc);
  }
}

// A response with a function code outside the user-defined ranges (0x49) has no length case in
// server_pdu_length(), so the frame ends where its CRC checks - the same way user-defined codes end.
// Frame: address + FC 0x49 + 3 data bytes + CRC = 7 bytes. Nothing follows it, so it is taken once the
// line goes quiet.
TEST(ModbusUnknownFunction, ClientParsesUnknownLengthResponse) {
  InjectableUART uart;
  TestClientHub hub;
  hub.set_uart_parent(&uart);
  hub.setup();  // computes frame timing from the baud rate
  CustomRecordingDevice device(&hub, 0x02);

  const uint8_t request[] = {0x49, 0x01};
  ASSERT_TRUE(device.queue_pdu(request));
  hub.loop();  // transmit
  ASSERT_FALSE(uart.written.empty());

  const uint8_t response_pdu[] = {0x49, 0x02, 0xAA, 0xBB};
  uart.inject_frame(0x02, response_pdu);
  hub.loop();  // receive
  hub.go_quiet();
  hub.loop();  // parse + match + dispatch

  ASSERT_EQ(device.responses.size(), 1u);
  EXPECT_EQ(device.requests[0], std::vector<uint8_t>(request, request + sizeof(request)));
  EXPECT_EQ(device.responses[0], std::vector<uint8_t>(response_pdu, response_pdu + sizeof(response_pdu)));
  EXPECT_FALSE(device.statuses[0].has_value());
}

// The server side of the same gap: a request with FC 0x49 for a registered device must parse (its end
// found by CRC again) so the hub can answer ILLEGAL_FUNCTION per the spec, instead of silence.
TEST(ModbusUnknownFunction, ServerRepliesIllegalFunctionToUnknownLengthRequest) {
  TestServerHub hub;
  RecordingUART uart;
  hub.set_uart_parent(&uart);

  SilentServerDevice device;
  device.set_address(0x02);
  hub.register_device(&device);

  const uint8_t data[] = {0x02, 0xAA, 0xBB};
  ASSERT_TRUE(hub.run_receive_parser_for_test(0x02, 0x49, data));

  // Address + FC with exception flag + ILLEGAL_FUNCTION.
  const uint8_t illegal_function[] = {0xC9, 0x01};
  EXPECT_EQ(uart.written, rtu_frame(0x02, illegal_function));
}

// A function code without a known length ends at the first length whose CRC checks and that a whole frame follows;
// without one it ends, once the line is quiet, at the last length whose CRC checks, so 0x00 bytes right behind it are
// taken in. Each case is a read, a second read before the line goes quiet, a quiet line, a read after it and a quiet
// line again.
struct QuietLineCase {
  const char *name;
  std::vector<uint8_t> first_read;
  std::vector<uint8_t> before_quiet;
  std::vector<uint8_t> after_quiet;
  std::vector<std::vector<uint8_t>> responses;
};

static std::vector<uint8_t> join(std::vector<uint8_t> a, std::span<const uint8_t> b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

// 02 49 02 AA 51 has CRC 0x0055 and 02 49 C1 has 0x0026, both sent low byte first, so each frame ends in 0x00 and its
// CRC already checks one byte early. 02 49 02 AA BB has CRC D4 8F. 00 06 00 01 00 05 is a broadcast write.
static const std::vector<uint8_t> CRC_ENDS_IN_ZERO = {0x49, 0x02, 0xAA, 0x51};
static const std::vector<uint8_t> ONE_DATA_BYTE = {0x49, 0xC1};
static const std::vector<uint8_t> REPLY = {0x49, 0x02, 0xAA, 0xBB};
static const std::vector<uint8_t> REPLY_AND_CRC_LOW = {0x49, 0x02, 0xAA, 0xBB, 0xD4};
static const std::vector<uint8_t> REPLY_AND_CRC = {0x49, 0x02, 0xAA, 0xBB, 0xD4, 0x8F};
static const std::vector<uint8_t> BROADCAST_WRITE = {0x06, 0x00, 0x01, 0x00, 0x05};
static const std::vector<uint8_t> OTHER_DEVICE = {0x49, 0x01, 0xCC};
static const std::vector<uint8_t> ZERO = {0x00};
static const std::vector<uint8_t> TWO_ZEROS = {0x00, 0x00};
static const std::vector<uint8_t> NOISE = {0xFF};

static std::vector<uint8_t> without_last(std::vector<uint8_t> bytes) {
  bytes.pop_back();
  return bytes;
}

TEST(ModbusUnknownFunction, ClientFindsResponseEnd) {
  const QuietLineCase cases[] = {
      {"crc ends in zero", rtu_frame(0x02, CRC_ENDS_IN_ZERO), {}, {}, {CRC_ENDS_IN_ZERO}},
      {"one data byte", rtu_frame(0x02, ONE_DATA_BYTE), {}, {}, {ONE_DATA_BYTE}},
      {"pause before the trailing zero", without_last(rtu_frame(0x02, CRC_ENDS_IN_ZERO)), ZERO, {}, {CRC_ENDS_IN_ZERO}},
      {"two zeros after the quiet line", rtu_frame(0x02, REPLY), {}, TWO_ZEROS, {REPLY}},
      {"noise glued on", join(rtu_frame(0x02, REPLY), NOISE), {}, {}, {REPLY}},
      // The CRC moves off 0 at the next frame's address and does not check again at its end, so the frame from
      // device 3 is parsed on its own (and is unexpected, so it is only logged).
      {"another frame glued on", join(rtu_frame(0x02, REPLY), rtu_frame(0x03, OTHER_DEVICE)), {}, {}, {REPLY}},
      // Known limit: a 0x00 behind a frame keeps the CRC at 0, so stray zeros before the quiet line are taken in.
      {"one zero glued on", join(rtu_frame(0x02, REPLY), ZERO), {}, {}, {REPLY_AND_CRC_LOW}},
      {"two zeros glued on", join(rtu_frame(0x02, REPLY), TWO_ZEROS), {}, {}, {REPLY_AND_CRC}},
      {"two zeros before the quiet line", rtu_frame(0x02, REPLY), TWO_ZEROS, {}, {REPLY_AND_CRC}},
      // The address of a broadcast keeps the CRC at 0 too, but the whole broadcast behind it ends the frame there.
      {"broadcast glued on", join(rtu_frame(0x02, REPLY), rtu_frame(0x00, BROADCAST_WRITE)), {}, {}, {REPLY}},
      {"broadcast after a stray zero",
       join(join(rtu_frame(0x02, REPLY), ZERO), rtu_frame(0x00, BROADCAST_WRITE)),
       {},
       {},
       {REPLY_AND_CRC_LOW}},
      {"crc ends in zero, then one zero",
       {0x02, 0x49, 0x02, 0xAA, 0x51, 0x55, 0x00, 0x00},
       {},
       {},
       {{0x49, 0x02, 0xAA, 0x51, 0x55}}},
  };
  for (const QuietLineCase &c : cases) {
    SCOPED_TRACE(c.name);
    InjectableUART uart;
    TestClientHub hub;
    hub.set_uart_parent(&uart);
    hub.setup();
    RawRecordingDevice device(&hub, 0x02);
    const uint8_t request[] = {0x49, 0x01};
    ASSERT_TRUE(device.queue_pdu(request));
    hub.loop();  // transmit

    uart.inject_bytes(c.first_read);
    hub.loop();
    uart.inject_bytes(c.before_quiet);
    hub.loop();
    hub.go_quiet();
    hub.loop();
    uart.inject_bytes(c.after_quiet);
    hub.loop();
    hub.go_quiet();
    hub.loop();

    EXPECT_EQ(device.responses, c.responses);
    EXPECT_TRUE(hub.rx_buffer_empty());
  }
}

// The same rule for a request to a server hub, which answers ILLEGAL_FUNCTION once it takes the request. Stray zeros
// are taken into the request; other stray bytes left behind it hold the reply until a new frame arrives, which drops
// it.
struct ServerQuietLineCase {
  const char *name;
  std::vector<uint8_t> first_read;
  std::vector<uint8_t> before_quiet;
  std::vector<uint8_t> written;
};

TEST(ModbusUnknownFunction, ServerFindsRequestEnd) {
  const uint8_t illegal_function[] = {0xC9, 0x01};
  const std::vector<uint8_t> reply = rtu_frame(0x02, illegal_function);
  const ServerQuietLineCase cases[] = {
      {"crc ends in zero", rtu_frame(0x02, CRC_ENDS_IN_ZERO), {}, reply},
      {"pause before the trailing zero", without_last(rtu_frame(0x02, CRC_ENDS_IN_ZERO)), ZERO, reply},
      {"two zeros glued on", join(rtu_frame(0x02, REPLY), TWO_ZEROS), {}, reply},
      {"noise glued on", join(rtu_frame(0x02, REPLY), NOISE), {}, {}},
  };
  for (const ServerQuietLineCase &c : cases) {
    SCOPED_TRACE(c.name);
    InjectableUART uart;
    QuietServerHub hub;
    hub.set_uart_parent(&uart);
    hub.setup();
    SilentServerDevice device;
    device.set_address(0x02);
    hub.register_device(&device);

    uart.inject_bytes(c.first_read);
    hub.loop();
    uart.inject_bytes(c.before_quiet);
    hub.loop();
    hub.go_quiet();
    hub.loop();

    EXPECT_EQ(uart.written, c.written);
  }
}

// A frame whose CRC ends in 0x00, split right before that byte: the first read already passes the CRC, but a frame
// without a known length is only taken once the line is quiet, so it is taken whole.
TEST(ModbusUnknownFunction, ClientWaitsWhenReadSplitsBeforeTrailingZero) {
  InjectableUART uart;
  TestClientHub hub;
  hub.set_uart_parent(&uart);
  hub.setup();
  RawRecordingDevice device(&hub, 0x02);
  const uint8_t request[] = {0x49, 0x01};
  ASSERT_TRUE(device.queue_pdu(request));
  hub.loop();  // transmit

  const std::vector<uint8_t> frame = rtu_frame(0x02, CRC_ENDS_IN_ZERO);
  uart.inject_bytes(without_last(frame));
  hub.loop();
  EXPECT_TRUE(device.responses.empty());

  uart.inject_bytes(ZERO);
  hub.loop();
  EXPECT_TRUE(device.responses.empty());  // the line is not quiet yet

  hub.go_quiet();
  hub.loop();
  EXPECT_EQ(device.responses, std::vector<std::vector<uint8_t>>{CRC_ENDS_IN_ZERO});
  EXPECT_TRUE(hub.rx_buffer_empty());
}

// A function code with a known length does not wait for a quiet line: the reply is taken in the loop that reads it.
TEST(ModbusUnknownFunction, ClientTakesKnownLengthResponseWithoutWaiting) {
  InjectableUART uart;
  TestClientHub hub;
  hub.set_uart_parent(&uart);
  hub.setup();
  RawRecordingDevice device(&hub, 0x02);
  const uint8_t request[] = {0x03, 0x00, 0x00, 0x00, 0x01};
  ASSERT_TRUE(device.queue_pdu(request));
  hub.loop();  // transmit

  const std::vector<uint8_t> reply = {0x03, 0x02, 0x12, 0x34};
  uart.inject_frame(0x02, reply);
  hub.loop();

  EXPECT_EQ(device.responses, std::vector<std::vector<uint8_t>>{reply});
}

// The reply without a known length, then another master's broadcast write so long that the buffer fills before it is
// in whole, read in pieces with no quiet line: the reply ends before the broadcast's 0x00 address.
TEST(ModbusUnknownFunction, ClientEndsReplyBeforeLongBroadcast) {
  struct Case {
    uint8_t data_bytes;
    uint8_t registers;
  };
  static constexpr Case CASES[] = {{3, 123}, {96, 75}};  // 7 + 255 and 100 + 159 bytes
  for (const Case &c : CASES) {
    SCOPED_TRACE(c.data_bytes);
    InjectableUART uart;
    TestClientHub hub;
    hub.set_uart_parent(&uart);
    hub.setup();
    RawRecordingDevice device(&hub, 0x02);
    const uint8_t request[] = {0x41, 0x01};
    ASSERT_TRUE(device.queue_pdu(request));
    hub.loop();  // transmit

    std::vector<uint8_t> reply{0x41};
    for (uint8_t i = 0; i < c.data_bytes; i++)
      reply.push_back(static_cast<uint8_t>(i * 7 + 1));
    std::vector<uint8_t> write{0x10, 0x00, 0x00, 0x00, c.registers, static_cast<uint8_t>(c.registers * 2)};
    for (uint8_t i = 0; i < c.registers * 2; i++)
      write.push_back(static_cast<uint8_t>(i + 0x20));
    const std::vector<uint8_t> wire = join(rtu_frame(0x02, reply), rtu_frame(BROADCAST_ADDRESS, write));
    static constexpr size_t PIECE = 16;
    for (size_t at = 0; at < wire.size(); at += PIECE) {
      uart.inject_bytes(std::span<const uint8_t>(wire).subspan(at, std::min(PIECE, wire.size() - at)));
      hub.loop();
    }
    EXPECT_EQ(device.responses, std::vector<std::vector<uint8_t>>{reply});
  }
}

}  // namespace esphome::modbus::testing
