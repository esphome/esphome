#ifdef USE_ESP32
#include "esp32_can.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cstring>

namespace esphome::esp32_can {

ESPHOME_LOG_TAG(TAG, "esp32_can");

// The legacy driver's defaults
static constexpr uint32_t DEFAULT_QUEUE_LEN = 5;

static constexpr uint8_t PENDING_PASSIVE = 1 << 0;
static constexpr uint8_t PENDING_ACTIVE = 1 << 1;
static constexpr uint8_t PENDING_BUS_OFF = 1 << 2;
static constexpr uint8_t PENDING_RX_QUEUE_FULL = 1 << 3;

static uint32_t bit_rate_bps(canbus::CanSpeed bit_rate) {
  switch (bit_rate) {
    case canbus::CAN_1KBPS:
      return 1000;
    case canbus::CAN_5KBPS:
      return 5000;
    case canbus::CAN_10KBPS:
      return 10000;
    case canbus::CAN_12K5BPS:
      return 12500;
    case canbus::CAN_16KBPS:
      return 16000;
    case canbus::CAN_20KBPS:
      return 20000;
    case canbus::CAN_25KBPS:
      return 25000;
    case canbus::CAN_50KBPS:
      return 50000;
    case canbus::CAN_100KBPS:
      return 100000;
    case canbus::CAN_125KBPS:
      return 125000;
    case canbus::CAN_250KBPS:
      return 250000;
    case canbus::CAN_500KBPS:
      return 500000;
    case canbus::CAN_800KBPS:
      return 800000;
    case canbus::CAN_1000KBPS:
      return 1000000;
    default:
      return 0;
  }
}

bool ESP32Can::on_rx_done(twai_node_handle_t handle, const twai_rx_done_event_data_t *edata, void *user_ctx) {
  auto *self = static_cast<ESP32Can *>(user_ctx);
  RxFrame rx{};
  twai_frame_t frame{};
  frame.buffer = rx.data;
  frame.buffer_len = sizeof(rx.data);
  if (twai_node_receive_from_isr(handle, &frame) != ESP_OK) {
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
  return woken == pdTRUE;
}

bool ESP32Can::on_tx_done(twai_node_handle_t handle, const twai_tx_done_event_data_t *edata, void *user_ctx) {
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

bool ESP32Can::on_state_change(twai_node_handle_t handle, const twai_state_change_event_data_t *edata, void *user_ctx) {
  auto *self = static_cast<ESP32Can *>(user_ctx);
  switch (edata->new_sta) {
    case TWAI_ERROR_ACTIVE:
      // Only a way back, as the legacy driver's alert: enabling the node also reports error active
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

bool ESP32Can::setup_internal() {
  const uint32_t bps = bit_rate_bps(this->bit_rate_);
  if (bps == 0) {
    this->mark_failed();
    return false;
  }
  const uint32_t tx_len = this->tx_queue_len_.value_or(DEFAULT_QUEUE_LEN);
  const uint32_t rx_len = this->rx_queue_len_.value_or(DEFAULT_QUEUE_LEN);
  if (tx_len == 0 || tx_len > UINT8_MAX) {
    ESP_LOGE(TAG, "tx_queue_len must be 1-255");
    this->mark_failed();
    return false;
  }

  twai_onchip_node_config_t config{};
  config.io_cfg.tx = static_cast<gpio_num_t>(this->tx_);
  config.io_cfg.rx = static_cast<gpio_num_t>(this->rx_);
  config.io_cfg.quanta_clk_out = GPIO_NUM_NC;
  config.io_cfg.bus_off_indicator = GPIO_NUM_NC;
  config.bit_timing.bitrate = bps;
  config.fail_retry_cnt = -1;  // retransmit until sent, as the legacy driver does
  config.tx_queue_depth = tx_len;
  if (this->mode_ == CAN_MODE_LISTEN_ONLY) {
    config.flags.enable_listen_only = true;
    ESP_LOGI(TAG, "CAN bus configured in LISTEN_ONLY mode (passive, no ACKs)");
  } else if (this->mode_ == CAN_MODE_NO_ACK) {
    config.flags.enable_self_test = true;
    ESP_LOGI(TAG, "CAN bus configured in NO_ACK mode (transmit without requiring ACK)");
  }

  this->rx_queue_ = xQueueCreate(rx_len, sizeof(RxFrame));
  this->tx_free_ = xQueueCreate(tx_len, sizeof(uint8_t));
  this->tx_slots_ = std::make_unique<TxSlot[]>(tx_len);
  if (this->rx_queue_ == nullptr || this->tx_free_ == nullptr) {
    this->mark_failed();
    return false;
  }
  for (uint32_t i = 0; i < tx_len; i++) {
    this->tx_slots_[i].frame.buffer = this->tx_slots_[i].data;
    const uint8_t index = i;  // tx_len is at most 255
    xQueueSend(this->tx_free_, &index, 0);
  }

  twai_node_handle_t node;
  esp_err_t err = twai_new_node_onchip(&config, &node);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Creating the TWAI node failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return false;
  }
  const twai_event_callbacks_t callbacks = {
      .on_tx_done = ESP32Can::on_tx_done,
      .on_rx_done = ESP32Can::on_rx_done,
      .on_state_change = ESP32Can::on_state_change,
      .on_error = nullptr,
  };
  if (twai_node_register_event_callbacks(node, &callbacks, this) != ESP_OK || twai_node_enable(node) != ESP_OK) {
    twai_node_delete(node);
    this->mark_failed();
    return false;
  }
  this->node_ = node;
  return true;
}

canbus::CanEventFlags ESP32Can::get_events() {
  if (this->node_ == nullptr) {
    return {};  // not set up yet, or setup failed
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
    // Start recovery at once, as the MCP2515 does in hardware; the node runs again once it is error active
    this->recovery_pending_ = true;
  }
  if (this->recovery_pending_) {
    this->handle_bus_off_recovery_();
  }
  if (pending & PENDING_RX_QUEUE_FULL) {
    events |= canbus::CAN_EVENT_RX_QUEUE_FULL;
  }
  return static_cast<canbus::CanEventFlags>(events);
}

void ESP32Can::handle_bus_off_recovery_() {
  // Fails only outside bus off, e.g. when it already recovered; retry on the next pass otherwise
  twai_node_status_t status;
  if (twai_node_get_info(this->node_, &status, nullptr) == ESP_OK && status.state != TWAI_ERROR_BUS_OFF) {
    this->recovery_pending_ = false;
    this->status_clear_error();
    return;
  }
  if (twai_node_recover(this->node_) != ESP_OK) {
    this->status_set_error(LOG_STR("Recovery after bus off failed"));
    return;
  }
  this->recovery_pending_ = false;
  this->status_clear_error();
}

canbus::CanStatus ESP32Can::get_status() {
  canbus::CanStatus status = {};
  twai_node_status_t node_status;
  twai_node_record_t record;
  if (this->node_ != nullptr && twai_node_get_info(this->node_, &node_status, &record) == ESP_OK) {
    status.bus_off = node_status.state == TWAI_ERROR_BUS_OFF;
    status.rx_error_counter = std::min<uint16_t>(node_status.rx_error_count, UINT8_MAX);
    status.tx_error_counter = std::min<uint16_t>(node_status.tx_error_count, UINT8_MAX);
    status.tx_failed_count = this->tx_failed_count_.load(std::memory_order_relaxed);
    status.rx_missed_count = this->rx_missed_count_.load(std::memory_order_relaxed);
    status.bus_error_count = record.bus_err_num;
  } else {
    ESP_LOGD(TAG, "failed to get CAN status");
  }
  return status;
}

canbus::Error ESP32Can::send_message(struct canbus::CanFrame *frame) {
  if (this->mode_ == CAN_MODE_LISTEN_ONLY) {
    ESP_LOGW(TAG, "Cannot send messages in LISTEN_ONLY mode");
    return canbus::ERROR_FAIL;
  }
  if (this->node_ == nullptr) {
    return canbus::ERROR_FAIL;  // not set up yet, or setup failed
  }
  if (frame->can_data_length_code > canbus::CAN_MAX_DATA_LENGTH) {
    return canbus::ERROR_FAILTX;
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

  // The driver queue holds as many frames as there are slots, so a free slot always finds room
  if (twai_node_transmit(this->node_, &slot.frame, 0) != ESP_OK) {
    xQueueSend(this->tx_free_, &index, 0);
    return canbus::ERROR_FAILTX;
  }
  return canbus::ERROR_OK;
}

canbus::Error ESP32Can::read_message(struct canbus::CanFrame *frame) {
  if (this->node_ == nullptr) {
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
  if (!rx.rtr) {
    memcpy(frame->data, rx.data, std::min<uint8_t>(rx.dlc, canbus::CAN_MAX_DATA_LENGTH));
  }
  return canbus::ERROR_OK;
}

}  // namespace esphome::esp32_can

#endif
