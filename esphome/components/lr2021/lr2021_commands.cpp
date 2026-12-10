#include "lr2021_commands.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace esphome::lr2021 {

// LoRa bandwidths, then FSK receiver bandwidths, in LR2021Bw order
static const uint32_t BANDWIDTH_HZ[LR2021_BW_COUNT] PROGMEM = {
    7812,   10417,  15625,  20833,  31250,   41667,  62500,  83333,   101562,  125000,  203125,
    250000, 406250, 500000, 812500, 1000000, 4800,   5800,   7400,    9700,    12000,   14900,
    19200,  23100,  29800,  38500,  46300,   59500,  76900,  92600,   119000,  153800,  185200,
    238100, 307700, 370400, 476200, 555600,  666700, 769200, 1111000, 2222000, 2666000, 3076000,
};
static const uint8_t BANDWIDTH_CODES[LR2021_BW_COUNT] PROGMEM = {
    0x00, 0x08, 0x01, 0x09, 0x02, 0x0A, 0x03, 0x0B, 0x0C, 0x04, 0x0D, 0x05, 0x0E, 0x06, 0x0F,
    0x07, 39,   215,  87,   38,   30,   86,   37,   213,  85,   36,   212,  84,   35,   211,
    83,   34,   210,  82,   33,   209,  81,   216,  152,  24,   200,  192,  128,  0,
};

static const uint16_t RAMP_US[] PROGMEM = {2,   4,   8,   16,  32,  48,  64,  80,  96, 112,
                                           128, 144, 160, 176, 192, 208, 240, 272, 304};

// Sub-GHz PA settings for -9 to 22 dBm, from RadioLib's LR2021 driver
struct PaEntry {
  uint8_t duty_cycle;
  uint8_t slices;
  int8_t value;
};
static constexpr int8_t PA_MIN_POWER = -9;
static constexpr int8_t PA_MAX_POWER = 22;
static const PaEntry PA_TABLE[PA_MAX_POWER - PA_MIN_POWER + 1] PROGMEM = {
    {1, 1, 8},  {2, 2, 1},  {2, 2, 3},  {2, 2, 5},  {1, 2, 13}, {2, 1, 13}, {2, 2, 11}, {2, 2, 13},
    {3, 1, 12}, {1, 1, 18}, {1, 1, 20}, {1, 1, 23}, {1, 1, 27}, {1, 1, 33}, {1, 2, 26}, {1, 2, 31},
    {1, 3, 27}, {1, 1, 37}, {1, 2, 40}, {2, 1, 38}, {2, 2, 39}, {2, 4, 40}, {2, 7, 41}, {3, 2, 39},
    {3, 3, 39}, {3, 6, 38}, {4, 3, 37}, {4, 5, 37}, {4, 7, 38}, {5, 3, 37}, {5, 6, 37}, {6, 7, 35},
};
static constexpr uint8_t PA_HF_UNUSED = 0x10;

// Low data rate optimization from this symbol time
static constexpr uint32_t LOW_DATA_RATE_SYMBOL_US = 16000;
static constexpr uint8_t LORA_SYNC_WORD_PRIVATE = 0x12;
static constexpr uint32_t CALIBRATION_TIMEOUT_MS = 100;
static constexpr uint8_t FRONT_END_ATTEMPTS = 3;
// Image, poly-phase filter and self-reception cancellation calibration errors
static constexpr uint16_t FRONT_END_ERRORS = 0xF080;
static constexpr uint32_t CLOCK_HZ = 32768;
// The TCXO start delay counts cycles of the 32 MHz clock
static constexpr uint32_t TCXO_DELAY_CLOCK_HZ = 32000000;
// Waking the TCXO holds BUSY for its delay, plus this
static constexpr uint32_t STANDBY_XOSC_TIMEOUT_MS = 20;
// Errors of the calibrations run at startup: PLL lock, RC oscillators, PLL, AAF, ADC and PA offset
static constexpr uint16_t STARTUP_CALIBRATION_ERRORS = 0x0C7C;

uint32_t LR2021Commands::bandwidth_hz(LR2021Bw bw) { return progmem_load(&BANDWIDTH_HZ[bw]); }

static uint8_t bandwidth_code(LR2021Bw bw) { return progmem_read_byte(&BANDWIDTH_CODES[bw]); }

uint32_t LR2021Commands::preamble_hold_ms(const RadioProfile &profile) {
  if (profile.modulation != PACKET_TYPE_LORA) {
    const uint64_t bits = (profile.preamble_size + profile.sync_size + 1) * 8;
    return bits * 1000 / profile.bitrate + 1;
  }
  const int sf = profile.spreading_factor;
  const uint64_t symbol_us = (uint64_t{1000000} << sf) / bandwidth_hz(profile.bandwidth);
  // In quarter symbols: the preamble, 4.25 symbols of sync word and frame start, and one to spare
  uint64_t quarters = profile.preamble_size * 4 + 17 + 4;
  if (profile.payload_length == 0) {
    // The explicit header is in the first 8 symbols after the frame start
    quarters += 8 * 4;
  } else {
    // The payload symbols of an implicit header packet, from the LoRa time on air formula
    const int de = symbol_us >= LOW_DATA_RATE_SYMBOL_US ? 2 : 0;
    const int numerator = 8 * profile.payload_length - 4 * sf + 8 + (profile.crc_enable ? 16 : 0);
    const int denominator = 4 * (sf - de);
    const int blocks = numerator > 0 ? (numerator + denominator - 1) / denominator : 0;
    quarters += (8 + blocks * (profile.coding_rate + 4)) * 4;
  }
  return symbol_us * quarters / 4 / 1000 + 1;
}

uint32_t LR2021Commands::max_airtime_ms(const RadioProfile &profile) {
  const uint32_t length = profile.max_packet_size();
  if (profile.modulation != PACKET_TYPE_LORA) {
    if (profile.bitrate == 0) {
      return 0;
    }
    // Preamble, sync word, length byte (two at most), payload and CRC
    const uint64_t bits = 8ULL * (profile.preamble_size + profile.sync_size + 2 + length + profile.crc_size);
    return bits * 1000 / profile.bitrate + 1;
  }
  const uint32_t sf = profile.spreading_factor;
  const uint32_t symbol_us = (uint64_t(1000000) << sf) / bandwidth_hz(profile.bandwidth);
  const uint32_t low_data_rate = symbol_us >= LOW_DATA_RATE_SYMBOL_US ? 2 : 0;
  const uint32_t coding_rate = clamp<uint32_t>(profile.coding_rate, LORA_CR_4_5, LORA_CR_4_8);
  // The explicit header form of the LoRa time on air formula, with SF5 and SF6's longer sync as the upper bound
  const uint32_t bits = 8 * length + 28 + (profile.crc_enable ? 16 : 0);
  const uint32_t per_block = 4 * (sf - low_data_rate);
  const uint32_t payload_symbols = 8 + (bits + per_block - 1) / per_block * (coding_rate + 4);
  // In quarter symbols: the preamble, 6.25 symbols of sync, and the header and payload
  const uint64_t quarters = 4ULL * profile.preamble_size + 25 + 4ULL * payload_symbols;
  return quarters * symbol_us / 4000 + 1;
}
uint16_t LR2021Commands::ramp_us(uint8_t ramp) {
  return ramp < std::size(RAMP_US) ? progmem_read_uint16(&RAMP_US[ramp]) : 0;
}

void LR2021Commands::write_u32_(uint16_t opcode, uint32_t value) {
  uint8_t buf[4];
  put_be32(buf, value);
  this->spi_device_.command(opcode, buf);
}

void LR2021Commands::write_register_(uint32_t address, uint32_t value) {
  uint8_t buf[7];
  put_be24(buf, address);
  put_be32(buf + 3, value);
  this->spi_device_.command(CMD_WRITE_REG_MEM_32, buf);
}

void LR2021Commands::write_register_mask_(uint32_t address, uint32_t mask, uint32_t value) {
  uint8_t buf[11];
  put_be24(buf, address);
  put_be32(buf + 3, mask);
  put_be32(buf + 7, value);
  this->spi_device_.command(CMD_WRITE_REG_MEM_MASK_32, buf);
}

uint32_t LR2021Commands::read_register_(uint32_t address) {
  uint8_t request[4];
  put_be24(request, address);
  request[3] = 1;  // words
  uint8_t reply[4]{};
  this->spi_device_.read(CMD_READ_REG_MEM_32, request, reply);
  return encode_uint32(reply[0], reply[1], reply[2], reply[3]);
}

uint16_t LR2021Commands::read_errors_() {
  uint8_t reply[2]{};
  this->spi_device_.read(CMD_GET_ERRORS, {}, reply);
  return encode_uint16(reply[0], reply[1]);
}

ConfigurationResult LR2021Commands::start(const RadioProfile &profile, std::span<char, 16> version) {
  uint8_t reply[2]{};
  uint8_t status[2]{};
  this->spi_device_.read(CMD_GET_VERSION, {}, reply, status);
  if (!this->spi_device_.ok()) {
    return ConfigurationResult::CONFIGURATION_RESULT_BUSY_TIMEOUT;
  }
  // A missing chip reads as all zeros or all ones
  if (status[0] == 0x00 || status[0] == 0xFF) {
    return ConfigurationResult::CONFIGURATION_RESULT_UNSUPPORTED;
  }
  snprintf(version.data(), version.size(), "LR2021 %u.%u", reply[0], reply[1]);

  this->standby(STDBY_RC);
  this->clear_irqs();
  this->tcxo_wait_ms_ = 0;
  if (profile.tcxo_voltage != TCXO_CTRL_NONE) {
    this->tcxo_wait_ms_ = (profile.tcxo_delay + 999) / 1000;
    // A failed oscillator start before the TCXO was powered stays flagged until cleared
    if (this->read_errors_() & ERROR_HF_XOSC_START) {
      this->spi_device_.command(CMD_CLEAR_ERRORS);
    }
    uint8_t buf[5];
    buf[0] = profile.tcxo_voltage;
    put_be32(buf + 1, clamp_at_least<uint32_t>(uint64_t(profile.tcxo_delay) * (TCXO_DELAY_CLOCK_HZ / 1000000), 1u));
    this->spi_device_.command(CMD_SET_TCXO_MODE, buf);
  }
  // Only accepted in STBY_RC
  const uint8_t regulator = profile.regulator;
  this->spi_device_.command(CMD_SET_REG_MODE, {&regulator, 1});
  // Keeping the TCXO running between packets saves its start time on each send and receive
  const uint8_t fallback = profile.tcxo_voltage != TCXO_CTRL_NONE ? FALLBACK_STDBY_XOSC : FALLBACK_STDBY_RC;
  this->spi_device_.command(CMD_SET_RX_TX_FALLBACK_MODE, {&fallback, 1});
  // DIO5 can only have a pull-up in sleep
  const uint8_t dio[2] = {profile.irq_dio,
                          uint8_t(DIO_FUNCTION_IRQ | (profile.irq_dio == 5 ? DIO_SLEEP_PULL_UP : DIO_SLEEP_PULL_DOWN))};
  this->spi_device_.command(CMD_SET_DIO_FUNCTION, dio);
  this->spi_device_.command(CMD_CLEAR_ERRORS);
  const uint8_t blocks = CALIBRATE_ALL;
  this->spi_device_.command(CMD_CALIBRATE, {&blocks, 1});
  // The startup calibration starts the TCXO twice
  this->spi_device_.wait_ready(CALIBRATION_TIMEOUT_MS + 2 * this->tcxo_wait_ms_);
  const uint16_t errors = this->read_errors_();
  this->calibration_errors_ = errors;
  const uint32_t irq = this->read_irq();
  if (!this->spi_device_.ok()) {
    return ConfigurationResult::CONFIGURATION_RESULT_BUSY_TIMEOUT;
  }
  if (errors & ERROR_HF_XOSC_START) {
    return ConfigurationResult::CONFIGURATION_RESULT_TCXO_FAILED;
  }
  if (errors & STARTUP_CALIBRATION_ERRORS) {
    return ConfigurationResult::CONFIGURATION_RESULT_CALIBRATION_FAILED;
  }
  return (irq & IRQ_CMD_ERROR) ? ConfigurationResult::CONFIGURATION_RESULT_COMMAND_FAILED
                               : ConfigurationResult::CONFIGURATION_RESULT_OK;
}

bool LR2021Commands::calibrate_front_end(uint32_t frequency) {
  // The low frequency path, in steps of 4 MHz; the other two entries are unused
  uint8_t buf[6]{};
  put_be16(buf, frequency / 4000000);
  for (uint8_t attempt = 0; attempt != FRONT_END_ATTEMPTS; attempt++) {
    this->spi_device_.command(CMD_CLEAR_ERRORS);
    this->spi_device_.command(CMD_CALIB_FRONT_END, buf);
    this->spi_device_.wait_ready(CALIBRATION_TIMEOUT_MS + this->tcxo_wait_ms_);
    const uint16_t errors = this->read_errors_();
    this->calibration_errors_ = errors;
    if (!this->spi_device_.ok()) {
      return false;
    }
    if ((errors & (FRONT_END_ERRORS | ERROR_HF_XOSC_START)) == 0) {
      return true;
    }
    // A strong signal nearby can saturate the receiver during calibration; nothing else is worth retrying
    if ((errors & ERROR_SRC_SATURATION_CALIB) == 0 || (errors & ERROR_HF_XOSC_START) != 0) {
      return false;
    }
    delay(5);
  }
  return false;
}

ConfigurationResult LR2021Commands::configure(const RadioProfile &profile, AppliedProfile &applied,
                                              uint32_t &calibrated_frequency) {
  applied.frequency = profile.frequency;
  applied.payload_length = profile.payload_length;
  applied.modulation = profile.modulation;
  applied.rx_start = profile.rx_start;
  applied.preamble_hold_ms = preamble_hold_ms(profile);
  applied.rx_boost = profile.rx_boost;
  applied.irq_dio = profile.irq_dio;
  applied.regulator = profile.regulator;
  applied.tcxo_voltage = profile.tcxo_voltage;
  applied.tcxo_delay = profile.tcxo_delay;
  applied.max_airtime_ms = max_airtime_ms(profile);
  applied.standby = profile.tcxo_voltage != TCXO_CTRL_NONE ? STDBY_XOSC : STDBY_RC;
  encode_packet_params(profile, applied);

  this->standby(applied.standby);
  this->clear_irqs();
  this->clear_rx_fifo();
  this->spi_device_.command(CMD_CLEAR_TX_FIFO);

  const uint8_t packet_type = profile.modulation;
  this->spi_device_.command(CMD_SET_PACKET_TYPE, {&packet_type, 1});
  this->reset_dcdc_workaround_(profile.frequency);

  const uint32_t offset = profile.frequency > calibrated_frequency ? profile.frequency - calibrated_frequency
                                                                   : calibrated_frequency - profile.frequency;
  if (calibrated_frequency == 0 || offset >= CALIBRATION_SPAN) {
    if (!this->calibrate_front_end(profile.frequency)) {
      calibrated_frequency = 0;
      if (!this->spi_device_.ok()) {
        return ConfigurationResult::CONFIGURATION_RESULT_BUSY_TIMEOUT;
      }
      return (this->calibration_errors_ & ERROR_HF_XOSC_START)
                 ? ConfigurationResult::CONFIGURATION_RESULT_TCXO_FAILED
                 : ConfigurationResult::CONFIGURATION_RESULT_CALIBRATION_FAILED;
    }
    calibrated_frequency = profile.frequency;
  }
  this->set_frequency(profile.frequency);
  this->set_rx_path_(profile.rx_boost, profile.frequency);

  // Power amplifier: the sub-GHz one, in full single-ended mode
  const int8_t power = clamp(profile.pa_power, PA_MIN_POWER, PA_MAX_POWER);
  const PaEntry pa = progmem_load(&PA_TABLE[power - PA_MIN_POWER]);
  const uint8_t pa_config[3] = {0x00, uint8_t((pa.duty_cycle << 4) | pa.slices), PA_HF_UNUSED};
  this->spi_device_.command(CMD_SET_PA_CONFIG, pa_config);
  const uint8_t tx_params[2] = {uint8_t(pa.value), profile.pa_ramp};
  this->spi_device_.command(CMD_SET_TX_PARAMS, tx_params);

  if (profile.modulation == PACKET_TYPE_LORA) {
    const uint32_t symbol_us = (uint64_t(1000000) << profile.spreading_factor) / bandwidth_hz(profile.bandwidth);
    const uint8_t modulation[2] = {
        uint8_t((profile.spreading_factor << 4) | bandwidth_code(profile.bandwidth)),
        uint8_t((profile.coding_rate << 4) | (symbol_us >= LOW_DATA_RATE_SYMBOL_US ? 1 : 0))};
    this->spi_device_.command(CMD_SET_LORA_MODULATION_PARAMS, modulation);
    this->apply_dcdc_workaround_(profile.frequency);
    this->spi_device_.command(CMD_SET_LORA_PACKET_PARAMS, {applied.packet_params.data(), applied.packet_params_size});
    // One byte, or the SX126x register form, whose nibbles 0x14 0x24 are the sync word 0x12
    uint8_t sync = LORA_SYNC_WORD_PRIVATE;
    if (profile.sync_size == 1) {
      sync = profile.sync_value[0];
    } else if (profile.sync_size == 2) {
      sync = (profile.sync_value[0] & 0xF0) | (profile.sync_value[1] >> 4);
    }
    this->spi_device_.command(CMD_SET_LORA_SYNCWORD, {&sync, 1});
    // No symbol timeout: receive waits for a preamble however long
    const uint8_t timeout[2] = {0, 0};
    this->spi_device_.command(CMD_SET_LORA_SYNCH_TIMEOUT, timeout);
  } else {
    uint8_t modulation[9];
    put_be32(modulation, profile.bitrate);
    modulation[4] = profile.shaping;
    modulation[5] = bandwidth_code(profile.bandwidth);
    put_be24(modulation + 6, profile.deviation);
    this->spi_device_.command(CMD_SET_GFSK_MODULATION_PARAMS, modulation);
    this->apply_dcdc_workaround_(profile.frequency);
    this->spi_device_.command(CMD_SET_GFSK_PACKET_PARAMS, {applied.packet_params.data(), applied.packet_params_size});
    if (profile.crc_enable) {
      uint8_t crc[8];
      put_be32(crc, profile.crc_polynomial);
      put_be32(crc + 4, profile.crc_initial);
      this->spi_device_.command(CMD_SET_GFSK_CRC_PARAMS, crc);
    }
    if (profile.whitening_enable) {
      // SX126x compatible whitening
      const uint8_t whitening[2] = {uint8_t((profile.whitening_initial >> 8) & 0x0F),
                                    uint8_t(profile.whitening_initial & 0xFF)};
      this->spi_device_.command(CMD_SET_GFSK_WHITENING_PARAMS, whitening);
    }
    // Right aligned in 8 bytes, then the bit order (MSB first) and length in bits
    uint8_t sync[9]{};
    std::copy_n(profile.sync_value.begin(), profile.sync_size, sync + 8 - profile.sync_size);
    sync[8] = 0x80 | (profile.sync_size * 8);
    this->spi_device_.command(CMD_SET_GFSK_SYNCWORD, sync);
  }

  // A rejected command leaves its setting unapplied
  const bool rejected = (this->read_irq() & IRQ_CMD_ERROR) != 0;
  if (profile.rx_start) {
    this->receive(applied);
  } else {
    this->sleep();
  }
  if (!this->spi_device_.ok()) {
    return ConfigurationResult::CONFIGURATION_RESULT_BUSY_TIMEOUT;
  }
  return rejected ? ConfigurationResult::CONFIGURATION_RESULT_COMMAND_FAILED
                  : ConfigurationResult::CONFIGURATION_RESULT_OK;
}

void LR2021Commands::encode_packet_params(const RadioProfile &profile, AppliedProfile &applied) {
  auto &buf = applied.packet_params;
  const uint8_t payload_length = profile.max_packet_size();
  if (profile.modulation == PACKET_TYPE_LORA) {
    put_be16(buf.data(), profile.preamble_size);
    buf[2] = payload_length;
    // Implicit header for a fixed length, CRC, standard IQ
    buf[3] = (profile.payload_length > 0 ? 0x04 : 0x00) | (profile.crc_enable ? 0x02 : 0x00);
    applied.packet_params_size = 4;
  } else {
    // Preamble and its detection in bits; a detection length of 0 turns it off
    put_be16(buf.data(), profile.preamble_size * 8);
    buf[2] = profile.preamble_detect * 8;
    buf[3] = profile.payload_length > 0 ? GFSK_PACKET_FIXED : GFSK_PACKET_VARIABLE_8BIT;
    put_be16(buf.data() + 4, payload_length);
    uint8_t crc = 0;
    if (profile.crc_enable) {
      crc = profile.crc_size | (profile.crc_inverted ? GFSK_CRC_INVERTED : 0);
    }
    buf[6] = (crc << 4) | (profile.whitening_enable ? 0x01 : 0x00);
    applied.packet_params_size = 7;
  }
}

void LR2021Commands::set_packet_length(AppliedProfile &applied, uint8_t length) {
  uint16_t opcode;
  if (applied.modulation == PACKET_TYPE_LORA) {
    applied.packet_params[2] = length;
    opcode = CMD_SET_LORA_PACKET_PARAMS;
  } else {
    put_be16(applied.packet_params.data() + 4, length);
    opcode = CMD_SET_GFSK_PACKET_PARAMS;
  }
  this->spi_device_.command(opcode, {applied.packet_params.data(), applied.packet_params_size});
}

void LR2021Commands::set_frequency(uint32_t frequency) { this->write_u32_(CMD_SET_RF_FREQUENCY, frequency); }

void LR2021Commands::set_rx_path_(uint8_t boost, uint32_t frequency) {
  const uint8_t buf[2] = {RX_PATH_LF, uint8_t(boost & 0x07)};
  this->spi_device_.command(CMD_SET_RX_PATH, buf);
  this->apply_dcdc_workaround_(frequency);
}

void LR2021Commands::apply_dcdc_workaround_(uint32_t frequency) {
  const uint32_t decimation = (this->read_register_(REG_DCDC_ADC_CTRL) >> 8) & 0x07;
  const bool slow = decimation == 1 || decimation == 2;
  this->write_register_mask_(REG_DCDC_SWITCHER, 0x0FUL << 20, (slow ? 11UL : 15UL) << 20);
  this->write_register_mask_(REG_DCDC_SWITCHER, 0x0FUL << 16, (slow ? 13UL : 15UL) << 16);
  this->write_register_(REG_DCDC_FREQ_LF, decimation == 1 ? 4508876 : 2936012);
  this->set_frequency(frequency);
}

void LR2021Commands::reset_dcdc_workaround_(uint32_t frequency) {
  this->write_register_mask_(REG_DCDC_SWITCHER, 0x0FUL << 20, 15UL << 20);
  this->write_register_mask_(REG_DCDC_SWITCHER, 0x0FUL << 16, 15UL << 16);
  this->write_register_(REG_DCDC_FREQ_LF, 2936012);
  this->set_frequency(frequency);
}

void LR2021Commands::set_dio_irq_(uint8_t dio, uint32_t irq) {
  uint8_t buf[5];
  buf[0] = dio;
  put_be32(buf + 1, irq);
  this->spi_device_.command(CMD_SET_DIO_IRQ_CONFIG, buf);
}

void LR2021Commands::receive(const AppliedProfile &applied) {
  this->set_rx_path_(applied.rx_boost, applied.frequency);
  // A valid header or sync word is flagged for LR2021Radio::is_receiving(), but not signalled on the pin
  this->set_dio_irq_(applied.irq_dio,
                     IRQ_RX_DONE | IRQ_TIMEOUT | IRQ_CRC_ERROR | IRQ_LEN_ERROR | IRQ_LORA_HEADER_ERROR);
  // One packet at a time: the FIFO then never holds two packets, whose boundary the chip does not report
  uint8_t buf[3];
  put_be24(buf, RX_SINGLE);
  this->spi_device_.command(CMD_SET_RX, buf);
  this->receiving_ = true;
}

void LR2021Commands::transmit(const AppliedProfile &applied, uint32_t timeout_ms) {
  this->receiving_ = false;
  this->set_dio_irq_(applied.irq_dio, IRQ_TX_DONE | IRQ_TIMEOUT);
  uint8_t buf[3];
  put_be24(buf, clamp_at_most<uint32_t>(uint64_t(timeout_ms) * CLOCK_HZ / 1000, RX_CONTINUOUS - 1));
  this->spi_device_.command(CMD_SET_TX, buf);
}

void LR2021Commands::sleep(bool cold) {
  this->receiving_ = false;
  // Configuration kept, and no wake-up timer
  uint8_t buf[5]{};
  buf[0] = cold ? 0x00 : SLEEP_RETAIN_CONFIG;
  this->spi_device_.command(CMD_SET_SLEEP, buf);
  if (this->spi_device_.ok()) {
    this->spi_device_.set_asleep();
  }
}

void LR2021Commands::standby(uint8_t mode) {
  this->receiving_ = false;
  this->spi_device_.command(CMD_SET_STANDBY, {&mode, 1});
  if (mode == STDBY_XOSC) {
    this->spi_device_.wait_ready(STANDBY_XOSC_TIMEOUT_MS + this->tcxo_wait_ms_);
  }
}

void LR2021Commands::clear_irqs(uint32_t mask) { this->write_u32_(CMD_CLEAR_IRQ, mask); }

void LR2021Commands::clear_rx_fifo() { this->spi_device_.command(CMD_CLEAR_RX_FIFO); }

uint16_t LR2021Commands::rx_fifo_level() {
  uint8_t reply[2]{};
  this->spi_device_.read(CMD_GET_RX_FIFO_LEVEL, {}, reply);
  return encode_uint16(reply[0], reply[1]);
}

uint32_t LR2021Commands::read_irq() {
  uint8_t status[6]{};
  this->spi_device_.read_status(status);
  return encode_uint32(status[2], status[3], status[4], status[5]);
}

void LR2021Commands::write_fifo(const uint8_t *data, size_t size) {
  // The FIFO appends, so whatever an earlier send left goes first
  this->spi_device_.command(CMD_CLEAR_TX_FIFO);
  this->spi_device_.command(CMD_WRITE_TX_FIFO, {data, size});
}

void LR2021Commands::read_packet(uint8_t modulation, std::span<uint8_t, LR2021_MAX_PACKET_SIZE> packet, uint8_t &length,
                                 float &rssi, float &snr) {
  if (modulation == PACKET_TYPE_LORA) {
    uint8_t status[9]{};
    this->spi_device_.read(CMD_GET_LORA_PACKET_STATUS, {}, status);
    snr = static_cast<int8_t>(status[2]) / 4.0f;
    rssi = ((status[3] << 1) | ((status[5] >> 1) & 0x01)) / -2.0f;
  } else {
    uint8_t status[6]{};
    this->spi_device_.read(CMD_GET_GFSK_PACKET_STATUS, {}, status);
    rssi = ((status[2] << 1) | ((status[4] >> 2) & 0x01)) / -2.0f;
    // FSK packets report no SNR
    snr = NAN;
  }
  uint8_t reply[2]{};
  this->spi_device_.read(CMD_GET_RX_PKT_LENGTH, {}, reply);
  if (!this->spi_device_.ok()) {
    return;  // The length was not read.
  }
  length = clamp_at_most<uint16_t>(encode_uint16(reply[0], reply[1]), LR2021_MAX_PACKET_SIZE);
  this->spi_device_.read_fifo(packet.first(length));
}

float LR2021Commands::read_rssi_instant() {
  uint8_t reply[2]{};
  this->spi_device_.read(CMD_GET_RSSI_INST, {}, reply);
  return ((reply[0] << 1) | (reply[1] >> 7)) / -2.0f;
}

}  // namespace esphome::lr2021
