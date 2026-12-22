#include "spi.h"

#include <cstring>

#ifdef USE_ESP32
#include <esp_err.h>
#include <esp_private/spi_common_internal.h>  // spi_bus_get_attr()
#include <soc/soc_caps.h>
#endif
#ifdef USE_SPI_PSRAM_DMA
#include <esp_memory_utils.h>
#endif

namespace esphome::spi {

#ifdef USE_ESP32
ESPHOME_LOG_TAG(TAG, "spi");
static const size_t MAX_TRANSFER_SIZE = 4092;  // dictated by ESP-IDF API.
static constexpr size_t SHORT_TRANSFER_SIZE = sizeof(spi_transaction_t::tx_data);

#ifdef USE_SPI_PSRAM_DMA
static uint32_t get_psram_dma_flags(bool enabled, const void *tx_buffer) {
  if (enabled && tx_buffer != nullptr && esp_ptr_dma_ext_capable(tx_buffer))
    return SPI_TRANS_DMA_USE_PSRAM;
  return 0;
}
#endif

class SPIDelegateHw : public SPIDelegate {
 public:
  SPIDelegateHw(SPIInterface channel, uint32_t data_rate, SPIBitOrder bit_order, SPIMode mode, GPIOPin *cs_pin,
                bool release_device, bool write_only)
      : SPIDelegate(data_rate, bit_order, mode, cs_pin),
        channel_(channel),
        release_device_(release_device),
        write_only_(write_only) {
    if (!this->release_device_)
      add_device_();

    if (this->write_only_) {
      ESP_LOGV(TAG, "SPI device with CS pin %d using half-duplex mode (write-only)",
               Utility::get_pin_no(this->cs_pin_));
    }
  }

  bool is_ready() override { return this->handle_ != nullptr; }

  void begin_transaction() override {
    if (this->release_device_)
      this->add_device_();
    if (this->is_ready()) {
      if (spi_device_acquire_bus(this->handle_, portMAX_DELAY) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to acquire SPI bus");
      }
      SPIDelegate::begin_transaction();
    } else {
      ESP_LOGW(TAG, "SPI device not ready, cannot begin transaction");
    }
  }

  void end_transaction() override {
    if (this->is_ready()) {
      SPIDelegate::end_transaction();
      spi_device_release_bus(this->handle_);
      if (this->release_device_) {
        spi_bus_remove_device(this->handle_);
        this->handle_ = nullptr;  // reset handle to indicate no device is registered
      }
    }
  }

  ~SPIDelegateHw() override {
    esp_err_t const err = spi_bus_remove_device(this->handle_);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Remove device failed - err %X", err);
    }
  }

  // do a transfer. either txbuf or rxbuf (but not both) may be null.
  // transfers above the maximum size will be split.
  // TODO - make use of the queue for interrupt transfers to provide a (short) pipeline of blocks
  // when splitting is required.
  void transfer(const uint8_t *txbuf, uint8_t *rxbuf, size_t length) override {
    if (rxbuf != nullptr && this->write_only_) {
      ESP_LOGE(TAG, "Attempted read from write-only channel");
      return;
    }
    if (length != 0 && length <= SHORT_TRANSFER_SIZE) {
      this->transfer_short_(txbuf, rxbuf, length);
      return;
    }
    size_t tail = 0;
#ifndef SOC_GDMA_SUPPORTED
    // Without GDMA, DMA writes an aligned receive buffer in 4-byte units, past its end unless the length is a
    // multiple of 4 (ESP-IDF copies an unaligned buffer). The last bytes go through the short path instead.
    if (rxbuf != nullptr && (reinterpret_cast<uintptr_t>(rxbuf) & 3) == 0)
      tail = length & 3;
    length -= tail;
#endif
    spi_transaction_t desc = {};
#ifdef USE_SPI_PSRAM_DMA
    const uint32_t psram_flags = rxbuf == nullptr ? get_psram_dma_flags(this->psram_dma_, txbuf) : 0;
#endif
    while (length != 0) {
#ifdef USE_SPI_PSRAM_DMA
      desc.flags = psram_flags;
#endif
      size_t const partial = std::min(length, MAX_TRANSFER_SIZE);
      desc.length = partial * 8;
      desc.rxlength = this->write_only_ ? 0 : partial * 8;
      desc.tx_buffer = txbuf;
      desc.rx_buffer = rxbuf;
      if (!this->transmit_(&desc))
        return;
#ifdef USE_SPI_PSRAM_DMA
      if ((desc.flags & SPI_TRANS_DMA_TX_FAIL) != 0) {
        ESP_LOGE(TAG, "PSRAM DMA TX underflow");
        return;
      }
#endif
      length -= partial;
      if (txbuf != nullptr)
        txbuf += partial;
      if (rxbuf != nullptr)
        rxbuf += partial;
    }
    if (tail != 0)
      this->transfer_short_(txbuf, rxbuf, tail);
  }

  void write(uint16_t data, size_t num_bits) override {
    spi_transaction_ext_t desc = {};
    desc.command_bits = num_bits;
    desc.base.flags = SPI_TRANS_VARIABLE_CMD;
    desc.base.cmd = data;
    esp_err_t err = spi_device_polling_start(this->handle_, (spi_transaction_t *) &desc, portMAX_DELAY);
    if (err == ESP_OK) {
      err = spi_device_polling_end(this->handle_, portMAX_DELAY);
    }

    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Transmit failed - err %X", err);
    }
  }

  /**
   * Write command, address and data
   * @param cmd_bits Number of bits to write in the command phase
   * @param cmd The command value to write
   * @param addr_bits Number of bits to write in addr phase
   * @param address Address data
   * @param data Remaining data bytes
   * @param length Number of data bytes
   * @param bus_width The number of data lines to use
   */
  void write_cmd_addr_data(size_t cmd_bits, uint32_t cmd, size_t addr_bits, uint32_t address, const uint8_t *data,
                           size_t length, uint8_t bus_width) override {
    spi_transaction_ext_t desc = {};
    if (length == 0 && cmd_bits == 0 && addr_bits == 0) {
      esph_log_w(TAG, "Nothing to transfer");
      return;
    }
    desc.base.flags = SPI_TRANS_VARIABLE_ADDR | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_DUMMY;
    if (bus_width == 4) {
      desc.base.flags |= SPI_TRANS_MODE_QIO;
    } else if (bus_width == 8) {
      desc.base.flags |= SPI_TRANS_MODE_OCT;
    }
    desc.command_bits = cmd_bits;
    desc.address_bits = addr_bits;
    desc.dummy_bits = 0;
    desc.base.rxlength = 0;
    desc.base.cmd = cmd;
    desc.base.addr = address;
#ifdef USE_SPI_PSRAM_DMA
    const uint32_t transaction_flags = desc.base.flags | get_psram_dma_flags(this->psram_dma_, data);
#endif
    do {
#ifdef USE_SPI_PSRAM_DMA
      desc.base.flags = transaction_flags;
#endif
      size_t chunk_size = std::min(length, MAX_TRANSFER_SIZE);
      if (data != nullptr && chunk_size != 0) {
        desc.base.length = chunk_size * 8;
        desc.base.tx_buffer = data;
        length -= chunk_size;
        data += chunk_size;
      } else {
        length = 0;
        desc.base.length = 0;
      }
      esp_err_t err = spi_device_polling_start(this->handle_, (spi_transaction_t *) &desc, portMAX_DELAY);
      if (err == ESP_OK) {
        err = spi_device_polling_end(this->handle_, portMAX_DELAY);
      }
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "Transmit failed - err %X", err);
        return;
      }
#ifdef USE_SPI_PSRAM_DMA
      if ((desc.base.flags & SPI_TRANS_DMA_TX_FAIL) != 0) {
        ESP_LOGE(TAG, "PSRAM DMA TX underflow");
        return;
      }
#endif
      // if more data is to be sent, skip the command and address phases.
      desc.command_bits = 0;
      desc.address_bits = 0;
    } while (length != 0);
  }

  void transfer(uint8_t *ptr, size_t length) override { this->transfer(ptr, ptr, length); }

  uint8_t transfer(uint8_t data) override {
    uint8_t rxbuf = 0;
    this->transfer(&data, &rxbuf, 1);
    return rxbuf;
  }

  void write16(uint16_t data) override { this->write(data, 16); }

  void write_array(const uint8_t *ptr, size_t length) override { this->transfer(ptr, nullptr, length); }

  void write_array16(const uint16_t *data, size_t length) override {
    if (this->bit_order_ == BIT_ORDER_LSB_FIRST) {
      this->write_array((uint8_t *) data, length * 2);
    } else {
      uint16_t buffer[MAX_TRANSFER_SIZE / 2];
      while (length != 0) {
        size_t const partial = std::min(length, MAX_TRANSFER_SIZE / 2);
        for (size_t i = 0; i != partial; i++) {
          buffer[i] = SPI_SWAP_DATA_TX(*data++, 16);
        }
        this->write_array((const uint8_t *) buffer, partial * 2);
        length -= partial;
      }
    }
  }

  void read_array(uint8_t *ptr, size_t length) override { this->transfer(nullptr, ptr, length); }

 protected:
  // A buffer on the stack is often not aligned for DMA, and ESP-IDF would allocate an aligned copy of it for every
  // transfer; the descriptor's own data fields need no copy
  void transfer_short_(const uint8_t *txbuf, uint8_t *rxbuf, size_t length) {
    spi_transaction_t desc = {};
    desc.length = length * 8;
    desc.rxlength = this->write_only_ ? 0 : length * 8;
    if (txbuf != nullptr) {
      desc.flags = SPI_TRANS_USE_TXDATA;
      memcpy(desc.tx_data, txbuf, length);
    }
    if (rxbuf != nullptr)
      desc.flags |= SPI_TRANS_USE_RXDATA;
    if (this->transmit_(&desc) && rxbuf != nullptr)
      memcpy(rxbuf, desc.rx_data, length);
  }

  // polling is used as it has about 10% less overhead than queuing an interrupt transfer
  bool transmit_(spi_transaction_t *desc) {
    esp_err_t err = spi_device_polling_start(this->handle_, desc, portMAX_DELAY);
    if (err == ESP_OK) {
      err = spi_device_polling_end(this->handle_, portMAX_DELAY);
    }
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Transmit failed - err %X", err);
      return false;
    }
    return true;
  }

  bool add_device_() {
    spi_device_interface_config_t config = {};
    config.mode = static_cast<uint8_t>(this->mode_);
    config.clock_speed_hz = static_cast<int>(this->data_rate_);
    config.spics_io_num = -1;
    config.flags = 0;
    config.queue_size = 1;
    config.pre_cb = nullptr;
    config.post_cb = nullptr;
    if (this->bit_order_ == BIT_ORDER_LSB_FIRST)
      config.flags |= SPI_DEVICE_BIT_LSBFIRST;
    if (this->write_only_)
      config.flags |= SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_NO_DUMMY;
    esp_err_t const err = spi_bus_add_device(this->channel_, &config, &this->handle_);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Add device failed - err %X", err);
      return false;
    }
    return true;
  }

  SPIInterface channel_{};
  spi_device_handle_t handle_{};
  bool release_device_{false};
  bool write_only_{false};
};

bool SPIComponent::setup_hw_bus_() {
  spi_bus_config_t buscfg = {};
  buscfg.sclk_io_num = Utility::get_pin_no(this->clk_pin_);
  buscfg.flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_SCLK;
  const auto &data_pins = this->data_pins_;
  if (data_pins.empty()) {
    buscfg.mosi_io_num = Utility::get_pin_no(this->sdo_pin_);
    buscfg.miso_io_num = Utility::get_pin_no(this->sdi_pin_);
    buscfg.quadwp_io_num = -1;
    buscfg.quadhd_io_num = -1;
  } else {
    buscfg.data0_io_num = data_pins[0];
    buscfg.data1_io_num = data_pins[1];
    buscfg.data2_io_num = data_pins[2];
    buscfg.data3_io_num = data_pins[3];
    if (data_pins.size() == 8) {
      buscfg.data4_io_num = data_pins[4];
      buscfg.data5_io_num = data_pins[5];
      buscfg.data6_io_num = data_pins[6];
      buscfg.data7_io_num = data_pins[7];
      buscfg.flags |= SPICOMMON_BUSFLAG_OCTAL;
    } else {
      buscfg.data4_io_num = -1;
      buscfg.data5_io_num = -1;
      buscfg.data6_io_num = -1;
      buscfg.data7_io_num = -1;
      buscfg.flags |= SPICOMMON_BUSFLAG_QUAD;
    }
  }
  buscfg.max_transfer_sz = MAX_TRANSFER_SIZE;
  auto err = spi_bus_initialize(this->interface_, &buscfg, SPI_DMA_CH_AUTO);
  // INVALID_STATE also means another driver claimed the peripheral; only an existing master bus can take devices
  if (err == ESP_ERR_INVALID_STATE && spi_bus_get_attr(this->interface_) != nullptr) {
    ESP_LOGW(TAG, "Bus already initialized by another driver, configured pins ignored");
  } else if (err != ESP_OK) {
    ESP_LOGE(TAG, "Bus init failed: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

SPIDelegate *SPIComponent::new_hw_delegate_(uint32_t data_rate, SPIBitOrder bit_order, SPIMode mode, GPIOPin *cs_pin,
                                            bool release_device, bool write_only) {
  return new SPIDelegateHw(this->interface_, data_rate, bit_order, mode, cs_pin, release_device,  // NOLINT
                           write_only || Utility::get_pin_no(this->sdi_pin_) == -1);
}

#endif  // USE_ESP32
}  // namespace esphome::spi
