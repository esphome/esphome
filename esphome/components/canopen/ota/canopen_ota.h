#pragma once

#include "esphome/components/ota/ota_backend_factory.h"
#include "program_download.h"

namespace esphome::canopen {

// `ota: - platform: canopen`: program download (program_download.h) into the platform's OTA backend, one backend per
// session (clear .. start / stop), as the other OTA platforms do: a stopped or failed download releases it.
class CANopenOTAComponent final : public ProgramDownload {
 protected:
  // 0: the size is unknown, CANopenNode doesn't pass on the size the client indicates. All backends accept it, and
  // none erases here: the reply to the clear isn't held up.
  ota::OTAResponseTypes backend_begin() override {
    this->backend_ = ota::make_ota_backend();
    ota::OTAResponseTypes ret = this->backend_->begin(0);
    if (ret != ota::OTA_RESPONSE_OK)
      this->backend_.reset();  // nothing to abort (and when busy, the lock is another session's)
    return ret;
  }
  ota::OTAResponseTypes backend_write(const uint8_t *data, size_t len) override {
    if (!this->backend_)
      return ota::OTA_RESPONSE_ERROR_UNKNOWN;
    return this->backend_->write(const_cast<uint8_t *>(data), len);
  }
  ota::OTAResponseTypes backend_end() override {
    if (!this->backend_)
      return ota::OTA_RESPONSE_ERROR_UNKNOWN;
    ota::OTAResponseTypes ret = this->backend_->end();
    if (ret == ota::OTA_RESPONSE_OK)
      this->backend_.reset();  // committed: a backend keeps its lock until the reboot
    return ret;                // on failure ProgramDownload aborts it
  }
  void backend_abort() override {
    if (this->backend_) {
      this->backend_->abort();
      this->backend_.reset();
    }
  }

  ota::OTABackendPtr backend_;
};

}  // namespace esphome::canopen
