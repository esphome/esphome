#include "esphome/components/virtual_uart/virtual_uart.h"

#ifdef USE_HOST

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace esphome::virtual_uart::testing {

static constexpr uint8_t FRAME[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x01, 0x84, 0x0A};

TEST(VirtualUART, WrittenBytesGoToOnTx) {
  VirtualUART<16> uart;
  std::vector<std::vector<uint8_t>> sent;
  uart.add_on_tx_callback([&sent](std::span<const uint8_t> data) { sent.emplace_back(data.begin(), data.end()); });
  uart.write_array(FRAME, sizeof(FRAME));
  uart.write_byte(0x55);
  ASSERT_EQ(sent.size(), 2u);
  EXPECT_EQ(sent[0], std::vector<uint8_t>(std::begin(FRAME), std::end(FRAME)));
  EXPECT_EQ(sent[1], std::vector<uint8_t>{0x55});
}

TEST(VirtualUART, OnTxThatWritesToItsOwnUartIsDropped) {
  VirtualUART<16> uart;
  int calls = 0;
  // An echo to the same UART would call on_tx again without end
  uart.add_on_tx_callback([&uart, &calls](std::span<const uint8_t> data) {
    calls++;
    uart.write_array(data.data(), data.size());
  });
  uart.write_byte(0x55);
  EXPECT_EQ(calls, 1);
  // The next write is passed on again
  uart.write_byte(0x56);
  EXPECT_EQ(calls, 2);
}

// inject_progmem() is the ESP8266 path for constant payloads; on host it reads plain memory
TEST(VirtualUART, InjectedBytesAreRead) {
  for (bool progmem : {false, true}) {
    VirtualUART<16> uart;
    progmem ? uart.inject_progmem(FRAME, sizeof(FRAME)) : uart.inject(FRAME, sizeof(FRAME));
    ASSERT_EQ(uart.available(), sizeof(FRAME));
    uint8_t out[sizeof(FRAME)];
    ASSERT_TRUE(uart.read_array(out, sizeof(out)));
    EXPECT_EQ(out[0], 0x01);
    EXPECT_EQ(out[7], 0x0A);
  }
}

TEST(VirtualUART, BlockThatDoesNotFitIsDropped) {
  for (bool progmem : {false, true}) {
    VirtualUART<4> uart;
    progmem ? uart.inject_progmem(FRAME, sizeof(FRAME)) : uart.inject(FRAME, sizeof(FRAME));
    EXPECT_EQ(uart.available(), 0u);
  }
}

#ifdef USE_UART_RX_SINK
class RecordingSink : public uart::UARTSink {
 public:
  void on_block(const uint8_t *data, size_t len) override { this->blocks.emplace_back(data, data + len); }

  std::vector<std::vector<uint8_t>> blocks;
};

// A bridged virtual_uart: a constant payload on ESP8266 goes through inject_progmem() and must reach the sink too
TEST(VirtualUART, InjectedBlockGoesToTheSinkWhole) {
  for (bool progmem : {false, true}) {
    VirtualUART<16> uart;
    RecordingSink sink;
    uart.set_rx_sink(&sink);
    progmem ? uart.inject_progmem(FRAME, sizeof(FRAME)) : uart.inject(FRAME, sizeof(FRAME));
    ASSERT_EQ(sink.blocks.size(), 1u);
    EXPECT_EQ(sink.blocks[0], std::vector<uint8_t>(std::begin(FRAME), std::end(FRAME)));
    EXPECT_EQ(uart.available(), 0u);
  }
}
#endif

}  // namespace esphome::virtual_uart::testing

#endif  // USE_HOST
