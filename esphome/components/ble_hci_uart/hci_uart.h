#pragma once

#include "esphome/core/defines.h"
#ifdef USE_BLE_HCI_UART

#include "h4_parser.h"
#include "esphome/components/uart/uart_component_esp_idf.h"
#include "esphome/core/component.h"

#include <driver/uart.h>
#include <esp_bluedroid_hci.h>
#include <freertos/FreeRTOS.h>

namespace esphome::ble_hci_uart {

/// The external controller of esp32_ble, on a HCI H4 UART with RTS/CTS.
class HCIUART final : public Component {
 public:
  HCIUART();
  void dump_config() override;

  /// The bus that carries HCI: its tx_pin, rx_pin and baud_rate are used.
  void set_uart(uart::IDFUARTComponent *uart);
  void set_rts_pin(int pin);
  void set_cts_pin(int pin);

  /// Reset the controller and attach it to Bluedroid. Call before esp_bluedroid_init().
  /// Returns false when the controller does not answer.
  bool attach();
  /// Detach from Bluedroid; attach() connects it again.
  void detach();

  static HCIUART *get_instance();

 protected:
  bool start_();
  bool reset_controller_();
  void receive_();

  H4Parser parser_;
  const esp_bluedroid_hci_driver_callbacks_t *host_{nullptr};
  uart::IDFUARTComponent *uart_{nullptr};
  uart_port_t port_{UART_NUM_MAX};
  int rts_pin_{-1};
  int cts_pin_{-1};
  bool started_{false};

 private:
  // Bluedroid's driver interface is made of plain functions, they reach the object through instance
  static void send(uint8_t *data, uint16_t len);
  static bool send_available();
  static esp_err_t register_host(const esp_bluedroid_hci_driver_callbacks_t *callbacks);
  static void rx_task(void *arg);
  /// Read what has arrived, waiting up to timeout for the first byte.
  int read_some_(uint8_t *buf, size_t size, TickType_t timeout);

  static HCIUART *instance;
};

}  // namespace esphome::ble_hci_uart
#endif
