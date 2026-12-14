#pragma once

#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/version.h"

#include "esphome/components/json/json_util.h"

#include <cstdint>
#include <string>

namespace esphome::http_request {

/// What an UpdateTarget reports about the install it was asked to perform.
enum class UpdateTargetState : uint8_t {
  UPDATE_TARGET_STATE_PROGRESS,
  UPDATE_TARGET_STATE_COMPLETE,
  UPDATE_TARGET_STATE_FAILED,
};

/// Receives install progress; @p progress is meaningful for PROGRESS, @p message only for FAILED.
using UpdateTargetListener = InstanceCallback<void(UpdateTargetState state, float progress, const LogString *message)>;

/** Installs an image announced by an update manifest.
 *
 * The http_request update platform fetches and parses the manifest and then
 * hands the resolved image over to its target. Implement this in any component
 * that can flash something - this device, a secondary MCU, a display module -
 * to reuse the manifest handling instead of duplicating it.
 */
class UpdateTarget {
 public:
  /** Whether this entry from the manifest's `builds` array is for this target.
   *
   * The whole build object is passed so that each target decides for itself
   * which fields identify it. Called while parsing the manifest, which happens
   * in a separate task on ESP32, so implementations must not touch state
   * shared with the main loop.
   */
  virtual bool matches_build(JsonObjectConst build) const = 0;

  /// Key inside a matching build entry that holds the image `path` and `md5`.
  virtual const char *get_manifest_key() const { return "ota"; }

  /** Version currently installed on this target, compared against the manifest's `version`.
   *
   * Defaults to the version of the firmware this device is running, which is what a target that
   * updates this device wants. A target that updates something else returns the version it read
   * from that device, in storage that outlives the call. Read while parsing the manifest, which
   * happens in a separate task on ESP32, so the value must be cached rather than fetched here.
   */
  virtual const char *get_current_version() const {
#ifdef ESPHOME_PROJECT_VERSION
    return ESPHOME_PROJECT_VERSION;
#else
    return ESPHOME_VERSION;
#endif
  }

  /** Install the image at @p url, which must hash to @p md5, and send the reports to @p listener.
   *
   * Returns false when the install could not start; nothing is reported then, and the previous listener
   * keeps receiving the reports of an install still running. Once it returns true the target must end the
   * install with report_complete_() or report_failed_(), from the main loop.
   */
  bool install(UpdateTargetListener listener, const std::string &url, const std::string &md5) {
    UpdateTargetListener previous = this->listener_;
    this->listener_ = listener;
    if (this->start_install_(url, md5))
      return true;
    this->listener_ = previous;
    return false;
  }

  /// Receives the reports of installs not started through install(), such as from an automation.
  void set_update_listener(UpdateTargetListener listener) { this->listener_ = listener; }

 protected:
  /// Start the install described at install(); a target that cannot start it, or is still busy, returns false.
  virtual bool start_install_(const std::string &url, const std::string &md5) = 0;

  void report_progress_(float progress) {
    this->report_(UpdateTargetState::UPDATE_TARGET_STATE_PROGRESS, progress, nullptr);
  }
  void report_complete_() { this->report_(UpdateTargetState::UPDATE_TARGET_STATE_COMPLETE, 0.0f, nullptr); }
  void report_failed_(const LogString *message) {
    this->report_(UpdateTargetState::UPDATE_TARGET_STATE_FAILED, 0.0f, message);
  }

  void report_(UpdateTargetState state, float progress, const LogString *message) {
    if (this->listener_.is_set())
      this->listener_.invoke(state, progress, message);
  }

  UpdateTargetListener listener_{};
};

}  // namespace esphome::http_request
