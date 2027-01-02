#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "usb_uart.h"
#include "usb/usb_host.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/string_ref.h"

#include <algorithm>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace esphome::usb_uart {

static constexpr uint8_t CMD_W_R = 0xC0;
static constexpr uint8_t CMD_W_BR = 0x80;
static constexpr uint8_t CMD_S_T = 0x20;
static constexpr uint8_t CMD_WB_E = 0x90;
static constexpr uint8_t R_C1 = 0x01;
static constexpr uint8_t R_C2 = 0x02;
static constexpr uint8_t R_C3 = 0x03;
static constexpr uint8_t R_C4 = 0x04;
static constexpr uint8_t R_MOD = 0x97;
static constexpr uint8_t R_TM_O = 0x9C;
static constexpr uint8_t R_UP_O = 0x9D;
static constexpr uint8_t R_INIT = 0xA1;
static constexpr uint8_t R_IO_CE = 0xA3;
static constexpr uint8_t R_IO_CI = 0xA7;
static constexpr uint8_t R_EE_CFG = 0xA9;
static constexpr uint8_t VEN_R = 0x85;
// Low nibble of a status report: the port's FIFO has room for another packet
static constexpr uint8_t STATUS_TX_READY = 0x02;

// Values written to R_C4 with CMD_W_BR: each names a modem line, and bit 0 asserts it
static constexpr uint8_t MODEM_DTR = 0x00;
static constexpr uint8_t MODEM_RTS = 0x10;

static constexpr size_t RX_BLOCK_SIZE = 32;
static constexpr size_t RX_HEADER_SIZE = 2;
static constexpr size_t RX_MAX_DATA = 30;

static constexpr uint32_t CH9344_MIN_BAUD = 300;
static constexpr uint32_t CH9344_MAX_BAUD = 12000000;
static constexpr uint32_t CH348_MIN_BAUD = 1200;
static constexpr uint32_t CH348_MAX_BAUD = 6000000;
// Writes of the line settings within a channel's sequence, which is all that a reload sends
static constexpr uint8_t CH9344_RELOAD_IDX = 5;
static constexpr uint8_t CH9344_RELOAD_COUNT = 5;
static constexpr uint8_t CH9344_WRITE_COUNT = 12;
static constexpr uint8_t CH348_RELOAD_IDX = 3;
static constexpr uint8_t CH348_RELOAD_COUNT = 2;
static constexpr uint8_t CH348_WRITE_COUNT = 7;
// A write gives up waiting for STATUS_TX_READY after this time. A full FIFO takes 34 s to empty at 300 baud.
static constexpr uint32_t TX_READY_TIMEOUT_MS = 60000;

static StringRef get_chiptype_string(uint8_t enum_value) {
  switch (enum_value) {
    case CHIP_CH9344L:
      return StringRef::from_lit("CH9344L");
    case CHIP_CH9344Q:
      return StringRef::from_lit("CH9344Q");
    case CHIP_CH348L:
      return StringRef::from_lit("CH348L");
    case CHIP_CH348Q:
      return StringRef::from_lit("CH348Q");
    default:
      return StringRef::from_lit("unknown");
  }
}

static optional<Ch934xEps> get_uart_hub(const usb_config_desc_t *config_desc, uint8_t intf_idx) {
  int conf_offset, ep_offset;
  Ch934xEps eps{};
  eps.data_interface = intf_idx;

  const auto *intf_desc = usb_parse_interface_descriptor(config_desc, intf_idx, 0, &conf_offset);
  if (!intf_desc) {
    ESP_LOGE(TAG, "usb_parse_interface_descriptor failed");
    return nullopt;
  }

  eps.data_interface_class = intf_desc->bInterfaceClass;

  ESP_LOGD(TAG, "intf_desc: bInterfaceClass=%02X, bInterfaceSubClass=%02X, bInterfaceProtocol=%02X, bNumEndpoints=%d",
           intf_desc->bInterfaceClass, intf_desc->bInterfaceSubClass, intf_desc->bInterfaceProtocol,
           intf_desc->bNumEndpoints);

  for (uint8_t i = 0; i < intf_desc->bNumEndpoints; i++) {
    ep_offset = conf_offset;
    const auto *ep = usb_parse_endpoint_descriptor_by_index(intf_desc, i, config_desc->wTotalLength, &ep_offset);
    if (!ep) {
      ESP_LOGE(TAG, "Ran out of endpoints before finding all required endpoints");
      return nullopt;
    }

    ESP_LOGD(TAG, "ep[%d]: bEndpointAddress=%02X, bmAttributes=%02X", i, ep->bEndpointAddress, ep->bmAttributes);

    switch (i) {
      case 0:
      case 1:
        if (ep->bmAttributes == USB_BM_ATTRIBUTES_XFER_BULK && (ep->bEndpointAddress & usb_host::USB_DIR_IN)) {
          eps.in_ep = ep;
        } else if (ep->bmAttributes == USB_BM_ATTRIBUTES_XFER_BULK) {
          eps.out_ep = ep;
        }
        break;
      case 2:
      case 3:
        if (ep->bmAttributes == USB_BM_ATTRIBUTES_XFER_BULK && (ep->bEndpointAddress & usb_host::USB_DIR_IN)) {
          eps.ep_cmd_read = ep;
        } else if (ep->bmAttributes == USB_BM_ATTRIBUTES_XFER_BULK) {
          eps.ep_cmd_write = ep;
        }
        break;
      default:
        ESP_LOGE(TAG, "Unexpected 5th endpoint detected");
        return nullopt;
    }
  }

  if (eps.in_ep != nullptr && eps.out_ep != nullptr && eps.ep_cmd_read != nullptr && eps.ep_cmd_write != nullptr) {
    return eps;
  }

  ESP_LOGE(TAG, "Failed to find all required endpoints");
  return nullopt;
}

uint8_t USBUartTypeCH934X::get_reg_address_(uint8_t portnum) const {
  if (this->is_ch9344_())
    return 0x10 * portnum + 0x08;
  return portnum < 4 ? 0x10 * portnum : 0x10 * (portnum - 4) + 0x08;
}

bool USBUartTypeCH934X::config_device_step(uint8_t step, bool ok, const uint8_t *response) {
  // The device was disconnected during the init
  if (this->uart_host_dev_.ep_cmd_write == nullptr)
    return false;
  if (step == 0) {
    // The reply tells the chip variants apart
    this->config_transfer_(USB_VENDOR_DEV | usb_host::USB_DIR_IN, 0x96, 0, 0, {0, 0, 0, 0});
    return true;
  }

  if (step == 1) {
    if (!ok) {
      ESP_LOGE(TAG, "Fetching chip id failed");
      this->status_set_error(LOG_STR("Fetching chip id failed"));
      return false;
    }
    if (this->pid_ == 0xE018) {
      this->chiptype_ = response[0] >= 0x40 ? CHIP_CH9344Q : CHIP_CH9344L;
      this->num_ports_ = 4;
      this->port_offset_ = 4;
      this->channel_write_count_ = CH9344_WRITE_COUNT;
    } else if (this->pid_ == 0x55D9) {
      this->chiptype_ = (response[1] & 0x80) ? CHIP_CH348Q : CHIP_CH348L;
      this->num_ports_ = 8;
      this->port_offset_ = 0;
      this->channel_write_count_ = CH348_WRITE_COUNT;
    } else {
      ESP_LOGE(TAG, "Unknown product_id: 0x%04X", this->pid_);
      this->status_set_error(LOG_STR("Unknown product_id"));
      return false;
    }
    ESP_LOGI(TAG, "Found chip type %s with %u ports", get_chiptype_string(this->chiptype_).c_str(), this->num_ports_);
    if (this->channels_.size() > this->num_ports_) {
      ESP_LOGE(TAG, "%u channels are configured", static_cast<unsigned>(this->channels_.size()));
      this->status_set_error(LOG_STR("More channels than the chip has ports"));
      return false;
    }
    this->init_failed_mask_.store(0);
    for (auto *channel : this->channels_) {
      if (!this->line_settings_supported_(channel))
        this->init_failed_mask_.fetch_or(1u << channel->index_);
    }
    this->init_write_idx_ = 0;
    // The chip answers every register write on this endpoint
    this->start_command_reader_();
  }

  while (this->init_write_idx_ < this->channel_write_count_) {
    const uint8_t idx = this->init_write_idx_++;
    // One extra count keeps the round open until every write of it has been submitted
    this->init_pending_.store(1);
    bool sent = false;
    for (auto *channel : this->channels_) {
      if (this->init_failed_mask_.load() & (1u << channel->index_))
        continue;
      uint8_t buffer[MAX_CHANNEL_WRITE_LEN];
      const uint8_t len = this->build_channel_write_(channel, idx, buffer);
      if (len == 0)
        continue;
      sent = true;
      this->init_pending_.fetch_add(1);
      this->config_bulk_write_(channel, buffer, len);
    }
    if (sent) {
      this->release_config_write_();
      return true;
    }
  }
  this->finalize_init_();
  return false;
}

// config_device_step() configures every channel on init, so only a reload has steps here
bool USBUartTypeCH934X::config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok,
                                    const uint8_t *response) {
  if (!reload)
    return false;
  if (step == 0 && !this->line_settings_supported_(channel)) {
    this->cfg_ok_ = false;
    return false;
  }
  if (step == (this->is_ch9344_() ? CH9344_RELOAD_COUNT : CH348_RELOAD_COUNT))
    return false;
  uint8_t buffer[MAX_CHANNEL_WRITE_LEN];
  const uint8_t len =
      this->build_channel_write_(channel, (this->is_ch9344_() ? CH9344_RELOAD_IDX : CH348_RELOAD_IDX) + step, buffer);
  this->init_pending_.store(1);
  this->config_bulk_write_(channel, buffer, len);
  return true;
}

void USBUartTypeCH934X::modem_control_transfer(USBUartChannelBase *channel) {
  if (!this->has_modem_lines_(channel->index_)) {
    ESP_LOGW(TAG, "Channel %u has no DTR or RTS line", channel->index_);
    this->cfg_done_.store(1);
    return;
  }
  ESP_LOGD(TAG, "Channel %u: DTR=%s RTS=%s", channel->index_, ONOFF(channel->dtr_), ONOFF(channel->rts_));
  this->init_pending_.store(2);
  for (uint8_t idx = this->channel_write_count_ - 2; idx != this->channel_write_count_; idx++) {
    uint8_t buffer[MAX_CHANNEL_WRITE_LEN];
    const uint8_t len = this->build_channel_write_(channel, idx, buffer);
    this->config_bulk_write_(channel, buffer, len);
  }
}

void USBUartTypeCH934X::release_config_write_() {
  if (this->init_pending_.fetch_sub(1) == 1) {
    this->cfg_done_.store(1);
    this->enable_loop_soon_any_context();
    App.wake_loop_threadsafe();
  }
}

void USBUartTypeCH934X::config_write_done_(USBUartChannelBase *channel, bool success) {
  if (!success) {
    this->cfg_ok_ = false;
    if (this->cfg_mode_ == ConfigMode::CONFIG_MODE_INIT)
      this->init_failed_mask_.fetch_or(1u << channel->index_);
  }
  this->release_config_write_();
}

void USBUartTypeCH934X::config_bulk_write_(USBUartChannelBase *channel, const uint8_t *data, uint16_t len) {
  auto callback = [channel](const usb_host::TransferStatus &status) {
    if (!status.success) {
      ESP_LOGE(TAG, "Channel %u register write failed: %s", channel->index_, esp_err_to_name(status.error_code));
    }
    static_cast<USBUartTypeCH934X *>(channel->get_parent())->config_write_done_(channel, status.success);
  };
  static_assert(usb_host::TransferCallback::fits_inline<decltype(callback)>());
  // transfer_out() logs why it failed; no callback follows, so the write is accounted for here
  if (!this->transfer_out(this->uart_host_dev_.ep_cmd_write->bEndpointAddress, callback, data, len))
    this->config_write_done_(channel, false);
}

void USBUartTypeCH934X::finalize_init_() {
  const uint8_t failed_mask = this->init_failed_mask_.load();
  for (auto *channel : this->channels_) {
    channel->cdc_dev_.out_ep = this->uart_host_dev_.out_ep;
    static_cast<CH934XChannel *>(channel)->tx_port_byte_ = this->port_offset_ + channel->index_;
    if (failed_mask & (1u << channel->index_)) {
      ESP_LOGE(TAG, "Channel %u failed to initialize and will not be used", channel->index_);
    } else {
      channel->initialised_.store(1);
    }
  }
  if (failed_mask != 0) {
    this->status_set_error(LOG_STR("One or more CH934X channels failed to initialize"));
  } else {
    this->status_clear_error();
  }
}

// Code from 1 of a baud rate the CH9344L makes from a fixed divisor, or 0
static uint8_t ch9344l_fixed_baud_code(uint32_t baud_rate) {
  static constexpr uint32_t FIXED_BAUD_RATES[] = {250000, 500000, 1000000, 1500000, 3000000, 12000000};
  for (uint8_t i = 0; i != std::size(FIXED_BAUD_RATES); i++) {
    if (baud_rate == FIXED_BAUD_RATES[i])
      return i + 1;
  }
  return 0;
}

// Clock that the CH9344L divides to make a baud rate
static uint32_t ch9344l_clock(uint32_t baud_rate) { return (baud_rate > 115200 ? 44236800 : 1843200) / 16; }

static uint16_t ch9344l_divisor(uint32_t baud_rate) {
  // 2000000 baud has a divisor of its own
  return baud_rate == 2000000 ? 2 : (ch9344l_clock(baud_rate) + baud_rate / 2) / baud_rate;
}

bool USBUartTypeCH934X::ch9344_baud_supported_(uint32_t baud_rate) const {
  if (baud_rate < CH9344_MIN_BAUD || baud_rate > CH9344_MAX_BAUD)
    return false;
  if (this->chiptype_ == CHIP_CH9344Q || baud_rate == 2000000 || ch9344l_fixed_baud_code(baud_rate) != 0)
    return true;
  const uint16_t divisor = ch9344l_divisor(baud_rate);
  if (divisor == 0)
    return false;
  // The datasheet allows a received rate to be up to 2% off
  const int32_t error = ch9344l_clock(baud_rate) / divisor - baud_rate;
  return static_cast<uint32_t>(std::abs(error)) <= baud_rate * 2 / 100;
}

bool USBUartTypeCH934X::line_settings_supported_(USBUartChannelBase *channel) const {
  if (channel->line_stop_bits_() == LineStopBits::LINE_STOP_BITS_1_5) {
    ESP_LOGE(TAG, "Channel %u: 1.5 stop bits are not supported", channel->index_);
    return false;
  }
  if (this->is_ch9344_()) {
    if (!this->ch9344_baud_supported_(channel->baud_rate_)) {
      ESP_LOGE(TAG, "Channel %u: the chip cannot make %" PRIu32 " baud", channel->index_, channel->baud_rate_);
      return false;
    }
    return true;
  }
  if (channel->data_bits_ != 8 || channel->line_parity_() > LineParity::LINE_PARITY_EVEN ||
      channel->baud_rate_ < CH348_MIN_BAUD || channel->baud_rate_ > CH348_MAX_BAUD) {
    ESP_LOGE(TAG, "Channel %u: the CH348 needs 8 data bits, no, odd or even parity, and 1200 to 6000000 baud",
             channel->index_);
    return false;
  }
  return true;
}

// Receive timeout after which the chip sends a part-filled block: 15 bit times, in units of 100 us
static uint8_t rx_timeout(uint32_t baud_rate) {
  return baud_rate >= 921600 ? 5 : std::min<uint32_t>(15000000 / baud_rate / 100 + 1, UINT8_MAX);
}

// Obscure the CH348 settings as the chip expects: rotate left by rol bits, then XOR
static void scramble(uint8_t *buffer, uint8_t rol, uint8_t xor_val) {
  uint64_t value = 0;
  for (uint8_t i = 0; i != 8; i++)
    value = (value << 8) | buffer[i];
  if (rol != 0)
    value = (value << rol) | (value >> (64 - rol));
  for (uint8_t i = 8; i-- != 0; value >>= 8)
    buffer[i] = static_cast<uint8_t>(value) ^ xor_val;
}

static uint8_t put_reg(uint8_t *buffer, uint8_t command, uint8_t reg, uint8_t value) {
  buffer[0] = command;
  buffer[1] = reg;
  buffer[2] = value;
  return 3;
}

uint8_t USBUartTypeCH934X::build_channel_write_(USBUartChannelBase *channel, uint8_t idx, uint8_t *buffer) const {
  const uint8_t port = channel->index_;
  const uint8_t reg = this->get_reg_address_(port);
  // The last two writes of both sequences
  if (idx >= this->channel_write_count_ - 2) {
    if (!this->has_modem_lines_(port))
      return 0;
    const bool rts = idx == this->channel_write_count_ - 1;
    return put_reg(buffer, CMD_W_BR, reg + R_C4, rts ? MODEM_RTS | channel->rts_ : MODEM_DTR | channel->dtr_);
  }
  if (this->is_ch9344_())
    return this->build_ch9344_write_(channel, idx, buffer);
  switch (idx) {
    case 0:  // FIFO on
      return put_reg(buffer, CMD_W_R, reg + R_C2, 0x87);
    case 1:
      return put_reg(buffer, CMD_W_R, reg + R_C4, 0x08);
    case 2:  // no hardware flow control
      return put_reg(buffer, CMD_W_BR, reg + R_C4, 0x50);
    case CH348_RELOAD_IDX: {
      const uint8_t rol = random_uint32() & 0x0F;
      const uint8_t xor_val = random_uint32() & 0xFF;
      buffer[0] = CMD_WB_E | port;
      buffer[1] = R_INIT;
      buffer[2] = port | (rol << 4);
      put_be32(buffer + 3, channel->baud_rate_);
      buffer[7] = static_cast<uint8_t>(channel->line_stop_bits_());
      buffer[8] = static_cast<uint8_t>(channel->line_parity_());
      buffer[9] = channel->data_bits_;
      buffer[10] = rx_timeout(channel->baud_rate_);
      buffer[11] = xor_val;
      scramble(buffer + 3, rol, xor_val);
      // Only bytes 3 to 10 are scrambled
      return 12;
    }
    default:  // receive, transmit and line status reports on
      return put_reg(buffer, CMD_W_R, reg + R_C1, 0x07);
  }
}

uint8_t USBUartTypeCH934X::build_ch9344_write_(USBUartChannelBase *channel, uint8_t idx, uint8_t *buffer) const {
  // Indexed by LineParity
  static constexpr uint8_t PARITY_BITS[] = {0x00, 0x08, 0x18, 0x28, 0x38};

  const uint32_t baud_rate = channel->baud_rate_;
  const uint8_t reg = this->get_reg_address_(channel->index_);
  const uint8_t port = this->port_offset_ + channel->index_;
  switch (idx) {
    case 0:  // FIFO on
      return put_reg(buffer, CMD_W_R, reg + R_C2, 0x87);
    case 1:
      return put_reg(buffer, CMD_W_R, reg + R_C3, 0x03);
    case 2:
      return put_reg(buffer, CMD_W_R, reg + R_C4, 0x08);
    case 3:  // no hardware flow control
      return put_reg(buffer, CMD_W_BR, reg + R_C4, 0x50);
    case 4:
      return put_reg(buffer, CMD_W_BR, R_MOD, 0x00);
    case CH9344_RELOAD_IDX:
      return put_reg(buffer, CMD_W_BR, reg + R_C1, baud_rate > 115200 ? 0x51 : 0x50);
    case 6: {
      buffer[0] = CMD_S_T;
      buffer[1] = reg + R_C3;
      if (this->chiptype_ == CHIP_CH9344Q) {
        buffer[2] = buffer[3] = buffer[4] = 0;
        put_le32(buffer + 5, baud_rate);
        return 9;
      }
      put_le16(buffer + 2, ch9344l_divisor(baud_rate));
      buffer[4] = ch9344l_fixed_baud_code(baud_rate);
      buffer[5] = 0;
      return 6;
    }
    case 7:
      return put_reg(buffer, CMD_W_R, reg + R_C3,
                     (channel->data_bits_ - 5) | PARITY_BITS[static_cast<uint8_t>(channel->line_parity_())] |
                         (channel->line_stop_bits_() == LineStopBits::LINE_STOP_BITS_2 ? 0x04 : 0));
    case 8:
      buffer[0] = CMD_WB_E + port;
      buffer[1] = R_TM_O;
      buffer[2] = port;
      buffer[3] = rx_timeout(baud_rate);
      return 4;
    default:  // receive, transmit and line status reports on
      return put_reg(buffer, CMD_W_R, reg + R_C1, 0x07);
  }
}

bool USBUartTypeCH934X::parse_descriptors_(usb_device_handle_t dev_hdl) {
  const usb_config_desc_t *config_desc;
  const usb_device_desc_t *device_desc;
  int desc_offset = 0;

  if (usb_host_get_device_descriptor(dev_hdl, &device_desc) != ESP_OK) {
    ESP_LOGE(TAG, "get_device_descriptor failed");
    return false;
  }
  if (usb_host_get_active_config_descriptor(dev_hdl, &config_desc) != ESP_OK) {
    ESP_LOGE(TAG, "get_active_config_descriptor failed");
    return false;
  }

  this->pid_ = device_desc->idProduct;

  // Take the interface index from the first interface descriptor rather than casting
  // whatever happens to follow the configuration descriptor. The previous code read an
  // unchecked usb_iad_desc_t, which only worked because bFirstInterface and
  // bInterfaceNumber share byte offset 2. Searching by descriptor type is correct whether
  // or not the device presents an IAD, since an IAD always precedes the interfaces it
  // covers, and it fails cleanly instead of returning a wrong index.
  const auto *this_desc = reinterpret_cast<const usb_standard_desc_t *>(config_desc);
  this_desc = usb_parse_next_descriptor_of_type(this_desc, config_desc->wTotalLength, USB_B_DESCRIPTOR_TYPE_INTERFACE,
                                                &desc_offset);
  if (!this_desc) {
    ESP_LOGE(TAG, "No interface descriptor found");
    return false;
  }

  const auto *intf_desc = reinterpret_cast<const usb_intf_desc_t *>(this_desc);
  optional<Ch934xEps> uart_host_dev = get_uart_hub(config_desc, intf_desc->bInterfaceNumber);
  if (uart_host_dev.has_value()) {
    this->uart_host_dev_ = *uart_host_dev;
    return true;
  }

  return false;
}

void USBUartTypeCH934X::start_rx_reader_() {
  // All ports share the reader, so channel 0 carries its paused and retry state for loop()
  auto *owner = this->channels_[0];
  const auto *ep = this->uart_host_dev_.in_ep;
  if (ep == nullptr || this->rx_running_.load() || owner->input_retry_at_.load() != 0)
    return;
  // A transfer holds a block per chunk, and loop() may hold one chunk it has popped. Without room for
  // all of them the transfer stays unsubmitted, and the chip keeps the data.
  if (this->usb_data_queue_.size() + ep->wMaxPacketSize / RX_BLOCK_SIZE + 1 > USB_DATA_QUEUE_SIZE - 1) {
    if (!owner->input_paused_.load()) {
      // Wake the loop after setting the flag: it may have drained the queue since the check above
      owner->input_paused_.store(1);
      this->enable_loop_soon_any_context();
      App.wake_loop_threadsafe();
    }
    return;
  }
  // The USB task and the main loop may both get here
  uint8_t expected = 0;
  if (!this->rx_running_.compare_exchange_strong(expected, 1))
    return;

  auto callback = [this](const usb_host::TransferStatus &status) {
    if (!status.success) {
      ESP_LOGE(TAG, "RX transfer failed, status=%s", esp_err_to_name(status.error_code));
      this->rx_running_.store(0);
      return;
    }
    if (!this->demux_rx_data_(status.data, status.data_len))
      this->retry_input_later_(this->channels_[0]);
    this->rx_running_.store(0);
    this->start_rx_reader_();
  };
  static_assert(usb_host::TransferCallback::fits_inline<decltype(callback)>());
  // transfer_in() logs why it failed
  if (!this->transfer_in(ep->bEndpointAddress, callback, ep->wMaxPacketSize)) {
    this->retry_input_later_(owner);
    this->rx_running_.store(0);
  }
}

bool USBUartTypeCH934X::demux_rx_data_(const uint8_t *data, size_t len) {
  bool complete = true;
  bool queued = false;
  for (size_t i = 0; i + RX_HEADER_SIZE <= len; i += RX_BLOCK_SIZE) {
    const uint8_t port = data[i] - this->port_offset_;
    const uint8_t data_len = data[i + 1];
    if (port >= this->num_ports_ || data_len > RX_MAX_DATA || i + RX_HEADER_SIZE + data_len > len) {
      ESP_LOGW(TAG, "Invalid RX block: port %u, length %u", data[i], data_len);
      break;
    }
    if (data_len == 0 || port >= this->channels_.size())
      continue;
    auto *channel = this->channels_[port];
    if (!channel->initialised_.load() || channel->dummy_receiver_)
      continue;
    UsbDataChunk *chunk = this->chunk_pool_.allocate();
    if (chunk == nullptr) {
      // Out of memory, as start_rx_reader_() checked that the queue has room
      this->usb_data_queue_.increment_dropped_count();
      complete = false;
      continue;
    }
    memcpy(chunk->data, data + i + RX_HEADER_SIZE, data_len);
    chunk->length = data_len;
    chunk->channel = channel;
    this->usb_data_queue_.push(chunk);
    queued = true;
  }
  if (queued) {
    this->enable_loop_soon_any_context();
    App.wake_loop_threadsafe();
  }
  return complete;
}

void USBUartTypeCH934X::loop() {
  const uint32_t retry_at = this->cmd_retry_at_.load();
  if (retry_at != 0 && static_cast<int32_t>(App.get_loop_component_start_time() - retry_at) >= 0) {
    this->cmd_retry_at_.store(0);
    this->start_command_reader_();
  }
  USBUartComponent::loop();
  // Keep the loop running until a pending retry is due
  if (this->cmd_retry_at_.load() != 0)
    this->enable_loop();
}

void USBUartTypeCH934X::start_command_reader_() {
  const auto *ep = this->uart_host_dev_.ep_cmd_read;
  if (ep == nullptr)
    return;
  // The USB task and the main loop may both get here
  uint8_t expected = 0;
  if (!this->cmd_running_.compare_exchange_strong(expected, 1))
    return;

  auto callback = [this](const usb_host::TransferStatus &status) {
    if (!status.success) {
      ESP_LOGW(TAG, "CMD transfer failed, status=%s", esp_err_to_name(status.error_code));
      this->cmd_running_.store(0);
      return;
    }
    this->handle_command_data_(status.data, status.data_len);
    this->cmd_running_.store(0);
    this->start_command_reader_();
  };
  static_assert(usb_host::TransferCallback::fits_inline<decltype(callback)>());
  // transfer_in() logs why it failed
  if (!this->transfer_in(ep->bEndpointAddress, callback, ep->wMaxPacketSize)) {
    // Not retry_input_later_(), which would also hold back the RX reader
    const uint32_t retry_at = millis() + INPUT_RETRY_DELAY_MS;
    this->cmd_retry_at_.store(retry_at != 0 ? retry_at : 1);
    this->cmd_running_.store(0);
    this->enable_loop_soon_any_context();
  }
}

// Length of the report or register reply that starts with this code
static size_t command_length(uint8_t code) {
  if (code == R_INIT)
    return 12;
  if (code == R_IO_CI)
    return 10;
  if ((code >= R_MOD && code <= R_UP_O) || code == R_EE_CFG || code == VEN_R)
    return 4;
  return 3;
}

void USBUartTypeCH934X::handle_command_data_(const uint8_t *data, size_t len) {
  size_t size;
  for (size_t i = 0; i + 1 < len; i += size) {
    const uint8_t code = data[i + 1];
    size = command_length(code);
    if (size != 3 || (code >= R_IO_CE && code <= R_IO_CI) || (code & 0x0F) != STATUS_TX_READY)
      continue;
    const uint8_t port = (data[i] & 0x0F) - this->port_offset_;
    if (port >= this->channels_.size())
      continue;
    auto *channel = static_cast<CH934XChannel *>(this->channels_[port]);
    // Before that, output_started_ holds back the output until the init has finished
    if (!channel->initialised_.load())
      continue;
    channel->tx_wait_start_.store(millis());
    channel->output_started_.store(0, std::memory_order_release);
    this->start_output(channel);
  }
}

void USBUartTypeCH934X::dump_config() {
  USBUartComponent::dump_config();
  // Chip variant and port count are only resolved at runtime, and per-port init can fail
  // independently, so without this the only record is the boot-time log.
  ESP_LOGCONFIG(TAG, "  CH934x chip: %s", get_chiptype_string(this->chiptype_).c_str());
  ESP_LOGCONFIG(TAG, "  Ports: %u", this->num_ports_);
  uint8_t failed = this->init_failed_mask_.load();
  if (failed != 0) {
    ESP_LOGCONFIG(TAG, "  Failed port init mask: 0x%02X", failed);
  }
}

void USBUartTypeCH934X::start_input(USBUartChannelBase *channel) {
  this->start_rx_reader_();
  this->start_command_reader_();
}

void CH934XChannel::write_array(const uint8_t *data, size_t len) {
  if (!this->initialised_.load()) {
    ESP_LOGD(TAG, "Channel not initialized - write ignored");
    return;
  }
#ifdef USE_UART_DEBUGGER
  if (this->debug_) {
    constexpr size_t batch = 16;
    char buf[format_hex_pretty_size(batch)];
    for (size_t off = 0; off < len; off += batch) {
      size_t n = std::min(len - off, batch);
      format_hex_pretty_to(buf, data + off, n, ',');
      ESP_LOGD(TAG, "%s>>> %s", this->debug_prefix_.c_str(), buf);
    }
  }
#endif
  const uint32_t now = millis();
  if (this->output_queue_.empty()) {
    this->tx_wait_start_.store(now);
  } else if (this->output_started_.load() && now - this->tx_wait_start_.load() > TX_READY_TIMEOUT_MS) {
    ESP_LOGW(TAG, "Channel %u did not report room for more output", this->index_);
    this->tx_wait_start_.store(now);
    this->parent_->start_input(this);
    this->output_started_.store(0);
  }
  const size_t max_data = this->cdc_dev_.out_ep->wMaxPacketSize - TX_HEADER_SIZE;
  while (len > 0) {
    UsbOutputChunk *chunk = this->output_pool_.allocate();
    if (chunk == nullptr) {
      ESP_LOGE(TAG, "Output pool full - lost %zu bytes", len);
      break;
    }
    const size_t data_len = std::min(len, max_data);
    chunk->data[0] = this->tx_port_byte_;
    put_le16(chunk->data + 1, data_len);
    memcpy(chunk->data + TX_HEADER_SIZE, data, data_len);
    chunk->length = TX_HEADER_SIZE + data_len;
    this->output_queue_.push(chunk);
    data += data_len;
    len -= data_len;
  }
  this->parent_->start_output(this);
}

void USBUartTypeCH934X::on_connected() {
  ESP_LOGI(TAG, "CH934X connected (VID=%04X, PID=%04X)", this->vid_, this->pid_);

  if (!this->parse_descriptors_(this->device_handle_)) {
    ESP_LOGE(TAG, "CH934X parse_descriptors_ failed");
    this->status_set_error(LOG_STR("No UART-Serial-Hub device found"));
    this->disconnect();
    return;
  }

  // A read shorter than the packet size fails, so nothing would be received
  const uint16_t packet_size = this->uart_host_dev_.in_ep->wMaxPacketSize;
  if (packet_size > usb_host::USB_MAX_PACKET_SIZE) {
    ESP_LOGE(TAG, "The device uses %u-byte packets: set 'max_packet_size: %u' in 'usb_host'", packet_size, packet_size);
    this->status_set_error(LOG_STR("max_packet_size of usb_host is too small"));
    this->uart_host_dev_ = {};  // nothing was claimed
    this->disconnect();
    return;
  }

  for (auto *channel : this->channels_) {
    channel->cdc_dev_.bulk_interface_number = this->uart_host_dev_.data_interface;
    channel->cdc_dev_.bulk_interface_class = this->uart_host_dev_.data_interface_class;
  }

  auto err = usb_host_interface_claim(this->handle_, this->device_handle_, this->uart_host_dev_.data_interface, 0);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "usb_host_interface_claim failed: %s, intf=%d", esp_err_to_name(err),
             this->uart_host_dev_.data_interface);
    this->status_set_error(LOG_STR("usb_host_interface_claim failed"));
    this->uart_host_dev_ = {};  // nothing was claimed
    this->disconnect();
    return;
  }

  this->enable_channels();
}

void USBUartTypeCH934X::on_disconnected() {
  this->rx_running_.store(0);
  this->cmd_running_.store(0);
  this->cmd_retry_at_.store(0);

  for (auto *channel : this->channels_) {
    channel->initialised_.store(0);
    channel->input_started_.store(1);
    channel->output_started_.store(1);
    channel->input_paused_.store(0);
    channel->input_retry_at_.store(0);
    UsbOutputChunk *chunk;
    while ((chunk = channel->output_queue_.pop()) != nullptr)
      channel->output_pool_.release(chunk);
    channel->input_buffer_.clear();
    channel->settings_applied_ = false;
    channel->dtr_ = true;
    channel->rts_ = true;
    channel->cdc_dev_ = {};
  }
  if (this->uart_host_dev_.in_ep != nullptr) {
    usb_host_endpoint_halt(this->device_handle_, this->uart_host_dev_.in_ep->bEndpointAddress);
    usb_host_endpoint_flush(this->device_handle_, this->uart_host_dev_.in_ep->bEndpointAddress);
  }
  if (this->uart_host_dev_.out_ep != nullptr) {
    usb_host_endpoint_halt(this->device_handle_, this->uart_host_dev_.out_ep->bEndpointAddress);
    usb_host_endpoint_flush(this->device_handle_, this->uart_host_dev_.out_ep->bEndpointAddress);
  }
  if (this->uart_host_dev_.ep_cmd_read != nullptr) {
    usb_host_endpoint_halt(this->device_handle_, this->uart_host_dev_.ep_cmd_read->bEndpointAddress);
    usb_host_endpoint_flush(this->device_handle_, this->uart_host_dev_.ep_cmd_read->bEndpointAddress);
  }
  if (this->uart_host_dev_.ep_cmd_write != nullptr) {
    usb_host_endpoint_halt(this->device_handle_, this->uart_host_dev_.ep_cmd_write->bEndpointAddress);
    usb_host_endpoint_flush(this->device_handle_, this->uart_host_dev_.ep_cmd_write->bEndpointAddress);
  }

  // Not set when the device was rejected before on_connected() ran
  if (this->uart_host_dev_.data_interface != usb_host::NO_INTERFACE)
    usb_host_interface_release(this->handle_, this->device_handle_, this->uart_host_dev_.data_interface);
  // The endpoint descriptors are freed with the device
  this->uart_host_dev_ = {};
  USBClient::on_disconnected();
}

}  // namespace esphome::usb_uart

#endif  // USE_ESP32_VARIANT_ESP32P4 || USE_ESP32_VARIANT_ESP32S2 || USE_ESP32_VARIANT_ESP32S3 ||
        // USE_ESP32_VARIANT_ESP32S31 || USE_ESP32_VARIANT_ESP32H4
