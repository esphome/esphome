#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "esphome/components/http_request/http_request.h"
#include "esphome/components/update/update_entity.h"

#include "update_target.h"

#ifdef USE_ESP32
#include <freertos/FreeRTOS.h>
#endif

namespace esphome::http_request {

namespace testing {
class HttpRequestUpdateTest;
class HttpRequestUpdateCheckTest;
}  // namespace testing

class HttpRequestUpdate;

// One manifest check: handed from update() to the task and back to the main loop.
struct TaskResult {
  HttpRequestUpdate *update{nullptr};
  const char *source_url{nullptr};  // the URL this check reads, fixed before it starts
  update::UpdateInfo info;
  const LogString *error_str{nullptr};  // set on failure, nullptr on success
  bool owns_source_url{false};          // the check holds the buffer until it ends, see begin_check_()
  bool discarded{false};                // an install started meanwhile; main loop only
};

class HttpRequestUpdate final : public update::UpdateEntity, public PollingComponent {
 public:
  void setup() override;
  void update() override;

  void perform(bool force) override;
  void check() override { this->update(); }

  ~HttpRequestUpdate() { this->release_source_url_(); }

  /// Codegen only: the config literal lives in flash for the life of the program, so it is kept by pointer.
  void set_source_url_static(const char *source_url) {
    this->release_source_url_();
    this->source_url_ = source_url;
  }
  /// Set the manifest URL at run time; the string is copied, so any storage may be passed.
  void set_source_url(const char *source_url) { this->set_source_url(source_url, strlen(source_url)); }
  void set_source_url(const std::string &source_url) { this->set_source_url(source_url.data(), source_url.size()); }
  void set_source_url(const char *source_url, size_t len);
  const char *get_source_url() const { return this->source_url_; }

  void set_request_parent(HttpRequestComponent *request_parent) { this->request_parent_ = request_parent; }
  void set_target(UpdateTarget *target) { this->target_ = target; }

  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

 protected:
  HttpRequestComponent *request_parent_;
  UpdateTarget *target_;

  static void update_task(void *params);
  TaskResult *pending_check_{nullptr};  // set from update() until finish_check_() applies the result
  uint8_t initial_check_remaining_{0};

 private:
  friend class testing::HttpRequestUpdateTest;
  friend class testing::HttpRequestUpdateCheckTest;
  void release_source_url_();
  UpdateTargetListener target_listener_();
  void discard_pending_check_();
  void on_target_state_(UpdateTargetState state, float progress, const LogString *message);
  // A check reads the URL it started with until it ends, on the update task or inline through an
  // automation it triggers. Ownership of that buffer moves to the check, so a set_source_url in the
  // meantime cannot free it; end_check_() hands it back or frees it on the main loop.
  void begin_check_(TaskResult *result);
  void end_check_(TaskResult *result);
  // Applies a finished check's result on the main loop, and takes ownership of it.
  void finish_check_(TaskResult *result);

  bool source_url_owned_{false};  // source_url_ was copied by a run-time setter; sits in the padding above
  const char *source_url_{nullptr};
};

}  // namespace esphome::http_request
