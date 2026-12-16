#pragma once

#ifdef USE_ESP32

#include "esphome/components/canbus/canbus.h"
#include "esphome/core/component.h"

#include <atomic>
#include <memory>
#include <esp_twai.h>
#include <esp_twai_onchip.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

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
  void set_bit_rate_hz(uint32_t bit_rate_hz) { this->bit_rate_hz_ = bit_rate_hz; }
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

  int rx_{-1};
  int tx_{-1};
  CanMode mode_{CAN_MODE_NORMAL};
  TickType_t tx_enqueue_timeout_ticks_{};
  optional<uint32_t> tx_queue_len_{};
  optional<uint32_t> rx_queue_len_{};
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
  static bool on_error(twai_node_handle_t handle, const twai_error_event_data_t *edata, void *user_ctx);
  static bool on_state_change(twai_node_handle_t handle, const twai_state_change_event_data_t *edata, void *user_ctx);

  twai_node_handle_t node_{nullptr};
  QueueHandle_t rx_queue_{nullptr};
  QueueHandle_t tx_free_{nullptr};  // indexes into tx_slots_ the driver does not hold
  std::unique_ptr<TxSlot[]> tx_slots_;
  // Set by the interrupts, taken by get_events()
  std::atomic<uint8_t> pending_events_{0};
  std::atomic<uint32_t> tx_failed_count_{0};
  std::atomic<uint32_t> rx_missed_count_{0};
  std::atomic<uint32_t> bus_error_count_{0};
  std::atomic<uint32_t> arb_lost_count_{0};
  uint32_t bit_rate_hz_{0};
  uint32_t start_at_ms_{0};  // next attempt to start the node
  bool started_{false};      // twai_node_enable() succeeded
  bool bus_held_{false};
  bool create_node_();
  bool bus_idle_();
  void start_node_();
  void stop_node_();
};

}  // namespace esphome::esp32_can

#endif
