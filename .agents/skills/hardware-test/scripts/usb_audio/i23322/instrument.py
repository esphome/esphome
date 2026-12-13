"""Add DBG counters to a copy of the usb_audio component; run inside the copy (ext/components/usb_audio).

The anchors follow #23358 at 03df47d and fail with an AssertionError when the code changes; adapt them to the head
under test. Needs patch_uac.py on the build's managed usb_host_uac (uac_dbg_ring_len = the driver's real ring fill,
uac_dbg_parks). debug_dump() (called once a second by cases.yaml) logs the count against the real fill, overcount
episodes, failed writes, timeout retries (wr_timeout: back-pressure, counted apart from wr_fail), writes in flight,
takes while a write is pending (writer task vs driver task), settle passes and replays, deferred STARTs, loop() runs
and disable_loop() calls.
"""

from pathlib import Path

H = Path("speaker/usb_audio_speaker.h")
C = Path("speaker/usb_audio_speaker.cpp")
s = H.read_text(encoding="utf-8")
assert " protected:\n" in s, "protected:"
s = s.replace(
    " protected:\n",
    " public:\n  void debug_dump();\n  uint32_t dbg_taken_{0}, dbg_notaken_{0}, dbg_ring_max_{0}, dbg_wfail_{0}, dbg_wtimeout_{0}, dbg_wok_{0}, dbg_tp_own_{0}, dbg_tp_drv_{0};\n  uint32_t dbg_arms_{0}, dbg_settles_{0}, dbg_replays_{0}, dbg_last_replays_{0}, dbg_defers_{0}, dbg_defer_since_{0}, dbg_defer_loops_{0};\n  uint32_t dbg_loops_{0}, dbg_disables_{0}, dbg_start_dropped_{0}, dbg_held_finish_{0};\n  int32_t dbg_over_max_{0}, dbg_over_max_total_{0}, dbg_wdiff_min_{0}, dbg_wdiff_max_{0};\n  uint32_t dbg_over_events_{0}, dbg_over_since_us_{0}, dbg_over_longest_us_{0}, dbg_over_episodes_{0};\n\n protected:\n",
    1,
)
H.write_text(s, encoding="utf-8")
s = C.read_text(encoding="utf-8")


def rep(old: str, new: str) -> None:
    global s  # noqa: PLW0603
    assert old in s, old[:70]
    s = s.replace(old, new, 1)


rep(
    '#include "sdkconfig.h"',
    '#include "sdkconfig.h"\n\nextern "C" volatile uint32_t uac_dbg_ring_len;\nextern "C" volatile uint32_t uac_dbg_parks;',
)
# loop runs / disables
rep(
    "void USBAudioSpeaker::loop() {\n",
    "void USBAudioSpeaker::loop() {\n  this->dbg_loops_++;\n",
)
rep(
    """  if (!this->finishing_ && !this->flush_tail_() && !settling) {
    this->disable_loop();""",
    """  if (!this->finishing_ && !this->flush_tail_() && !settling) {
    this->dbg_disables_++;
    this->disable_loop();""",
)
# deferred START (held behind a write; dropped if a stop() came meanwhile); anchors work for 068f07f and c5bcc48
rep(
    """      uint8_t pending = this->commands_;
""",
    """      if (this->dbg_defer_since_ == 0) {
        this->dbg_defer_since_ = millis() | 1;
        this->dbg_defers_++;
        this->dbg_defer_loops_ = 0;
      }
      this->dbg_defer_loops_++;
      if (commands & COMMAND_FINISH) this->dbg_held_finish_++;
      uint8_t pending = this->commands_;
""",
)
rep(
    """          // Not disabled, so loop() retries at its normal pace.
          return;
        }
      }
    } else {""",
    """          // Not disabled, so loop() retries at its normal pace.
          return;
        }
      }
      if (pending & COMMAND_STOP) {
        this->dbg_start_dropped_++;
        ESP_LOGW(TAG, "DBG held START dropped: stop() came after %" PRIu32 " ms", millis() - this->dbg_defer_since_);
        this->dbg_defer_since_ = 0;
      }
    } else {
      if (this->dbg_defer_since_ != 0) {
        ESP_LOGW(TAG, "DBG deferred START applied after %" PRIu32 " ms, %" PRIu32 " loops (finish in batch: %d)",
                 millis() - this->dbg_defer_since_, this->dbg_defer_loops_, (commands & COMMAND_FINISH) ? 1 : 0);
        this->dbg_defer_since_ = 0;
      }""",
)
# finish completions
fin_old = "    if (this->pad_remaining_ == 0) {\n      this->stop_();"
if fin_old in s:
    rep(
        fin_old,
        '    if (this->pad_remaining_ == 0) {\n      ESP_LOGW(TAG, "DBG finish completed -> STOPPED");\n      this->stop_();\n    } else {\n      ESP_LOGW(TAG, "DBG finish: padding a %" PRIu32 "-byte tail first", this->pad_remaining_);',
    )
else:
    rep(
        """  if (this->finishing_ && this->pad_remaining_ == 0 && !this->has_buffered_data_()) {
    this->stop_();""",
        """  if (this->finishing_ && this->pad_remaining_ == 0 && !this->has_buffered_data_()) {
    ESP_LOGW(TAG, "DBG finish completed -> STOPPED");
    this->stop_();""",
    )
rep(
    """  if (commands & COMMAND_FINISH) {
    if (this->state_ == speaker::STATE_RUNNING) {""",
    """  if (commands & COMMAND_FINISH) {
    ESP_LOGW(TAG, "DBG FINISH command seen in state %d", (int) this->state_);
    if (this->state_ == speaker::STATE_RUNNING) {""",
)
# settle replays
rep(
    """    if (ring < size) {
      break;
    }
    this->take_(""",
    """    if (ring < size) {
      break;
    }
    this->dbg_replays_++;
    this->dbg_last_replays_++;
    this->take_(""",
)
rep(
    """  portEXIT_CRITICAL(&this->taken_lock_);
  this->deliver_reports_();
  return false;""",
    """  portEXIT_CRITICAL(&this->taken_lock_);
  if (this->dbg_last_replays_ > 0) {
    this->dbg_settles_++;
    ESP_LOGW(TAG, "DBG settle replayed %" PRIu32 " takes; count now %" PRIu32 ", real fill %" PRIu32,
             this->dbg_last_replays_, (uint32_t) this->ring_bytes_, (uint32_t) uac_dbg_ring_len);
  } else {
    this->dbg_arms_++;
  }
  this->dbg_last_replays_ = 0;
  this->deliver_reports_();
  return false;""",
)

# takes while pending
anchor = (
    "  if (writer != nullptr && writer == xTaskGetCurrentTaskHandle() && this->pending_bytes_ != 0) {"
    if "&& this->pending_bytes_ != 0) {" in s
    else "  if (writer != nullptr && writer == xTaskGetCurrentTaskHandle()) {"
)
rep(
    anchor,
    """  if (writer != nullptr) {
    if (writer == xTaskGetCurrentTaskHandle()) {
      this->dbg_tp_own_++;
    } else {
      this->dbg_tp_drv_++;
    }
  }
"""
    + anchor,
)
rep(
    """  bool tail = ring < size && ring > padding_now;""",
    """  bool tail = ring < size && ring > padding_now;
  if (ring > this->dbg_ring_max_) this->dbg_ring_max_ = ring;
  if (ring >= size) {
    this->dbg_taken_++;
  } else {
    this->dbg_notaken_++;
  }""",
)
rep(
    """  portEXIT_CRITICAL(&this->taken_lock_);
  if (report || tail) {""",
    """  {
    const int32_t over = static_cast<int32_t>(this->ring_bytes_.load()) - static_cast<int32_t>(uac_dbg_ring_len);
    const uint32_t now32 = static_cast<uint32_t>(now_us);
    if (over > 0) {
      this->dbg_over_events_++;
      if (over > this->dbg_over_max_) this->dbg_over_max_ = over;
      if (over > this->dbg_over_max_total_) this->dbg_over_max_total_ = over;
      if (this->dbg_over_since_us_ == 0) {
        this->dbg_over_since_us_ = now32 | 1;
        this->dbg_over_episodes_++;
      }
    } else if (this->dbg_over_since_us_ != 0) {
      const uint32_t d = now32 - this->dbg_over_since_us_;
      if (d > this->dbg_over_longest_us_) this->dbg_over_longest_us_ = d;
      this->dbg_over_since_us_ = 0;
    }
  }
  portEXIT_CRITICAL(&this->taken_lock_);
  if (report || tail) {""",
)
rep(
    """  const esp_err_t err = this->parent_->write_speaker(data, length, timeout_ms);""",
    """  const esp_err_t err = this->parent_->write_speaker(data, length, timeout_ms);
  if (err == ESP_OK) {
    this->dbg_wok_++;
  } else if (err == ESP_ERR_TIMEOUT) {
    this->dbg_wtimeout_++;  // back-pressure or the driver gate held by a volume request; the caller retries
  } else {
    this->dbg_wfail_++;
  }""",
)
rep(
    """  } else {
    this->count_(length, false);
  }
  return err;""",
    """  } else {
    this->count_(length, false);
  }
  if (this->writer_task_ == nullptr) {
    const int32_t d = static_cast<int32_t>(this->ring_bytes_.load()) - static_cast<int32_t>(uac_dbg_ring_len);
    if (d < this->dbg_wdiff_min_) this->dbg_wdiff_min_ = d;
    if (d > this->dbg_wdiff_max_) this->dbg_wdiff_max_ = d;
  }
  return err;""",
)
rep(
    "}  // namespace esphome::usb_audio",
    """void USBAudioSpeaker::debug_dump() {
  const uint32_t open_us =
      this->dbg_over_since_us_ != 0 ? static_cast<uint32_t>(esp_timer_get_time()) - this->dbg_over_since_us_ : 0;
  ESP_LOGI(TAG,
           "DBG state=%d ring_bytes=%" PRIu32 " real=%" PRIu32 " ring_max=%" PRIu32 " buffer=%" PRIu32 " pending=%" PRIu32
           " padding=%" PRIu32 " taken=%" PRIu32 " notaken=%" PRIu32 " parks=%" PRIu32 " wr_ok=%" PRIu32 " wr_fail=%" PRIu32 " wr_timeout=%" PRIu32
           " over_max=%" PRId32 " over_max_total=%" PRId32 " over_events=%" PRIu32 " over_episodes=%" PRIu32
           " over_longest_us=%" PRIu32 " over_open_us=%" PRIu32,
           (int) this->state_, (uint32_t) this->ring_bytes_, (uint32_t) uac_dbg_ring_len, this->dbg_ring_max_,
           this->buffer_size_, (uint32_t) this->pending_bytes_, (uint32_t) this->ring_padding_, this->dbg_taken_,
           this->dbg_notaken_, (uint32_t) uac_dbg_parks, this->dbg_wok_, this->dbg_wfail_, this->dbg_wtimeout_, this->dbg_over_max_,
           this->dbg_over_max_total_, this->dbg_over_events_, this->dbg_over_episodes_, this->dbg_over_longest_us_, open_us);
  ESP_LOGI(TAG,
           "DBG2 writes_in_flight=%u takes_pending_own=%" PRIu32 " takes_pending_driver=%" PRIu32 " settle_idle_passes=%" PRIu32
           " settles=%" PRIu32 " replays=%" PRIu32 " held_finish=%" PRIu32 " start_dropped=%d start_defers=%" PRIu32 " loops=%" PRIu32
           " disables=%" PRIu32 " count_minus_real_after_write min=%" PRId32 " max=%" PRId32,
           (unsigned) this->writes_in_flight_, this->dbg_tp_own_, this->dbg_tp_drv_, this->dbg_arms_, this->dbg_settles_,
           this->dbg_replays_, this->dbg_held_finish_, (int) this->dbg_start_dropped_, this->dbg_defers_, this->dbg_loops_, this->dbg_disables_,
           this->dbg_wdiff_min_, this->dbg_wdiff_max_);
  this->dbg_wdiff_min_ = 0;
  this->dbg_wdiff_max_ = 0;
  this->dbg_ring_max_ = 0;
  this->dbg_over_max_ = 0;
}

}  // namespace esphome::usb_audio""",
)
C.write_text(s, encoding="utf-8")
