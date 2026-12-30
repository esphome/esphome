#if defined(USE_ZEPHYR)
#include "usb_cdc_acm.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include <zephyr/drivers/uart.h>
#include "esphome/components/zephyr/cdc_acm.h"
#include "esphome/components/zephyr/usb_device.h"

//==============================================================================
// USBCDCACMInstance Implementation
//==============================================================================
namespace esphome::usb_cdc_acm {

ESPHOME_LOG_TAG(TAG, "usb_cdc_acm");
static constexpr uint32_t FLUSH_TIMEOUT_MS = 500;
static constexpr uint32_t LINE_STATE_POLL_MS = 100;

#ifdef CONFIG_USB_DEVICE_STACK_NEXT
#define TX_FIFO_SIZE_IF_DEVICE(node_id) \
  if (dev == DEVICE_DT_GET(node_id)) \
    return DT_PROP(node_id, tx_fifo_size);

/// Size of the driver's own TX buffer, which each port sets in the device tree
static uint32_t driver_tx_buffer_size(const device *dev) {
  DT_FOREACH_STATUS_OKAY(zephyr_cdc_acm_uart, TX_FIFO_SIZE_IF_DEVICE)
  return 0;
}
#else
static uint32_t driver_tx_buffer_size(const device * /*dev*/) { return CONFIG_USB_CDC_ACM_RINGBUF_SIZE; }
#endif

void USBCDCACMInstance::uart_tx_process_() {
  uint8_t *data;
  uint32_t send_len = ring_buf_get_claim(&this->tx_ringbuf_, &data, UINT32_MAX);
  if (send_len == 0) {
    // Our ring buffer is empty. Here (tx_ready set) cdc_acm reports the free space in its own
    // TX ring buffer. On the legacy stack tx_ready is cleared before each USB transfer and set
    // again when it completes, so a fully free driver buffer means the host has received
    // everything. The new stack also calls this handler when a transfer completes, but a free
    // buffer there only means the last packet has been handed to the USB controller.
    if (static_cast<uint32_t>(uart_irq_tx_ready(this->uart_dev_)) == driver_tx_buffer_size(this->uart_dev_)) {
      this->tx_drained_ = true;
    }
    uart_irq_tx_disable(this->uart_dev_);
    return;
  }
  int sent = uart_fifo_fill(this->uart_dev_, data, send_len);
  if (sent <= 0) {
    // No progress: the USB device is suspended (host asleep, hub power save) or not configured.
    // On the legacy stack fill() then returns 0 without clearing tx_ready, and irq_update() always
    // returns 1 for cdc_acm, so the IRQ handler would loop forever on the cooperative USB work
    // queue and block the main loop. Disabling TX ends that loop, because irq_is_pending() only
    // reports TX while the TX IRQ is enabled. loop() turns it back on while data is waiting.
    ring_buf_get_finish(&this->tx_ringbuf_, 0);
    uart_irq_tx_disable(this->uart_dev_);
    this->tx_irq_disabled_ = true;
    return;
  }
  ring_buf_get_finish(&this->tx_ringbuf_, sent);
}

void USBCDCACMInstance::uart_rx_process_() {
  uint8_t *data;
  uint32_t recv_len = ring_buf_put_claim(&this->rx_ringbuf_, &data, UINT32_MAX);
  if (recv_len == 0) {
    // Ring buffer full: disable RX IRQ so the ISR stops firing. read_array() re-enables it
    // once it has freed space.
    uart_irq_rx_disable(this->uart_dev_);
    this->rx_irq_disabled_ = true;
    return;
  }
  int rx = uart_fifo_read(this->uart_dev_, data, recv_len);
  if (rx < 0) {
    ESP_LOGE(TAG, "Failed to read UART FIFO, err %d", rx);
  }
  ring_buf_put_finish(&this->rx_ringbuf_, rx > 0 ? rx : 0);
}

void USBCDCACMInstance::uart_irq_handler(const device *dev, void *instance) {
  USBCDCACMInstance *thiz = static_cast<USBCDCACMInstance *>(instance);
  while (uart_irq_update(dev) && uart_irq_is_pending(dev)) {
    if (uart_irq_rx_ready(dev)) {
      thiz->uart_rx_process_();
    }

    // No early exit here: pending RX data must still be read. The loop ends once neither
    // RX nor TX is pending (both process functions disable their IRQ when they cannot progress).
    if (uart_irq_tx_ready(dev)) {
      thiz->uart_tx_process_();
    }
  }
}

void USBCDCACMInstance::setup() {
  if (!device_is_ready(this->uart_dev_)) {
    ESP_LOGE(TAG, "UART Bus %s: is not ready.", this->uart_dev_->name);
    this->get_parent()->mark_failed();
    return;
  }
  if (int err = zephyr::usb_device_enable(); err != 0) {
    ESP_LOGE(TAG, "USB device setup failed: %d", err);
    this->get_parent()->mark_failed();
    return;
  }
  ring_buf_init(&this->rx_ringbuf_, ESPHOME_CDC_RX_RING_BUFFER_SIZE, this->rx_ringbuf_data_);
  ring_buf_init(&this->tx_ringbuf_, ESPHOME_CDC_TX_RING_BUFFER_SIZE, this->tx_ringbuf_data_);
  // The driver only reports the bit rate; the frame format is fixed on USB
  this->data_bits_ = 8;
  this->stop_bits_ = 1;
#if defined(USE_ZEPHYR_CDC_ACM_RATE_CALLBACK)
  zephyr::CdcAcm::add_on_rate_callback([this](const device *dev, uint32_t bit_rate) {
    if (dev == this->uart_dev_) {
      // Queue event for processing in main loop
      this->queue_line_coding_event(bit_rate, this->stop_bits_, this->parity_, this->data_bits_);
    }
  });
#endif
  uart_irq_callback_user_data_set(this->uart_dev_, uart_irq_handler, this);

  uart_irq_rx_enable(this->uart_dev_);
}

void USBCDCACMInstance::loop() {
  // Retry TX stopped by uart_tx_process_() (e.g. after the host resumes from suspend)
  if (this->tx_irq_disabled_ && !ring_buf_is_empty(&this->tx_ringbuf_)) {
    this->tx_irq_disabled_ = false;
    uart_irq_tx_enable(this->uart_dev_);
  }
  // Line state is polled here on the main loop, so it needs no event queue
  const uint32_t now = App.get_loop_component_start_time();
  if (now - this->last_line_poll_ms_ >= LINE_STATE_POLL_MS) {
    this->last_line_poll_ms_ = now;
    uint32_t dtr_val = 0;
    uint32_t rts_val = 0;
    uart_line_ctrl_get(this->uart_dev_, UART_LINE_CTRL_DTR, &dtr_val);
    uart_line_ctrl_get(this->uart_dev_, UART_LINE_CTRL_RTS, &rts_val);
    const bool dtr = dtr_val != 0;
    const bool rts = rts_val != 0;
    if (dtr != this->dtr_) {
      ESP_LOGD(TAG, "UART Bus %s: %s", this->uart_dev_->name,
               dtr ? LOG_STR_LITERAL("Opened") : LOG_STR_LITERAL("Closed"));
    }
    if (dtr != this->dtr_ || rts != this->rts_) {
      ESP_LOGV(TAG, "Line state device %s: DTR=%d, RTS=%d", this->uart_dev_->name, dtr, rts);
      this->dtr_ = dtr;
      this->rts_ = rts;
      if (this->line_state_callback_.fn_ != nullptr) {
        this->line_state_callback_.call(dtr, rts);
      }
    }
  }
  // Line coding changes arrive from the USB thread through the event queue
  this->process_events_();
}

void USBCDCACMInstance::dump_config() {
  ESP_LOGCONFIG(TAG,
                "UART Bus %s:\n"
                "  Opened: %s\n"
                "  Baud Rate: %" PRIu32 " baud\n"
                "  Data Bits: %u\n"
                "  Parity: %s\n"
                "  Stop bits: %u",
                this->uart_dev_->name, YESNO(this->dtr_), this->baud_rate_, this->data_bits_,
                LOG_STR_ARG(parity_to_str(this->parity_)), this->stop_bits_);
}

size_t USBCDCACMInstance::available() {
  uint32_t size = ring_buf_size_get(&this->rx_ringbuf_) + (this->has_peek_ ? 1 : 0);
  ESP_LOGVV(TAG, "UART Bus %s: available %" PRIu32, this->uart_dev_->name, size);
  return size;
}

bool USBCDCACMInstance::read_array(uint8_t *data, size_t len) {
  if (len == 0) {
    return true;
  }
  if (this->available() < len) {
    return false;
  }

  if (this->consume_peek_(data, len)) {
    return true;
  }
  const uint32_t got = ring_buf_get(&this->rx_ringbuf_, data, len);
  // Space is free again: resume RX stopped by uart_rx_process_()
  if (got > 0 && this->rx_irq_disabled_.exchange(false)) {
    uart_irq_rx_enable(this->uart_dev_);
  }
  if (got != len) {
    ESP_LOGE(TAG, "UART CDC unexpected size");
    return false;
  }
  this->report_rx_debug_(data, len);
  return true;
}

uart::UARTFlushResult USBCDCACMInstance::flush() {
  // The driver only moves data while the host reads the port. With no host listening (DTR off)
  // the data cannot drain, so do not stall the caller waiting for it.
  if (!this->dtr_) {
    return uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED;
  }
  // flush() and write_array() both run on the main loop, so nothing is added while we wait.
  // The IRQ handler sets tx_drained_ once both our ring buffer and the driver are empty.
  this->tx_drained_ = false;
  // A stall may have left the flag set; clear it once so a handler run during the wait is not undone.
  // The handler sets it again if the device is still suspended.
  this->tx_irq_disabled_ = false;
  uint32_t start = millis();
  while (true) {
    // Wakes the IRQ handler now if the driver is idle, or after the transfer in progress
    uart_irq_tx_enable(this->uart_dev_);
    // ring_buf_is_empty() is not enough: it is already true while the IRQ handler holds
    // claimed bytes that it has not yet copied into the driver.
    if (this->tx_drained_ && ring_buf_space_get(&this->tx_ringbuf_) == ESPHOME_CDC_TX_RING_BUFFER_SIZE) {
#ifdef CONFIG_USB_DEVICE_STACK_NEXT
      // The new stack reports an empty buffer while its last USB packet may still be in flight
      return uart::UARTFlushResult::UART_FLUSH_RESULT_ASSUMED_SUCCESS;
#else
      return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS;
#endif
    }
    // USB device suspended or not configured (see uart_tx_process_()): nothing will drain
    if (this->tx_irq_disabled_) {
      return uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED;
    }
    if (millis() - start > FLUSH_TIMEOUT_MS) {
      ESP_LOGW(TAG, "Flush timeout");
      return uart::UARTFlushResult::UART_FLUSH_RESULT_TIMEOUT;
    }
    delay(1);
  }
}

size_t USBCDCACMInstance::available_for_write() {
  // write_array() drops everything while the device is not ready
  if (!device_is_ready(this->uart_dev_)) {
    return 0;
  }
  // write_array() is the only writer, so the space can only grow before it runs
  return ring_buf_space_get(&this->tx_ringbuf_);
}

bool USBCDCACMInstance::is_connected() { return this->dtr_; }

void USBCDCACMInstance::write_array(const uint8_t *data, size_t len) {
  if (!device_is_ready(this->uart_dev_)) {
    return;
  }
  uint32_t recv_len = ring_buf_put(&this->tx_ringbuf_, data, len);
  if (recv_len < len) {
    this->record_tx_drop_(len - recv_len);
  }
  uart_irq_tx_enable(this->uart_dev_);
  // Only report the bytes that were queued, not the dropped ones
  this->report_tx_debug_(data, recv_len);
}

}  // namespace esphome::usb_cdc_acm
#endif
