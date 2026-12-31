#include "nextion.h"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstring>
#include <new>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include "esphome/core/string_ref.h"
#include "esphome/core/util.h"

namespace esphome::nextion {

ESPHOME_LOG_TAG(TAG, "nextion");

// A user entity may be named sleep_wake too; only the internal NO_RESULT command clears the sleeping flag
static bool is_sleep_wake_command(const NextionComponentBase *component) {
  return component->get_queue_type() == NextionQueueType::NO_RESULT && component->get_variable_name() == "sleep_wake";
}

// The display answers a raw "get" with a value instead of 0x01. Its queue entry is named RAW_GET_NAME so that
// value removes it. An entity with this variable name would clash when it writes its state; none is expected.
static constexpr const char *RAW_GET_NAME = "raw_get";

static bool is_raw_get_command(const NextionComponentBase *component) {
  return component->get_queue_type() == NextionQueueType::NO_RESULT && component->get_variable_name() == RAW_GET_NAME;
}

static const char *raw_command_name(const char *command, const char *name) {
  return ESPHOME_strncmp_P(command, ESPHOME_PSTR("get "), 4) == 0 ? RAW_GET_NAME : name;
}

// Nextion command terminator: three consecutive 0xFF bytes (per Nextion Instruction Set v1.1).
static constexpr uint8_t COMMAND_DELIMITER[3] = {0xFF, 0xFF, 0xFF};
static constexpr size_t DELIMITER_SIZE = sizeof(COMMAND_DELIMITER);

#ifdef USE_NEXTION_WAVEFORM
#ifdef USE_NEXTION_COMMAND_SPACING
// The most values one addt announces, and so the size of the filler for a lost 0xFE. A sensor with more values keeps
// its entry, and the rest go out in later addt blocks, one per turn.
static constexpr size_t MAX_ADDT_VALUES = 32;
#else
// The most values one addt can announce
static constexpr size_t MAX_ADDT_VALUES = 255;
#endif  // USE_NEXTION_COMMAND_SPACING
#endif  // USE_NEXTION_WAVEFORM

#ifdef USE_NEXTION_COMMAND_SPACING
// Sending pauses at this many unanswered commands, so that a page build does not overflow the display's 1 KB buffer
static constexpr size_t MAX_UNANSWERED_COMMANDS = 16;
// A sent command still unanswered this long after it went out is taken as lost and dropped with the older ones
static constexpr uint32_t MAX_COMMAND_ANSWER_WAIT_MS = 1000;
#ifdef USE_NEXTION_WAVEFORM
// The 0xFE of an addt is taken as lost this long after the addt went out, whatever else the display sent: a page build
// can keep it busy for seconds, and a command sent after the entry was removed would end up in the waveform.
// Commands held behind the addt age meanwhile, so a max_queue_age under about 5.1 s can drop them.
static constexpr uint32_t MAX_ADDT_WAIT_MS = 5000;
// The next addt waits this long at most for the 0xFD after the values
static constexpr uint32_t MAX_TRANSFER_DONE_WAIT_MS = 1000;
// After the filler for a lost 0xFE, nothing else goes out for this long plus its wire time, so an error that comes
// meanwhile answers the filler
static constexpr uint32_t FILLER_REPLY_WAIT_MS = 100;
// Longer than one loop pass, so a message that was still arriving when the wait ended is complete
static constexpr uint32_t FILLER_REST_SETTLE_MS = 20;
#endif  // USE_NEXTION_WAVEFORM
#ifdef USE_NEXTION_RX_QUIET_WAIT
// The ESP8266 software UART cannot receive while it sends; a command waits this long after the last byte received
static constexpr uint32_t RX_QUIET_MS = 5;
#endif  // USE_NEXTION_RX_QUIET_WAIT
#endif  // USE_NEXTION_COMMAND_SPACING

void Nextion::setup() {
  this->is_setup_ = false;
  this->connection_state_.ignore_is_setup_ = true;

  // Wake up the nextion and ensure clean communication state
  this->send_command_("sleep=0");  // Exit sleep mode if sleeping
  this->send_command_("bkcmd=0");  // Disable return data during init sequence

  // Reset device for clean state - critical for reliable communication
  this->send_command_("rest");

  this->connection_state_.ignore_is_setup_ = false;
}

bool Nextion::send_command_(const std::string &command) {
  if (!this->connection_state_.ignore_is_setup_ && !this->is_setup()) {
    return false;
  }

#ifdef USE_NEXTION_COMMAND_SPACING
  const uint32_t now = App.get_loop_component_start_time();
  if (!this->connection_state_.ignore_is_setup_ && this->hold_for_pacer_(now)) {
    ESP_LOGN(TAG, "Command spacing: delaying '%s'", command.c_str());
    return false;
  }
#endif  // USE_NEXTION_COMMAND_SPACING

  this->write_command_(command.c_str());

#ifdef USE_NEXTION_COMMAND_SPACING
  // Mark sent immediately after writing to UART. The pacer enforces inter-command
  // spacing from the transmit side. Marking on ACK (0x01) would leave last_command_time_
  // at zero indefinitely, making remaining() always return 0 and spacing a no-op.
  // ignore_is_setup_ commands (setup/init sequence) bypass spacing intentionally.
  if (!this->connection_state_.ignore_is_setup_) {
    this->command_pacer_.mark_sent(now);
  } else if (this->spacing_enabled_()) {
    // The spacing of the next command counts from when these bytes are out: a burst can outlast it
    this->command_pacer_.add_wire_time(now, this->parent_->wire_time_us(command.size() + DELIMITER_SIZE));
  }
#endif  // USE_NEXTION_COMMAND_SPACING

  return true;
}

void Nextion::write_command_(const char *command) {
  ESP_LOGN(TAG, "cmd: %s", command);
  this->write_str(command);
  this->write_array(COMMAND_DELIMITER, DELIMITER_SIZE);
}

bool Nextion::check_connect_() {
  if (this->connection_state_.is_connected_)
    return true;

#ifdef USE_NEXTION_CONFIG_SKIP_CONNECTION_HANDSHAKE
  ESP_LOGW(TAG, "Connected (no handshake)");     // Log the connection status without handshake
  this->connection_state_.is_connected_ = true;  // Set the connection status to true
  return true;                                   // Return true indicating the connection is set
#else                                            // USE_NEXTION_CONFIG_SKIP_CONNECTION_HANDSHAKE
  if (this->comok_sent_ == 0) {
    this->reset_(false);

    this->connection_state_.ignore_is_setup_ = true;
    this->send_command_("boguscommand=0");  // bogus command. needed sometimes after updating
#ifdef USE_NEXTION_CONFIG_EXIT_REPARSE_ON_START
    this->send_command_("DRAKJHSUYDGBNCJHGJKSHBDN");
#endif  // USE_NEXTION_CONFIG_EXIT_REPARSE_ON_START
    this->send_command_("connect");

    this->comok_sent_ = App.get_loop_component_start_time();
    this->connection_state_.ignore_is_setup_ = false;

    return false;
  }

  if (App.get_loop_component_start_time() - this->comok_sent_ <= 500)  // Wait 500 ms
    return false;

  std::string response;

  this->recv_ret_string_(response, 0, false);
  if (!response.empty() && response[0] == 0x1A) {
    // Swallow invalid variable name responses that may be caused by the above commands
    ESP_LOGV(TAG, "0x1A error ignored (setup)");
    return false;
  }
  if (response.empty() || response.find("comok") == std::string::npos) {
#ifdef NEXTION_PROTOCOL_LOG
    ESP_LOGN(TAG, "Bad connect: %s", response.c_str());
    for (size_t i = 0; i < response.length(); i++) {
      ESP_LOGN(TAG, "resp: %s %d %d %c", response.c_str(), i, response[i], response[i]);
    }
#endif  // NEXTION_PROTOCOL_LOG

    ESP_LOGW(TAG, "Not connected");
    this->comok_sent_ = 0;
    return false;
  }

  this->connection_state_.ignore_is_setup_ = true;
  ESP_LOGI(TAG, "Connected");
  this->connection_state_.is_connected_ = true;

  ESP_LOGN(TAG, "connect: %s", response.c_str());

  // Parse comok response fields directly
  // Format: comok <touch>,<reserved>,<model>,<fw>,<mcu_code>,<serial>,<flash>
  size_t field_count = 0;
  size_t start = 0;
  size_t end = 0;
  auto copy_field = [&](char *dst, size_t cap) {
    size_t len = (end == std::string::npos ? response.size() : end) - start;
    size_t n = len < cap ? len : cap;
    std::memcpy(dst, response.data() + start, n);
    dst[n] = '\0';
  };
  while ((start = response.find_first_not_of(',', end)) != std::string::npos) {
    end = response.find(',', start);
    switch (field_count) {
      case 2:
        copy_field(this->device_model_, this->NEXTION_MODEL_MAX);
        break;
      case 3:
        copy_field(this->firmware_version_, this->NEXTION_FW_MAX);
        break;
      case 5:
        copy_field(this->serial_number_, this->NEXTION_SERIAL_MAX);
        break;
      case 6:
        this->flash_size_ = static_cast<uint32_t>(std::strtoul(response.data() + start, nullptr, 10));
        break;
      default:
        break;
    }
    ++field_count;
  }

  this->is_detected_ = (field_count == 7);
  if (this->is_detected_) {
    ESP_LOGN(TAG, "Connect info: %zu fields", field_count);
  } else {
    ESP_LOGE(TAG, "Bad connect value: '%s'", response.c_str());
  }

  this->connection_state_.ignore_is_setup_ = false;
  this->dump_config();
  return true;
#endif  // USE_NEXTION_CONFIG_SKIP_CONNECTION_HANDSHAKE
}

// NO_RESULT components are owned by their entry; every other component is a user entity. Entry and
// component storage comes from RAMAllocator, so delete is not valid for either.
void Nextion::release_queue_entry_(NextionQueue *nb) {
  if (nb->component != nullptr && nb->component->get_queue_type() == NextionQueueType::NO_RESULT) {
    nb->component->~NextionComponentBase();
    RAMAllocator<NextionComponentBase>().deallocate(nb->component, 1);
  }
  nb->~NextionQueue();
  RAMAllocator<NextionQueue>().deallocate(nb, 1);
}

#ifdef USE_NEXTION_WAVEFORM
void Nextion::pop_waveform_entry_() {
  this->release_queue_entry_(this->waveform_queue_.front());
  this->waveform_queue_.pop();
}

void Nextion::clear_waveform_queue_() {
  for (auto *entry : this->waveform_queue_)
    this->release_queue_entry_(entry);
  this->waveform_queue_.clear();
  // Nor will the filler's error come for what was sent before
  this->connection_state_.waveform_filler_pending_ = false;
#ifdef USE_NEXTION_COMMAND_SPACING
  // Nor will a 0xFD come for values sent before
  this->connection_state_.waveform_done_pending_ = false;
#endif  // USE_NEXTION_COMMAND_SPACING
}

void Nextion::drop_waveform_entry_() {
  NextionComponentBase *component = this->waveform_queue_.front()->component;
  ESP_LOGN(TAG, "Remove waveform ID %d/ch %d", component->get_component_id(), component->get_wave_channel_id());
  this->pop_waveform_entry_();
}
#endif  // USE_NEXTION_WAVEFORM

void Nextion::reset_(bool reset_nextion) {
  this->discard_available();
  for (auto *entry : this->nextion_queue_) {
    this->release_queue_entry_(entry);
  }
  this->nextion_queue_.clear();
#ifdef USE_NEXTION_WAVEFORM
  this->clear_waveform_queue_();
#endif  // USE_NEXTION_WAVEFORM
}

void Nextion::dump_config() {
  ESP_LOGCONFIG(TAG, "Nextion:");

#ifdef USE_NEXTION_CONFIG_SKIP_CONNECTION_HANDSHAKE
  ESP_LOGCONFIG(TAG, "  Skip handshake: YES");
#else  // USE_NEXTION_CONFIG_SKIP_CONNECTION_HANDSHAKE
  if (this->is_setup()) {
    ESP_LOGCONFIG(TAG,
                  "  Device Model: %s\n"
                  "  FW Version: %s\n"
                  "  Serial Number: %s\n"
                  "  Flash Size: %" PRIu32 " bytes",
                  this->device_model_, this->firmware_version_, this->serial_number_, this->flash_size_);
  } else {
    ESP_LOGCONFIG(TAG, "  Device info: not yet detected");
  }
  ESP_LOGCONFIG(TAG,
#ifdef USE_NEXTION_CONFIG_EXIT_REPARSE_ON_START
                "  Exit reparse: YES\n"
#endif  // USE_NEXTION_CONFIG_EXIT_REPARSE_ON_START
                "  Max queue age: %u ms\n"
                "  Startup override: %u ms\n"
                "  Wake On Touch: %s\n"
                "  Touch Timeout: %" PRIu16,
                this->max_q_age_ms_, this->startup_override_ms_, YESNO(this->connection_state_.auto_wake_on_touch_),
                this->touch_sleep_timeout_);
#endif  // USE_NEXTION_CONFIG_SKIP_CONNECTION_HANDSHAKE

#ifdef USE_NEXTION_MAX_COMMANDS_PER_LOOP
  ESP_LOGCONFIG(TAG, "  Max commands per loop: %u", this->max_commands_per_loop_);
#endif  // USE_NEXTION_MAX_COMMANDS_PER_LOOP

  if (this->wake_up_page_ != 255) {
    ESP_LOGCONFIG(TAG, "  Wake Up Page: %u", this->wake_up_page_);
  }

#ifdef USE_NEXTION_CONF_START_UP_PAGE
  if (this->start_up_page_ != 255) {
    ESP_LOGCONFIG(TAG, "  Start Up Page: %u", this->start_up_page_);
  }
#endif  // USE_NEXTION_CONF_START_UP_PAGE

#ifdef USE_NEXTION_COMMAND_SPACING
  ESP_LOGCONFIG(TAG, "  Cmd spacing: %u ms", this->command_pacer_.get_spacing());
#endif  // USE_NEXTION_COMMAND_SPACING

#ifdef USE_NEXTION_MAX_QUEUE_SIZE
  ESP_LOGCONFIG(TAG, "  Max queue size: %zu", this->max_queue_size_);
#endif
#ifdef USE_NEXTION_TFT_UPLOAD
  ESP_LOGCONFIG(TAG,
                "  TFT URL: %s\n"
                "  TFT upload HTTP timeout: %" PRIu16 "ms\n"
                "  TFT upload HTTP retries: %u",
                this->tft_url_.c_str(), this->tft_upload_http_timeout_, this->tft_upload_http_retries_);
#ifdef USE_ESP32
  if (this->tft_upload_watchdog_timeout_ > 0) {
    ESP_LOGCONFIG(TAG, "  TFT upload WDT timeout: %" PRIu32 "ms", this->tft_upload_watchdog_timeout_);
  }
#endif  // USE_ESP32
#endif  // USE_NEXTION_TFT_UPLOAD
}

void Nextion::update() {
  if (!this->is_setup()) {
    return;
  }
  if (this->writer_.has_value()) {
    (*this->writer_)(*this);
  }
}

void Nextion::update_all_components() {
  if ((!this->is_setup() && !this->connection_state_.ignore_is_setup_) || this->is_sleeping())
    return;

  for (auto *binarysensortype : this->binarysensortype_) {
    binarysensortype->update_component();
  }
  for (auto *sensortype : this->sensortype_) {
    sensortype->update_component();
  }
  for (auto *switchtype : this->switchtype_) {
    switchtype->update_component();
  }
  for (auto *textsensortype : this->textsensortype_) {
    textsensortype->update_component();
  }
}

bool Nextion::send_command(const char *command) {
  if ((!this->is_setup() && !this->connection_state_.ignore_is_setup_) || this->is_sleeping())
    return false;

  this->add_no_result_to_queue_with_command_(raw_command_name(command, "command"), command);
  return true;
}

bool Nextion::send_command_printf(const char *format, ...) {
  if ((!this->is_setup() && !this->connection_state_.ignore_is_setup_) || this->is_sleeping())
    return false;

  char buffer[256];
  va_list arg;
  va_start(arg, format);
  int ret = vsnprintf(buffer, sizeof(buffer), format, arg);
  va_end(arg);
  if (ret <= 0) {
    ESP_LOGW(TAG, "Bad cmd format: '%s'", format);
    return false;
  }

  this->add_no_result_to_queue_with_command_(raw_command_name(buffer, "command_printf"), buffer);
  return true;
}

#ifdef NEXTION_PROTOCOL_LOG
void Nextion::print_queue_members_() {
  ESP_LOGN(TAG, "print_queue_members_ (top 10) size %zu", this->nextion_queue_.size());
  ESP_LOGN(TAG, "*******************************************");
  int count = 0;
  for (auto *i : this->nextion_queue_) {
    if (count++ == 10)
      break;

    if (i == nullptr) {
      ESP_LOGN(TAG, "Queue null");
    } else {
      ESP_LOGN(TAG, "Queue type: %d:%s, name: %s", i->component->get_queue_type(),
               LOG_STR_ARG(i->component->get_queue_type_string()), i->component->get_variable_name().c_str());
    }
  }
  ESP_LOGN(TAG, "*******************************************");
}
#endif

void Nextion::send_setup_commands_() {
  this->connection_state_.ignore_is_setup_ = true;
  this->connection_state_.sent_setup_commands_ = true;
  // Always, returns 0x00 to 0x23 result of serial command. The display answers it too.
  this->add_no_result_to_queue_with_command_("bkcmd", "bkcmd=3");

  if (this->brightness_.has_value()) {
    this->set_backlight_brightness(this->brightness_.value());
  }

#ifdef USE_NEXTION_CONF_START_UP_PAGE
  // Check if a startup page has been set and send the command
  if (this->start_up_page_ != 255) {
    this->goto_page(this->start_up_page_);
  }
#endif  // USE_NEXTION_CONF_START_UP_PAGE

  if (this->wake_up_page_ != 255) {
    this->set_wake_up_page(this->wake_up_page_);
  }

  if (this->touch_sleep_timeout_ != 0) {
    this->set_touch_sleep_timeout(this->touch_sleep_timeout_);
  }

  this->set_auto_wake_on_touch(this->connection_state_.auto_wake_on_touch_);

  this->connection_state_.ignore_is_setup_ = false;
}

void Nextion::handle_display_restart_() {
  // It starts awake, and it will not answer the commands sent before
  const bool was_sleeping = this->is_sleeping_;
  this->is_sleeping_ = false;
  // Commands that still wait go out after the setup commands, on the start page. Their age starts again.
  const uint32_t now = App.get_loop_component_start_time();
  size_t dropped = 0;
  this->nextion_queue_.remove_if([this, now, &dropped](NextionQueue *nb) {
    // Except sleep=1: is_sleeping_ is cleared here, and sending it later would not set it again
    if (!nb->pending_command.empty() && nb->pending_command != "sleep=1") {
      nb->queue_time = now;
      return false;
    }
    this->release_queue_entry_(nb);
    dropped++;
    return true;
  });
  std::list<NextionQueue *> waiting;
  waiting.swap(this->nextion_queue_);
  ESP_LOGW(TAG, "Display restarted, %zu queued commands dropped", dropped);
#ifdef USE_NEXTION_WAVEFORM
  // Nor will it send 0xFE for an addt. The values stay in the sensors' buffers and go out with their next update.
  this->clear_waveform_queue_();
#endif  // USE_NEXTION_WAVEFORM
  // The display can have received part of a command while it started. End it, or bkcmd=3 becomes part of it.
  this->write_command_("");
  this->send_setup_commands_();
  this->nextion_queue_.splice(this->nextion_queue_.end(), waiting);

  if (was_sleeping)
    this->woke_up_();
}

void Nextion::woke_up_() {
  this->is_sleeping_ = false;
  this->wake_callback_.call();
  // Values that changed while it slept go out now
  this->all_components_send_state_(false);
}

void Nextion::read_answers_and_purge_() {
  this->process_serial_();             // Receive serial data
  this->process_nextion_commands_();   // Process nextion return commands
  this->purge_stale_queue_entries_();  // Drop expired entries even when the display sends no data
}

void Nextion::loop() {
  if (!this->check_connect_() || this->connection_state_.is_updating_)
    return;

  if (this->connection_state_.nextion_reports_is_setup_ && !this->connection_state_.sent_setup_commands_)
    this->send_setup_commands_();

  this->read_answers_and_purge_();

  if (!this->connection_state_.nextion_reports_is_setup_) {
    if (this->started_ms_ == 0)
      this->started_ms_ = App.get_loop_component_start_time();

    if (this->startup_override_ms_ > 0 &&
        App.get_loop_component_start_time() - this->started_ms_ > this->startup_override_ms_) {
      ESP_LOGV(TAG, "Manual ready set");
      this->connection_state_.nextion_reports_is_setup_ = true;
    }
  }

#ifdef USE_NEXTION_COMMAND_SPACING
  this->process_pending_in_queue_();
#endif  // USE_NEXTION_COMMAND_SPACING
}

#ifdef USE_NEXTION_COMMAND_SPACING
void Nextion::process_pending_in_queue_() {
  if (this->spacing_enabled_() && this->is_front_answer_lost_(App.get_loop_component_start_time())) {
    // An answer the display already sent may still wait unread; loop() reads and handles it first. Until then the lost
    // ones stay, and a late answer to them would go to the next command sent.
    if (this->has_unhandled_answers_())
      return;
    this->drop_lost_commands_();
  }

#ifdef USE_NEXTION_WAVEFORM
  if (this->must_wait_for_waveform_())
    return;
#endif  // USE_NEXTION_WAVEFORM

#ifdef USE_NEXTION_MAX_COMMANDS_PER_LOOP
  size_t commands_sent = 0;
#endif  // USE_NEXTION_MAX_COMMANDS_PER_LOOP

  size_t unanswered = 0;
  for (auto *item : this->nextion_queue_) {
    if (item == nullptr || item->pending_command.empty()) {
      unanswered++;
      continue;  // Already sent, waiting for ACK — skip, don't stop
    }

#ifdef USE_NEXTION_MAX_COMMANDS_PER_LOOP
    // With a spacing above 0 the pacer already holds back every command after the first of a pass
    if (!this->spacing_enabled_() && ++commands_sent > this->max_commands_per_loop_) {
      ESP_LOGV(TAG, "Pending cmds: loop limit reached, deferring");
      break;
    }
#endif  // USE_NEXTION_MAX_COMMANDS_PER_LOOP

    // No wake-up: loop() calls this on each pass, so an answer or the drop of lost ones lets the next one out
    if (this->spacing_enabled_() && unanswered >= MAX_UNANSWERED_COMMANDS) {
      break;
    }

    if (!this->send_command_(item->pending_command)) {
      break;  // Spacing not elapsed, so a wake-up is planned, or not set up: stop
    }
    // From now on its age counts toward MAX_COMMAND_ANSWER_WAIT_MS and max_queue_age
    item->queue_time = App.get_loop_component_start_time();
    item->pending_command.clear();
    unanswered++;
    ESP_LOGVV(TAG, "Pending cmd sent: %s", item->component->get_variable_name().c_str());
  }

#ifdef USE_NEXTION_WAVEFORM
  this->check_pending_waveform_();
#endif  // USE_NEXTION_WAVEFORM
}

#ifdef USE_NEXTION_WAVEFORM
bool Nextion::must_wait_for_waveform_() {
  const uint32_t now = App.get_loop_component_start_time();
  if (this->connection_state_.waveform_filler_pending_) {
    const uint32_t wait_ms =
        FILLER_REPLY_WAIT_MS + this->parent_->wire_time_us(this->addt_count_ + DELIMITER_SIZE) / 1000;
    // bytes without an end get one more loop pass: a message still arriving (a touch) completes and is handled
    const uint32_t elapsed = now - this->values_sent_time_;
    if (elapsed < wait_ms || this->has_unhandled_answers_() ||
        (!this->command_data_.empty() && elapsed < wait_ms + FILLER_REST_SETTLE_MS))
      return true;
    this->connection_state_.waveform_filler_pending_ = false;
    // a reply damaged while the filler went out leaves bytes that never end, which would come before the next answer
    this->command_data_.clear();
  }

  if (!this->is_addt_sent_())
    return false;

  // The addt can wait in the display's buffer behind commands it is still answering. With a spacing above 0, the
  // commands sent before it get their MAX_COMMAND_ANSWER_WAIT_MS, and nothing went out after it.
  if (this->spacing_enabled_() && this->front_is_sent_())
    return true;
  NextionQueue *nb = this->waveform_queue_.front();
  if (now - nb->queue_time < MAX_ADDT_WAIT_MS || this->has_unhandled_answers_())
    return true;

  // Sent again, the addt could meet a late 0xFE. The values stay in the sensor's buffer for its next update.
  NextionComponentBase *component = nb->component;
  ESP_LOGW(TAG, "No 0xFE after %" PRIu32 " ms for waveform ID %d/ch %d", MAX_ADDT_WAIT_MS,
           component->get_component_id(), component->get_wave_channel_id());
  // A display that still waits for the values would take the next commands as values. The filler finishes them, and
  // draws the oldest waiting value again; a display that was not waiting answers it as a broken command. Never 0xFF,
  // which a display that was not waiting would take as many empty commands, each with its own error.
  const auto &waiting = component->get_wave_buffer();
  const uint8_t fill = waiting.empty() ? 0 : std::min<uint8_t>(waiting[0], 0xFE);
  std::array<uint8_t, MAX_ADDT_VALUES + DELIMITER_SIZE> filler;
  std::fill_n(filler.begin(), this->addt_count_, fill);
  std::memcpy(filler.data() + this->addt_count_, COMMAND_DELIMITER, DELIMITER_SIZE);
  this->write_array(filler.data(), this->addt_count_ + DELIMITER_SIZE);
  this->command_pacer_.mark_sent(now);
  this->values_sent_time_ = now;
  this->connection_state_.waveform_done_pending_ = true;
  this->connection_state_.waveform_filler_pending_ = true;
  this->drop_waveform_entry_();
  return true;
}
#endif  // USE_NEXTION_WAVEFORM

bool Nextion::must_hold_new_command_() const {
  // Sending now would overtake commands that are still waiting or end up in a waveform; with a spacing above 0, it
  // also waits behind MAX_UNANSWERED_COMMANDS queued commands, or until the lost commands ahead of it are dropped, so
  // their late answers cannot go to it
  return this->must_queue_commands_() || this->unanswered_limit_reached_() ||
         (this->spacing_enabled_() && this->is_front_answer_lost_(App.get_loop_component_start_time()));
}

bool Nextion::has_unhandled_answers_() {
  return this->available() > 0 || this->command_data_.find(reinterpret_cast<const char *>(COMMAND_DELIMITER), 0,
                                                           DELIMITER_SIZE) != std::string::npos;
}

bool Nextion::is_front_answer_lost_(uint32_t now) const {
  return this->front_is_sent_() && now - this->nextion_queue_.front()->queue_time >= MAX_COMMAND_ANSWER_WAIT_MS;
}

void Nextion::drop_lost_commands_() {
  // Entries go out in queue order, so the ones that reached the age are at the front. Answers come in order too, so
  // an entry is dropped with every older one, whether or not other answers came in between.
  const uint32_t now = App.get_loop_component_start_time();
  size_t dropped = 0;
  size_t unanswered_setup = 0;
  while (this->is_front_answer_lost_(now)) {
    auto it = this->nextion_queue_.begin();
    unanswered_setup += this->drop_queue_entry_(it);
    dropped++;
  }
  if (dropped > unanswered_setup) {
    ESP_LOGW(TAG, "No answer after 1 s, dropped %zu commands", dropped - unanswered_setup);
  }
  this->finish_setup_after_lost_(unanswered_setup);
}

bool Nextion::hold_for_pacer_(uint32_t now) {
  // The next loop pass can be up to loop_interval away; a timeout sends the command once the spacing has elapsed
  const uint32_t wait_ms = this->pacer_wait_ms_(now);
  if (wait_ms == 0)
    return false;
  this->plan_pacer_wake_(wait_ms);
  return true;
}

uint32_t Nextion::pacer_wait_ms_(uint32_t now) {
  uint32_t wait_ms = this->command_pacer_.remaining(now);
#ifdef USE_NEXTION_RX_QUIET_WAIT
  // Only with this display's spacing above 0: another display can enable the feature
  if (this->spacing_enabled_())
    wait_ms = std::max(wait_ms, this->rx_quiet_wait_ms_());
#endif  // USE_NEXTION_RX_QUIET_WAIT
  return wait_ms;
}

bool Nextion::unanswered_limit_reached_() const {
  return this->spacing_enabled_() && this->nextion_queue_.size() >= MAX_UNANSWERED_COMMANDS;
}

#ifdef USE_NEXTION_RX_QUIET_WAIT
uint32_t Nextion::rx_quiet_wait_ms_() {
  const uint32_t now = App.get_loop_component_start_time();
  // A byte not read yet came in after the last read
  if (this->available() > 0)
    this->last_rx_ms_ = now;
  const uint32_t quiet_ms = now - this->last_rx_ms_;
  return quiet_ms >= RX_QUIET_MS ? 0 : RX_QUIET_MS - quiet_ms;
}
#endif  // USE_NEXTION_RX_QUIET_WAIT

void Nextion::plan_pacer_wake_(uint32_t wait_ms) {
  // A wake-up that is already planned is never late, because the time the next command may go out only moves
  // later; if it comes early, it plans again. A flag instead of a named timeout: replacing that timeout on every held
  // send would queue a new scheduler item each loop pass.
  if (this->command_pacer_.is_wake_planned()) {
    return;
  }
  this->command_pacer_.set_wake_planned(true);
  this->set_timeout(wait_ms, [this]() {
    this->command_pacer_.set_wake_planned(false);
    // As in loop(), a TFT upload has the UART for itself. A wake-up is only planned once the display is connected.
    if (this->connection_state_.is_updating_)
      return;
    // As loop() does: answers that came meanwhile and expired entries are handled before anything is sent
    this->read_answers_and_purge_();
    this->process_pending_in_queue_();
  });
}
#endif  // USE_NEXTION_COMMAND_SPACING

bool Nextion::remove_from_q_(bool report_empty) {
  if (this->nextion_queue_.empty()) {
    if (report_empty) {
      ESP_LOGE(TAG, "Queue empty");
    }
    return false;
  }

  NextionQueue *nb = this->nextion_queue_.front();
  if (!nb || !nb->component) {
    ESP_LOGE(TAG, "Invalid queue");
    if (nb != nullptr) {
      this->release_queue_entry_(nb);
    }
    this->nextion_queue_.pop_front();
    return false;
  }
  NextionComponentBase *component = nb->component;

#ifdef USE_NEXTION_COMMAND_SPACING
  if (!nb->pending_command.empty()) {
    // Not sent yet, so this response cannot belong to it. Dropping the
    // response leaves the command queued instead of losing it.
    ESP_LOGW(TAG, "Response for unsent cmd '%s' (queue %zu), ignoring", component->get_variable_name().c_str(),
             this->nextion_queue_.size());
    return false;
  }
#endif  // USE_NEXTION_COMMAND_SPACING

  ESP_LOGN(TAG, "Removed: %s", component->get_variable_name().c_str());
  this->erase_queue_entry_(this->nextion_queue_.begin());
  return true;
}

Nextion::QueueIterator Nextion::erase_queue_entry_(QueueIterator it) {
  NextionQueue *nb = *it;
  if (is_sleep_wake_command(nb->component))
    this->is_sleeping_ = false;
  this->release_queue_entry_(nb);
  return this->nextion_queue_.erase(it);
}

bool Nextion::drop_queue_entry_(QueueIterator &it) {
  const NextionComponentBase *component = (*it)->component;
  ESP_LOGV(TAG, "Remove '%s':'%s'", LOG_STR_ARG(component->get_queue_type_string()),
           component->get_variable_name().c_str());
  const bool setup_command = component->is_setup_command();
  it = this->erase_queue_entry_(it);
  return setup_command;
}

void Nextion::deliver_queue_response_(const LogString *response_name, const NextionQueueResponse &resp) {
  auto it = this->nextion_queue_.begin();
  while (it != this->nextion_queue_.end()) {
    NextionQueue *nb = *it;
    if (nb == nullptr || nb->component == nullptr) {
      ESP_LOGE(TAG, "Invalid queue entry");
      if (nb != nullptr) {
        this->release_queue_entry_(nb);
      }
      it = this->nextion_queue_.erase(it);
      continue;
    }
    NextionComponentBase *component = nb->component;
    NextionQueueType qtype = component->get_queue_type();
    const bool raw_get = is_raw_get_command(component);

    if (!nb->pending_command.empty()) {
      ESP_LOGV(TAG, "%s: skipping unsent '%s'", LOG_STR_ARG(response_name), component->get_variable_name().c_str());
      ++it;
      continue;
    }

    if (qtype == NextionQueueType::NO_RESULT && !raw_get) {
      // Leave in queue -- its 0x01 ACK will remove it via remove_from_q_().
      ESP_LOGV(TAG, "%s: skipping NO_RESULT '%s'", LOG_STR_ARG(response_name), component->get_variable_name().c_str());
      ++it;
      continue;
    }

    // The display answers queries in order, so the response belongs to this query even when the type does
    // not match. Consume only this entry and never hand the value to a later query.
    if (raw_get) {
      // A raw "get" from send_command() has no entity to update
      ESP_LOGV(TAG, "%s for raw get dropped", LOG_STR_ARG(response_name));
    } else if (!resp.is_string && (qtype == NextionQueueType::SENSOR || qtype == NextionQueueType::BINARY_SENSOR ||
                                   qtype == NextionQueueType::SWITCH)) {
      ESP_LOGN(TAG, "Numeric: %s type %d:%s val %d", component->get_variable_name().c_str(), qtype,
               LOG_STR_ARG(component->get_queue_type_string()), resp.int_value);
      component->set_state_from_int(resp.int_value, true, false);
    } else if (resp.is_string && qtype == NextionQueueType::TEXT_SENSOR) {
      ESP_LOGN(TAG, "String resp: '%s' id: %s type: %s", resp.str_value->c_str(),
               component->get_variable_name().c_str(), LOG_STR_ARG(component->get_queue_type_string()));
      component->set_state_from_string(*resp.str_value, true, false);
    } else {
      ESP_LOGE(TAG, "%s but '%s' invalid type %d", LOG_STR_ARG(response_name), component->get_variable_name().c_str(),
               qtype);
    }

    this->release_queue_entry_(nb);
    this->nextion_queue_.erase(it);
    return;
  }
  ESP_LOGE(TAG, "%s but no sent query in queue", LOG_STR_ARG(response_name));
}

void Nextion::set_numeric_return_(int value) {
  NextionQueueResponse resp{};
  resp.is_string = false;
  resp.int_value = value;
  this->deliver_queue_response_(LOG_STR("Numeric return"), resp);
}

void Nextion::set_string_return_(const std::string &value) {
  NextionQueueResponse resp{};
  resp.is_string = true;
  resp.str_value = &value;
  this->deliver_queue_response_(LOG_STR("String return"), resp);
}

void Nextion::process_serial_() {
  this->read_available_chunks([this](const uint8_t *data, size_t len) {
    this->command_data_.append(reinterpret_cast<const char *>(data), len);
#ifdef USE_NEXTION_RX_QUIET_WAIT
    this->last_rx_ms_ = App.get_loop_component_start_time();
#endif  // USE_NEXTION_RX_QUIET_WAIT
  });
}

// The display sends 0x00 0x00 0x00 when it starts. Switching its power can put other bytes on the line before them, so
// only the end of the message counts. An 0x88 alone does not show a start, because some pages send it when they open.
static bool is_startup_message(const char *message, size_t length) {
  // A 0xFF in front is the end of a message that was read in two parts, for example of a negative value
  while (length > 0 && *message == '\xFF') {
    message++;
    length--;
  }
  if (length < 3)
    return false;
  // Touch events, values and custom components carry data that can end the same way
  const uint8_t event = message[0];
  if ((event >= 0x65 && event <= 0x71) || (event >= 0x90 && event <= 0x93))
    return false;
  return message[length - 3] == 0 && message[length - 2] == 0 && message[length - 1] == 0;
}

// nextion.tech/instruction-set/
void Nextion::process_nextion_commands_() {
  if (this->command_data_.empty()) {
    return;
  }

#ifdef USE_NEXTION_MAX_COMMANDS_PER_LOOP
  size_t commands_processed = 0;
#endif  // USE_NEXTION_MAX_COMMANDS_PER_LOOP

  size_t to_process_length = 0;
  std::string to_process;

  ESP_LOGN(TAG, "command_data_ %s len %d", this->command_data_.c_str(), this->command_data_.length());
#ifdef NEXTION_PROTOCOL_LOG
  this->print_queue_members_();
#endif
  while ((to_process_length = this->command_data_.find(reinterpret_cast<const char *>(COMMAND_DELIMITER), 0,
                                                       DELIMITER_SIZE)) != std::string::npos) {
#ifdef USE_NEXTION_MAX_COMMANDS_PER_LOOP
    if (++commands_processed > this->max_commands_per_loop_) {
      ESP_LOGV(TAG, "Command limit reached, deferring");
      break;
    }
#endif  // USE_NEXTION_MAX_COMMANDS_PER_LOOP
    ESP_LOGN(TAG, "queue size: %zu", this->nextion_queue_.size());
    while (to_process_length + DELIMITER_SIZE < this->command_data_.length() &&
           static_cast<uint8_t>(this->command_data_[to_process_length + DELIMITER_SIZE]) == 0xFF) {
      ++to_process_length;
      ESP_LOGN(TAG, "Add 0xFF");
    }

    const uint8_t nextion_event = this->command_data_[0];
    // A startup message that 0x88 does not follow was a damaged answer
    const bool after_startup_message = this->connection_state_.startup_message_seen_;
    this->connection_state_.startup_message_seen_ = false;
    if (after_startup_message && nextion_event != 0x88) {
      ESP_LOGW(TAG, "Damaged message");
    }

    if (is_startup_message(this->command_data_.data(), to_process_length)) {
      // The display restarted if 0x88 comes next. A damaged value can end like this too, but 0x88 does not follow it.
      ESP_LOGV(TAG, "Startup message: %zu", to_process_length);
      if (this->connection_state_.sent_setup_commands_) {
        // A damaged answer belongs to the oldest query, and a restart drops all sent queries anyway. A sleep=0 is never
        // answered with a value, and removing it would hide from the restart that the display slept.
        const NextionQueue *oldest = this->nextion_queue_.empty() ? nullptr : this->nextion_queue_.front();
        if (oldest == nullptr || oldest->component == nullptr || !is_sleep_wake_command(oldest->component))
          this->remove_from_q_(false);
        this->connection_state_.startup_message_seen_ = true;
      }
      this->command_data_.erase(0, to_process_length + DELIMITER_SIZE);
      continue;
    }

    to_process_length -= 1;
    to_process = this->command_data_.substr(1, to_process_length);

#if defined(USE_NEXTION_COMMAND_SPACING) && defined(USE_NEXTION_WAVEFORM)
    // Nothing else goes out until the filler's error or its time is up, so this is the filler's error. A display that
    // took the filler as a command was not waiting for values and sends no 0xFD.
    if ((nextion_event == 0x00 || nextion_event == 0x1A) && this->connection_state_.waveform_filler_pending_) {
      ESP_LOGV(TAG, "0x%02X after the waveform filler ignored", nextion_event);
      this->connection_state_.waveform_filler_pending_ = false;
      this->connection_state_.waveform_done_pending_ = false;
      this->command_data_.erase(0, to_process_length + DELIMITER_SIZE + 1);
      continue;
    }
#endif  // USE_NEXTION_COMMAND_SPACING && USE_NEXTION_WAVEFORM

    switch (nextion_event) {
      case 0x00:  // instruction sent by user has failed
        ESP_LOGW(TAG, "Invalid instruction");
        this->remove_from_q_();

        break;
      case 0x01:  // instruction sent by user was successful

        ESP_LOGVV(TAG, "Cmd OK");
        ESP_LOGN(TAG, "this->nextion_queue_.empty() %s", YESNO(this->nextion_queue_.empty()));

        this->remove_from_q_();
        this->finish_setup_if_answered_();
        break;
      case 0x02:  // invalid Component ID or name was used
        ESP_LOGW(TAG, "Invalid component ID/name");
        this->remove_from_q_();
        break;
      case 0x03:  // invalid Page ID or name was used
        ESP_LOGW(TAG, "Invalid page ID");
        this->remove_from_q_();
        break;
      case 0x04:  // invalid Picture ID was used
        ESP_LOGW(TAG, "Invalid picture ID");
        this->remove_from_q_();
        break;
      case 0x05:  // invalid Font ID was used
        ESP_LOGW(TAG, "Invalid font ID");
        this->remove_from_q_();
        break;
      case 0x06:  // File operation fails
        ESP_LOGW(TAG, "File operation failed");
        break;
      case 0x09:  // Instructions with CRC validation fails their CRC check
        ESP_LOGW(TAG, "CRC validation failed");
        break;
      case 0x11:  // invalid Baud rate was used
        ESP_LOGW(TAG, "Invalid baud rate");
        break;
      case 0x12:  // invalid Waveform ID or Channel # was used
#ifdef USE_NEXTION_WAVEFORM
        if (this->waveform_queue_.empty()) {
          ESP_LOGW(TAG, "Waveform ID/ch used but no sensor queued");
#ifdef USE_NEXTION_COMMAND_SPACING
        } else if (!this->is_addt_sent_()) {
          // It belongs to an addt whose entry is gone, not to the one that still waits at the front
          ESP_LOGW(TAG, "Unexpected 0x%02X ignored", 0x12);
#endif  // USE_NEXTION_COMMAND_SPACING
        } else {
          auto &nb = this->waveform_queue_.front();
          NextionComponentBase *component = nb->component;
          ESP_LOGW(TAG, "Invalid waveform ID %d/ch %d", component->get_component_id(),
                   component->get_wave_channel_id());
          this->drop_waveform_entry_();
        }
#else   // USE_NEXTION_WAVEFORM
        ESP_LOGW(TAG, "Waveform ID/ch error but waveform not enabled");
#endif  // USE_NEXTION_WAVEFORM
        break;
      case 0x1A:  // variable name invalid
        ESP_LOGW(TAG, "Invalid variable name");
        this->remove_from_q_();
        break;
      case 0x1B:  // variable operation invalid
        ESP_LOGW(TAG, "Invalid variable operation");
        this->remove_from_q_();
        break;
      case 0x1C:  // failed to assign
        ESP_LOGW(TAG, "Variable assign failed");
        this->remove_from_q_();
        break;
      case 0x1D:  // operate EEPROM failed
        ESP_LOGW(TAG, "EEPROM operation failed");
        break;
      case 0x1E:  // parameter quantity invalid
        ESP_LOGW(TAG, "Invalid parameter count");
        this->remove_from_q_();
        break;
      case 0x1F:  // IO operation failed
        ESP_LOGW(TAG, "Invalid component I/O");
        break;
      case 0x20:  // undefined escape characters
        ESP_LOGW(TAG, "Undefined escape chars");
        this->remove_from_q_();
        break;
      case 0x23:  // too long variable name
        ESP_LOGW(TAG, "Variable name too long");
        this->remove_from_q_();
        break;
      case 0x24:  //  Serial Buffer overflow occurs
        // Buffer will continue to receive the current instruction, all previous instructions are lost.
        ESP_LOGE(TAG, "Serial buffer overflow");
        this->buffer_overflow_callback_.call();
        break;
      case 0x65: {  // touch event return data
        if (to_process_length != 3) {
          ESP_LOGW(TAG, "Incorrect touch len: %zu (need 3)", to_process_length);
          break;
        }

        uint8_t page_id = to_process[0];
        uint8_t component_id = to_process[1];
        uint8_t touch_event = to_process[2];  // 0 -> release, 1 -> press
        ESP_LOGV(TAG, "Touch %s: page %u comp %u", touch_event ? LOG_STR_LITERAL("PRESS") : LOG_STR_LITERAL("RELEASE"),
                 page_id, component_id);
        for (auto *touch : this->touch_) {
          touch->process_touch(page_id, component_id, touch_event != 0);
        }
        this->touch_callback_.call(page_id, component_id, touch_event != 0);
        break;
      }
      case 0x66: {  // Nextion initiated new page event return data.
                    // Also is used for sendme command which we never explicitly initiate
        if (to_process_length != 1) {
          ESP_LOGW(TAG, "Page event: expect 1, got %zu", to_process_length);
          break;
        }

        uint8_t page_id = to_process[0];
        ESP_LOGV(TAG, "New page: %u", page_id);
        this->page_callback_.call(page_id);
        break;
      }
      case 0x67: {  // Touch Coordinate (awake)
        break;
      }
      case 0x68: {  // touch coordinate data (sleep)

        if (to_process_length != 5) {
          ESP_LOGW(TAG, "Touch coordinate: expect 5, got %zu", to_process_length);
          ESP_LOGW(TAG, "%s", to_process.c_str());
          break;
        }

        const uint16_t x = (uint16_t(to_process[0]) << 8) | to_process[1];
        const uint16_t y = (uint16_t(to_process[2]) << 8) | to_process[3];
        const uint8_t touch_event = to_process[4];  // 0 -> release, 1 -> press
        ESP_LOGV(TAG, "Touch %s at %u,%u", touch_event ? LOG_STR_LITERAL("PRESS") : LOG_STR_LITERAL("RELEASE"), x, y);
        break;
      }

      //  0x70 0x61 0x62 0x31 0x32 0x33 0xFF 0xFF 0xFF
      //  Returned when using get command for a string.
      //  Each byte is converted to char.
      //  data: ab123
      case 0x70:  // string variable data return
      {
        if (this->nextion_queue_.empty()) {
          ESP_LOGW(TAG, "String return but queue is empty");
          break;
        }

        this->set_string_return_(to_process);
        break;
      }
        //  0x71 0x01 0x02 0x03 0x04 0xFF 0xFF 0xFF
        //  Returned when get command to return a number
        //  4 byte 32-bit value in little endian order.
        //  (0x01+0x02*256+0x03*65536+0x04*16777216)
        //  data: 67305985
      case 0x71:  // numeric variable data return
      {
        if (this->nextion_queue_.empty()) {
          ESP_LOGE(TAG, "Numeric return but queue empty");
          break;
        }

        if (to_process_length < 4) {
          ESP_LOGE(TAG, "Numeric return but insufficient data (need 4, got %zu)", to_process_length);
          break;
        }

        int value = static_cast<int>(encode_uint32(to_process[3], to_process[2], to_process[1], to_process[0]));

        this->set_numeric_return_(value);
        break;
      }

      case 0x86: {  // device automatically enters into sleep mode
        ESP_LOGVV(TAG, "Auto sleep");
        this->is_sleeping_ = true;
        this->sleep_callback_.call();
        break;
      }
      case 0x87:  // device automatically wakes up
      {
        ESP_LOGVV(TAG, "Auto wake");
        this->woke_up_();
        break;
      }
      case 0x88:  // system successful start up
      {
        ESP_LOGV(TAG, "System start: %zu", to_process_length);
        if (after_startup_message)
          this->handle_display_restart_();
        this->connection_state_.nextion_reports_is_setup_ = true;
        break;
      }
      case 0x89: {  // start SD card upgrade
        break;
      }
      // Data from nextion is
      // 0x90 - Start
      // variable length of 0x70 return formatted data (bytes) that contain the variable name: prints "temp1",0
      // 00 - NULL
      // 00/01 - Single byte for on/off
      // FF FF FF - End
      case 0x90: {  // Switched component
        std::string variable_name;

        // Get variable name
        auto index = to_process.find('\0');
        if (index == std::string::npos || (to_process_length - index - 1) < 1) {
          ESP_LOGE(TAG, "Bad switch data (0x90)");
          ESP_LOGN(TAG, "proc: %s %zu %zu", to_process.c_str(), to_process_length, index);
          break;
        }

        variable_name = to_process.substr(0, index);
        ++index;

        ESP_LOGN(TAG, "Switch %s: %s", ONOFF(to_process[index] != 0), variable_name.c_str());

#ifdef USE_NEXTION_TRIGGER_CUSTOM_SWITCH
        this->custom_switch_callback_.call(StringRef(variable_name), to_process[index] != 0);
#endif  // USE_NEXTION_TRIGGER_CUSTOM_SWITCH

        for (auto *switchtype : this->switchtype_) {
          switchtype->process_bool(variable_name, to_process[index] != 0);
        }
        break;
      }
      // Data from nextion is
      // 0x91 - Start
      // variable length of 0x70 return formatted data (bytes) that contain the variable name: prints "temp1",0
      // 00 - NULL
      // variable length of 0x71 return data: prints temp1.val,0
      // FF FF FF - End
      case 0x91: {  // Sensor component
        std::string variable_name;

        auto index = to_process.find('\0');
        if (index == std::string::npos || (to_process_length - index - 1) != 4) {
          ESP_LOGE(TAG, "Bad sensor data (0x91)");
          ESP_LOGN(TAG, "proc: %s %zu %zu", to_process.c_str(), to_process_length, index);
          break;
        }

        index = to_process.find('\0');
        variable_name = to_process.substr(0, index);
        // // Get variable name
        int value = static_cast<int>(
            encode_uint32(to_process[index + 4], to_process[index + 3], to_process[index + 2], to_process[index + 1]));

        ESP_LOGN(TAG, "Sensor: %s=%d", variable_name.c_str(), value);

#ifdef USE_NEXTION_TRIGGER_CUSTOM_SENSOR
        this->custom_sensor_callback_.call(StringRef(variable_name), value);
#endif  // USE_NEXTION_TRIGGER_CUSTOM_SENSOR

        for (auto *sensor : this->sensortype_) {
          sensor->process_sensor(variable_name, value);
        }
        break;
      }

      // Data from nextion is
      // 0x92 - Start
      // variable length of 0x70 return formatted data (bytes) that contain the variable name: prints "temp1",0
      // 00 - NULL
      // variable length of 0x70 return formatted data (bytes) that contain the text prints temp1.txt,0
      // 00 - NULL
      // FF FF FF - End
      case 0x92: {  // Text Sensor Component
        std::string variable_name;
        std::string text_value;

        // Get variable name
        auto index = to_process.find('\0');
        if (index == std::string::npos || (to_process_length - index - 1) < 1) {
          ESP_LOGE(TAG, "Bad text data (0x92)");
          ESP_LOGN(TAG, "proc: %s %zu %zu", to_process.c_str(), to_process_length, index);
          break;
        }

        variable_name = to_process.substr(0, index);
        ++index;

        // Get variable value without terminating NUL byte.  Length check above ensures substr len >= 0.
        text_value = to_process.substr(index, to_process_length - index - 1);

        ESP_LOGN(TAG, "Text sensor: %s='%s'", variable_name.c_str(), text_value.c_str());

        // NextionTextSensorResponseQueue *nq = new NextionTextSensorResponseQueue;
        // nq->variable_name = variable_name;
        // nq->state = text_value;
        // this->textsensorq_.push_back(nq);

#ifdef USE_NEXTION_TRIGGER_CUSTOM_TEXT_SENSOR
        this->custom_text_sensor_callback_.call(StringRef(variable_name), StringRef(text_value));
#endif  // USE_NEXTION_TRIGGER_CUSTOM_TEXT_SENSOR

        for (auto *textsensortype : this->textsensortype_) {
          textsensortype->process_text(variable_name, text_value);
        }
        break;
      }
      // Data from nextion is
      // 0x93 - Start
      // variable length of 0x70 return formatted data (bytes) that contain the variable name: prints "temp1",0
      // 00 - NULL
      // 00/01 - Single byte for on/off
      // FF FF FF - End
      case 0x93: {  // Binary Sensor component
        std::string variable_name;

        // Get variable name
        auto index = to_process.find('\0');
        if (index == std::string::npos || (to_process_length - index - 1) < 1) {
          ESP_LOGE(TAG, "Bad binary data (0x93)");
          ESP_LOGN(TAG, "proc: %s %zu %zu", to_process.c_str(), to_process_length, index);
          break;
        }

        variable_name = to_process.substr(0, index);
        ++index;

        ESP_LOGN(TAG, "Binary sensor: %s=%s", variable_name.c_str(), ONOFF(to_process[index] != 0));

#ifdef USE_NEXTION_TRIGGER_CUSTOM_BINARY_SENSOR
        this->custom_binary_sensor_callback_.call(StringRef(variable_name), to_process[index] != 0);
#endif  // USE_NEXTION_TRIGGER_CUSTOM_BINARY_SENSOR

        for (auto *binarysensortype : this->binarysensortype_) {
          binarysensortype->process_bool(&variable_name[0], to_process[index] != 0);
        }
        break;
      }
      case 0xFD: {  // data transparent transmit finished
        ESP_LOGVV(TAG, "Data transmit done");
#ifdef USE_NEXTION_WAVEFORM
#ifdef USE_NEXTION_COMMAND_SPACING
        // Only the 0xFD: other messages handled in the same pass may have come in before the values went out
        this->connection_state_.waveform_done_pending_ = false;
#endif  // USE_NEXTION_COMMAND_SPACING
        // On ESP8266 a byte sent while the 0xFD comes in can cost some of its 0xFF, and then it swallows the 0xFE that
        // follows it
        if (!to_process.empty() && static_cast<uint8_t>(to_process.back()) == 0xFE &&
            to_process.find_first_not_of('\xFF') == to_process.size() - 1) {
          this->send_waveform_values_();
          break;
        }
        this->check_pending_waveform_();
#endif  // USE_NEXTION_WAVEFORM
        break;
      }
      case 0xFE: {  // data transparent transmit ready
        ESP_LOGVV(TAG, "Ready for transmit");
#ifdef USE_NEXTION_WAVEFORM
        this->send_waveform_values_();
#else   // USE_NEXTION_WAVEFORM
        ESP_LOGW(TAG, "Waveform transmit ready but waveform not enabled");
#endif  // USE_NEXTION_WAVEFORM
        break;
      }
      default:
        ESP_LOGW(TAG, "Unknown event: 0x%02X", nextion_event);
        break;
    }

    this->command_data_.erase(0, to_process_length + DELIMITER_SIZE + 1);
  }

  ESP_LOGN(TAG, "Loop end");
  this->process_serial_();
}  // Nextion::process_nextion_commands_()

void Nextion::purge_stale_queue_entries_() {
  const uint32_t ms = App.get_loop_component_start_time();

  size_t unanswered_setup = 0;
  // Every entry is checked: the age of a command starts again when it goes out, so a sent one can be younger than one
  // that still waits behind it
  if (this->max_q_age_ms_ > 0) {
    size_t unsent = 0;
    for (auto it = this->nextion_queue_.begin(); it != this->nextion_queue_.end();) {
      const NextionQueue *nb = *it;
      if (ms - nb->queue_time > this->max_q_age_ms_) {
        if (!nb->pending_command.empty())
          unsent++;
        // Setup commands count also after a display restart, when they are sent again
        unanswered_setup += this->drop_queue_entry_(it);
      } else {
        ++it;
      }
    }
    if (unsent > 0) {
      ESP_LOGW(TAG, "Dropped %zu old commands that were never sent", unsent);
    }
  }
  this->finish_setup_after_lost_(unanswered_setup);
}

void Nextion::finish_setup_after_lost_(size_t unanswered_setup) {
  if (unanswered_setup > 0) {
    ESP_LOGW(TAG, "No answer to %zu setup commands", unanswered_setup);
  }
  // A lost or failed answer to the last setup command leaves no 0x01 that would end the setup
  this->finish_setup_if_answered_();
}

void Nextion::finish_setup_if_answered_() {
  if (!this->is_setup_ && this->connection_state_.sent_setup_commands_ && this->nextion_queue_.empty()) {
    this->is_setup_ = true;
    this->setup_callback_.call();
  }
}

void Nextion::set_nextion_sensor_state(int queue_type, const std::string &name, float state) {
  this->set_nextion_sensor_state(static_cast<NextionQueueType>(queue_type), name, state);
}

void Nextion::set_nextion_sensor_state(NextionQueueType queue_type, const std::string &name, float state) {
  ESP_LOGN(TAG, "State: %s=%lf (type %d)", name.c_str(), state, queue_type);

  switch (queue_type) {
    case NextionQueueType::SENSOR: {
      for (auto *sensor : this->sensortype_) {
        if (name == sensor->get_variable_name()) {
          sensor->set_state(state, true, true);
          break;
        }
      }
      break;
    }
    case NextionQueueType::BINARY_SENSOR: {
      for (auto *sensor : this->binarysensortype_) {
        if (name == sensor->get_variable_name()) {
          sensor->set_state(state != 0, true, true);
          break;
        }
      }
      break;
    }
    case NextionQueueType::SWITCH: {
      for (auto *sensor : this->switchtype_) {
        if (name == sensor->get_variable_name()) {
          sensor->set_state(state != 0, true, true);
          break;
        }
      }
      break;
    }
    default: {
      ESP_LOGW(TAG, "set_sensor_state: bad type %d", queue_type);
    }
  }
}

void Nextion::set_nextion_text_state(const std::string &name, const std::string &state) {
  ESP_LOGV(TAG, "State: %s='%s'", name.c_str(), state.c_str());

  for (auto *sensor : this->textsensortype_) {
    if (name == sensor->get_variable_name()) {
      sensor->set_state(state, true, true);
      break;
    }
  }
}

void Nextion::all_components_send_state_(bool force_update) {
  ESP_LOGV(TAG, "Send states");
  for (auto *binarysensortype : this->binarysensortype_) {
    if (force_update || binarysensortype->get_needs_to_send_update())
      binarysensortype->send_state_to_nextion();
  }
  for (auto *sensortype : this->sensortype_) {
#ifdef USE_NEXTION_WAVEFORM
    if ((force_update || sensortype->get_needs_to_send_update()) && sensortype->get_wave_channel_id() == UINT8_MAX) {
#else   // USE_NEXTION_WAVEFORM
    if (force_update || sensortype->get_needs_to_send_update()) {
#endif  // USE_NEXTION_WAVEFORM
      sensortype->send_state_to_nextion();
    }
  }
  for (auto *switchtype : this->switchtype_) {
    if (force_update || switchtype->get_needs_to_send_update())
      switchtype->send_state_to_nextion();
  }
  for (auto *textsensortype : this->textsensortype_) {
    if (force_update || textsensortype->get_needs_to_send_update())
      textsensortype->send_state_to_nextion();
  }
}

void Nextion::update_components_by_prefix(const std::string &prefix) {
  for (auto *binarysensortype : this->binarysensortype_) {
    if (binarysensortype->get_variable_name().find(prefix, 0) != std::string::npos)
      binarysensortype->update_component_settings(true);
  }
  for (auto *sensortype : this->sensortype_) {
    if (sensortype->get_variable_name().find(prefix, 0) != std::string::npos)
      sensortype->update_component_settings(true);
  }
  for (auto *switchtype : this->switchtype_) {
    if (switchtype->get_variable_name().find(prefix, 0) != std::string::npos)
      switchtype->update_component_settings(true);
  }
  for (auto *textsensortype : this->textsensortype_) {
    if (textsensortype->get_variable_name().find(prefix, 0) != std::string::npos)
      textsensortype->update_component_settings(true);
  }
}

uint16_t Nextion::recv_ret_string_(std::string &response, uint32_t timeout, bool recv_flag) {
  uint8_t c = 0;
  uint8_t nr_of_ff_bytes = 0;
  bool exit_flag = false;
  bool ff_flag = false;

  const uint32_t start = millis();

  while ((timeout == 0 && this->available()) || millis() - start <= timeout) {
    if (!this->available()) {
      App.feed_wdt();
      delay(1);
      continue;
    }

    this->read_byte(&c);
    if (c == 0xFF) {
      nr_of_ff_bytes++;
    } else {
      nr_of_ff_bytes = 0;
      ff_flag = false;
    }

    if (nr_of_ff_bytes >= 3)
      ff_flag = true;

    response += (char) c;
    if (recv_flag) {
      if (response.find(0x05) != std::string::npos) {
        exit_flag = true;
      }
    }
    App.feed_wdt();
    delay(2);

    if (exit_flag || ff_flag) {
      break;
    }
  }

  if (ff_flag)
    response = response.substr(0, response.length() - 3);  // Remove last 3 0xFF

  return response.length();
}

// Allocates a queue entry owning a bare NO_RESULT component; nullptr when the queue is full or memory is out
NextionQueue *Nextion::make_no_result_entry_(const std::string &variable_name) {
#ifdef USE_NEXTION_MAX_QUEUE_SIZE
  // The few setup commands are never dropped: after a restart of the display, commands that wait can fill the queue
  if (this->max_queue_size_ > 0 && this->nextion_queue_.size() >= this->max_queue_size_ &&
      !this->connection_state_.ignore_is_setup_) {
    ESP_LOGW(TAG, "Queue full (%zu), drop: %s", this->nextion_queue_.size(), variable_name.c_str());
    return nullptr;
  }
#endif

  auto *nextion_queue = RAMAllocator<nextion::NextionQueue>().allocate(1);
  if (nextion_queue == nullptr) {
    ESP_LOGW(TAG, "Queue alloc failed");
    return nullptr;
  }
  new (nextion_queue) nextion::NextionQueue;

  nextion_queue->component = RAMAllocator<nextion::NextionComponentBase>().allocate(1);
  if (nextion_queue->component == nullptr) {
    ESP_LOGW(TAG, "Component alloc failed");
    this->release_queue_entry_(nextion_queue);
    return nullptr;
  }
  new (nextion_queue->component) nextion::NextionComponentBase;
  nextion_queue->component->set_variable_name(variable_name);
  nextion_queue->component->set_setup_command(this->connection_state_.ignore_is_setup_);
  nextion_queue->queue_time = App.get_loop_component_start_time();
  return nextion_queue;
}

/**
 * @brief Add a command to the Nextion queue that expects no response.
 *
 * This is typically used for write-only operations such as variable assignments or component updates
 * where no return value or acknowledgment is expected from the display.
 *
 * If the `max_queue_size` limit is configured and reached, the command will be skipped.
 *
 * @param variable_name Name of the variable or component associated with the command.
 */
void Nextion::add_no_result_to_queue_(const std::string &variable_name) {
  auto *nextion_queue = this->make_no_result_entry_(variable_name);
  if (nextion_queue == nullptr)
    return;
  this->nextion_queue_.push_back(nextion_queue);
  ESP_LOGN(TAG, "Queue NORESULT: %s", variable_name.c_str());
}

/**
 * @brief Send a command and enqueue it for response tracking.
 *
 * Callers are responsible for checking is_sleeping() before calling this
 * method. The sleep guard is deliberately absent here because some callers
 * (e.g. add_no_result_to_queue_with_ignore_sleep_printf_()) are explicitly
 * sleep-safe and must bypass it.
 *
 * If USE_NEXTION_COMMAND_SPACING is enabled and the command cannot go out right away (see
 * must_hold_new_command_()), it is saved in the queue entry for retry rather than dropped.
 *
 * @param variable_name Name of the variable or component associated with the command.
 * @param command       The raw command string to send.
 */
void Nextion::add_no_result_to_queue_with_command_(const std::string &variable_name, const std::string &command) {
  if ((!this->is_setup() && !this->connection_state_.ignore_is_setup_) || command.empty())
    return;

  ESP_LOGV(TAG, "Queue NORESULT '%s': %s", variable_name.c_str(), command.c_str());

#ifdef USE_NEXTION_COMMAND_SPACING
  // process_pending_in_queue_() transmits held commands in order
  if (this->must_hold_new_command_()) {
    this->add_no_result_to_queue_with_pending_command_(variable_name, command);
    return;
  }
#endif  // USE_NEXTION_COMMAND_SPACING

  if (this->send_command_(command)) {
    this->add_no_result_to_queue_(variable_name);
#ifdef USE_NEXTION_COMMAND_SPACING
  } else {
    // Command blocked by spacing, add to queue WITH the command for retry
    this->add_no_result_to_queue_with_pending_command_(variable_name, command);
#endif  // USE_NEXTION_COMMAND_SPACING
  }
}

#ifdef USE_NEXTION_COMMAND_SPACING
void Nextion::add_no_result_to_queue_with_pending_command_(const std::string &variable_name,
                                                           const std::string &command) {
  auto *nextion_queue = this->make_no_result_entry_(variable_name);
  if (nextion_queue == nullptr)
    return;
  nextion_queue->pending_command = command;  // Store command for retry
  this->nextion_queue_.push_back(nextion_queue);
  ESP_LOGVV(TAG, "Queue with pending command: %s", variable_name.c_str());
}
#endif  // USE_NEXTION_COMMAND_SPACING

bool Nextion::add_no_result_to_queue_with_ignore_sleep_printf_(const std::string &variable_name, const char *format,
                                                               ...) {
  if ((!this->is_setup() && !this->connection_state_.ignore_is_setup_))
    return false;

  char buffer[256];
  va_list arg;
  va_start(arg, format);
  int ret = vsnprintf(buffer, sizeof(buffer), format, arg);
  va_end(arg);
  if (ret <= 0) {
    ESP_LOGW(TAG, "Bad cmd format: '%s'", format);
    return false;
  }

  this->add_no_result_to_queue_with_command_(variable_name, buffer);
  return true;
}

/**
 * @brief Sends a formatted command to the nextion
 *
 * @param variable_name Variable name for the queue
 * @param format The printf-style command format, like "vis %s,0"
 * @param ... The format arguments
 */
bool Nextion::add_no_result_to_queue_with_printf_(const std::string &variable_name, const char *format, ...) {
  if ((!this->is_setup() && !this->connection_state_.ignore_is_setup_) || this->is_sleeping())
    return false;

  char buffer[256];
  va_list arg;
  va_start(arg, format);
  int ret = vsnprintf(buffer, sizeof(buffer), format, arg);
  va_end(arg);
  if (ret <= 0) {
    ESP_LOGW(TAG, "Bad cmd format: '%s'", format);
    return false;
  }

  this->add_no_result_to_queue_with_command_(variable_name, buffer);
  return true;
}

/**
 * @brief
 *
 * @param variable_name Variable name for the queue
 * @param variable_name_to_send Variable name for the left of the command
 * @param state_value Value to set
 * @param is_sleep_safe The command is safe to send when the Nextion is sleeping
 */

void Nextion::add_no_result_to_queue_with_set(NextionComponentBase *component, int32_t state_value) {
  this->add_no_result_to_queue_with_set(component->get_variable_name(), component->get_variable_name_to_send(),
                                        state_value);
}

void Nextion::add_no_result_to_queue_with_set(const std::string &variable_name,
                                              const std::string &variable_name_to_send, int32_t state_value) {
  this->add_no_result_to_queue_with_set_internal_(variable_name, variable_name_to_send, state_value);
}

void Nextion::add_no_result_to_queue_with_set_internal_(const std::string &variable_name,
                                                        const std::string &variable_name_to_send, int32_t state_value,
                                                        bool is_sleep_safe) {
  if ((!this->is_setup() && !this->connection_state_.ignore_is_setup_) || (!is_sleep_safe && this->is_sleeping()))
    return;

  this->add_no_result_to_queue_with_ignore_sleep_printf_(variable_name, "%s=%" PRId32, variable_name_to_send.c_str(),
                                                         state_value);
}

/**
 * @brief
 *
 * @param variable_name Variable name for the queue
 * @param variable_name_to_send Variable name for the left of the command
 * @param state_value String value to set
 * @param is_sleep_safe The command is safe to send when the Nextion is sleeping
 */
void Nextion::add_no_result_to_queue_with_set(NextionComponentBase *component, const std::string &state_value) {
  this->add_no_result_to_queue_with_set(component->get_variable_name(), component->get_variable_name_to_send(),
                                        state_value);
}
void Nextion::add_no_result_to_queue_with_set(const std::string &variable_name,
                                              const std::string &variable_name_to_send,
                                              const std::string &state_value) {
  this->add_no_result_to_queue_with_set_internal_(variable_name, variable_name_to_send, state_value);
}

void Nextion::add_no_result_to_queue_with_set_internal_(const std::string &variable_name,
                                                        const std::string &variable_name_to_send,
                                                        const std::string &state_value, bool is_sleep_safe) {
  if ((!this->is_setup() && !this->connection_state_.ignore_is_setup_) || (!is_sleep_safe && this->is_sleeping()))
    return;

  this->add_no_result_to_queue_with_printf_(variable_name, "%s=\"%s\"", variable_name_to_send.c_str(),
                                            state_value.c_str());
}

/**
 * @brief Queue a GET command for a component that expects a response from the Nextion display.
 *
 * This method is used for querying values such as sensor states, text content, or switch status.
 * The component will be added to the Nextion queue only if the display is already set up,
 * the queue has not reached the configured maximum size (if set), and the command is sent successfully.
 *
 * @param component Pointer to the Nextion component that will handle the response.
 */
void Nextion::add_to_get_queue(NextionComponentBase *component) {
  if ((!this->is_setup() && !this->connection_state_.ignore_is_setup_))
    return;

#ifdef USE_NEXTION_MAX_QUEUE_SIZE
  if (this->max_queue_size_ > 0 && this->nextion_queue_.size() >= this->max_queue_size_) {
    ESP_LOGW(TAG, "Queue full (%zu), drop GET: %s", this->nextion_queue_.size(),
             component->get_variable_name().c_str());
    return;
  }
#endif

  RAMAllocator<nextion::NextionQueue> allocator;
  nextion::NextionQueue *nextion_queue = allocator.allocate(1);
  if (nextion_queue == nullptr) {
    ESP_LOGW(TAG, "Queue alloc failed");
    return;
  }
  new (nextion_queue) nextion::NextionQueue;

  nextion_queue->component = component;
  nextion_queue->queue_time = App.get_loop_component_start_time();

  ESP_LOGN(TAG, "Queue %s: %s", LOG_STR_ARG(component->get_queue_type_string()),
           component->get_variable_name().c_str());

  std::string command = "get " + component->get_variable_name_to_send();

#ifdef USE_NEXTION_COMMAND_SPACING
  // Anything not sent here keeps its command for process_pending_in_queue_() to transmit in order
  if (this->must_hold_new_command_() || !this->send_command_(command)) {
    nextion_queue->pending_command = std::move(command);
  }
  this->nextion_queue_.push_back(nextion_queue);
#else   // USE_NEXTION_COMMAND_SPACING
  if (this->send_command_(command)) {
    this->nextion_queue_.push_back(nextion_queue);
  } else {
    this->release_queue_entry_(nextion_queue);
  }
#endif  // USE_NEXTION_COMMAND_SPACING
}

#ifdef USE_NEXTION_WAVEFORM
/**
 * @brief Add addt command to the waveform queue.
 *
 * @param component Pointer to the Nextion component with waveform data to send.
 */
void Nextion::add_addt_command_to_queue(NextionComponentBase *component) {
  if ((!this->is_setup() && !this->connection_state_.ignore_is_setup_) || this->is_sleeping())
    return;

#ifdef USE_NEXTION_COMMAND_SPACING
  // One entry per sensor: it stays queued until its values are out, and takes the new ones along
  for (auto *nb : this->waveform_queue_) {
    if (nb->component == component)
      return;
  }
#endif  // USE_NEXTION_COMMAND_SPACING

  RAMAllocator<nextion::NextionQueue> allocator;
  nextion::NextionQueue *nextion_queue = allocator.allocate(1);
  if (nextion_queue == nullptr) {
    ESP_LOGW(TAG, "Queue alloc failed");
    return;
  }
  new (nextion_queue) nextion::NextionQueue;

  nextion_queue->component = component;

  if (!this->waveform_queue_.push(nextion_queue)) {
    ESP_LOGW(TAG, "Waveform queue full, drop");
    this->release_queue_entry_(nextion_queue);
    return;
  }
  if (this->waveform_queue_.size() == 1)
    this->check_pending_waveform_();
}

void Nextion::send_waveform_values_() {
  if (this->waveform_queue_.empty()) {
    ESP_LOGE(TAG, "No waveforms queued");
    return;
  }
#ifdef USE_NEXTION_COMMAND_SPACING
  if (!this->is_addt_sent_()) {
    // It belongs to an addt whose entry is gone, not to the one that still waits at the front
    ESP_LOGW(TAG, "Unexpected 0x%02X ignored", 0xFE);
    return;
  }
#endif  // USE_NEXTION_COMMAND_SPACING
  auto &nb = this->waveform_queue_.front();
  auto *component = nb->component;
  // Exactly the count the addt announced: values added since then wait for the next addt
  const size_t buffer_to_send = std::min<size_t>(this->addt_count_, component->get_wave_buffer_size());
  this->write_array(component->get_wave_buffer().data(), static_cast<int>(buffer_to_send));
  ESP_LOGN(TAG, "Send waveform: component id %d, waveform id %d, size %zu", component->get_component_id(),
           component->get_wave_channel_id(), buffer_to_send);
  component->clear_wave_buffer(buffer_to_send);
#ifdef USE_NEXTION_COMMAND_SPACING
  this->connection_state_.waveform_done_pending_ = true;
  this->values_sent_time_ = App.get_loop_component_start_time();
  // Values added after the addt went out keep the entry for the next addt, behind the other waiting sensors so they
  // take turns. The pop frees the slot the push takes.
  if (component->get_wave_buffer_size() > 0) {
    NextionQueue *entry = nb;
    this->waveform_queue_.pop();
    entry->queue_time = 0;
    this->waveform_queue_.push(entry);
    return;
  }
#endif  // USE_NEXTION_COMMAND_SPACING
  this->pop_waveform_entry_();
}

void Nextion::check_pending_waveform_() {
  if (this->waveform_queue_.empty())
    return;
#ifdef USE_NEXTION_COMMAND_SPACING
  // It waits behind MAX_UNANSWERED_COMMANDS unanswered commands, and for the 0xFD of the values before it, at most
  // MAX_TRANSFER_DONE_WAIT_MS after they are on the wire: on ESP8266, sending while the 0xFD comes in can damage it so
  // that it swallows the 0xFE of that addt. It also waits for the display to wake: a sleeping display may not answer
  // it, and the sleep=0 would wait behind it.
  if (this->must_queue_commands_() || this->unanswered_limit_reached_() || this->is_sleeping() ||
      (this->connection_state_.waveform_done_pending_ &&
       App.get_loop_component_start_time() - this->values_sent_time_ <
           MAX_TRANSFER_DONE_WAIT_MS + this->parent_->wire_time_us(this->addt_count_) / 1000))
    return;
#endif  // USE_NEXTION_COMMAND_SPACING

  // Without command_spacing a sensor can have more entries, and an earlier addt can take their values along. Such an
  // entry would send an addt for no values.
  while (!this->waveform_queue_.empty() && this->waveform_queue_.front()->component->get_wave_buffer_size() == 0)
    this->pop_waveform_entry_();
  if (this->waveform_queue_.empty())
    return;

  auto *nb = this->waveform_queue_.front();
  auto *component = nb->component;
  const uint8_t buffer_to_send = std::min(component->get_wave_buffer_size(), MAX_ADDT_VALUES);

  char command[24];  // "addt " + uint8 + "," + uint8 + "," + uint8 + null = max 17 chars
  buf_append_printf(command, sizeof(command), 0, "addt %u,%u,%u", component->get_component_id(),
                    component->get_wave_channel_id(), buffer_to_send);
  // If spacing or setup state blocks the send, the next loop iteration tries again
  if (this->send_command_(command)) {
    this->addt_count_ = buffer_to_send;
    // queue_time 0 means not sent, so an addt sent when the clock wraps to 0 stores the millisecond before it
    const uint32_t now = App.get_loop_component_start_time();
    nb->queue_time = now == 0 ? UINT32_MAX : now;
  }
}
#endif  // USE_NEXTION_WAVEFORM

bool Nextion::is_updating() { return this->connection_state_.is_updating_; }

}  // namespace esphome::nextion
