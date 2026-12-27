#include "sx126x_commands.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

#include <cmath>
#include <cstring>

namespace esphome::sx126x {
static constexpr uint16_t RAMP[8] PROGMEM = {10, 20, 40, 80, 200, 800, 1700, 3400};
// Aligned 32 bit loads from flash are safe on ESP8266, so this table is read directly
static constexpr uint32_t BW_HZ[31] PROGMEM = {4800,   5800,   7300,   9700,   11700,  14600,  19500,  23400,
                                               29300,  39000,  46900,  58600,  78200,  93800,  117300, 156200,
                                               187200, 234300, 312000, 373600, 467000, 7810,   10420,  15630,
                                               20830,  31250,  41670,  62500,  125000, 250000, 500000};
static constexpr uint8_t BW_LORA[10] PROGMEM = {LORA_BW_7810,   LORA_BW_10420, LORA_BW_15630, LORA_BW_20830,
                                                LORA_BW_31250,  LORA_BW_41670, LORA_BW_62500, LORA_BW_125000,
                                                LORA_BW_250000, LORA_BW_500000};
static constexpr uint8_t BW_FSK[21] PROGMEM = {
    FSK_BW_4800,   FSK_BW_5800,   FSK_BW_7300,   FSK_BW_9700,   FSK_BW_11700,  FSK_BW_14600,  FSK_BW_19500,
    FSK_BW_23400,  FSK_BW_29300,  FSK_BW_39000,  FSK_BW_46900,  FSK_BW_58600,  FSK_BW_78200,  FSK_BW_93800,
    FSK_BW_117300, FSK_BW_156200, FSK_BW_187200, FSK_BW_234300, FSK_BW_312000, FSK_BW_373600, FSK_BW_467000};

// OCP (Over Current Protection) values
static constexpr uint8_t OCP_80MA = 0x18;   // 80 mA max current
static constexpr uint8_t OCP_140MA = 0x38;  // 140 mA max current

// RX gain register value (datasheet section 9.6)
static constexpr uint8_t RX_GAIN_BOOSTED = 0x96;

// LoRa low data rate optimization threshold
static constexpr float LOW_DATA_RATE_OPTIMIZE_THRESHOLD = 16.38f;  // 16.38 ms

void SX126xCommands::read_opcode_(uint8_t opcode, uint8_t *data, uint8_t size) {
  const uint8_t header[] = {opcode, 0};
  this->spi_device_.read(header, {data, size});
}

void SX126xCommands::write_opcode_(uint8_t opcode, const uint8_t *data, uint8_t size) {
  this->spi_device_.write({&opcode, 1}, {data, size});
}

void SX126xCommands::read_register_(uint16_t reg, uint8_t *data, uint8_t size) {
  const uint8_t header[] = {RADIO_READ_REGISTER, static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg), 0};
  this->spi_device_.read(header, {data, size});
}

void SX126xCommands::write_register_(uint16_t reg, const uint8_t *data, uint8_t size) {
  const uint8_t header[] = {RADIO_WRITE_REGISTER, static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg)};
  this->spi_device_.write(header, {data, size});
}

ConfigurationResult SX126xCommands::configure(const RadioProfile &profile, std::span<char, 16> version,
                                              AppliedProfile &applied) {
  applied.frequency = profile.frequency;
  applied.modulation = profile.modulation;
  applied.rx_start = profile.rx_start;
  applied.cc1101_framing = profile.cc1101_framing && profile.modulation != PACKET_TYPE_LORA;
  applied.payload_length = applied.uses_cc1101_framing() ? 0 : profile.payload_length;
  if (applied.uses_cc1101_framing())
    applied.first_byte_wait_us = 16000000 / profile.bitrate;
  applied.preamble_hold_ms = preamble_hold_ms(profile);
  this->receiving_ = false;
  this->rx_boosted_gain_ = profile.rx_boosted_gain;
  encode_packet_params(profile, applied);
  uint8_t buf[8];
  // wakeup
  this->read_opcode_(RADIO_GET_STATUS, nullptr, 0);

  // config tcxo
  if (profile.tcxo_voltage != TCXO_CTRL_NONE) {
    uint32_t delay = profile.tcxo_delay >> 6;
    buf[0] = profile.tcxo_voltage;
    put_be24(buf + 1, delay);
    this->write_opcode_(RADIO_SET_TCXOMODE, buf, 4);
    buf[0] = 0x7F;
    this->write_opcode_(RADIO_CALIBRATE, buf, 1);
  }

  // clear errors
  buf[0] = 0x00;
  buf[1] = 0x00;
  this->write_opcode_(RADIO_CLR_ERROR, buf, 2);

  // rf switch
  if (profile.rf_switch) {
    buf[0] = 0x01;
    this->write_opcode_(RADIO_SET_RFSWITCHMODE, buf, 1);
  }

  // check silicon version to make sure hw is ok
  this->read_register_(REG_VERSION_STRING, reinterpret_cast<uint8_t *>(version.data()), version.size());
  if (!this->spi_device_.ok()) {
    return ConfigurationResult::CONFIGURATION_RESULT_BUSY_TIMEOUT;
  }
  version[version.size() - 1] = '\0';
  if (strncmp(version.data(), "SX126", 5) != 0 && strncmp(version.data(), "LLCC68", 6) != 0) {
    return ConfigurationResult::CONFIGURATION_RESULT_UNSUPPORTED;
  }

  // setup packet type
  buf[0] = profile.modulation;
  this->write_opcode_(RADIO_SET_PACKETTYPE, buf, 1);

  // calibrate image
  this->calibrate_image(profile.frequency);

  this->set_frequency(profile.frequency);

  // configure pa
  int8_t pa_power = profile.pa_power;
  if (profile.sx1261) {
    // the following values were taken from section 13.1.14.1 table 13-21
    // in rev 2.1 of the datasheet
    if (pa_power == 15) {
      uint8_t cfg[4] = {0x06, 0x00, 0x01, 0x01};
      this->write_opcode_(RADIO_SET_PACONFIG, cfg, 4);
    } else {
      uint8_t cfg[4] = {0x04, 0x00, 0x01, 0x01};
      this->write_opcode_(RADIO_SET_PACONFIG, cfg, 4);
    }
    pa_power = clamp(pa_power, (int8_t) -3, (int8_t) 14);
    buf[0] = OCP_80MA;
    this->write_register_(REG_OCP, buf, 1);
  } else {
    // the following values were taken from section 13.1.14.1 table 13-21
    // in rev 2.1 of the datasheet
    uint8_t cfg[4] = {0x04, 0x07, 0x00, 0x01};
    this->write_opcode_(RADIO_SET_PACONFIG, cfg, 4);
    pa_power = clamp(pa_power, (int8_t) -3, (int8_t) 22);
    buf[0] = OCP_140MA;
    this->write_register_(REG_OCP, buf, 1);
  }
  buf[0] = pa_power;
  buf[1] = profile.pa_ramp;
  this->write_opcode_(RADIO_SET_TXPARAMS, buf, 2);

  // configure modem
  if (profile.modulation == PACKET_TYPE_LORA) {
    // set modulation params
    float duration = 1000.0f * (1UL << profile.spreading_factor) / BW_HZ[profile.bandwidth];
    buf[0] = profile.spreading_factor;
    buf[1] = progmem_read_byte(&BW_LORA[profile.bandwidth - SX126X_BW_7810]);
    buf[2] = profile.coding_rate;
    buf[3] = (duration > LOW_DATA_RATE_OPTIMIZE_THRESHOLD) ? 0x01 : 0x00;
    this->write_opcode_(RADIO_SET_MODULATIONPARAMS, buf, 4);

    // set packet params and sync word
    this->write_opcode_(RADIO_SET_PACKETPARAMS, applied.packet_params.data(), applied.packet_params_size);
    if (profile.sync_size == 2) {
      this->write_register_(REG_LORA_SYNCWORD, profile.sync_value.data(), profile.sync_size);
    }
  } else {
    // set modulation params
    uint32_t bitrate = ((uint64_t) XTAL_FREQ * 32) / profile.bitrate;
    uint32_t fdev = ((uint64_t) profile.deviation << 25) / XTAL_FREQ;
    put_be24(buf, bitrate);
    buf[3] = profile.shaping;
    buf[4] = progmem_read_byte(&BW_FSK[profile.bandwidth - SX126X_BW_4800]);
    put_be24(buf + 5, fdev);
    this->write_opcode_(RADIO_SET_MODULATIONPARAMS, buf, 8);

    // set crc params
    if (profile.crc_enable) {
      put_be16(buf, profile.crc_initial);
      this->write_register_(REG_CRC_INITIAL, buf, 2);
      put_be16(buf, profile.crc_polynomial);
      this->write_register_(REG_CRC_POLYNOMIAL, buf, 2);
    }

    // set whitening params
    if (profile.whitening_enable) {
      // according to the datasheet, section 12 table 12-1 "The user should not
      // change the value of the 7 MSB of this register"
      this->read_register_(REG_WHITENING_INITIAL, buf, 1);
      buf[0] = (buf[0] & 0xFE) | ((profile.whitening_initial >> 8) & 0x01);
      buf[1] = profile.whitening_initial & 0xFF;
      this->write_register_(REG_WHITENING_INITIAL, buf, 2);
    }

    // set packet params and sync word
    this->write_opcode_(RADIO_SET_PACKETPARAMS, applied.packet_params.data(), applied.packet_params_size);
    if (profile.sync_size != 0) {
      this->write_register_(REG_GFSK_SYNCWORD, profile.sync_value.data(), profile.sync_size);
    }
  }

  // switch to rx or sleep
  if (profile.rx_start) {
    this->receive(applied.uses_cc1101_framing());
  } else {
    this->sleep();
  }
  return this->spi_device_.ok() ? ConfigurationResult::CONFIGURATION_RESULT_OK
                                : ConfigurationResult::CONFIGURATION_RESULT_BUSY_TIMEOUT;
}

void SX126xCommands::encode_packet_params(const RadioProfile &profile, AppliedProfile &applied) {
  auto &buf = applied.packet_params;
  const uint8_t payload_length = applied.receive_length();
  if (profile.modulation == PACKET_TYPE_LORA) {
    put_be16(buf.data(), profile.preamble_size);
    buf[2] = (profile.payload_length > 0) ? 0x01 : 0x00;
    buf[3] = payload_length;
    buf[4] = (profile.crc_enable) ? 0x01 : 0x00;
    buf[5] = 0x00;
    applied.packet_params_size = 6;
  } else {
    uint16_t preamble_size = profile.preamble_size * 8;
    put_be16(buf.data(), preamble_size);
    buf[2] = (profile.preamble_detect > 0) ? ((profile.preamble_detect - 1) | 0x04) : 0x00;
    buf[3] = profile.sync_size * 8;
    buf[4] = 0x00;
    const bool cc1101 = applied.uses_cc1101_framing();
    buf[5] = (profile.payload_length > 0 || cc1101) ? 0x00 : 0x01;
    buf[6] = payload_length;
    if (profile.crc_enable && !cc1101) {
      buf[7] = (profile.crc_inverted ? 0x04 : 0x00) + (profile.crc_size & 0x02);
    } else {
      buf[7] = 0x01;
    }
    buf[8] = (profile.whitening_enable && !cc1101) ? 0x01 : 0x00;
    applied.packet_params_size = 9;
  }
}

void SX126xCommands::set_packet_length(AppliedProfile &applied, uint8_t length) {
  applied.packet_params[applied.modulation == PACKET_TYPE_LORA ? 3 : 6] = length;
  this->write_opcode_(RADIO_SET_PACKETPARAMS, applied.packet_params.data(), applied.packet_params_size);
}

void SX126xCommands::calibrate_image(uint32_t frequency) {
  // the following values were taken from section 9.2.1 table 9-2
  // in rev 2.1 of the datasheet
  uint8_t buf[2] = {0, 0};
  if (frequency > 900000000) {
    buf[0] = 0xE1;
    buf[1] = 0xE9;
  } else if (frequency > 850000000) {
    buf[0] = 0xD7;
    buf[1] = 0xDB;
  } else if (frequency > 770000000) {
    buf[0] = 0xC1;
    buf[1] = 0xC5;
  } else if (frequency > 460000000) {
    buf[0] = 0x75;
    buf[1] = 0x81;
  } else if (frequency > 425000000) {
    buf[0] = 0x6B;
    buf[1] = 0x6F;
  }
  if (buf[0] > 0 && buf[1] > 0) {
    this->write_opcode_(RADIO_CALIBRATEIMAGE, buf, 2);
    this->receiving_ = false;  // The chip ends calibration in standby
  }
}

// Only the dio1 interrupts are routed to DIO1; DIO2 and DIO3 stay unused.
void SX126xCommands::set_dio_irq_params_(uint16_t flags, uint16_t dio1) {
  uint8_t buf[8];
  put_be16(buf, flags);
  put_be16(buf + 2, dio1);
  put_be16(buf + 4, IRQ_RADIO_NONE);
  put_be16(buf + 6, IRQ_RADIO_NONE);
  this->write_opcode_(RADIO_SET_DIOIRQPARAMS, buf, 8);
}

void SX126xCommands::set_receiving_length(uint8_t length) {
  this->write_register_(REG_RXTX_PAYLOAD_LENGTH, &length, 1);
}

uint8_t SX126xCommands::received_bytes() {
  uint8_t count = 0;
  this->read_register_(REG_RX_ADDRESS_POINTER, &count, 1);
  return count;
}

uint8_t SX126xCommands::read_first_byte() {
  uint8_t value = 0;
  this->read_buffer_(0, {&value, 1});
  return value;
}

void SX126xCommands::read_buffer_(uint8_t offset, std::span<uint8_t> data) {
  const uint8_t header[] = {RADIO_READ_BUFFER, offset, 0};
  this->spi_device_.read(header, data);
}

void SX126xCommands::receive(bool signal_sync_word) {
  // A detected preamble, valid header or sync word is flagged for SX126xRadio. Only the sync word also raises DIO1, if
  // asked.
  const uint16_t irq = IRQ_RX_DONE | IRQ_RX_TX_TIMEOUT | IRQ_CRC_ERROR;
  this->set_dio_irq_params_(irq | IRQ_PREAMBLE_DETECTED | IRQ_HEADER_VALID | IRQ_SYNCWORD_VALID,
                            signal_sync_word ? irq | IRQ_SYNCWORD_VALID : irq);

  uint8_t buf[3];

  if (this->rx_boosted_gain_) {
    // Datasheet section 9.6: 0x96 enables RX boosted mode (+~3 dB sensitivity).
    // Written on each RX entry because warm sleep resets REG_RX_GAIN to 0x94.
    buf[0] = RX_GAIN_BOOSTED;
    this->write_register_(REG_RX_GAIN, buf, 1);
  }

  // set timeout to 0
  buf[0] = 0x00;
  this->write_opcode_(RADIO_SET_LORASYMBTIMEOUT, buf, 1);

  // switch to continuous mode rx
  buf[0] = 0xFF;
  buf[1] = 0xFF;
  buf[2] = 0xFF;
  this->write_opcode_(RADIO_SET_RX, buf, 3);
  this->receiving_ = true;
}

void SX126xCommands::transmit(uint32_t timeout_ms) {
  this->set_dio_irq_params_(IRQ_TX_DONE | IRQ_RX_TX_TIMEOUT, IRQ_TX_DONE | IRQ_RX_TX_TIMEOUT);

  uint8_t buf[3];

  const uint32_t ticks = timeout_ms * 64;
  put_be24(buf, ticks);
  this->write_opcode_(RADIO_SET_TX, buf, 3);
  this->receiving_ = false;
}

void SX126xCommands::sleep(bool cold) {
  // 0x04 = warm start (config retained), 0x00 = cold start (config lost, lowest power)
  const uint8_t mode = cold ? 0x00 : 0x04;
  this->write_opcode_(RADIO_SET_SLEEP, &mode, 1);
  this->receiving_ = false;
}

void SX126xCommands::set_frequency(uint32_t frequency) {
  uint8_t buf[4];
  const uint64_t freq = ((uint64_t) frequency << 25) / XTAL_FREQ;
  put_be32(buf, static_cast<uint32_t>(freq));
  this->write_opcode_(RADIO_SET_RFFREQUENCY, buf, 4);
}

void SX126xCommands::standby(SX126xStandbyMode mode) {
  const uint8_t value = mode;
  this->write_opcode_(RADIO_SET_STANDBY, &value, 1);
  this->receiving_ = false;
}

uint32_t SX126xCommands::bandwidth_hz(SX126xBw bw) { return BW_HZ[bw]; }

uint32_t SX126xCommands::preamble_hold_ms(const RadioProfile &profile) {
  if (profile.modulation != PACKET_TYPE_LORA) {
    const uint64_t bits = (profile.preamble_size + profile.sync_size + 1) * 8;
    return bits * 1000 / profile.bitrate + 1;
  }
  const uint32_t sf = profile.spreading_factor;
  const uint64_t symbol_us = (uint64_t{1} << sf) * 1000000 / BW_HZ[profile.bandwidth];
  // In quarter symbols: the preamble, 4.25 symbols of sync word and frame start, and one to spare
  uint64_t quarters = profile.preamble_size * 4 + 17 + 4;
  if (profile.payload_length == 0) {
    // The explicit header is in the first 8 symbols after the frame start
    quarters += 8 * 4;
  } else {
    // The payload symbols of an implicit header packet, from the LoRa time on air formula
    const int de = symbol_us > 16380 ? 2 : 0;
    const int numerator = 8 * profile.payload_length - 4 * int(sf) + 8 + (profile.crc_enable ? 16 : 0);
    const int denominator = 4 * (int(sf) - de);
    const int blocks = numerator > 0 ? (numerator + denominator - 1) / denominator : 0;
    quarters += (8 + blocks * (profile.coding_rate + 4)) * 4;
  }
  return symbol_us * quarters / 4 / 1000 + 1;
}
uint16_t SX126xCommands::ramp_us(uint8_t ramp) { return progmem_read_uint16(&RAMP[ramp]); }

void SX126xCommands::clear_irqs(uint16_t mask) {
  const uint8_t data[] = {static_cast<uint8_t>(mask >> 8), static_cast<uint8_t>(mask)};
  this->write_opcode_(RADIO_CLR_IRQSTATUS, data, 2);
}

float SX126xCommands::read_rssi_instant() {
  uint8_t raw = 0;
  this->read_opcode_(RADIO_GET_RSSIINST, &raw, 1);
  return raw / -2.0f;
}

uint16_t SX126xCommands::read_irq() {
  uint8_t data[2]{};
  this->read_opcode_(RADIO_GET_IRQSTATUS, data, 2);
  return (uint16_t(data[0]) << 8) | data[1];
}

void SX126xCommands::write_fifo(const uint8_t *data, size_t size) {
  const uint8_t header[] = {RADIO_WRITE_BUFFER, 0};
  this->spi_device_.write(header, {data, size});
}

void SX126xCommands::read_packet(const AppliedProfile &applied, bool ended_by_chip,
                                 std::span<uint8_t, SX126X_MAX_PACKET_SIZE> packet, uint8_t &length, float &rssi,
                                 float &snr) {
  uint8_t data[3]{};
  this->read_opcode_(RADIO_GET_PACKETSTATUS, data, 3);
  if (applied.modulation == PACKET_TYPE_LORA) {
    rssi = data[0] / -2.0f;
    snr = static_cast<int8_t>(data[1]) / 4.0f;
  } else {
    // The average also covers the noise after a short CC1101 packet, so take the level at the sync word
    rssi = (applied.uses_cc1101_framing() ? data[1] : data[2]) / -2.0f;
    snr = NAN;  // FSK packets report no SNR
  }
  if (applied.uses_cc1101_framing() && !ended_by_chip) {
    // The chip does not know its size, but it is the first one since the reception began
    data[0] = CC1101_RAW_SIZE;
    data[1] = 0;
  } else {
    this->read_opcode_(RADIO_GET_RXBUFFERSTATUS, data, 2);
  }
  if (!this->spi_device_.ok()) {
    return;  // The length and offset were not read.
  }
  length = data[0];
  this->read_buffer_(data[1], packet.first(length));
}

}  // namespace esphome::sx126x
