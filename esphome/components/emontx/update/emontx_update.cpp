#ifdef USE_ESP32

#include "emontx_update.h"
#include "esphome/components/network/util.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::emontx {

ESPHOME_LOG_TAG(TAG, "emontx.update");

constexpr uint32_t INITIAL_CHECK_INTERVAL_ID = 0;

void EmonTxUpdate::set_emontx(EmonTx *emontx) {
  this->emontx_ = emontx;
  // EmonTx decides in its own setup() whether to ask for the version, so register before any setup() runs
  emontx->add_on_version_callback([this](StringRef version) {
    this->update_info_.current_version.assign(version.data(), version.size());
    if (!this->flashing_) {
      this->publish_offer_state_();
    }
  });
}

void EmonTxUpdate::setup() {
  this->update_info_.title = "emonTx firmware";

  // Check every 10 s until the network is up, at most 6 times
  if (this->get_update_interval() > 60000) {
    this->initial_check_remaining_ = 6;
    this->set_interval(INITIAL_CHECK_INTERVAL_ID, 10000, [this]() {
      bool connected = network::is_connected();
      if (--this->initial_check_remaining_ == 0 || connected) {
        this->cancel_interval(INITIAL_CHECK_INTERVAL_ID);
        if (connected) {
          this->check();
        }
      }
    });
  }
}

void EmonTxUpdate::dump_config() {
  ESP_LOGCONFIG(TAG,
                "emonTx Update:\n"
                "  Current Version: %s\n"
                "  Latest Version: %s\n"
                "  Source URL: %s\n"
                "  Bootloader Timeout: %" PRIu32 " ms",
                this->update_info_.current_version.c_str(), this->update_info_.latest_version.c_str(),
                this->source_url_, this->bootloader_timeout_);
}

void EmonTxUpdate::perform(bool force) {}

void EmonTxUpdate::check() {
  if (this->flashing_) {
    return;
  }
  if (!network::is_connected()) {
    ESP_LOGD(TAG, "Network not connected, skipping update check");
    return;
  }
  if (!this->fetch_manifest_()) {
    return;
  }

  this->status_clear_error();
  this->publish_offer_state_();
}

void EmonTxUpdate::publish_offer_state_() {
  const bool was_available = this->state_ == update::UPDATE_STATE_AVAILABLE;
  this->state_ = offer_state(this->update_info_.latest_version, this->update_info_.current_version);
  this->update_info_.has_progress = false;
  this->update_info_.progress = 0.0f;
  this->publish_state();
  if (this->state_ == update::UPDATE_STATE_AVAILABLE && !was_available && this->update_available_trigger_) {
    this->update_available_trigger_->trigger(this->update_info_);
  }
}

bool EmonTxUpdate::fetch_manifest_() {
  ESP_LOGD(TAG, "Fetching manifest");

  auto container = this->http_request_parent_->get(this->source_url_);
  if (container == nullptr || container->status_code != 200) {
    ESP_LOGE(TAG, "Failed to fetch manifest from %s", this->source_url_);
    this->status_set_error(LOG_STR("Failed to fetch manifest"));
    return false;
  }

  // The manifest is small (under 1 KB)
  // NOTE: HttpContainer::read() has non-BSD socket semantics - see http_request.h
  std::string body;
  body.reserve(container->content_length);
  uint8_t buf[256];
  uint32_t last_data_time = millis();
  const uint32_t read_timeout = this->http_request_parent_->get_timeout();
  while (container->get_bytes_read() < container->content_length) {
    int read_or_error = container->read(buf, sizeof(buf));
    App.feed_wdt();
    yield();
    auto result =
        http_request::http_read_loop_result(read_or_error, last_data_time, read_timeout, container->is_read_complete());
    if (result == http_request::HttpReadLoopResult::RETRY)
      continue;
    if (result != http_request::HttpReadLoopResult::DATA)
      break;  // ERROR or TIMEOUT
    body.append(reinterpret_cast<char *>(buf), read_or_error);
  }
  container->end();

  ManifestOffer offer;
  if (!parse_manifest(reinterpret_cast<const uint8_t *>(body.data()), body.size(), offer)) {
    ESP_LOGE(TAG, "Failed to parse manifest");
    this->status_set_error(LOG_STR("Failed to parse manifest"));
    return false;
  }

  if (!offer.title.empty()) {
    this->update_info_.title = offer.title;
  }
  this->update_info_.latest_version = offer.version;
  this->update_info_.release_url = offer.release_url;
  this->update_info_.summary = offer.summary;
  this->update_info_.firmware_url = offer.firmware_url;
  this->offer_ = std::move(offer);
  this->has_offer_ = true;
  ESP_LOGD(TAG, "Latest version: %s", this->update_info_.latest_version.c_str());
  return true;
}

}  // namespace esphome::emontx

#endif
