#include "hci_uart.h"
#ifdef USE_BLE_HCI_UART

#include "esphome/core/log.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstring>

namespace esphome::ble_hci_uart {

ESPHOME_LOG_TAG(TAG, "ble_hci_uart");
static constexpr int RX_FLOW_THRESHOLD = 100;  // FIFO bytes at which RTS stops the controller
static constexpr uint32_t PACKET_TIMEOUT_MS = 100;
static constexpr uint32_t RESET_TIMEOUT_MS = 1000;
static constexpr uint32_t TASK_STACK = 2048;  // bytes, about 1 KB is used
static constexpr UBaseType_t TASK_PRIORITY = configMAX_PRIORITIES - 3;

HCIUART *HCIUART::instance = nullptr;

HCIUART::HCIUART() { instance = this; }

void HCIUART::set_uart(uart::IDFUARTComponent *uart) { this->uart_ = uart; }

void HCIUART::set_rts_pin(int pin) { this->rts_pin_ = pin; }

void HCIUART::set_cts_pin(int pin) { this->cts_pin_ = pin; }

HCIUART *HCIUART::get_instance() { return instance; }

void HCIUART::dump_config() {
  ESP_LOGCONFIG(TAG,
                "HCI UART:\n"
                "  UART: %d\n"
                "  RTS Pin: %d\n"
                "  CTS Pin: %d",
                this->port_, this->rts_pin_, this->cts_pin_);
}

bool HCIUART::attach() {
  static const esp_bluedroid_hci_driver_operations_t OPS = {HCIUART::send, HCIUART::send_available,
                                                            HCIUART::register_host};
  if (!this->started_)
    this->started_ = this->start_();
  if (!this->started_)
    return false;
  return esp_bluedroid_attach_hci_driver(&OPS) == ESP_OK;
}

void HCIUART::detach() { esp_bluedroid_detach_hci_driver(); }

void HCIUART::send(uint8_t *data, uint16_t len) { uart_write_bytes(instance->port_, data, len); }

bool HCIUART::send_available() { return true; }  // uart_write_bytes() blocks while the FIFO is full

esp_err_t HCIUART::register_host(const esp_bluedroid_hci_driver_callbacks_t *callbacks) {
  instance->host_ = callbacks;
  return ESP_OK;
}

int HCIUART::read_some_(uint8_t *buf, size_t size, TickType_t timeout) {
  int n = uart_read_bytes(this->port_, buf, 1, timeout);
  if (n != 1)
    return 0;
  size_t waiting = 0;
  uart_get_buffered_data_len(this->port_, &waiting);
  if (waiting > size - 1)
    waiting = size - 1;
  if (waiting > 0)
    n += uart_read_bytes(this->port_, buf + 1, waiting, 0);
  return n;
}

/// HCI Reset, answered by a Command Complete event. Without this a missing controller would hang Bluedroid.
bool HCIUART::reset_controller_() {
  static const uint8_t RESET[] = {0x01, 0x03, 0x0C, 0x00};
  uart_flush_input(this->port_);
  this->parser_.reset();
  uart_write_bytes(this->port_, RESET, sizeof(RESET));
  const TickType_t start = xTaskGetTickCount();
  while (xTaskGetTickCount() - start < pdMS_TO_TICKS(RESET_TIMEOUT_MS)) {
    uint8_t byte;
    if (uart_read_bytes(this->port_, &byte, 1, pdMS_TO_TICKS(PACKET_TIMEOUT_MS)) != 1)
      continue;
    // Command Complete: 04 0E len num_packets opcode_lo opcode_hi status
    const uint8_t *event = this->parser_.data();
    if (this->parser_.feed(byte) >= 7 && event[1] == 0x0E && memcmp(event + 4, RESET + 1, 2) == 0)
      return event[6] == 0;
  }
  return false;
}

void HCIUART::rx_task(void *arg) { static_cast<HCIUART *>(arg)->receive_(); }

void HCIUART::receive_() {
  uint8_t chunk[128];
  for (;;) {
    // A packet that stops half way means a byte was lost: drop it so the parser can find the next one
    const int n = this->read_some_(chunk, sizeof(chunk),
                                   this->parser_.partial() ? pdMS_TO_TICKS(PACKET_TIMEOUT_MS) : portMAX_DELAY);
    if (n == 0 && this->parser_.partial()) {
      ESP_LOGW(TAG, "Incomplete packet dropped");
      this->parser_.reset();
    }
    for (int i = 0; i < n; i++) {
      const size_t len = this->parser_.feed(chunk[i]);
      if (len != 0 && this->host_ != nullptr)
        this->host_->notify_host_recv(this->parser_.data(), len);
    }
  }
}

bool HCIUART::start_() {
  if (this->uart_->is_failed()) {
    ESP_LOGE(TAG, "UART bus failed");
    return false;
  }
  // The bus is set up and has its driver installed; only the hardware flow control is added here
  this->port_ = static_cast<uart_port_t>(this->uart_->get_hw_serial_number());
  if (uart_set_pin(this->port_, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE, this->rts_pin_, this->cts_pin_) != ESP_OK ||
      uart_set_hw_flow_ctrl(this->port_, UART_HW_FLOWCTRL_CTS_RTS, RX_FLOW_THRESHOLD) != ESP_OK) {
    ESP_LOGE(TAG, "Setting up RTS/CTS failed");
    return false;
  }
  if (!this->reset_controller_()) {
    ESP_LOGE(TAG, "Controller does not answer; check wiring and baud rate");
    return false;
  }
  return xTaskCreate(HCIUART::rx_task, "hci_uart", TASK_STACK, this, TASK_PRIORITY, nullptr) == pdPASS;
}

}  // namespace esphome::ble_hci_uart
#endif
