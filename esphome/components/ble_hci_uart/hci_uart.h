#pragma once

#include "esphome/core/defines.h"
#ifdef USE_BLE_HCI_UART

#include "h4_parser.h"
#include "esphome/components/uart/uart_component_esp_idf.h"
#include "esphome/core/component.h"

#include <driver/uart.h>
#include <driver/uart_select.h>
#include <esp_bluedroid_hci.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>

namespace esphome::ble_hci_uart {

/// The external controller of esp32_ble, on a HCI H4 UART with RTS/CTS.
class HCIUART final : public Component {
 public:
  /// uart is the bus that carries HCI: its tx_pin, rx_pin and baud_rate are used.
  HCIUART(uart::IDFUARTComponent *uart, int rts_pin, int cts_pin);
  void dump_config() override;
  /// The uart bus deletes its driver at shutdown, the receive task must be gone before that.
  void on_shutdown() override;

  /// Reset the controller and attach it to Bluedroid. Call before esp_bluedroid_init().
  /// Returns false when the controller does not answer.
  bool attach();
  /// End the receive task, after which nothing is delivered to Bluedroid. Returns once the task has ended.
  void stop();
  /// Detach from Bluedroid; attach() connects it again.
  void detach();

  static HCIUART *get_instance();

 protected:
  bool start_();
  bool reset_controller_();
  void receive_();

  H4Parser parser_;
  // Set by Bluedroid while the receive task runs
  std::atomic<const esp_bluedroid_hci_driver_callbacks_t *> host_{nullptr};
  uart::IDFUARTComponent *const uart_;
  uart_port_t port_{UART_NUM_MAX};
  const int rts_pin_;
  const int cts_pin_;
  TaskHandle_t task_{nullptr};
  SemaphoreHandle_t stopped_{nullptr};  // given by the receive task when it ends
  // uint8_t: std::atomic<bool> is an out-of-line call on Xtensa
  std::atomic<uint8_t> stop_requested_{false};

 private:
  // Bluedroid's driver interface is made of plain functions, they reach the object through instance
  static void send(uint8_t *data, uint16_t len);
  static bool send_available();
  static esp_err_t register_host(const esp_bluedroid_hci_driver_callbacks_t *callbacks);
  static void rx_task(void *arg);
  /// Called by the UART driver from its interrupt, wakes the receive task.
  static void uart_isr(uart_port_t port, uart_select_notif_t notification, BaseType_t *task_woken);

  static HCIUART *instance;
};

}  // namespace esphome::ble_hci_uart
#endif
