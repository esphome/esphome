#pragma once

#include <cstdint>

namespace esphome::cmt2300a {

// The registers below this address hold the configuration, which code generation works out
static constexpr uint8_t CONFIG_SIZE = 0x60;

static constexpr uint8_t READ_FLAG = 0x80;

enum CMT2300AReg : uint8_t {
  REG_PAYLOAD_LENGTH = 0x46,
  REG_MODE_CONTROL = 0x60,
  REG_MODE_STATUS = 0x61,
  REG_ENABLE_CONTROL = 0x62,
  REG_IO_SELECT = 0x65,
  REG_INT1_CONTROL = 0x66,
  REG_INT2_CONTROL = 0x67,
  REG_INT_ENABLE = 0x68,
  REG_FIFO_CONTROL = 0x69,
  REG_INT_CLEAR1 = 0x6A,
  REG_INT_CLEAR2 = 0x6B,
  REG_FIFO_CLEAR = 0x6C,
  REG_INT_FLAGS = 0x6D,
  REG_FIFO_FLAGS = 0x6E,
  REG_RSSI_DBM = 0x70,
  REG_SOFT_RESET = 0x7F,
};

enum CMT2300ACommand : uint8_t {
  COMMAND_STANDBY = 0x02,
  COMMAND_RX = 0x08,
  COMMAND_SLEEP = 0x10,
  COMMAND_TX = 0x40,
};

enum CMT2300AModeStatus : uint8_t {
  MODE_SLEEP = 0x01,
  MODE_STANDBY = 0x02,
  MODE_RX = 0x05,
  MODE_TX = 0x06,
  MODE_MASK = 0x0F,
  CONFIG_RETAIN = 0x10,
  RESET_PIN_ENABLE = 0x20,
};

enum CMT2300AEnableControl : uint8_t {
  UNLOCK_STOP_ENABLE = 0x20,
};

enum CMT2300AIoSelect : uint8_t {
  GPIO2_INT1 = 0x00,
  GPIO3_INT2 = 0x20,
};

enum CMT2300AIntSource : uint8_t {
  INT_SOURCE_RX_ACTIVE = 0x00,
  INT_SOURCE_TX_DONE = 0x0A,
  INT_SOURCE_PACKET_DONE = 0x19,
  // In the register of INT1, but for both
  INT_ACTIVE_LOW = 0x20,
};

// The same bits in REG_INT_ENABLE and REG_INT_FLAGS, except for TX_DONE
enum CMT2300AInt : uint8_t {
  INT_PACKET_DONE = 0x01,
  INT_CRC_OK = 0x02,
  INT_SYNC_OK = 0x08,
  INT_ENABLE_TX_DONE = 0x20,
  INT_ENABLE_USED = INT_PACKET_DONE | INT_CRC_OK | INT_SYNC_OK | INT_ENABLE_TX_DONE,
};

enum CMT2300AFifoControl : uint8_t {
  FIFO_SPI_WRITE = 0x01,
  FIFO_MERGE = 0x02,  // One FIFO of 64 bytes instead of two of 32
  FIFO_FOR_TX = 0x04,
};

enum CMT2300AFifoFlags : uint8_t {
  RX_FIFO_NOT_EMPTY = 0x20,
};

enum CMT2300AFifoClear : uint8_t {
  FIFO_CLEAR_TX = 0x01,
  FIFO_CLEAR_RX = 0x02,
};

}  // namespace esphome::cmt2300a
