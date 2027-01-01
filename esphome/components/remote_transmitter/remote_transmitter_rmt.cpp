#include "remote_transmitter.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"

#include <utility>

#ifdef USE_ESP32
#include <soc/soc_caps.h>
#if SOC_RMT_SUPPORTED
#include <driver/gpio.h>

namespace esphome::remote_transmitter {

ESPHOME_LOG_TAG(TAG, "remote_transmitter");

static constexpr uint32_t COMPLETE_TIMEOUT_ID = 0;

// Maximum RMT symbol duration (15-bit field)
static constexpr uint32_t RMT_SYMBOL_DURATION_MAX = 0x7FFF;

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 1)
#ifdef USE_REMOTE_TRANSMITTER_WORD_BUFFER
// The buffer may be in 32-bit-only IRAM: halves come out of whole-word loads, each word loaded once
using HalfReader = RmtHalfReader;
#else
struct HalfReader {
  // Forced inline like RmtHalfReader, so nothing the IRAM encoder calls lands in flash
  ESPHOME_ALWAYS_INLINE explicit HalfReader(const void *data) : halves_(static_cast<const rmt_symbol_half_t *>(data)) {}
  ESPHOME_ALWAYS_INLINE uint16_t at(size_t index) { return this->halves_[index].val; }
  const rmt_symbol_half_t *halves_;
};
#endif

static size_t IRAM_ATTR HOT encoder_callback(const void *data, size_t size, size_t written, size_t free,
                                             rmt_symbol_word_t *symbols, bool *done, void *arg) {
  auto *store = static_cast<RemoteTransmitterComponentStore *>(arg);
  size_t length = size / sizeof(rmt_symbol_half_t);
  size_t count = 0;
  HalfReader reader(data);

  // copy symbols
  for (size_t i = 0; i < free; i++) {
#ifdef USE_REMOTE_TRANSMITTER_WORD_BUFFER
    // Both halves of one stored word before the frame's end: emit it as is. The last pair takes the path below,
    // which handles the frame wrap; at() still loads its word once.
    if (store->index % 2 == 0 && store->index + 2 < length) {
      symbols[count++].val = reader.pair(store->index);
      store->index += 2;
      continue;
    }
#endif
    uint16_t sym_0 = reader.at(store->index++);
    if (store->index >= length) {
      store->index = 0;
      store->times--;
      if (store->times == 0) {
        *done = true;
        symbols[count++].val = sym_0;
        return count;
      }
    }
    uint16_t sym_1 = reader.at(store->index++);
    if (store->index >= length) {
      store->index = 0;
      store->times--;
      if (store->times == 0) {
        *done = true;
        symbols[count++].val = sym_0 | (sym_1 << 16);
        return count;
      }
    }
    symbols[count++].val = sym_0 | (sym_1 << 16);
  }
  *done = false;
  return count;
}
#endif

void RemoteTransmitterComponent::fail_(esp_err_t error, const LogString *reason) {
  ESP_LOGE(TAG, "RMT driver failed: %s", esp_err_to_name(error));
  this->mark_failed(reason);
}

bool RemoteTransmitterComponent::can_send_(uint32_t send_times, uint32_t send_wait) {
  if (!this->is_failed()) {
    if (this->initialized_) {
      return true;
    }
    if (this->early_.capacity() == 0) {
      this->early_.try_init(MAX_EARLY_TRANSMITS);
    }
    // the list is full, or there was no memory for it
    if (this->early_.full()) {
      ESP_LOGW(TAG, "Transmit before setup dropped");
      return false;
    }
    ESP_LOGD(TAG, "Not set up yet, transmit held until setup");
#ifdef USE_IR_RF_TRANSMIT_COMPLETE
    const uint16_t seq = this->current_seq_;
#else
    const uint16_t seq = 0;
#endif
    this->early_.push_back(EarlyTransmit{std::move(this->temp_), send_times, send_wait, seq});
    return false;
  }
  // both triggers still fire, so a paced API client or on_complete automation is not left waiting
  this->fire_transmit_();
  this->fire_complete_(false);
  return false;
}

void RemoteTransmitterComponent::setup() {
  this->inverted_ = this->pin_->is_inverted();
  this->configure_rmt_();
  for (EarlyTransmit &early : this->early_) {
    // each send waits for the frame before it
    App.feed_wdt();
    this->temp_ = std::move(early.data);
    this->send_(early.send_times, early.send_wait, early.seq);
  }
  this->early_.release();
}

void RemoteTransmitterComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "Remote Transmitter:");
  ESP_LOGCONFIG(TAG,
                "  Clock resolution: %" PRIu32 " hz\n"
                "  RMT symbols: %" PRIu32,
                this->clock_resolution_, this->rmt_symbols_);
  LOG_PIN("  Pin: ", this->pin_);

  if (this->current_carrier_frequency_ != 0 && this->carrier_duty_percent_ != 100) {
    ESP_LOGCONFIG(TAG, "    Carrier Duty: %u%%", this->carrier_duty_percent_);
  }
}

void RemoteTransmitterComponent::digital_write(bool value) {
  if (!this->initialized_) {
    if (!this->is_failed()) {
      ESP_LOGW(TAG, "digital_write ignored: not set up yet");
    }
    return;
  }
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 1)
  rmt_symbol_half_t symbol = {
      .duration = 1,
      .level = value,
  };
#ifdef USE_REMOTE_TRANSMITTER_WORD_BUFFER
  // A whole aligned word: the word reader loads the payload a word at a time
  const uint32_t payload = symbol.val;
#else
  // The half symbol itself, which the vector reader reads through its own type
  const rmt_symbol_half_t payload = symbol;
#endif
  rmt_transmit_config_t config;
  memset(&config, 0, sizeof(config));
  config.flags.eot_level = value;
  this->store_.times = 1;
  this->store_.index = 0;
  esp_err_t error = rmt_transmit(this->channel_, this->encoder_, &payload, sizeof(symbol), &config);
#else
  rmt_symbol_word_t symbol = {
      .duration0 = 1,
      .level0 = value,
      .duration1 = 0,
      .level1 = value,
  };
  rmt_transmit_config_t config;
  memset(&config, 0, sizeof(config));
  config.flags.eot_level = value;
  esp_err_t error = rmt_transmit(this->channel_, this->encoder_, &symbol, sizeof(symbol), &config);
#endif
  if (error != ESP_OK) {
    ESP_LOGW(TAG, "rmt_transmit failed: %s", esp_err_to_name(error));
    this->status_set_warning();
  }
  error = rmt_tx_wait_all_done(this->channel_, -1);
  if (error != ESP_OK) {
    ESP_LOGW(TAG, "rmt_tx_wait_all_done failed: %s", esp_err_to_name(error));
    this->status_set_warning();
  }
}

void RemoteTransmitterComponent::configure_rmt_() {
  esp_err_t error;

  if (!this->initialized_) {
    bool open_drain = (this->pin_->get_flags() & gpio::FLAG_OPEN_DRAIN) != 0;
    rmt_tx_channel_config_t channel;
    memset(&channel, 0, sizeof(channel));
    channel.clk_src = RMT_CLK_SRC_DEFAULT;
    channel.resolution_hz = this->clock_resolution_;
    channel.gpio_num = gpio_num_t(this->pin_->get_pin());
    channel.mem_block_symbols = this->rmt_symbols_;
    channel.trans_queue_depth = 1;
    channel.flags.invert_out = 0;
    channel.flags.with_dma = this->with_dma_;
    channel.intr_priority = 0;
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)
    channel.flags.io_loop_back = open_drain;
    channel.flags.io_od_mode = open_drain;
#endif
    error = rmt_new_tx_channel(&channel, &this->channel_);
    if (error != ESP_OK) {
      this->fail_(error,
                  error == ESP_ERR_NOT_FOUND ? LOG_STR("out of RMT symbol memory") : LOG_STR("in rmt_new_tx_channel"));
      return;
    }
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    if (open_drain) {
      gpio_num_t gpio = gpio_num_t(this->pin_->get_pin());
      gpio_od_enable(gpio);
      gpio_input_enable(gpio);
    }
#endif
    if (this->pin_->get_flags() & gpio::FLAG_PULLUP) {
      gpio_pullup_en(gpio_num_t(this->pin_->get_pin()));
    } else {
      gpio_pullup_dis(gpio_num_t(this->pin_->get_pin()));
    }

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 1)
    rmt_simple_encoder_config_t encoder;
    memset(&encoder, 0, sizeof(encoder));
    encoder.callback = encoder_callback;
    encoder.arg = &this->store_;
    encoder.min_chunk_size = 1;
    error = rmt_new_simple_encoder(&encoder, &this->encoder_);
    if (error != ESP_OK) {
      this->fail_(error, LOG_STR("in rmt_new_simple_encoder"));
      return;
    }
#else
    rmt_copy_encoder_config_t encoder;
    memset(&encoder, 0, sizeof(encoder));
    error = rmt_new_copy_encoder(&encoder, &this->encoder_);
    if (error != ESP_OK) {
      this->fail_(error, LOG_STR("in rmt_new_copy_encoder"));
      return;
    }
#endif

    error = rmt_enable(this->channel_);
    if (error != ESP_OK) {
      this->fail_(error, LOG_STR("in rmt_enable"));
      return;
    }
    // set first: digital_write() does nothing before this
    this->initialized_ = true;
    this->digital_write(open_drain || this->inverted_);
  }

  if (this->current_carrier_frequency_ == 0 || this->carrier_duty_percent_ == 100) {
    error = rmt_apply_carrier(this->channel_, nullptr);
  } else {
    rmt_carrier_config_t carrier;
    memset(&carrier, 0, sizeof(carrier));
    carrier.frequency_hz = this->current_carrier_frequency_;
    carrier.duty_cycle = (float) this->carrier_duty_percent_ / 100.0f;
    carrier.flags.polarity_active_low = this->inverted_;
    carrier.flags.always_on = 1;
    error = rmt_apply_carrier(this->channel_, &carrier);
  }
  if (error != ESP_OK) {
    this->fail_(error, LOG_STR("in rmt_apply_carrier"));
    return;
  }
}

void RemoteTransmitterComponent::wait_for_rmt_() {
  esp_err_t error = rmt_tx_wait_all_done(this->channel_, -1);
  if (error != ESP_OK) {
    ESP_LOGW(TAG, "rmt_tx_wait_all_done failed: %s", esp_err_to_name(error));
    this->status_set_warning();
  }

  this->fire_complete_(error == ESP_OK);
}

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 1)
void RemoteTransmitterComponent::flush_pending_completion() {
  // a frame still on the wire is waited out, and its completion reported, before the next one;
  // on_complete may start another frame, so repeat until none is pending
  while (this->non_blocking_ && this->cancel_timeout(COMPLETE_TIMEOUT_ID)) {
    this->wait_for_rmt_();
  }
}

void RemoteTransmitterComponent::send_internal(uint32_t send_times, uint32_t send_wait) {
  uint64_t total_duration = 0;

  if (!this->can_send_(send_times, send_wait)) {
    return;
  }

  if (this->current_carrier_frequency_ != this->temp_.get_carrier_frequency()) {
    this->current_carrier_frequency_ = this->temp_.get_carrier_frequency();
    this->configure_rmt_();
    if (this->is_failed()) {  // the carrier change failed, there is no channel to send on
      this->fire_transmit_();
      this->fire_complete_(false);
      return;
    }
  }

  this->rmt_temp_.clear();
  this->rmt_temp_.reserve(this->temp_.get_data().size() + 1);

  // encode any delay at the start of the buffer to simplify the encoder callback
  // this will be skipped the first time around
  total_duration += send_wait * (send_times - 1);
  send_wait = this->from_microseconds_(static_cast<uint32_t>(send_wait));
  while (send_wait > 0) {
    int32_t duration = std::min(send_wait, uint32_t(RMT_SYMBOL_DURATION_MAX));
    this->rmt_temp_.push_back({
        .duration = static_cast<uint16_t>(duration),
        .level = static_cast<uint16_t>(this->eot_level_),
    });
    send_wait -= duration;
  }

  // encode data
  size_t offset = this->rmt_temp_.size();
  for (int32_t value : this->temp_.get_data()) {
    bool level = value >= 0;
    if (!level) {
      value = -value;
    }
    total_duration += value * send_times;
    value = this->from_microseconds_(static_cast<uint32_t>(value));
    while (value > 0) {
      int32_t duration = std::min(value, int32_t(RMT_SYMBOL_DURATION_MAX));
      this->rmt_temp_.push_back({
          .duration = static_cast<uint16_t>(duration),
          .level = static_cast<uint16_t>(level ^ this->inverted_),
      });
      value -= duration;
    }
  }

  if ((this->rmt_temp_.data() == nullptr) || this->rmt_temp_.size() <= offset) {
    const LogString *reason = LOG_STR("Empty data");
#ifdef USE_REMOTE_TRANSMITTER_WORD_BUFFER
    if (this->rmt_temp_.failed()) {
      reason = LOG_STR("Out of memory for RMT symbols");
      // Cleared by status_comm_result() once a later frame is queued
      this->status_set_warning();
    }
#endif
    ESP_LOGE(TAG, "%s", LOG_STR_ARG(reason));
    this->fire_transmit_();
    this->fire_complete_(false);
    return;
  }

  this->fire_transmit_();

  rmt_transmit_config_t config;
  memset(&config, 0, sizeof(config));
  config.flags.eot_level = this->eot_level_;
  this->store_.times = send_times;
  this->store_.index = offset;
  esp_err_t error = rmt_transmit(this->channel_, this->encoder_, this->rmt_temp_.data(),
                                 this->rmt_temp_.size() * sizeof(rmt_symbol_half_t), &config);
  if (!this->status_comm_result(error == ESP_OK, nullptr)) {
    ESP_LOGW(TAG, "rmt_transmit failed: %s", esp_err_to_name(error));
    // nothing was queued, so there is no frame to wait for
    this->fire_complete_(false);
    return;
  }

  if (this->non_blocking_) {
    this->set_timeout(COMPLETE_TIMEOUT_ID, total_duration / 1000, [this]() {
      // a running timeout can still be cancelled; on_complete may transmit, and must not see this frame as pending
      this->cancel_timeout(COMPLETE_TIMEOUT_ID);
      this->wait_for_rmt_();
    });
  } else {
    this->wait_for_rmt_();
  }
}
#else
void RemoteTransmitterComponent::flush_pending_completion() {}

void RemoteTransmitterComponent::send_internal(uint32_t send_times, uint32_t send_wait) {
  if (!this->can_send_(send_times, send_wait)) {
    return;
  }

  if (this->current_carrier_frequency_ != this->temp_.get_carrier_frequency()) {
    this->current_carrier_frequency_ = this->temp_.get_carrier_frequency();
    this->configure_rmt_();
    if (this->is_failed()) {  // the carrier change failed, there is no channel to send on
      this->fire_transmit_();
      this->fire_complete_(false);
      return;
    }
  }

  this->rmt_temp_.clear();
  this->rmt_temp_.reserve((this->temp_.get_data().size() + 1) / 2);
  uint32_t rmt_i = 0;
  rmt_symbol_word_t rmt_item;

  for (int32_t val : this->temp_.get_data()) {
    bool level = val >= 0;
    if (!level)
      val = -val;
    val = this->from_microseconds_(static_cast<uint32_t>(val));

    do {
      int32_t item = std::min(val, int32_t(RMT_SYMBOL_DURATION_MAX));
      val -= item;

      if (rmt_i % 2 == 0) {
        rmt_item.level0 = static_cast<uint32_t>(level ^ this->inverted_);
        rmt_item.duration0 = static_cast<uint32_t>(item);
      } else {
        rmt_item.level1 = static_cast<uint32_t>(level ^ this->inverted_);
        rmt_item.duration1 = static_cast<uint32_t>(item);
        this->rmt_temp_.push_back(rmt_item);
      }
      rmt_i++;
    } while (val != 0);
  }

  if (rmt_i % 2 == 1) {
    rmt_item.level1 = 0;
    rmt_item.duration1 = 0;
    this->rmt_temp_.push_back(rmt_item);
  }

  if ((this->rmt_temp_.data() == nullptr) || this->rmt_temp_.empty()) {
    ESP_LOGE(TAG, "Empty data");
    this->fire_transmit_();
    this->fire_complete_(false);
    return;
  }
  this->fire_transmit_();
  bool sent = send_times != 0;  // same answer as the ISR backend for a frame sent zero times
  for (uint32_t i = 0; i < send_times; i++) {
    rmt_transmit_config_t config;
    memset(&config, 0, sizeof(config));
    config.flags.eot_level = this->eot_level_;
    esp_err_t error = rmt_transmit(this->channel_, this->encoder_, this->rmt_temp_.data(),
                                   this->rmt_temp_.size() * sizeof(rmt_symbol_word_t), &config);
    if (error != ESP_OK) {
      ESP_LOGW(TAG, "rmt_transmit failed: %s", esp_err_to_name(error));
      this->status_set_warning();
      sent = false;
    }
    error = rmt_tx_wait_all_done(this->channel_, -1);
    if (error != ESP_OK) {
      ESP_LOGW(TAG, "rmt_tx_wait_all_done failed: %s", esp_err_to_name(error));
      this->status_set_warning();
      sent = false;
    }
    if (i + 1 < send_times)
      delayMicroseconds(send_wait);
  }
  // a later repeat must not clear the warning a failed one raised
  if (sent)
    this->status_clear_warning();
  this->fire_complete_(sent);
}
#endif

}  // namespace esphome::remote_transmitter

#endif  // SOC_RMT_SUPPORTED
#endif  // USE_ESP32
