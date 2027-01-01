#include "tflite_forecast.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include "esphome/core/log.h"
#include <cmath>
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome::tflite_forecast {

ESPHOME_LOG_TAG(TAG, "tflite_forecast");

// The model was trained on 15 minute averages of one reading a minute, so neither is configurable.
static constexpr uint32_t SAMPLE_INTERVAL_MS = 60 * 1000;

bool ForecastDecoder::decode(TfLiteTensor *const *outputs, size_t count) {
  if (count != 1 || tflite_output_processor::tensor_element_count(outputs[0]) != HORIZON_COUNT) {
    ESP_LOGE(TAG, "The model needs one output of %zu values", HORIZON_COUNT);
    return false;
  }
  for (size_t i = 0; i < HORIZON_COUNT; i++) {
    if (!tflite_output_processor::read_tensor_value(outputs[0], i, &this->changes_[i])) {
      ESP_LOGE(TAG, "Cannot read output %zu", i);
      return false;
    }
    // A NaN or infinite change would be published as a forecast, so it counts as a model that did not run.
    if (!std::isfinite(this->changes_[i])) {
      ESP_LOGE(TAG, "Output %zu is not a finite number", i);
      return false;
    }
  }
  return true;
}

void TFLiteForecast::setup() {
  this->set_interval(SAMPLE_INTERVAL_MS, [this]() { this->sample_(); });
}

void TFLiteForecast::dump_config() {
  ESP_LOGCONFIG(TAG, "TFLite Forecast:");
#ifdef USE_API
  ESP_LOGCONFIG(TAG, "  Requires an API connection: %s", YESNO(this->require_api_connection_));
#endif
  LOG_SENSOR("  ", "Room", this->room_);
  LOG_SENSOR("  ", "Target", this->target_);
  LOG_SENSOR("  ", "Outdoor", this->outdoor_);
  LOG_SENSOR("  ", "Solar", this->solar_);
  LOG_SENSOR("  ", "History hours", this->history_hours_);
  for (const Output &output : this->outputs_) {
    ESP_LOGCONFIG(TAG, "  Forecast in %d h (%s):", HORIZON_HOURS[output.index],
                  output.change ? LOG_STR_LITERAL("change") : LOG_STR_LITERAL("temperature"));
    LOG_SENSOR("    ", "Sensor", output.sensor);
  }
}

void TFLiteForecast::sample_() {
  Readings readings{this->room_->state, this->target_->state, this->outdoor_->state, this->solar_->state};
#ifdef USE_API
  this->api_missing_ = false;
  if (this->require_api_connection_ &&
      (api::global_api_server == nullptr || !api::global_api_server->is_connected(true))) {
    readings = {NAN, NAN, NAN, NAN};
    this->api_missing_ = true;
  }
#endif
  this->history_.add(readings);
  if (++this->samples_ < ForecastHistory::SAMPLES_PER_STEP)
    return;
  this->samples_ = 0;
  this->history_.close_step();
  if (this->history_hours_ != nullptr)
    this->history_hours_->publish_state(this->history_.hours_filled());
  this->predict_();
}

void TFLiteForecast::predict_() {
  const ESPTime now = this->time_->now();
  if (!now.is_valid()) {
    this->unavailable_(LOG_STR("the time is not set"));
    return;
  }
  // Checked before the history, which takes two days to fill, so a model that did not load shows at once.
  if (!this->runtime_->is_model_loaded()) {
    ESP_LOGW(TAG, "The model is not loaded");
    this->status_set_warning();
    this->withdraw_(LOG_STR("the model is not loaded"));
    return;
  }
  const FeatureStatus status = this->history_.features(now.hour + now.minute / 60.0f, now.day_of_year, this->features_);
  if (status != FeatureStatus::FEATURE_STATUS_MISSING_READING) {
    if (this->unavailable_steps_ > 1)
      this->status_clear_warning();
    this->unavailable_steps_ = 0;
  }
  switch (status) {
    case FeatureStatus::FEATURE_STATUS_OK:
      break;
    case FeatureStatus::FEATURE_STATUS_SHORT_HISTORY:
      this->withdraw_(LOG_STR("less than 48 hours are recorded"));
      return;
    case FeatureStatus::FEATURE_STATUS_MISSING_READING:
      this->unavailable_(this->api_missing_ ? LOG_STR("no API client is connected") : this->missing_signal_());
      return;
    case FeatureStatus::FEATURE_STATUS_HISTORY_GAP:
      this->withdraw_(LOG_STR("the history has a gap"));
      return;
  }
  if (!this->runtime_->run(reinterpret_cast<const uint8_t *>(this->features_), sizeof(this->features_))) {
    // A fault, unlike the warm-up and the gaps above, so it is not left at DEBUG.
    ESP_LOGW(TAG, "The model could not be run");
    this->status_set_warning();
    this->withdraw_(LOG_STR("the model did not run"));
    return;
  }
  this->status_clear_warning();
  this->last_reason_ = nullptr;
  const float room = this->history_.room_now();
  for (const Output &output : this->outputs_) {
    const float change = this->decoder_->change(output.index);
    output.sensor->publish_state(output.change ? change : room + change);
  }
  this->published_ = true;
}

const LogString *TFLiteForecast::missing_signal_() const {
  if (!std::isfinite(this->room_->state))
    return LOG_STR("the room temperature is missing");
  if (!std::isfinite(this->target_->state))
    return LOG_STR("the target temperature is missing");
  if (!std::isfinite(this->outdoor_->state))
    return LOG_STR("the outdoor temperature is missing");
  return LOG_STR("the solar radiation is missing");
}

void TFLiteForecast::unavailable_(const LogString *reason) {
  // One missed step can be a restart of the source. A longer outage must not leave the device looking healthy.
  if (this->unavailable_steps_ < 2)
    this->unavailable_steps_++;
  if (this->unavailable_steps_ > 1)
    this->status_set_warning(reason);
  this->withdraw_(reason);
}

void TFLiteForecast::withdraw_(const LogString *reason) {
  // A new reason is reported once where it can be seen; its repeats every 15 minutes are not.
  if (reason != this->last_reason_) {
    this->last_reason_ = reason;
    ESP_LOGI(TAG, "No forecast: %s", LOG_STR_ARG(reason));
  } else {
    ESP_LOGD(TAG, "No forecast: %s", LOG_STR_ARG(reason));
  }
  // An old forecast must not pass for a present one. Before the first one there is nothing to withdraw.
  if (!this->published_)
    return;
  this->published_ = false;
  for (const Output &output : this->outputs_)
    output.sensor->publish_state(NAN);
}

}  // namespace esphome::tflite_forecast

#endif  // USE_TFLITE_MICRO_HELPER
