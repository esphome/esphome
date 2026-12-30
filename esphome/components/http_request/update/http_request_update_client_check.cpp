#include "http_request_update.h"

#ifdef USE_UPDATE_CLIENT_CHECK
#include "esphome/components/api/api_server.h"

namespace esphome::http_request {

bool HttpRequestUpdate::ask_checker_(ClientCheck check, uint8_t asked) {
  // A client checks the manifest, which saves this device the memory of an HTTPS download
  const uint32_t wait_ms = this->client_requester_.ask(this, this->source_url_, asked, this->keep_client_summary_());
  if (wait_ms == 0)
    return false;
  this->client_check_ = check;
  this->wait_for_answer_(wait_ms);
  return true;
}

void HttpRequestUpdate::begin_client_check(uint8_t asked) {
  // Not checked since boot or since the source URL changed, or an update available, so a restarted client gets the
  // release notes back
  const bool unknown = this->state_ == update::UPDATE_STATE_UNKNOWN || this->result_stale_;
  if ((!unknown && this->state_ != update::UPDATE_STATE_AVAILABLE) ||
      this->get_update_interval() == SCHEDULER_DONT_RUN || this->check_running_())
    return;
  if (asked == 0) {
    // A client that reads the result from the device connected: check now unless the boot wait will, or have a
    // checker bring back notes a check dropped
    if (unknown) {
#if !defined(USE_UPDATE_SUMMARY) && !defined(USE_PROMETHEUS)  // with other readers the polls download on their own
      if (this->initial_check_remaining_ == 0)
        this->check_(false);
#endif
    } else if (this->update_info_.summary.empty()) {
      this->ask_checker_(ClientCheck::CLIENT_CHECK_NOTES_ONLY, 0);
    }
    return;
  }
  // The new checker, retried like any other when its send buffer is full. With the state known this only asks for
  // the notes again: no answer is no reason to download.
  this->ask_checker_(unknown ? ClientCheck::CLIENT_CHECK_FULL : ClientCheck::CLIENT_CHECK_NOTES_ONLY, asked - 1);
}

bool HttpRequestUpdate::own_check_wanted_() const {
#if defined(USE_UPDATE_SUMMARY) || defined(USE_PROMETHEUS)
  return true;
#else
  // Only API clients show the result, so with none connected the download waits for the first one
  return api::global_api_server->is_connected();
#endif
}

bool HttpRequestUpdate::keep_client_summary_() const {
  return this->get_update_interval() == SCHEDULER_DONT_RUN || api::global_api_server->update_summary_needed();
}

void HttpRequestUpdate::wait_for_answer_(uint32_t delay_ms) {
  this->set_timeout(CLIENT_CHECK_ID, delay_ms, [this]() { this->client_check_timed_out_(); });
}

void HttpRequestUpdate::client_check_timed_out_() {
  const ClientCheck check = this->client_check_;
  if (check == ClientCheck::CLIENT_CHECK_IDLE)
    return;  // the check ended; its timer was left to run out
  if (this->state_ == update::UPDATE_STATE_INSTALLING) {
    this->end_client_check_();  // an install that started needs no check
    return;
  }
  const bool notes_only = check == ClientCheck::CLIENT_CHECK_NOTES_ONLY;
  // Once a checker could not check, no other is asked
  if (check != ClientCheck::CLIENT_CHECK_FAILED) {
    const uint32_t wait_ms = this->client_requester_.ask_next(this, this->source_url_, this->keep_client_summary_(),
                                                              /* retry_only= */ notes_only);
    if (wait_ms != 0) {
      this->wait_for_answer_(wait_ms);
      return;
    }
  }
  const bool download = !notes_only && (this->client_check_requested_ || this->own_check_wanted_());
  this->end_client_check_();
  if (download)
    this->request_manifest_(ManifestRequest::MANIFEST_REQUEST_CHECK);
}

}  // namespace esphome::http_request
#endif  // USE_UPDATE_CLIENT_CHECK
