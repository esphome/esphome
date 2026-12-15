#pragma once

#ifdef USE_ESP32

#include "esphome/components/canbus/canbus.h"
#include "esphome/core/component.h"

#include <soc/soc_caps.h>
// IDF 6 renamed SOC_TWAI_SUPPORT_FD
#if SOC_TWAI_FD_SUPPORTED || SOC_TWAI_SUPPORT_FD
#define ESP32_CAN_USE_TWAI_NODE
#endif
#ifdef ESP32_CAN_USE_TWAI_NODE
#include <atomic>
#include <memory>
#include <esp_twai.h>
#include <esp_twai_onchip.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#else
#include <driver/twai.h>
#endif

namespace esphome::esp32_can {

enum CanMode : uint8_t {
  CAN_MODE_NORMAL = 0,
  CAN_MODE_LISTEN_ONLY = 1,
  CAN_MODE_NO_ACK = 2,
};

class ESP32Can final : public canbus::Canbus {
 public:
  void set_rx(int rx) { rx_ = rx; }
  void set_tx(int tx) { tx_ = tx; }
  void set_mode(CanMode mode) { mode_ = mode; }
  void set_tx_queue_len(uint32_t tx_queue_len) { this->tx_queue_len_ = tx_queue_len; }
  void set_rx_queue_len(uint32_t rx_queue_len) { this->rx_queue_len_ = rx_queue_len; }
  void set_tx_enqueue_timeout_ms(uint32_t tx_enqueue_timeout_ms) {
    this->tx_enqueue_timeout_ticks_ = pdMS_TO_TICKS(tx_enqueue_timeout_ms);
  }
  canbus::CanStatus get_status() override;
  ESP32Can() {};

 protected:
  bool setup_internal() override;
  canbus::CanEventFlags get_events() override;
  canbus::Error send_message(struct canbus::CanFrame *frame) override;
  canbus::Error read_message(struct canbus::CanFrame *frame) override;
  void handle_bus_off_recovery_();

  int rx_{-1};
  int tx_{-1};
  CanMode mode_{CAN_MODE_NORMAL};
  bool recovery_pending_{false};
  TickType_t tx_enqueue_timeout_ticks_{};
  optional<uint32_t> tx_queue_len_{};
  optional<uint32_t> rx_queue_len_{};
#ifdef ESP32_CAN_USE_TWAI_NODE
  // A received frame, queued by the RX interrupt for read_message()
  struct RxFrame {
    uint32_t id;
    uint8_t dlc;
    bool extended;
    bool rtr;
    uint8_t data[canbus::CAN_MAX_DATA_LENGTH];
  };
  // The driver keeps a pointer to the frame and its data until the TX done interrupt
  struct TxSlot {
    twai_frame_t frame;
    uint8_t data[canbus::CAN_MAX_DATA_LENGTH];
  };
  static bool on_rx_done(twai_node_handle_t handle, const twai_rx_done_event_data_t *edata, void *user_ctx);
  static bool on_tx_done(twai_node_handle_t handle, const twai_tx_done_event_data_t *edata, void *user_ctx);
  static bool on_state_change(twai_node_handle_t handle, const twai_state_change_event_data_t *edata, void *user_ctx);

  twai_node_handle_t node_{nullptr};
  QueueHandle_t rx_queue_{nullptr};
  QueueHandle_t tx_free_{nullptr};  // indexes into tx_slots_ the driver does not hold
  std::unique_ptr<TxSlot[]> tx_slots_;
  // Set by the interrupts, taken by get_events()
  std::atomic<uint8_t> pending_events_{0};
  std::atomic<uint32_t> tx_failed_count_{0};
  std::atomic<uint32_t> rx_missed_count_{0};
  uint32_t bus_errors_before_recovery_{0};  // twai_node_recover() clears the driver's count
  uint32_t bit_ns_{0};
  uint32_t start_retry_ms_{0};
  bool started_{false};  // twai_node_enable() succeeded
  bool bus_idle_();
  bool start_node_();
#else
  bool restart_pending_{false};
  twai_handle_t twai_handle_{nullptr};
#endif
};

}  // namespace esphome::esp32_can

#endif
