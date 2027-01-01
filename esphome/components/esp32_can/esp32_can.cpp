#ifdef USE_ESP32
#include "esp32_can.h"
#include "esphome/core/log.h"

#include <driver/gpio.h>
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include <algorithm>
#include <cstring>

namespace esphome::esp32_can {

ESPHOME_LOG_TAG(TAG, "esp32_can");

static constexpr uint32_t DEFAULT_QUEUE_LEN = 5;
// How often get_events() tries again to start a node whose bus was held dominant
static constexpr uint32_t START_RETRY_MS = 1000;
// After bus off a node has to see 128 times 11 recessive bits before it joins again. The new node waits that long in
// bit times instead, which is the same only on an idle bus: on a busy bus it joins earlier
static constexpr uint32_t BUS_OFF_BITS = 128 * 11;
// Longest time bus_idle_() blocks the loop; at the lowest bit rates it may need several tries to find an idle bus
static constexpr uint32_t IDLE_WINDOW_MAX_US = 20000;

static constexpr uint8_t PENDING_PASSIVE = 1 << 0;
static constexpr uint8_t PENDING_ACTIVE = 1 << 1;
static constexpr uint8_t PENDING_BUS_OFF = 1 << 2;
static constexpr uint8_t PENDING_RX_QUEUE_FULL = 1 << 3;

bool IRAM_ATTR ESP32Can::on_rx_done(twai_node_handle_t handle, const twai_rx_done_event_data_t *edata, void *user_ctx) {
  auto *self = static_cast<ESP32Can *>(user_ctx);
  RxFrame rx{};
  twai_frame_t frame{};
  frame.buffer = rx.data;
  frame.buffer_len = sizeof(rx.data);
  // Only classic frames are supported
  if (twai_node_receive_from_isr(handle, &frame) != ESP_OK || frame.header.fdf) {
    self->rx_missed_count_.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  rx.id = frame.header.id;
  rx.dlc = frame.header.dlc;
  rx.extended = frame.header.ide;
  rx.rtr = frame.header.rtr;
  BaseType_t woken = pdFALSE;
  if (xQueueSendFromISR(self->rx_queue_, &rx, &woken) != pdTRUE) {
    self->rx_missed_count_.fetch_add(1, std::memory_order_relaxed);
    self->pending_events_.fetch_or(PENDING_RX_QUEUE_FULL, std::memory_order_relaxed);
  }
  // The queue can fill up within one loop interval
  Application::wake_loop_isrsafe(&woken);
  return woken == pdTRUE;
}

bool IRAM_ATTR ESP32Can::on_tx_done(twai_node_handle_t handle, const twai_tx_done_event_data_t *edata, void *user_ctx) {
  auto *self = static_cast<ESP32Can *>(user_ctx);
  if (!edata->is_tx_success) {
    self->tx_failed_count_.fetch_add(1, std::memory_order_relaxed);
  }
  // The frame is the first member of its slot
  const uint8_t index = reinterpret_cast<const TxSlot *>(edata->done_tx_frame) - self->tx_slots_.get();
  BaseType_t woken = pdFALSE;
  xQueueSendFromISR(self->tx_free_, &index, &woken);
  return woken == pdTRUE;
}

bool IRAM_ATTR ESP32Can::on_state_change(twai_node_handle_t handle, const twai_state_change_event_data_t *edata,
                                         void *user_ctx) {
  auto *self = static_cast<ESP32Can *>(user_ctx);
  switch (edata->new_sta) {
    case TWAI_ERROR_ACTIVE:
    case TWAI_ERROR_WARNING:  // still error active, with an error counter at 96 or more
      // Only on the way back: enabling the node also reports error active
      if (edata->old_sta == TWAI_ERROR_PASSIVE || edata->old_sta == TWAI_ERROR_BUS_OFF) {
        self->pending_events_.fetch_or(PENDING_ACTIVE, std::memory_order_relaxed);
      }
      break;
    case TWAI_ERROR_PASSIVE:
      self->pending_events_.fetch_or(PENDING_PASSIVE, std::memory_order_relaxed);
      break;
    case TWAI_ERROR_BUS_OFF:
      self->pending_events_.fetch_or(PENDING_BUS_OFF, std::memory_order_relaxed);
      break;
    default:
      break;
  }
  return false;
}

bool IRAM_ATTR ESP32Can::on_error(twai_node_handle_t handle, const twai_error_event_data_t *edata, void *user_ctx) {
  auto *self = static_cast<ESP32Can *>(user_ctx);
  // Counted here as the driver adds lost arbitrations to its bus error count and clears it on recovery
  auto &count = edata->err_flags.arb_lost ? self->arb_lost_count_ : self->bus_error_count_;
  count.fetch_add(1, std::memory_order_relaxed);
  return false;
}

bool ESP32Can::setup_internal() {
  const uint32_t tx_len = this->tx_queue_len_.value_or(DEFAULT_QUEUE_LEN);
  const uint32_t rx_len = this->rx_queue_len_.value_or(DEFAULT_QUEUE_LEN);

  if (this->mode_ == CAN_MODE_LISTEN_ONLY) {
    ESP_LOGI(TAG, "CAN bus configured in LISTEN_ONLY mode (passive, no ACKs)");
  } else if (this->mode_ == CAN_MODE_NO_ACK) {
    ESP_LOGI(TAG, "CAN bus configured in NO_ACK mode (transmit without requiring ACK)");
  }

  this->rx_queue_ = xQueueCreate(rx_len, sizeof(RxFrame));
  // One slot more than the driver queue holds: the frame in the controller is out of the queue, so
  // tx_queue_len frames can wait behind it
  const uint32_t slots = tx_len + 1;
  this->tx_free_ = xQueueCreate(slots, sizeof(uint8_t));
  this->tx_slots_ = std::make_unique<TxSlot[]>(slots);
  if (this->rx_queue_ == nullptr || this->tx_free_ == nullptr) {
    ESP_LOGE(TAG, "Not enough memory for the queues");
    this->mark_failed();
    return false;
  }
  for (uint32_t i = 0; i < slots; i++) {
    this->tx_slots_[i].frame.buffer = this->tx_slots_[i].data;
  }
  if (!this->create_node_()) {
    this->mark_failed();
    return false;
  }
  this->start_node_();
  return !this->is_failed();
}

bool ESP32Can::create_node_() {
  const uint32_t tx_len = this->tx_queue_len_.value_or(DEFAULT_QUEUE_LEN);
  twai_onchip_node_config_t config{};
  config.io_cfg.tx = static_cast<gpio_num_t>(this->tx_);
  config.io_cfg.rx = static_cast<gpio_num_t>(this->rx_);
  config.io_cfg.quanta_clk_out = GPIO_NUM_NC;
  config.io_cfg.bus_off_indicator = GPIO_NUM_NC;
  config.bit_timing.bitrate = this->bit_rate_hz_;         // the driver calculates the timing
  config.fail_retry_cnt = -1;                             // retransmit until sent
  config.tx_queue_depth = std::max<uint32_t>(tx_len, 1);  // 0: only the frame in the controller
  config.flags.enable_listen_only = this->mode_ == CAN_MODE_LISTEN_ONLY;
  config.flags.enable_self_test = this->mode_ == CAN_MODE_NO_ACK;

  twai_node_handle_t node;
  esp_err_t err = twai_new_node_onchip(&config, &node);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Creating the TWAI node failed: %s", esp_err_to_name(err));
    return false;
  }
  const twai_event_callbacks_t callbacks = {
      .on_tx_done = ESP32Can::on_tx_done,
      .on_rx_done = ESP32Can::on_rx_done,
      .on_state_change = ESP32Can::on_state_change,
      .on_error = ESP32Can::on_error,
  };
  err = twai_node_register_event_callbacks(node, &callbacks, this);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Registering the TWAI callbacks failed: %s", esp_err_to_name(err));
    twai_node_delete(node);
    return false;
  }
  this->node_ = node;
  // The new node holds no frames, so every slot is free
  xQueueReset(this->tx_free_);
  for (uint32_t i = 0; i <= tx_len; i++) {
    const uint8_t index = i;  // at most 255
    xQueueSend(this->tx_free_, &index, 0);
  }
  return true;
}

bool ESP32Can::bus_idle_() {
  // The controller joins the bus after 11 recessive bits. Back-to-back frames are exactly that far apart, too short to
  // be sure to see with polling, so look for 8 on the RX pin within ~300 bit times: more than bit stuffing allows
  // inside a frame, so the bus is not held dominant and the controller finds its 11.
  const auto rx = static_cast<gpio_num_t>(this->rx_);
  const uint32_t idle_us = 8 * 1000000 / this->bit_rate_hz_ + 1;
  const uint32_t window_us =
      std::min<uint32_t>(IDLE_WINDOW_MAX_US, std::max<uint32_t>(1000, 300 * 1000000 / this->bit_rate_hz_));
  const uint32_t start = micros();
  uint32_t recessive_since = start;
  bool recessive = false;
  for (uint32_t now = start; now - start < window_us; now = micros()) {
    if (gpio_get_level(rx) == 0) {
      recessive = false;
    } else if (!recessive) {
      recessive = true;
      recessive_since = now;
    } else if (now - recessive_since >= idle_us) {
      return true;
    }
  }
  return false;
}

void ESP32Can::start_node_() {
  this->start_at_ms_ = App.get_loop_component_start_time() + START_RETRY_MS;
  // twai_node_enable() waits without a timeout for the controller to join the bus: on a bus held dominant
  // (e.g. a transceiver whose TX input floats) the task watchdog would reset the chip, so start only on an idle bus
  if (!this->bus_idle_()) {
    if (!this->bus_held_) {
      this->bus_held_ = true;
      ESP_LOGW(TAG, "The bus is held dominant, the node starts once it is idle");
      this->status_set_warning(LOG_STR("Bus held dominant"));
    }
    return;
  }
  const esp_err_t err = twai_node_enable(this->node_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Starting the TWAI node failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  this->started_ = true;
  if (this->bus_held_) {
    this->bus_held_ = false;
    ESP_LOGI(TAG, "The bus is idle, node started");
    this->status_clear_warning();
  }
}

void ESP32Can::stop_node_() {
  // After bus off a new node replaces the old one, as twai_node_recover() has two problems:
  // - the driver does not report the frame that was being sent as done, so its slot would never be free again
  // - the ESP32 can stay in bus off for good, as its receive error counter still counts (errata TWAI-3.13.1) and the
  //   driver does not freeze it with listen-only mode as the legacy one did
  // The frames in the old node are lost.
  this->started_ = false;
  this->tx_failed_count_.fetch_add(uxQueueSpacesAvailable(this->tx_free_), std::memory_order_relaxed);
  const esp_err_t err = twai_node_delete(this->node_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Deleting the TWAI node failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  this->node_ = nullptr;
  this->start_at_ms_ = App.get_loop_component_start_time() + BUS_OFF_BITS * 1000 / this->bit_rate_hz_ + 1;
}

canbus::CanEventFlags ESP32Can::get_events() {
  if (!this->started_) {
    const uint32_t now = App.get_loop_component_start_time();
    if (static_cast<int32_t>(now - this->start_at_ms_) < 0) {
      return {};
    }
    if (this->node_ == nullptr && !this->create_node_()) {
      this->start_at_ms_ = now + START_RETRY_MS;
      this->status_set_error(LOG_STR("Recovery after bus off failed"));
      return {};
    }
    this->status_clear_error();
    this->start_node_();
    return {};
  }
  const uint8_t pending = this->pending_events_.exchange(0, std::memory_order_relaxed);
  uint8_t events = 0;
  if (pending & PENDING_PASSIVE) {
    events |= canbus::CAN_EVENT_PASSIVE;
  }
  if (pending & PENDING_ACTIVE) {
    events |= canbus::CAN_EVENT_ACTIVE;
  }
  if (pending & PENDING_BUS_OFF) {
    events |= canbus::CAN_EVENT_BUS_OFF;
    this->stop_node_();
  }
  if (pending & PENDING_RX_QUEUE_FULL) {
    events |= canbus::CAN_EVENT_RX_QUEUE_FULL;
  }
  return static_cast<canbus::CanEventFlags>(events);
}

canbus::CanStatus ESP32Can::get_status() {
  canbus::CanStatus status = {};
  status.tx_failed_count = this->tx_failed_count_.load(std::memory_order_relaxed);
  status.rx_missed_count = this->rx_missed_count_.load(std::memory_order_relaxed);
  status.bus_error_count = this->bus_error_count_.load(std::memory_order_relaxed);
  status.arb_lost_count = this->arb_lost_count_.load(std::memory_order_relaxed);
  twai_node_status_t node_status;
  if (this->node_ == nullptr || !this->started_) {
    status.bus_off = true;  // waiting for a new node or for an idle bus: frames cannot be sent
  } else if (twai_node_get_info(this->node_, &node_status, nullptr) == ESP_OK) {
    status.bus_off = node_status.state == TWAI_ERROR_BUS_OFF;
    status.rx_error_counter = std::min<uint16_t>(node_status.rx_error_count, UINT8_MAX);
    status.tx_error_counter = std::min<uint16_t>(node_status.tx_error_count, UINT8_MAX);
  }
  return status;
}

canbus::Error ESP32Can::send_message(struct canbus::CanFrame *frame) {
  if (this->mode_ == CAN_MODE_LISTEN_ONLY) {
    ESP_LOGW(TAG, "Cannot send messages in LISTEN_ONLY mode");
    return canbus::ERROR_FAIL;
  }
  if (!this->started_) {
    return canbus::ERROR_FAIL;  // not set up yet, setup failed, bus off, or waiting for an idle bus
  }
  if (frame->can_data_length_code > canbus::CAN_MAX_DATA_LENGTH) {
    return canbus::ERROR_FAILTX;
  }

  twai_node_status_t status;
  if (twai_node_get_info(this->node_, &status, nullptr) != ESP_OK || status.state == TWAI_ERROR_BUS_OFF) {
    return canbus::ERROR_FAILTX;  // the driver would log an error for every frame
  }

  uint8_t index;
  if (xQueueReceive(this->tx_free_, &index, this->tx_enqueue_timeout_ticks_) != pdTRUE) {
    return canbus::ERROR_ALLTXBUSY;
  }
  TxSlot &slot = this->tx_slots_[index];
  slot.frame.header = {};
  slot.frame.header.id = frame->can_id;
  slot.frame.header.dlc = frame->can_data_length_code;
  slot.frame.header.ide = frame->use_extended_id;
  slot.frame.header.rtr = frame->remote_transmission_request;
  slot.frame.buffer_len = frame->remote_transmission_request ? 0 : frame->can_data_length_code;
  memcpy(slot.data, frame->data, slot.frame.buffer_len);

  // The driver queue and the controller hold as many frames as there are slots, so a free slot always finds room
  if (twai_node_transmit(this->node_, &slot.frame, 0) != ESP_OK) {
    xQueueSend(this->tx_free_, &index, 0);
    return canbus::ERROR_FAILTX;
  }
  return canbus::ERROR_OK;
}

canbus::Error ESP32Can::read_message(struct canbus::CanFrame *frame) {
  if (this->rx_queue_ == nullptr) {
    return canbus::ERROR_FAIL;  // not set up yet, or setup failed
  }
  RxFrame rx;
  if (xQueueReceive(this->rx_queue_, &rx, 0) != pdTRUE) {
    return canbus::ERROR_NOMSG;
  }
  frame->can_id = rx.id;
  frame->use_extended_id = rx.extended;
  frame->remote_transmission_request = rx.rtr;
  frame->can_data_length_code = rx.dlc;
  memcpy(frame->data, rx.data, sizeof(rx.data));
  return canbus::ERROR_OK;
}

}  // namespace esphome::esp32_can

#endif
