#pragma once

#include <cstdint>

namespace esphome::lr2021 {

// Commands are 16 bit, sent MSB first
enum LR2021Command : uint16_t {
  CMD_NOP = 0x0000,
  CMD_READ_RX_FIFO = 0x0001,
  CMD_WRITE_TX_FIFO = 0x0002,
  CMD_WRITE_REG_MEM_32 = 0x0104,
  CMD_WRITE_REG_MEM_MASK_32 = 0x0105,
  CMD_READ_REG_MEM_32 = 0x0106,
  CMD_GET_VERSION = 0x0101,
  CMD_GET_ERRORS = 0x0110,
  CMD_CLEAR_ERRORS = 0x0111,
  CMD_GET_RX_FIFO_LEVEL = 0x011C,
  CMD_SET_DIO_FUNCTION = 0x0112,
  CMD_SET_DIO_IRQ_CONFIG = 0x0115,
  CMD_CLEAR_IRQ = 0x0116,
  CMD_CLEAR_RX_FIFO = 0x011E,
  CMD_CLEAR_TX_FIFO = 0x011F,
  CMD_SET_TCXO_MODE = 0x0120,
  CMD_SET_REG_MODE = 0x0121,
  CMD_CALIBRATE = 0x0122,
  CMD_CALIB_FRONT_END = 0x0123,
  CMD_SET_SLEEP = 0x0127,
  CMD_SET_STANDBY = 0x0128,
  CMD_SET_RF_FREQUENCY = 0x0200,
  CMD_SET_RX_PATH = 0x0201,
  CMD_SET_PA_CONFIG = 0x0202,
  CMD_SET_TX_PARAMS = 0x0203,
  CMD_SET_RX_TX_FALLBACK_MODE = 0x0206,
  CMD_SET_PACKET_TYPE = 0x0207,
  CMD_GET_RSSI_INST = 0x020B,
  CMD_SET_RX = 0x020C,
  CMD_SET_TX = 0x020D,
  CMD_GET_RX_PKT_LENGTH = 0x0212,
  CMD_SET_LORA_MODULATION_PARAMS = 0x0220,
  CMD_SET_LORA_PACKET_PARAMS = 0x0221,
  CMD_SET_LORA_SYNCH_TIMEOUT = 0x0222,
  CMD_SET_LORA_SYNCWORD = 0x0223,
  CMD_GET_LORA_PACKET_STATUS = 0x022A,
  CMD_SET_GFSK_MODULATION_PARAMS = 0x0240,
  CMD_SET_GFSK_PACKET_PARAMS = 0x0241,
  CMD_SET_GFSK_WHITENING_PARAMS = 0x0242,
  CMD_SET_GFSK_CRC_PARAMS = 0x0243,
  CMD_SET_GFSK_SYNCWORD = 0x0244,
  CMD_GET_GFSK_PACKET_STATUS = 0x0247,
};

// Registers written by the DC-DC workaround from Semtech's lr20xx driver (lr20xx_workarounds.c)
static constexpr uint32_t REG_DCDC_FREQ_LF = 0x80004C;
static constexpr uint32_t REG_DCDC_SWITCHER = 0xF20024;
static constexpr uint32_t REG_DCDC_ADC_CTRL = 0xF40200;

// Interrupt flags, in the status bytes and for SetDioIrqConfig
enum LR2021Irq : uint32_t {
  IRQ_NONE = 0,
  IRQ_PREAMBLE_DETECTED = 1UL << 5,
  // LoRa header valid, or FSK sync word valid
  IRQ_SYNC_HEADER_VALID = 1UL << 6,
  IRQ_LORA_HEADER_ERROR = 1UL << 9,
  IRQ_ERROR = 1UL << 16,
  IRQ_CMD_ERROR = 1UL << 17,
  IRQ_RX_DONE = 1UL << 18,
  IRQ_TX_DONE = 1UL << 19,
  IRQ_TIMEOUT = 1UL << 21,
  IRQ_CRC_ERROR = 1UL << 22,
  IRQ_LEN_ERROR = 1UL << 23,
  IRQ_ALL = 0xFFFFFFFFUL,
};

// The command status in bits 3:1 of the first status byte
enum LR2021CommandStatus : uint8_t {
  CMD_STATUS_FAIL = 0,
  CMD_STATUS_PERR = 1,
  CMD_STATUS_OK = 2,
  CMD_STATUS_DAT = 3,
};

// Device errors from GetErrors
static constexpr uint16_t ERROR_HF_XOSC_START = 1 << 0;
static constexpr uint16_t ERROR_SRC_SATURATION_CALIB = 1 << 14;

enum LR2021PacketType : uint8_t {
  PACKET_TYPE_LORA = 0x00,
  PACKET_TYPE_GFSK = 0x02,
};

enum LR2021StandbyMode : uint8_t {
  STDBY_RC = 0x00,
  STDBY_XOSC = 0x01,
};

enum LR2021FallbackMode : uint8_t {
  FALLBACK_STDBY_RC = 0x01,
  FALLBACK_STDBY_XOSC = 0x02,
};

enum LR2021Regulator : uint8_t {
  REGULATOR_LDO = 0x00,
  REGULATOR_DCDC = 0x02,
};

// Reference voltages on VTCXO, as for the SX126x
enum LR2021TcxoVoltage : uint8_t {
  TCXO_CTRL_1_6V = 0x00,
  TCXO_CTRL_1_7V = 0x01,
  TCXO_CTRL_1_8V = 0x02,
  TCXO_CTRL_2_2V = 0x03,
  TCXO_CTRL_2_4V = 0x04,
  TCXO_CTRL_2_7V = 0x05,
  TCXO_CTRL_3_0V = 0x06,
  TCXO_CTRL_3_3V = 0x07,
  TCXO_CTRL_NONE = 0xFF,
};

enum LR2021LoraCr : uint8_t {
  LORA_CR_4_5 = 0x01,
  LORA_CR_4_6 = 0x02,
  LORA_CR_4_7 = 0x03,
  LORA_CR_4_8 = 0x04,
};

enum LR2021PulseShape : uint8_t {
  NO_FILTER = 0x00,
  GAUSSIAN_BT_0_3 = 0x04,
  GAUSSIAN_BT_0_5 = 0x05,
  GAUSSIAN_BT_0_7 = 0x06,
  GAUSSIAN_BT_1_0 = 0x07,
};

// PA ramp times, in the units of SetTxParams
enum LR2021RampTime : uint8_t {
  PA_RAMP_2 = 0x00,
  PA_RAMP_4 = 0x01,
  PA_RAMP_8 = 0x02,
  PA_RAMP_16 = 0x03,
  PA_RAMP_32 = 0x04,
  PA_RAMP_48 = 0x05,
  PA_RAMP_64 = 0x06,
  PA_RAMP_80 = 0x07,
  PA_RAMP_96 = 0x08,
  PA_RAMP_112 = 0x09,
  PA_RAMP_128 = 0x0A,
  PA_RAMP_144 = 0x0B,
  PA_RAMP_160 = 0x0C,
  PA_RAMP_176 = 0x0D,
  PA_RAMP_192 = 0x0E,
  PA_RAMP_208 = 0x0F,
  PA_RAMP_240 = 0x10,
  PA_RAMP_272 = 0x11,
  PA_RAMP_304 = 0x12,
};

// GFSK packet formats and CRC types
static constexpr uint8_t GFSK_PACKET_FIXED = 0x00;
static constexpr uint8_t GFSK_PACKET_VARIABLE_8BIT = 0x01;
static constexpr uint8_t GFSK_CRC_INVERTED = 0x08;

// SetDioFunction
static constexpr uint8_t DIO_FUNCTION_IRQ = 0x10;
static constexpr uint8_t DIO_SLEEP_PULL_UP = 0x02;
static constexpr uint8_t DIO_SLEEP_PULL_DOWN = 0x01;

static constexpr uint8_t CALIBRATE_ALL = 0x6F;
static constexpr uint8_t SLEEP_RETAIN_CONFIG = 0x02;
static constexpr uint8_t RX_PATH_LF = 0x00;
// SetRx and SetTx timeouts count periods of the 32.768 kHz clock
static constexpr uint32_t RX_CONTINUOUS = 0xFFFFFF;
// RX that stops after one packet, with no timeout
static constexpr uint32_t RX_SINGLE = 0;

}  // namespace esphome::lr2021
