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

HCIUART::HCIUART() {
  instance = this;
  this->stopped_ = xSemaphoreCreateBinary();
}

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
  // Every time: the controller may have lost power while BLE was disabled
  this->stop();
  return this->start_() && esp_bluedroid_attach_hci_driver(&OPS) == ESP_OK;
}

void HCIUART::stop() {
  if (this->task_ == nullptr)
    return;
  // No more notifications from the interrupt once the task is about to go
  uart_set_select_notif_callback(this->port_, nullptr);
  this->stop_requested_ = true;
  xTaskNotifyGive(this->task_);
  xSemaphoreTake(this->stopped_, portMAX_DELAY);
  this->task_ = nullptr;
}

void HCIUART::on_shutdown() { this->stop(); }

void HCIUART::detach() { esp_bluedroid_detach_hci_driver(); }

void HCIUART::send(uint8_t *data, uint16_t len) { uart_write_bytes(instance->port_, data, len); }

bool HCIUART::send_available() { return true; }  // uart_write_bytes() blocks while the FIFO is full

esp_err_t HCIUART::register_host(const esp_bluedroid_hci_driver_callbacks_t *callbacks) {
  instance->host_ = callbacks;
  return ESP_OK;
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

void IRAM_ATTR HCIUART::uart_isr(uart_port_t port, uart_select_notif_t notification, BaseType_t *task_woken) {
  if (notification == UART_SELECT_READ_NOTIF)
    vTaskNotifyGiveFromISR(instance->task_, task_woken);
}

void HCIUART::rx_task(void *arg) {
  HCIUART *self = static_cast<HCIUART *>(arg);
  self->receive_();
  xSemaphoreGive(self->stopped_);  // the object is not used after this
  vTaskDelete(nullptr);
}

void HCIUART::receive_() {
  uint8_t chunk[128];
  while (!this->stop_requested_) {
    int n;
    while (!this->stop_requested_ && (n = uart_read_bytes(this->port_, chunk, sizeof(chunk), 0)) > 0) {
      for (int i = 0; i < n; i++) {
        const size_t len = this->parser_.feed(chunk[i]);
        const esp_bluedroid_hci_driver_callbacks_t *host = this->host_;
        if (len != 0 && host != nullptr)
          host->notify_host_recv(this->parser_.data(), len);
      }
    }
    if (this->stop_requested_)
      break;
    // Sleeps until the UART interrupt or stop() notifies. A packet that stops half way means a byte was
    // lost: drop it so the parser can find the next one.
    const TickType_t timeout = this->parser_.partial() ? pdMS_TO_TICKS(PACKET_TIMEOUT_MS) : portMAX_DELAY;
    if (ulTaskNotifyTake(pdTRUE, timeout) == 0) {
      size_t waiting = 0;
      uart_get_buffered_data_len(this->port_, &waiting);
      if (waiting == 0) {
        ESP_LOGW(TAG, "Incomplete packet dropped");
        this->parser_.reset();
      }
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
  if (this->port_ >= SOC_UART_HP_NUM) {
    ESP_LOGE(TAG, "The low power UART cannot be used: its FIFO is too small");
    return false;
  }
  if (uart_set_pin(this->port_, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE, this->rts_pin_, this->cts_pin_) != ESP_OK ||
      uart_set_hw_flow_ctrl(this->port_, UART_HW_FLOWCTRL_CTS_RTS, RX_FLOW_THRESHOLD) != ESP_OK) {
    ESP_LOGE(TAG, "Setting up RTS/CTS failed");
    return false;
  }
  if (!this->reset_controller_()) {
    ESP_LOGE(TAG, "Controller does not answer; check wiring and baud rate");
    return false;
  }
  this->stop_requested_ = false;
  if (xTaskCreate(HCIUART::rx_task, "hci_uart", TASK_STACK, this, TASK_PRIORITY, &this->task_) != pdPASS) {
    this->task_ = nullptr;
    return false;
  }
  uart_set_select_notif_callback(this->port_, HCIUART::uart_isr);
  return true;
}

}  // namespace esphome::ble_hci_uart
#endif
