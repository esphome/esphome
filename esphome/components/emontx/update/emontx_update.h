#pragma once

#ifdef USE_ESP32

#include "esphome/core/component.h"
#include "esphome/components/http_request/http_request.h"
#include "esphome/components/update/update_entity.h"
#include "../emontx.h"
#include "manifest.h"

namespace esphome::emontx {

class EmonTxUpdate final : public update::UpdateEntity, public PollingComponent {
 public:
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void update() override { this->check(); }  // PollingComponent - delegates to check()
  void perform(bool force) override;
  void check() override;

  void set_emontx(EmonTx *emontx);
  void set_http_request_parent(http_request::HttpRequestComponent *parent) { this->http_request_parent_ = parent; }
  void set_source_url(const char *url) { this->source_url_ = url; }
  void set_bootloader_timeout(uint32_t ms) { this->bootloader_timeout_ = ms; }

 protected:
  bool fetch_manifest_();
  void publish_offer_state_();

  EmonTx *emontx_{nullptr};
  http_request::HttpRequestComponent *http_request_parent_{nullptr};
  const char *source_url_{nullptr};  // literal from codegen
  uint32_t bootloader_timeout_{0};
  uint8_t initial_check_remaining_{0};
  bool flashing_{false};
  bool has_offer_{false};
  ManifestOffer offer_;
};

}  // namespace esphome::emontx

#endif
