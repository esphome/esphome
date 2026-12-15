#ifdef USE_ESP32
#include "esp32_can.h"
#include "esphome/core/log.h"

#ifdef ESP32_CAN_USE_TWAI_NODE
#include <driver/gpio.h>
#include <esp_clk_tree.h>
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include <algorithm>
#include <cstring>
#else
#include <driver/twai.h>
#endif

// WORKAROUND, because CAN_IO_UNUSED is just defined as (-1) in this version
// of the framework which does not work with -fpermissive
#undef CAN_IO_UNUSED
#define CAN_IO_UNUSED (static_cast<gpio_num_t>(-1))

namespace esphome::esp32_can {

ESPHOME_LOG_TAG(TAG, "esp32_can");

static bool get_bitrate(canbus::CanSpeed bitrate, twai_timing_config_t *t_config) {
  switch (bitrate) {
#if defined(USE_ESP32_VARIANT_ESP32C3) || defined(USE_ESP32_VARIANT_ESP32C6) || defined(USE_ESP32_VARIANT_ESP32C61) || \
    defined(USE_ESP32_VARIANT_ESP32H2) || defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || \
    defined(USE_ESP32_VARIANT_ESP32S3)
    case canbus::CAN_1KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_1KBITS();
      return true;
    case canbus::CAN_5KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_5KBITS();
      return true;
    case canbus::CAN_10KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_10KBITS();
      return true;
    case canbus::CAN_12K5BPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_12_5KBITS();
      return true;
#endif
#if defined(USE_ESP32_VARIANT_ESP32C3) || defined(USE_ESP32_VARIANT_ESP32C6) || defined(USE_ESP32_VARIANT_ESP32C61) || \
    defined(USE_ESP32_VARIANT_ESP32H2) || defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || \
    defined(USE_ESP32_VARIANT_ESP32S3) || defined(USE_ESP32_VARIANT_ESP32C5)
    case canbus::CAN_16KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_16KBITS();
      return true;
#endif
#if defined(USE_ESP32_VARIANT_ESP32C3) || defined(USE_ESP32_VARIANT_ESP32C6) || defined(USE_ESP32_VARIANT_ESP32C61) || \
    defined(USE_ESP32_VARIANT_ESP32H2) || defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || \
    defined(USE_ESP32_VARIANT_ESP32S3) || defined(USE_ESP32_VARIANT_ESP32C5) || \
    (defined(USE_ESP32_VARIANT_ESP32) && CONFIG_ESP32_REV_MIN_FULL >= 200)
    case canbus::CAN_20KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_20KBITS();
      return true;
#endif
    case canbus::CAN_25KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_25KBITS();
      return true;
    case canbus::CAN_50KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_50KBITS();
      return true;
    case canbus::CAN_100KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_100KBITS();
      return true;
    case canbus::CAN_125KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_125KBITS();
      return true;
    case canbus::CAN_250KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_250KBITS();
      return true;
    case canbus::CAN_500KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_500KBITS();
      return true;
    case canbus::CAN_800KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_800KBITS();
      return true;
    case canbus::CAN_1000KBPS:
      *t_config = (twai_timing_config_t) TWAI_TIMING_CONFIG_1MBITS();
      return true;
    default:
      return false;
  }
}

#ifdef ESP32_CAN_USE_TWAI_NODE
// The legacy driver is not built for TWAI-FD controllers: use the TWAI node driver

// The legacy driver's defaults
static constexpr uint32_t DEFAULT_QUEUE_LEN = 5;
// How often get_events() tries again to start a node whose bus was held dominant
static constexpr uint32_t START_RETRY_MS = 1000;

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
  if (twai_node_receive_from_isr(handle, &frame) != ESP_OK) {
    return false;
  }
  if (frame.header.fdf) {
    return false;  // only classic frames are supported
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
  App.wake_loop_isrsafe(&woken);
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
  // The legacy driver's timings, so that the bit timing is the same on every variant
  twai_timing_config_t t_config;
  uint32_t clk_hz = 0;
  if (!get_bitrate(this->bit_rate_, &t_config) ||
      esp_clk_tree_src_get_freq_hz(static_cast<soc_module_clk_t>(t_config.clk_src),
                                   ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED, &clk_hz) != ESP_OK) {
    this->mark_failed();
    return false;
  }
  const twai_timing_advanced_config_t timing = {
      .brp = clk_hz / t_config.quanta_resolution_hz,
      .prop_seg = 0,
      .tseg_1 = t_config.tseg_1,
      .tseg_2 = t_config.tseg_2,
      .sjw = t_config.sjw,
      .ssp_offset = 0,
  };
  this->bit_ns_ =
      static_cast<uint32_t>((1ULL + t_config.tseg_1 + t_config.tseg_2) * 1000000000ULL / t_config.quanta_resolution_hz);
  const uint32_t tx_len = this->tx_queue_len_.value_or(DEFAULT_QUEUE_LEN);
  const uint32_t rx_len = this->rx_queue_len_.value_or(DEFAULT_QUEUE_LEN);
  if (tx_len > UINT8_MAX) {
    ESP_LOGE(TAG, "tx_queue_len must be at most 255");
    this->mark_failed();
    return false;
  }

  twai_onchip_node_config_t config{};
  config.io_cfg.tx = static_cast<gpio_num_t>(this->tx_);
  config.io_cfg.rx = static_cast<gpio_num_t>(this->rx_);
  config.io_cfg.quanta_clk_out = GPIO_NUM_NC;
  config.io_cfg.bus_off_indicator = GPIO_NUM_NC;
  config.clk_src = t_config.clk_src;
  // Required to create the node; replaced by the legacy timing below
  config.bit_timing.bitrate = t_config.quanta_resolution_hz / (1 + t_config.tseg_1 + t_config.tseg_2);
  config.fail_retry_cnt = -1;                             // retransmit until sent, as the legacy driver does
  config.tx_queue_depth = std::max<uint32_t>(tx_len, 1);  // 0: the single slot below limits it to the frame being sent
  if (this->mode_ == CAN_MODE_LISTEN_ONLY) {
    config.flags.enable_listen_only = true;
    ESP_LOGI(TAG, "CAN bus configured in LISTEN_ONLY mode (passive, no ACKs)");
  } else if (this->mode_ == CAN_MODE_NO_ACK) {
    config.flags.enable_self_test = true;
    ESP_LOGI(TAG, "CAN bus configured in NO_ACK mode (transmit without requiring ACK)");
  }

  this->rx_queue_ = xQueueCreate(rx_len, sizeof(RxFrame));
  // One slot more than the driver queue holds: the frame in the controller is out of the queue, as with the
  // legacy driver, so tx_queue_len frames can wait behind it
  const uint32_t slots = tx_len + 1;
  this->tx_free_ = xQueueCreate(slots, sizeof(uint8_t));
  this->tx_slots_ = std::make_unique<TxSlot[]>(slots);
  if (this->rx_queue_ == nullptr || this->tx_free_ == nullptr) {
    this->mark_failed();
    return false;
  }
  for (uint32_t i = 0; i < slots; i++) {
    this->tx_slots_[i].frame.buffer = this->tx_slots_[i].data;
    const uint8_t index = i;  // slots is at most 256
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
  if (twai_node_reconfig_timing(node, &timing, nullptr) != ESP_OK ||
      twai_node_register_event_callbacks(node, &callbacks, this) != ESP_OK) {
    twai_node_delete(node);
    this->mark_failed();
    return false;
  }
  this->node_ = node;
  if (!this->start_node_() && !this->is_failed()) {
    ESP_LOGW(TAG, "The bus is held dominant, the node starts once it is idle");
    this->status_set_warning(LOG_STR("Bus held dominant"));
  }
  return !this->is_failed();
}

bool ESP32Can::bus_idle_() {
  // The controller joins the bus after 11 recessive bits. Back-to-back frames are exactly that far apart, too short to
  // be sure to see with polling, so look for 8 on the RX pin within ~300 bit times: more than bit stuffing allows
  // inside a frame, so the bus is not held dominant and the controller finds its 11.
  const auto rx = static_cast<gpio_num_t>(this->rx_);
  const uint32_t idle_us = (8 * this->bit_ns_ + 999) / 1000;
  const uint32_t window_us = std::max<uint32_t>(1000, 300 * this->bit_ns_ / 1000);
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

bool ESP32Can::start_node_() {
  // twai_node_enable() waits without a timeout for the controller to join the bus: on a bus held dominant
  // (e.g. a transceiver whose TX input floats) the task watchdog would reset the chip, so start only on an idle bus
  if (!this->bus_idle_()) {
    return false;
  }
  const esp_err_t err = twai_node_enable(this->node_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Starting the TWAI node failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return false;
  }
  this->started_ = true;
  this->status_clear_warning();
  return true;
}

canbus::CanEventFlags ESP32Can::get_events() {
  if (this->node_ == nullptr) {
    return {};  // not set up yet, or setup failed
  }
  if (!this->started_) {
    const uint32_t now = millis();
    if (now - this->start_retry_ms_ >= START_RETRY_MS) {
      this->start_retry_ms_ = now;
      if (this->start_node_()) {
        ESP_LOGI(TAG, "The bus is idle, node started");
      }
    }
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
  // twai_node_recover() clears the bus error count; keep it running, as the legacy driver does
  twai_node_record_t record{};
  twai_node_get_info(this->node_, nullptr, &record);
  if (twai_node_recover(this->node_) != ESP_OK) {
    this->status_set_error(LOG_STR("Recovery after bus off failed"));
    return;
  }
  this->bus_errors_before_recovery_ += record.bus_err_num;
  this->recovery_pending_ = false;
  this->status_clear_error();
}

canbus::CanStatus ESP32Can::get_status() {
  canbus::CanStatus status = {};
  twai_node_status_t node_status;
  twai_node_record_t record;
  if (this->node_ != nullptr && twai_node_get_info(this->node_, &node_status, &record) == ESP_OK) {
    status.bus_off = this->started_ && node_status.state == TWAI_ERROR_BUS_OFF;
    status.rx_error_counter = std::min<uint16_t>(node_status.rx_error_count, UINT8_MAX);
    status.tx_error_counter = std::min<uint16_t>(node_status.tx_error_count, UINT8_MAX);
    status.tx_failed_count = this->tx_failed_count_.load(std::memory_order_relaxed);
    status.rx_missed_count = this->rx_missed_count_.load(std::memory_order_relaxed);
    status.bus_error_count = this->bus_errors_before_recovery_ + record.bus_err_num;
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
  if (!this->started_) {
    return canbus::ERROR_FAIL;  // not set up yet, setup failed, or waiting for an idle bus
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

  // The driver queue and the controller hold as many frames as there are slots, so a free slot always finds room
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
  memcpy(frame->data, rx.data, sizeof(rx.data));
  return canbus::ERROR_OK;
}

#else

bool ESP32Can::setup_internal() {
  static int next_twai_ctrl_num = 0;
  if (static_cast<unsigned>(next_twai_ctrl_num) >= SOC_TWAI_CONTROLLER_NUM) {
    ESP_LOGW(TAG, "Maximum number of esp32_can components created already");
    this->mark_failed();
    return false;
  }

  // Select TWAI mode based on configuration
  twai_mode_t twai_mode = TWAI_MODE_NORMAL;
  if (this->mode_ == CAN_MODE_LISTEN_ONLY) {
    twai_mode = TWAI_MODE_LISTEN_ONLY;
    ESP_LOGI(TAG, "CAN bus configured in LISTEN_ONLY mode (passive, no ACKs)");
  } else if (this->mode_ == CAN_MODE_NO_ACK) {
    twai_mode = TWAI_MODE_NO_ACK;
    ESP_LOGI(TAG, "CAN bus configured in NO_ACK mode (transmit without requiring ACK)");
  }

  twai_general_config_t g_config =
      TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t) this->tx_, (gpio_num_t) this->rx_, twai_mode);
  g_config.controller_id = next_twai_ctrl_num++;
  g_config.alerts_enabled = TWAI_ALERT_ERR_PASS | TWAI_ALERT_ERR_ACTIVE | TWAI_ALERT_BUS_OFF |
                            TWAI_ALERT_BUS_RECOVERED | TWAI_ALERT_RX_QUEUE_FULL;
  if (this->tx_queue_len_.has_value()) {
    g_config.tx_queue_len = this->tx_queue_len_.value();
  }
  if (this->rx_queue_len_.has_value()) {
    g_config.rx_queue_len = this->rx_queue_len_.value();
  }

  twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  twai_timing_config_t t_config;

  if (!get_bitrate(this->bit_rate_, &t_config)) {
    // invalid bit rate
    this->mark_failed();
    return false;
  }

  // Install TWAI driver
  if (twai_driver_install_v2(&g_config, &t_config, &f_config, &(this->twai_handle_)) != ESP_OK) {
    // Failed to install driver
    this->mark_failed();
    return false;
  }

  // Start TWAI driver
  if (twai_start_v2(this->twai_handle_) != ESP_OK) {
    // Failed to start driver
    this->mark_failed();
    return false;
  }
  return true;
}

canbus::CanEventFlags ESP32Can::get_events() {
  if (this->twai_handle_ == nullptr) {
    return {};  // not set up yet, or setup failed
  }

  uint32_t alerts;
  esp_err_t err = twai_read_alerts_v2(this->twai_handle_, &alerts, 0);
  if (err != ESP_OK) {
    if (err != ESP_ERR_TIMEOUT) {
      ESP_LOGD(TAG, "failed to get CAN events");
    }
    alerts = 0;
  }

  uint8_t events = 0;
  if (alerts & TWAI_ALERT_ERR_PASS) {
    events |= canbus::CAN_EVENT_PASSIVE;
  }
  if (alerts & TWAI_ALERT_ERR_ACTIVE) {
    events |= canbus::CAN_EVENT_ACTIVE;
  }
  if (alerts & TWAI_ALERT_BUS_OFF) {
    events |= canbus::CAN_EVENT_BUS_OFF;
    // Start recovery at once, as the MCP2515 does in hardware
    this->recovery_pending_ = true;
  }
  if (alerts & TWAI_ALERT_BUS_RECOVERED) {
    // Recovery leaves the controller stopped
    this->restart_pending_ = true;
  }
  if (this->recovery_pending_ || this->restart_pending_) {
    this->handle_bus_off_recovery_();
  }
  if (alerts & TWAI_ALERT_RX_QUEUE_FULL) {
    events |= canbus::CAN_EVENT_RX_QUEUE_FULL;
  }
  return static_cast<canbus::CanEventFlags>(events);
}

void ESP32Can::handle_bus_off_recovery_() {
  // These only fail with an invalid handle or outside the expected state; retry on the next pass
  if (this->recovery_pending_) {
    if (twai_initiate_recovery_v2(this->twai_handle_) != ESP_OK) {
      this->status_set_error(LOG_STR("Recovery after bus off failed"));
      return;
    }
    this->recovery_pending_ = false;
  }
  if (this->restart_pending_) {
    if (twai_start_v2(this->twai_handle_) != ESP_OK) {
      this->status_set_error(LOG_STR("Restart after bus off failed"));
      return;
    }
    this->restart_pending_ = false;
  }
  this->status_clear_error();
}

canbus::CanStatus ESP32Can::get_status() {
  canbus::CanStatus status = {};

  twai_status_info_t twai_status;

  if (this->twai_handle_ != nullptr && twai_get_status_info_v2(this->twai_handle_, &twai_status) == ESP_OK) {
    status.bus_off = (twai_status.state == TWAI_STATE_BUS_OFF) || (twai_status.state == TWAI_STATE_RECOVERING);
    status.rx_error_counter = twai_status.rx_error_counter;
    status.tx_error_counter = twai_status.tx_error_counter;

    status.tx_failed_count = twai_status.tx_failed_count;
    status.rx_missed_count = twai_status.rx_missed_count;
    status.rx_overrun_count = twai_status.rx_overrun_count;
    status.arb_lost_count = twai_status.arb_lost_count;
    status.bus_error_count = twai_status.bus_error_count;
  } else {
    ESP_LOGD(TAG, "failed to get CAN status");
  }

  return status;
}

canbus::Error ESP32Can::send_message(struct canbus::CanFrame *frame) {
  // In listen-only mode, we cannot transmit
  if (this->mode_ == CAN_MODE_LISTEN_ONLY) {
    ESP_LOGW(TAG, "Cannot send messages in LISTEN_ONLY mode");
    return canbus::ERROR_FAIL;
  }

  if (this->twai_handle_ == nullptr) {
    // not setup yet or setup failed
    return canbus::ERROR_FAIL;
  }

  if (frame->can_data_length_code > canbus::CAN_MAX_DATA_LENGTH) {
    return canbus::ERROR_FAILTX;
  }

  uint32_t flags = TWAI_MSG_FLAG_NONE;
  if (frame->use_extended_id) {
    flags |= TWAI_MSG_FLAG_EXTD;
  }
  if (frame->remote_transmission_request) {
    flags |= TWAI_MSG_FLAG_RTR;
  }

  twai_message_t message = {
      .flags = flags,
      .identifier = frame->can_id,
      .data_length_code = frame->can_data_length_code,
      .data = {},  // to suppress warning, data is initialized properly below
  };
  if (!frame->remote_transmission_request) {
    memcpy(message.data, frame->data, frame->can_data_length_code);
  }

  if (twai_transmit_v2(this->twai_handle_, &message, this->tx_enqueue_timeout_ticks_) == ESP_OK) {
    return canbus::ERROR_OK;
  } else {
    return canbus::ERROR_ALLTXBUSY;
  }
}

canbus::Error ESP32Can::read_message(struct canbus::CanFrame *frame) {
  if (this->twai_handle_ == nullptr) {
    // not setup yet or setup failed
    return canbus::ERROR_FAIL;
  }

  twai_message_t message;

  if (twai_receive_v2(this->twai_handle_, &message, 0) != ESP_OK) {
    return canbus::ERROR_NOMSG;
  }

  frame->can_id = message.identifier;
  frame->use_extended_id = message.flags & TWAI_MSG_FLAG_EXTD;
  frame->remote_transmission_request = message.flags & TWAI_MSG_FLAG_RTR;
  frame->can_data_length_code = message.data_length_code;

  if (!frame->remote_transmission_request) {
    size_t dlc =
        message.data_length_code < canbus::CAN_MAX_DATA_LENGTH ? message.data_length_code : canbus::CAN_MAX_DATA_LENGTH;
    memcpy(frame->data, message.data, dlc);
  }

  return canbus::ERROR_OK;
}

#endif  // ESP32_CAN_USE_TWAI_NODE

}  // namespace esphome::esp32_can

#endif
