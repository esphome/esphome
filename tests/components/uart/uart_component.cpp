#include "common.h"

namespace esphome::uart::testing {

TEST(UARTComponentTest, SetGetBaudRate) {
  MockUARTComponent mock;
  mock.set_baud_rate(38400);
  EXPECT_EQ(mock.get_baud_rate(), 38400);
}

TEST(UARTComponentTest, SetGetStopBits) {
  MockUARTComponent mock;
  mock.set_stop_bits(2);
  EXPECT_EQ(mock.get_stop_bits(), 2);
}

TEST(UARTComponentTest, SetGetDataBits) {
  MockUARTComponent mock;
  mock.set_data_bits(7);
  EXPECT_EQ(mock.get_data_bits(), 7);
}

TEST(UARTComponentTest, SetGetParity) {
  MockUARTComponent mock;
  mock.set_parity(UARTParityOptions::UART_CONFIG_PARITY_EVEN);
  EXPECT_EQ(mock.get_parity(), UARTParityOptions::UART_CONFIG_PARITY_EVEN);
}

struct CharTimeCase {
  uint32_t baud;
  uint8_t data_bits, stop_bits;
  UARTParityOptions parity;
  uint8_t bits;
  uint32_t one_char_us, seven_chars_us;
};

// 0 data or stop bits means the framing was never set: 8N1. No baud rate gives no time.
static constexpr CharTimeCase CHAR_TIME_CASES[] = {
    {9600, 8, 1, UART_CONFIG_PARITY_NONE, 10, 1042, 7292}, {9600, 8, 1, UART_CONFIG_PARITY_EVEN, 11, 1146, 8021},
    {115200, 7, 2, UART_CONFIG_PARITY_ODD, 11, 96, 669},   {9600, 0, 0, UART_CONFIG_PARITY_NONE, 10, 1042, 7292},
    {0, 8, 1, UART_CONFIG_PARITY_NONE, 10, 0, 0},
};

TEST(UARTComponentTest, CharacterTimeFollowsTheFraming) {
  for (const auto &c : CHAR_TIME_CASES) {
    MockUARTComponent mock;
    mock.set_baud_rate(c.baud);
    mock.set_data_bits(c.data_bits);
    mock.set_stop_bits(c.stop_bits);
    mock.set_parity(c.parity);
    EXPECT_EQ(mock.get_bits_per_char(), c.bits) << c.baud;
    EXPECT_EQ(mock.chars_to_us(1), c.one_char_us) << c.baud;
    EXPECT_EQ(mock.chars_to_us(7), c.seven_chars_us) << c.baud;
  }
}

TEST(UARTComponentTest, SetGetRxBufferSize) {
  MockUARTComponent mock;
  mock.set_rx_buffer_size(128);
  EXPECT_EQ(mock.get_rx_buffer_size(), 128);
}

TEST(UARTComponentTest, WriteArrayVector) {
  MockUARTComponent mock;
  std::vector<uint8_t> data = {10, 20, 30};
  mock.write_array(data);
  EXPECT_EQ(mock.written_data, data);
}
TEST(UARTComponentTest, WriteByte) {
  MockUARTComponent mock;
  uint8_t byte = 0x79;
  mock.write_byte(byte);
  EXPECT_EQ(mock.written_data.size(), 1);
  EXPECT_EQ(mock.written_data[0], byte);
}

TEST(UARTComponentTest, WriteStr) {
  MockUARTComponent mock;
  const char *str = "Hello";
  std::vector<uint8_t> captured;
  mock.write_str(str);
  EXPECT_EQ(mock.written_data.size(), strlen(str));
  EXPECT_EQ(0, strncmp(str, (const char *) mock.written_data.data(), mock.written_data.size()));
}

// Tests for wrapper methods forwarding to pure virtual read_array
TEST(UARTComponentTest, ReadByteSuccess) {
  MockUARTComponent mock;
  uint8_t value = 0;
  EXPECT_CALL(mock, read_array(&value, 1)).WillOnce(Return(true));
  EXPECT_TRUE(mock.read_byte(&value));
}

TEST(UARTComponentTest, ReadByteFailure) {
  MockUARTComponent mock;
  uint8_t value = 0xFF;
  EXPECT_CALL(mock, read_array(&value, 1)).WillOnce(Return(false));
  EXPECT_FALSE(mock.read_byte(&value));
}

}  // namespace esphome::uart::testing
