#include "hdmi_cec.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#ifdef USE_HDMI_CEC_UART
#include "esphome/components/uart/uart_component.h"
#endif
#ifdef USE_HDMI_CEC_DECODER
#include "cec_decoder.h"
#endif
#ifdef USE_ESP8266
#include <Arduino.h>
#endif
#ifdef USE_RP2040
#include <pico/time.h>
#endif

namespace esphome::hdmi_cec {

ESPHOME_LOG_TAG(TAG, "hdmi_cec");

#if defined(USE_ESP8266) || defined(USE_RP2040)
// The timer interrupt of these platforms carries no argument
static HDMICEC *ack_timer_owner = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
#endif

// Max line length to display decoded messages in debug log
static constexpr uint32_t MESSAGE_LINE_LENGTH = 160;

// Bit timing from the HDMI 1.4 CEC specification, in microseconds
static constexpr uint32_t START_BIT_MIN_US = 3500;  // a low period at least this long is a start bit
static constexpr uint32_t START_BIT_NOM_US = 3700;
static constexpr uint32_t START_BIT_HIGH_US = 800;
static constexpr uint32_t HIGH_BIT_MIN_US = 400;  // shortest low period of a logical 1
static constexpr uint32_t HIGH_BIT_US = 600;      // nominal low period of a logical 1
static constexpr uint32_t LOW_BIT_US = 1500;      // nominal low period of a logical 0
static constexpr uint32_t SAFE_SAMPLE_US = 1050;  // the line is sampled here; a longer low period is a logical 0
static constexpr uint32_t TOTAL_BIT_US = 2400;
static constexpr uint32_t SIGNAL_FREE_TIME_AFTER_RECEIVE = TOTAL_BIT_US * 5;  // also for a new initiator
static constexpr uint32_t SIGNAL_FREE_TIME_AFTER_XMIT_FAIL = TOTAL_BIT_US * 3;
static constexpr uint32_t SIGNAL_FREE_TIME_AFTER_XMIT_SUCCESS = TOTAL_BIT_US * 7;
static constexpr uint32_t ABORTED_FRAME_US = TOTAL_BIT_US * 15;  // no edge for this long: our frame was cut short
static constexpr uint8_t MAX_ATTEMPTS = 8;  // CEC allows 5, but a busy bus counts as an attempt here too

// Opcodes of the built-in replies
static constexpr uint8_t OPCODE_FEATURE_ABORT = 0x00;
static constexpr uint8_t OPCODE_ABORT = 0xFF;
static constexpr uint8_t ABORT_REASON_UNRECOGNIZED_OPCODE = 0x00;
static constexpr uint8_t ABORT_REASON_REFUSED = 0x04;
static constexpr uint8_t OPCODE_GIVE_OSD_NAME = 0x46;
static constexpr uint8_t OPCODE_GIVE_PHYSICAL_ADDRESS = 0x83;
static constexpr uint8_t OPCODE_REPORT_PHYSICAL_ADDRESS = 0x84;
static constexpr uint8_t OPCODE_GET_CEC_VERSION = 0x9F;
static constexpr uint8_t OPCODE_CEC_VERSION = 0x9E;
static constexpr uint8_t CEC_VERSION_1_4 = 0x05;

#ifdef USE_HDMI_CEC_FEATURE_ABORT
// Directed answers to requests, never aborted
static constexpr uint8_t OPCODE_TUNER_DEVICE_STATUS = 0x07;
static constexpr uint8_t OPCODE_DECK_STATUS = 0x1B;
static constexpr uint8_t OPCODE_SET_OSD_NAME = 0x47;
static constexpr uint8_t OPCODE_REPORT_AUDIO_STATUS = 0x7A;
static constexpr uint8_t OPCODE_SYSTEM_AUDIO_MODE_STATUS = 0x7E;
static constexpr uint8_t OPCODE_MENU_STATUS = 0x8E;
static constexpr uint8_t OPCODE_REPORT_POWER_STATUS = 0x90;
static constexpr uint8_t OPCODE_REPORT_SHORT_AUDIO_DESCRIPTOR = 0xA3;
static constexpr uint8_t OPCODE_REPORT_ARC_INITIATED = 0xC1;
static constexpr uint8_t OPCODE_REPORT_ARC_TERMINATED = 0xC2;

/// A directed answer to a request, likely one a lambda sent: never aborted, since Feature Abort is
/// for requests the device does not support
static bool is_response(uint8_t opcode) {
  switch (opcode) {
    case OPCODE_TUNER_DEVICE_STATUS:
    case OPCODE_DECK_STATUS:
    case OPCODE_SET_OSD_NAME:
    case OPCODE_REPORT_AUDIO_STATUS:
    case OPCODE_SYSTEM_AUDIO_MODE_STATUS:
    case OPCODE_MENU_STATUS:
    case OPCODE_REPORT_POWER_STATUS:
    case OPCODE_CEC_VERSION:
    case OPCODE_REPORT_SHORT_AUDIO_DESCRIPTOR:
    case OPCODE_REPORT_ARC_INITIATED:
    case OPCODE_REPORT_ARC_TERMINATED:
      return true;
    default:
      return false;
  }
}
#endif

/// An on_message automation with a data prefix answers this opcode itself
static bool is_claimed(uint8_t opcode) {
#ifdef HDMI_CEC_CLAIMED_OPCODE_COUNT
  for (uint8_t i = 0; i < HDMI_CEC_CLAIMED_OPCODE_COUNT; i++) {
    if (progmem_read_byte(&CLAIMED_OPCODES[i]) == opcode) {
      return true;
    }
  }
#endif
  return false;
}

Frame::Frame(uint8_t initiator_addr, uint8_t destination_addr, std::span<const uint8_t> payload) {
  this->data_[0] = ((initiator_addr & 0xf) << 4) | (destination_addr & 0xf);
  // No length clamp: send() refuses a payload over MAX_PAYLOAD_LENGTH, and the built-in replies are shorter
  this->size_ = 1 + payload.size();
  // the payload may be a flash table (hdmi_cec.send); progmem_memcpy reads RAM too. A poll has none,
  // and memcpy from its null data is undefined even for no bytes
  if (!payload.empty()) {
    progmem_memcpy(this->data_.data() + 1, payload.data(), payload.size());
  }
}

int Frame::to_text(char *line, unsigned int line_size) const {
  if (!line || !line_size || !this->size())
    return 0;

  unsigned int length = 0;
  if (format_hex_pretty_size(this->size()) <= line_size) {
    format_hex_pretty_to(line, line_size, this->bytes().data(), this->size());
    length = format_hex_pretty_size(this->size()) - 1;
  }
#ifdef USE_HDMI_CEC_DECODER
  length = buf_append_printf(line, line_size, length, " \"");
  Decoder decoder(*this, line + length, line_size - length);
  length += decoder.decode();
  length = buf_append_printf(line, line_size, length, "\"");
#endif

  return length;
}

void HDMICEC::setup() {
  // The line is open drain with a weak pull-up: driven low to send, released to read
  this->pin_->setup();
  this->isr_pin_ = this->pin_->to_isr();
  this->set_pin_input_high_();
  this->required_idle_period_ = SIGNAL_FREE_TIME_AFTER_RECEIVE;
  if (!this->setup_ack_timer_()) {
    ESP_LOGE(TAG, "Failed to set up the acknowledge timer");
    this->mark_failed();
    return;
  }
  this->pin_->attach_interrupt(HDMICEC::gpio_isr_s, this, gpio::INTERRUPT_ANY_EDGE);
  // loop() only has work once the interrupt queues a frame or send() queues one
  this->disable_loop();
}

void HDMICEC::dump_config() {
  ESP_LOGCONFIG(TAG,
                "HDMI-CEC:\n"
                "  Address: 0x%X\n"
                "  Monitor mode: %s\n"
                "  Promiscuous mode: %s",
                this->address_, YESNO(this->monitor_mode_), YESNO(this->promiscuous_mode_));
  LOG_PIN("  Pin: ", this->pin_);
  if (this->physical_address_ != UNSET_PHYSICAL_ADDRESS) {
    const uint8_t high = this->physical_address_ >> 8;
    const uint8_t low = this->physical_address_;
    ESP_LOGCONFIG(TAG, "  Physical address: %X.%X.%X.%X", high_nibble(high), low_nibble(high), high_nibble(low),
                  low_nibble(low));
  }
#ifdef HDMI_CEC_OSD_NAME_LENGTH
  ESP_LOGCONFIG(TAG, "  OSD name: %s", LOG_STR_ARG(OSD_NAME_REPLY + 1));
#endif
#ifdef USE_HDMI_CEC_DECODER
  ESP_LOGCONFIG(TAG, "  Decode messages: True");
#else
  ESP_LOGCONFIG(TAG, "  Decode messages: False");
#endif
#ifdef USE_HDMI_CEC_UART
  ESP_LOGCONFIG(TAG, "  Transmit: UART");
#endif
}

void HDMICEC::loop() {
  const uint8_t dropped = atomic_get(this->dropped_frames_);
  if (dropped != this->reported_dropped_frames_) {
    const uint8_t count = dropped - this->reported_dropped_frames_;
    ESP_LOGW(TAG, "%u received frame%s dropped (queue full or oversized)", count,
             count == 1 ? LOG_STR_LITERAL("") : LOG_STR_LITERAL("s"));
    this->reported_dropped_frames_ = dropped;
  }

  // One inbound frame per pass keeps the time spent in the automations bounded
  if (const Frame *frame = this->frames_queue_.front()) {
    this->handle_received_message_(frame);
    this->frames_queue_.pop_front();
  }

  // A frame being sent stays at the front of the queue until its attempts are over
  if (!this->send_queue_.is_empty()) {
    this->transmit_message_();
  }
  if (this->frames_queue_.is_empty() && this->send_queue_.is_empty()) {
    this->disable_loop();
  }
}

// Polling frames (header only) never get here: the receive interrupt answers them with the acknowledge
void HDMICEC::handle_received_message_(const Frame *frame) {
#ifdef ESPHOME_LOG_HAS_DEBUG
  char line[MESSAGE_LINE_LENGTH];
  frame->to_text(line, MESSAGE_LINE_LENGTH);
  ESP_LOGD(TAG, "Received: %s", line);
#endif
#ifdef HDMI_CEC_MESSAGE_CALLBACK_COUNT
  this->message_callbacks_.call(frame->initiator_addr(), frame->destination_addr(), frame->payload());
#endif
  // Only a frame directed at us from a registered device gets a built-in reply: a broadcast is
  // never answered (so an instance on the unregistered address 0xF answers nothing, though it may
  // still send), and an unregistered initiator cannot be answered directly
  if (!this->monitor_mode_ && !frame->is_broadcast() && frame->destination_addr() == this->address_ &&
      frame->initiator_addr() != Frame::BROADCAST_ADDRESS && !is_claimed(frame->opcode())) {
    this->reply_builtin_(frame);
  }
}

void HDMICEC::reply_builtin_(const Frame *frame) {
  const uint8_t source = frame->initiator_addr();
  const uint8_t opcode = frame->opcode();
  switch (opcode) {
    case OPCODE_FEATURE_ABORT:
      return;  // never answered
    case OPCODE_GET_CEC_VERSION:
      this->send(source, {OPCODE_CEC_VERSION, CEC_VERSION_1_4});
      return;
    case OPCODE_GIVE_PHYSICAL_ADDRESS:
      if (this->physical_address_ != UNSET_PHYSICAL_ADDRESS) {
        // Reported to everybody, with the device type the logical address stands for
        this->send(Frame::BROADCAST_ADDRESS,
                   {OPCODE_REPORT_PHYSICAL_ADDRESS, static_cast<uint8_t>(this->physical_address_ >> 8),
                    static_cast<uint8_t>(this->physical_address_), this->device_type_});
        return;
      }
      break;
#ifdef HDMI_CEC_OSD_NAME_LENGTH
    case OPCODE_GIVE_OSD_NAME:
      this->send(source, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(OSD_NAME_REPLY),
                                                  1 + HDMI_CEC_OSD_NAME_LENGTH));
      return;
#endif
    default:
      break;
  }
#ifdef USE_HDMI_CEC_FEATURE_ABORT
  if (is_response(opcode)) {
    return;
  }
  // Nothing here or in an automation answers it: tell the initiator, as the bus expects. <Abort> is a
  // test message that CEC requires to be refused
  this->send(source, {OPCODE_FEATURE_ABORT, opcode,
                      opcode == OPCODE_ABORT ? ABORT_REASON_REFUSED : ABORT_REASON_UNRECOGNIZED_OPCODE});
#endif
}

bool HDMICEC::send(uint8_t source, uint8_t destination, std::span<const uint8_t> payload) {
  if (this->monitor_mode_) {
    ESP_LOGW(TAG, "Monitor mode, not sending 0x%X->0x%X", source, destination);
    return false;
  }
  if (source > 0xf || destination > 0xf) {
    ESP_LOGE(TAG, "Send abort: logical address 0x%X->0x%X out of range", source, destination);
    return false;
  }
  if (payload.size() > Frame::MAX_PAYLOAD_LENGTH) {
    ESP_LOGE(TAG, "Send abort 0x%X->0x%X: payload of %zu bytes exceeds %zu", source, destination, payload.size(),
             Frame::MAX_PAYLOAD_LENGTH);
    return false;
  }
  Frame *frame = this->send_queue_.back();
  if (frame == nullptr) {
    ESP_LOGW(TAG, "Send queue full, frame 0x%X->0x%X dropped", source, destination);
    return false;
  }
  *frame = Frame(source, destination, payload);
  this->send_queue_.push_back();
  // Not enable_loop_soon_any_context(): send() is only called on the main loop (automations, lambdas
  // and the built-in replies), where this re-enables a sleeping loop at once
  this->enable_loop();
  return true;
}

void HDMICEC::transmit_message_() {
  // The edge first: an interrupt after micros() would leave it newer than now, and the difference would wrap
  const uint32_t last_edge = atomic_get(this->last_edge_us_);
  const uint32_t now = micros();
  const uint32_t since_last_edge = now - last_edge;
  if (this->transmitting_) {
    // The interrupt sees our own frame; wait for its end of message bit, or give up when the
    // bus went quiet without one
    if (!atomic_get(this->eom_received_) && since_last_edge < ABORTED_FRAME_US) {
      return;
    }
    this->transmitting_ = false;
    atomic_set(this->eom_received_, false);  // the end of our own frame is not a foreign one
    const Frame *frame = this->send_queue_.front();
    // A broadcast is acknowledged by nobody; a directed frame on every byte
    const bool bytes_ok = this->n_bytes_received_ == frame->size();
    const bool acks_ok = this->n_acks_received_ == (frame->is_broadcast() ? 0 : frame->size());
    if (bytes_ok && acks_ok) {
      ESP_LOGD(TAG, "Send frame success in %u attempt%s", this->transmit_attempts_,
               this->transmit_attempts_ > 1 ? LOG_STR_LITERAL("s") : LOG_STR_LITERAL(""));
    } else if (!bytes_ok) {
      ESP_LOGD(TAG, "Send frame incorrect on attempt %u, saw %u bytes but expected %zu", this->transmit_attempts_,
               this->n_bytes_received_, frame->size());
    } else {
      ESP_LOGD(TAG, "Send frame not acknowledged on attempt %u", this->transmit_attempts_);
    }
    this->finish_attempt_(bytes_ok && acks_ok);
  } else if (atomic_get(this->eom_received_)) {
    // Another device finished a frame; the standard asks a new initiator to wait after it
    this->required_idle_period_ = SIGNAL_FREE_TIME_AFTER_RECEIVE;
    atomic_set(this->eom_received_, false);
  }

  const Frame *frame = this->send_queue_.front();
  // An edge within the signal free time means the bus is in use or not yet free for us; a start
  // bit refused by a held line drives no edge, so that attempt is timed on its own
  if (frame == nullptr || since_last_edge < this->required_idle_period_ ||
      now - this->last_attempt_us_ < this->required_idle_period_) {
    return;
  }

  this->last_attempt_us_ = now;
  this->transmit_attempts_++;
#ifdef ESPHOME_LOG_HAS_DEBUG
  if (this->transmit_attempts_ == 1) {
    char line[MESSAGE_LINE_LENGTH];
    frame->to_text(line, MESSAGE_LINE_LENGTH);
    ESP_LOGD(TAG, "Sending: %s", line);
  }
#endif
  // The interrupt counts the bytes and acknowledge bits of our own frame
  this->n_bytes_received_ = 0;
  this->n_acks_received_ = 0;
  atomic_set(this->eom_received_, false);
  this->transmitting_ = true;
  if (!this->transmit_frame_(frame)) {
    // The line was held, or another initiator sent at the same time
    this->transmitting_ = false;
    this->finish_attempt_(false);
  }
  // Otherwise, a UART transmit can proceed in the background,
  // and the transmit acknowledge result arrives through the receiver interrupt
}

void HDMICEC::finish_attempt_(bool sent_ok) {
  this->required_idle_period_ = sent_ok ? SIGNAL_FREE_TIME_AFTER_XMIT_SUCCESS : SIGNAL_FREE_TIME_AFTER_XMIT_FAIL;
  if (!sent_ok) {
    if (this->transmit_attempts_ < MAX_ATTEMPTS) {
      return;  // the signal free time has to pass before the retry
    }
    ESP_LOGW(TAG, "Frame not sent after %u attempts, dropped", this->transmit_attempts_);
  }
  this->transmit_attempts_ = 0;
  this->send_queue_.pop_front();
}

bool HDMICEC::transmit_frame_(const Frame *frame) {
  if (!this->send_start_bit_()) {
    return false;
  }
  // The four initiator address bits, most significant first, watch for a collision with another
  // initiator that started at the same moment; a lower address wins by holding the line
  const uint8_t header = frame->bytes()[0];
  for (int8_t i = 7; i >= 4; i--) {
    if (!this->send_bit_((header >> i) & 0x1)) {
      ESP_LOGD(TAG, "Bus collision on sending initiator address 0x%X on attempt %u", frame->initiator_addr(),
               this->transmit_attempts_);
      return false;
    }
  }
  this->transmit_body_(frame);
  return true;
}

/// The bits sent for frame byte i, highest first from bit frame_first_bit(i): the byte, its end of
/// message bit and the acknowledge bit (sent high, the receiver pulls it low)
static uint16_t frame_bits(std::span<const uint8_t> bytes, size_t i) {
  return (static_cast<uint16_t>(bytes[i]) << 2) | (i == bytes.size() - 1 ? 0x2 : 0) | 0x1;
}
/// The header starts after its initiator address bits
static int8_t frame_first_bit(size_t i) { return i == 0 ? 5 : 9; }

// At 2083 baud one UART byte (start bit, 8 data bits, stop bit) spans two CEC bits of five UART
// bits each. The UART start bit is low and its stop bit high, so a byte always begins the first
// CEC bit low and ends the second one high; the data bits, sent least significant first, fill in
// the rest: a logical 0 is low for three UART bits, a logical 1 for one.
size_t encode_uart_body(const Frame &frame, uint8_t *out) {
  static constexpr uint8_t TWO_BITS_TO_UART_BYTE[4] PROGMEM = {0x8C, 0xEC, 0x8F, 0xEF};  // 00, 01, 10, 11
  size_t length = 0;
  const auto bytes = frame.bytes();
  for (size_t i = 0; i < bytes.size(); i++) {
    const uint16_t bits = frame_bits(bytes, i);
    for (int8_t pair = frame_first_bit(i) / 2; pair >= 0; pair--) {
      out[length++] = progmem_read_byte(&TWO_BITS_TO_UART_BYTE[(bits >> (2 * pair)) & 0x3]);
    }
  }
  return length;
}

#ifdef USE_HDMI_CEC_UART
void HDMICEC::transmit_body_(const Frame *frame) {
  uint8_t data[MAX_UART_BODY_LENGTH];
  this->uart_->write_array(data, encode_uart_body(*frame, data));
}
#else
void HDMICEC::transmit_body_(const Frame *frame) {
  const auto bytes = frame->bytes();
  for (size_t i = 0; i < bytes.size(); i++) {
    const uint16_t bits = frame_bits(bytes, i);
    for (int8_t bit = frame_first_bit(i); bit >= 0; bit--) {
      this->send_bit_((bits >> bit) & 0x1);
    }
  }
}
#endif

bool HDMICEC::send_start_bit_() {
  if (!this->isr_pin_.digital_read()) {
    ESP_LOGD(TAG, "Bus occupied before start bit on attempt %u", this->transmit_attempts_);
    return false;
  }
  this->set_pin_output_low_();
  delay_microseconds_safe(START_BIT_NOM_US);
  // Release the line and check that nobody else keeps it low
  this->set_pin_input_high_();
  delay_microseconds_safe(START_BIT_HIGH_US / 2);
  bool value = this->isr_pin_.digital_read();
  delay_microseconds_safe(START_BIT_HIGH_US / 2);
  value &= this->isr_pin_.digital_read();
  if (!value) {
    ESP_LOGD(TAG, "Bus collision on sending start bit on attempt %u", this->transmit_attempts_);
  }
  return value;
}

bool HDMICEC::send_bit_(bool bit_value) {
  const uint32_t start_us = micros();
  this->set_pin_output_low_();
  delay_microseconds_safe(bit_value ? HIGH_BIT_US : LOW_BIT_US);
  this->set_pin_input_high_();
  bool clear = true;
  if (bit_value) {
    // Sample in the middle of the safe sample period: a line still low means another initiator
    // is sending a logical 0 at the same time
    uint32_t elapsed = micros() - start_us;
    if (elapsed < SAFE_SAMPLE_US) {
      delay_microseconds_safe(SAFE_SAMPLE_US - elapsed);
    }
    clear = this->isr_pin_.digital_read();
  }
  const uint32_t elapsed = micros() - start_us;
  if (elapsed < TOTAL_BIT_US) {
    delay_microseconds_safe(TOTAL_BIT_US - elapsed);
  }
  return clear;
}

void IRAM_ATTR HDMICEC::send_ack_() {
  // The acknowledge has to start right at this falling edge; the timer releases the line
  this->set_pin_output_low_();
  this->start_ack_timer_();
}

#if defined(USE_ESP32)
bool HDMICEC::setup_ack_timer_() {
  gptimer_config_t config = {
      .clk_src = GPTIMER_CLK_SRC_DEFAULT,
      .direction = GPTIMER_COUNT_UP,
      .resolution_hz = 1000000,  // one tick per microsecond
  };
  if (gptimer_new_timer(&config, &this->ack_timer_) != ESP_OK) {
    return false;
  }
  gptimer_event_callbacks_t callbacks = {.on_alarm = HDMICEC::ack_timer_isr_s};
  // The alarm reloads the count to zero itself, so the interrupt only has to start the timer
  gptimer_alarm_config_t alarm = {
      .alarm_count = LOW_BIT_US, .reload_count = 0, .flags = {.auto_reload_on_alarm = true}};
  return gptimer_register_event_callbacks(this->ack_timer_, &callbacks, this) == ESP_OK &&
         gptimer_set_alarm_action(this->ack_timer_, &alarm) == ESP_OK && gptimer_enable(this->ack_timer_) == ESP_OK;
}

void IRAM_ATTR HDMICEC::start_ack_timer_() { gptimer_start(this->ack_timer_); }

bool IRAM_ATTR HDMICEC::ack_timer_isr_s(gptimer_handle_t timer, const gptimer_alarm_event_data_t *edata, void *arg) {
  auto *self = static_cast<HDMICEC *>(arg);
  self->set_pin_input_high_();
  gptimer_stop(timer);
  return false;  // no task to wake
}

#elif defined(USE_ESP8266)
static constexpr uint32_t TIMER1_TICKS_PER_US = 5;  // TIM_DIV16 of the 80 MHz clock

bool HDMICEC::setup_ack_timer_() {
  ack_timer_owner = this;
  timer1_isr_init();
  timer1_attachInterrupt(HDMICEC::ack_timer_isr_s);
  timer1_enable(TIM_DIV16, TIM_EDGE, TIM_SINGLE);  // a write arms one shot
  return true;
}

void IRAM_ATTR HDMICEC::start_ack_timer_() { timer1_write(LOW_BIT_US * TIMER1_TICKS_PER_US); }

void IRAM_ATTR HDMICEC::ack_timer_isr_s() { ack_timer_owner->set_pin_input_high_(); }

#elif defined(USE_RP2040)
bool HDMICEC::setup_ack_timer_() {
  this->ack_alarm_ = hardware_alarm_claim_unused(false);
  if (this->ack_alarm_ < 0) {
    return false;  // every hardware alarm is taken
  }
  ack_timer_owner = this;
  hardware_alarm_set_callback(this->ack_alarm_, HDMICEC::ack_timer_isr_s);
  return true;
}

void IRAM_ATTR HDMICEC::start_ack_timer_() {
  hardware_alarm_set_target(this->ack_alarm_, make_timeout_time_us(LOW_BIT_US));
}

void IRAM_ATTR HDMICEC::ack_timer_isr_s(uint alarm_num) { ack_timer_owner->set_pin_input_high_(); }

#else
bool HDMICEC::setup_ack_timer_() { return true; }

// Without a one-shot timer the interrupt holds the line itself
void IRAM_ATTR HDMICEC::start_ack_timer_() {
  delay_microseconds_safe(LOW_BIT_US);
  this->set_pin_input_high_();
}
#endif

void IRAM_ATTR HDMICEC::gpio_isr_s(HDMICEC *self) { self->gpio_isr_(); }

void IRAM_ATTR HDMICEC::gpio_isr_() {
  const uint32_t now = micros();
  const bool level = this->isr_pin_.digital_read();
  if (level == this->prev_pin_level_) {
    return;  // a mode change of the pin, not a bus edge
  }
  this->prev_pin_level_ = level;
  atomic_set(this->last_edge_us_, now);

  if (!level) {
    // Falling edge: the start of a low period
    if (now - this->last_falling_edge_us_ > START_BIT_NOM_US + TOTAL_BIT_US) {
      // The bus was quiet; whatever was gathered belongs to an aborted frame
      this->reset_receiver_();
    }
    this->last_falling_edge_us_ = now;
    if (this->recv_ack_queued_) {
      // Acknowledge by stretching this low period
      this->send_ack_();
      this->recv_ack_queued_ = false;
    }
    return;
  }

  // Rising edge: the low period tells the bit value
  const uint32_t pulse_duration = now - this->last_falling_edge_us_;
  if (pulse_duration > START_BIT_MIN_US) {
    this->reset_receiver_();
    this->receiver_state_ = ReceiverState::RECEIVER_STATE_RECEIVING_BYTE;
    // Without a free slot the frame is neither acknowledged nor delivered, so its initiator retries
    this->recv_frame_ = this->frames_queue_.back();
    if (this->recv_frame_ != nullptr) {
      this->recv_frame_->clear();
    }
    return;
  }
  if (pulse_duration < HIGH_BIT_MIN_US / 4) {
    return;  // glitch
  }
  const bool value = pulse_duration <= SAFE_SAMPLE_US;
  // Our own frame is on the bus until its end of message; send() may give it any initiator address
  const bool own_frame = this->transmitting_ && !atomic_get(this->eom_received_);

  switch (this->receiver_state_) {
    case ReceiverState::RECEIVER_STATE_IDLE:
      break;

    case ReceiverState::RECEIVER_STATE_RECEIVING_BYTE:
      this->recv_byte_ = (this->recv_byte_ << 1) | value;
      if (++this->recv_bit_counter_ == 8) {
        if (this->recv_length_++ == 0) {
          this->recv_header_ = this->recv_byte_;
        }
        if (this->recv_frame_ != nullptr && !this->recv_frame_->push_back(this->recv_byte_)) {
          this->recv_frame_ = nullptr;  // longer than the bus allows: corrupt, do not deliver it
        }
        this->recv_bit_counter_ = 0;
        this->receiver_state_ = ReceiverState::RECEIVER_STATE_WAITING_FOR_EOM;
      }
      break;

    case ReceiverState::RECEIVER_STATE_WAITING_FOR_EOM:
      this->recv_eom_ = value;
      // A frame for us is acknowledged on the next bit, unless there is no room for it (so its
      // initiator retries) or it is our own, which includes a polling message from a device
      // claiming our logical address. A polling message for us (header only) needs no room, and
      // goes unacknowledged only when nobody holds the address
      if (!this->monitor_mode_ && !own_frame && (this->recv_frame_ != nullptr || (value && this->recv_length_ == 1)) &&
          (this->recv_header_ & 0xf) == this->address_ && (this->recv_header_ >> 4) != this->address_) {
        this->recv_ack_queued_ = true;
      }
      this->receiver_state_ = ReceiverState::RECEIVER_STATE_WAITING_FOR_ACK;
      break;

    case ReceiverState::RECEIVER_STATE_WAITING_FOR_ACK:
      if (own_frame) {
        // A low acknowledge bit means the addressed device took the byte
        // (for a broadcast it means some device refused it)
        this->n_bytes_received_++;
        if (!value) {
          this->n_acks_received_++;
        }
      }
      if (!this->recv_eom_) {
        this->receiver_state_ = ReceiverState::RECEIVER_STATE_RECEIVING_BYTE;
        break;
      }
      atomic_set(this->eom_received_, true);  // publishes the tally above to loop()
      // The application only gets frames that are not our own and not a polling message (header
      // only), which the acknowledge answered already, and that are addressed to us unless
      // promiscuous
      const uint8_t destination = this->recv_header_ & 0xf;
      const bool wanted = this->recv_length_ > 1 && !own_frame && (this->recv_header_ >> 4) != this->address_ &&
                          (this->promiscuous_mode_ || destination == 0xf || destination == this->address_);
      if (!wanted) {
        // nothing to deliver
      } else if (this->recv_frame_ == nullptr) {
        atomic_set<uint8_t>(this->dropped_frames_, atomic_get(this->dropped_frames_) + 1);
      } else {
        this->frames_queue_.push_back();
        this->enable_loop_soon_any_context();
      }
      this->reset_receiver_();
      break;
  }
}

void IRAM_ATTR HDMICEC::reset_receiver_() {
  this->receiver_state_ = ReceiverState::RECEIVER_STATE_IDLE;
  this->recv_bit_counter_ = 0;
  this->recv_length_ = 0;
  this->recv_ack_queued_ = false;
  this->recv_frame_ = nullptr;
}

}  // namespace esphome::hdmi_cec
