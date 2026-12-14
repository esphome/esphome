#pragma once

#include <array>
#include <atomic>
#include <initializer_list>
#include <span>

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/defines.h"
#include "esphome/core/gpio.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32
#include "driver/gptimer.h"
#endif
#ifdef USE_RP2040
#include <hardware/timer.h>
#endif

#ifdef USE_HDMI_CEC_UART
namespace esphome::uart {
class UARTComponent;
}
#endif

namespace esphome::hdmi_cec {

// Generated from the configuration, in flash
#ifdef HDMI_CEC_OSD_NAME_LENGTH
// The <Set OSD Name> reply: its opcode 0x47 ('G'), then the name
extern const char OSD_NAME_REPLY[] PROGMEM;
#endif
#ifdef HDMI_CEC_CLAIMED_OPCODE_COUNT
extern const uint8_t CLAIMED_OPCODES[] PROGMEM;
#endif

// Opcode values of cec messages, according to HDMI CEC specification
enum Opcode : uint8_t {
  OPCODE_FEATURE_ABORT = 0x00,
  OPCODE_IMAGE_VIEW_ON = 0x04,
  OPCODE_TUNER_STEP_INCREMENT = 0x05,
  OPCODE_TUNER_STEP_DECREMENT = 0x06,
  OPCODE_TUNER_DEVICE_STATUS = 0x07,
  OPCODE_GIVE_TUNER_DEVICE_STATUS = 0x08,
  OPCODE_RECORD_ON = 0x09,
  OPCODE_RECORD_STATUS = 0x0A,
  OPCODE_RECORD_OFF = 0x0B,
  OPCODE_TEXT_VIEW_ON = 0x0D,
  OPCODE_RECORD_TV_SCREEN = 0x0F,
  OPCODE_GIVE_DECK_STATUS = 0x1A,
  OPCODE_DECK_STATUS = 0x1B,
  OPCODE_SET_MENU_LANGUAGE = 0x32,
  OPCODE_CLEAR_ANALOG_TIMER = 0x33,
  OPCODE_SET_ANALOG_TIMER = 0x34,
  OPCODE_TIMER_STATUS = 0x35,
  OPCODE_STANDBY = 0x36,
  OPCODE_PLAY = 0x41,
  OPCODE_DECK_CONTROL = 0x42,
  OPCODE_TIMER_CLEARED_STATUS = 0x43,
  OPCODE_USER_CONTROL_PRESSED = 0x44,
  OPCODE_USER_CONTROL_RELEASED = 0x45,
  OPCODE_GIVE_OSD_NAME = 0x46,
  OPCODE_SET_OSD_NAME = 0x47,
  OPCODE_SET_OSD_STRING = 0x64,
  OPCODE_SET_TIMER_PROGRAM_TITLE = 0x67,
  OPCODE_SYSTEM_AUDIO_MODE_REQUEST = 0x70,
  OPCODE_GIVE_AUDIO_STATUS = 0x71,
  OPCODE_SET_SYSTEM_AUDIO_MODE = 0x72,
  OPCODE_REPORT_AUDIO_STATUS = 0x7A,
  OPCODE_GIVE_SYSTEM_AUDIO_MODE_STATUS = 0x7D,
  OPCODE_SYSTEM_AUDIO_MODE_STATUS = 0x7E,
  OPCODE_ROUTING_CHANGE = 0x80,
  OPCODE_ROUTING_INFORMATION = 0x81,
  OPCODE_ACTIVE_SOURCE = 0x82,
  OPCODE_GIVE_PHYSICAL_ADDRESS = 0x83,
  OPCODE_REPORT_PHYSICAL_ADDRESS = 0x84,
  OPCODE_REQUEST_ACTIVE_SOURCE = 0x85,
  OPCODE_SET_STREAM_PATH = 0x86,
  OPCODE_DEVICE_VENDOR_ID = 0x87,
  OPCODE_VENDOR_COMMAND = 0x89,
  OPCODE_VENDOR_REMOTE_BUTTON_DOWN = 0x8A,
  OPCODE_VENDOR_REMOTE_BUTTON_UP = 0x8B,
  OPCODE_GIVE_DEVICE_VENDOR_ID = 0x8C,
  OPCODE_MENU_REQUEST = 0x8D,
  OPCODE_MENU_STATUS = 0x8E,
  OPCODE_GIVE_DEVICE_POWER_STATUS = 0x8F,
  OPCODE_REPORT_POWER_STATUS = 0x90,
  OPCODE_GET_MENU_LANGUAGE = 0x91,
  OPCODE_SELECT_ANALOGUE_SERVICE = 0x92,
  OPCODE_SELECT_DIGITAL_SERVICE = 0x93,
  OPCODE_SET_DIGITAL_TIMER = 0x97,
  OPCODE_CLEAR_DIGITAL_TIMER = 0x99,
  OPCODE_SET_AUDIO_RATE = 0x9A,
  OPCODE_INACTIVE_SOURCE = 0x9D,
  OPCODE_CEC_VERSION = 0x9E,
  OPCODE_GET_CEC_VERSION = 0x9F,
  OPCODE_VENDOR_COMMAND_WITH_ID = 0xA0,
  OPCODE_CLEAR_EXTERNAL_TIMER = 0xA1,
  OPCODE_SET_EXTERNAL_TIMER = 0xA2,
  OPCODE_REPORT_SHORT_AUDIO_DESCRIPTOR = 0xA3,
  OPCODE_REQUEST_SHORT_AUDIO_DESCRIPTOR = 0xA4,
  OPCODE_INITIATE_ARC = 0xC0,
  OPCODE_REPORT_ARC_INITIATED = 0xC1,
  OPCODE_REPORT_ARC_TERMINATED = 0xC2,
  OPCODE_REQUEST_ARC_INITIATION = 0xC3,
  OPCODE_REQUEST_ARC_TERMINATION = 0xC4,
  OPCODE_TERMINATE_ARC = 0xC5,
  OPCODE_CDC_MESSAGE = 0xF8,
  OPCODE_ABORT = 0xFF
};

// Release/acquire store and load. The read-modify-write forms of std::atomic are not available on
// every target (the ESP8266 has none), so a writer computes the new value itself; that is safe here
// because every atomic in this component has exactly one writer.
template<typename T> inline ESPHOME_ALWAYS_INLINE void atomic_set(std::atomic<T> &atom, T value) {
  atom.store(value, std::memory_order_release);
}
template<typename T> inline ESPHOME_ALWAYS_INLINE T atomic_get(const std::atomic<T> &atom) {
  return atom.load(std::memory_order_acquire);
}

/// One CEC bus message: a header byte with the initiator and destination addresses, then up to
/// 15 payload bytes of which the first is the opcode. Fixed storage, so the receive interrupt
/// never allocates.
class Frame {
 public:
  static constexpr size_t MAX_LENGTH = 16;  // HDMI-CEC 1.4
  static constexpr size_t MAX_PAYLOAD_LENGTH = MAX_LENGTH - 1;
  static constexpr uint8_t BROADCAST_ADDRESS = 0xF;  // also the address of an unregistered device

  Frame() = default;
  /// The payload, in RAM or flash, is at most MAX_PAYLOAD_LENGTH bytes; send() checks that
  Frame(uint8_t initiator_addr, uint8_t destination_addr, std::span<const uint8_t> payload);

#ifdef ESPHOME_LOG_HAS_DEBUG
#ifdef USE_HDMI_CEC_DECODER
  /// The longest decoded text, which cec_decoder.cpp checks against its tables
  static constexpr size_t DECODED_TEXT_LENGTH = 279;
  /// The bytes in hex, a space, then the decoded text in quotes
  static constexpr size_t TEXT_SIZE = format_hex_pretty_size(MAX_LENGTH) + 3 + DECODED_TEXT_LENGTH;
#else
  static constexpr size_t TEXT_SIZE = format_hex_pretty_size(MAX_LENGTH);
#endif
  /// The frame as text for the debug log
  void to_text(char (&line)[TEXT_SIZE]) const;
#endif
  ESPHOME_ALWAYS_INLINE uint8_t initiator_addr() const { return this->data_[0] >> 4; }
  ESPHOME_ALWAYS_INLINE uint8_t destination_addr() const { return this->data_[0] & 0xf; }
  ESPHOME_ALWAYS_INLINE bool is_broadcast() const { return this->destination_addr() == BROADCAST_ADDRESS; }
  ESPHOME_ALWAYS_INLINE size_t size() const { return this->size_; }
  // No size check: a frame without an opcode is a poll, acknowledged in the interrupt and never handled
  ESPHOME_ALWAYS_INLINE uint8_t opcode() const { return this->data_[1]; }
  std::span<const uint8_t> bytes() const { return {this->data_.data(), this->size_}; }
  /// The bytes after the header, starting with the opcode
  std::span<const uint8_t> payload() const { return this->bytes().subspan(1); }
  ESPHOME_ALWAYS_INLINE void clear() { this->size_ = 0; }
  /// False when the frame is full already; the bus allows no more
  ESPHOME_ALWAYS_INLINE bool push_back(uint8_t data) {
    if (this->size_ == MAX_LENGTH) {
      return false;
    }
    this->data_[this->size_++] = data;
    return true;
  }

 protected:
  std::array<uint8_t, MAX_LENGTH> data_{};
  uint8_t size_{0};
};

/// The most UART bytes encode_uart_body() writes: ten CEC bits per frame byte, two per UART byte,
/// minus the initiator address
static constexpr size_t MAX_UART_BODY_LENGTH = Frame::MAX_LENGTH * 5 - 2;
/// The UART bytes that send a frame after its initiator address bits, at 2083 baud; returns how
/// many it wrote to out
size_t encode_uart_body(const Frame &frame, uint8_t *out);

/// A queue of frames between one producer and one consumer, for instance the receive interrupt and
/// loop(). The indices run freely and each is written by one side only, so no lock is needed.
/// back() hands out a slot to fill and push_back() commits it; front() and pop_front() do the same
/// on the reading side.
template<size_t SIZE> class FrameRingBuffer {
  static_assert((SIZE & (SIZE - 1)) == 0, "SIZE must be a power of two");

 public:
  ESPHOME_ALWAYS_INLINE Frame *front() { return this->is_empty() ? nullptr : this->slot_(this->front_inx_); }
  ESPHOME_ALWAYS_INLINE void pop_front() { this->advance_(this->front_inx_); }
  ESPHOME_ALWAYS_INLINE Frame *back() { return this->count_() == SIZE ? nullptr : this->slot_(this->back_inx_); }
  ESPHOME_ALWAYS_INLINE void push_back() { this->advance_(this->back_inx_); }
  ESPHOME_ALWAYS_INLINE bool is_empty() const { return this->count_() == 0; }

 protected:
  ESPHOME_ALWAYS_INLINE uint8_t count_() const {
    return static_cast<uint8_t>(atomic_get(this->back_inx_) - atomic_get(this->front_inx_));
  }
  ESPHOME_ALWAYS_INLINE Frame *slot_(const std::atomic<uint8_t> &inx) { return &this->store_[atomic_get(inx) % SIZE]; }
  ESPHOME_ALWAYS_INLINE void advance_(std::atomic<uint8_t> &inx) {
    atomic_set<uint8_t>(inx, static_cast<uint8_t>(atomic_get(inx) + 1));
  }

  std::array<Frame, SIZE> store_{};
  std::atomic<uint8_t> front_inx_{0};
  std::atomic<uint8_t> back_inx_{0};
};

/// The HDMI-CEC bus on one GPIO pin. The receive interrupt decodes the edges of every frame,
/// including those this device sends, and queues complete frames for loop(); loop() runs the
/// on_message automations and transmits queued frames, one blocking bit-banged attempt per pass.
class HDMICEC : public Component {
 public:
  /// device_type: the CEC device type of the logical address, for <Report Physical Address>
  HDMICEC(InternalGPIOPin *pin, uint8_t address, uint8_t device_type)
      : pin_(pin), address_(address), device_type_(device_type) {}
  void setup() override;
  void dump_config() override;
  void loop() override;

  void set_promiscuous_mode(bool promiscuous) { this->promiscuous_mode_ = promiscuous; }
  void set_monitor_mode(bool monitor_mode) { this->monitor_mode_ = monitor_mode; }
  /// Answer "Give Physical Address" with this address and the device type of the logical address.
  /// A lambda may change it at run time, for instance after reading it from the HDMI sink's EDID
  void set_physical_address(uint16_t physical_address) { this->physical_address_ = physical_address; }
  uint16_t get_physical_address() const { return this->physical_address_; }
  uint8_t get_address() const { return this->address_; }
#ifdef USE_HDMI_CEC_UART
  /// Send the frame body from this UART (its TX pin on the line through a diode) instead of bit-banging it
  void set_uart(uart::UARTComponent *uart) { this->uart_ = uart; }
#endif
#ifdef HDMI_CEC_MESSAGE_CALLBACK_COUNT
  /// Called with the initiator, the destination and the payload (opcode first) of every received
  /// frame; the payload is only valid during the call
  template<typename F> void add_on_message_callback(F &&callback) {
    this->message_callbacks_.add(std::forward<F>(callback));
  }
#endif

  /// Queue a frame for transmission; false when the queue is full or in monitor mode
  bool send(uint8_t source, uint8_t destination, std::span<const uint8_t> payload);
  bool send(uint8_t destination, std::span<const uint8_t> payload) {
    return this->send(this->address_, destination, payload);
  }
  /// For lambdas: id(cec).send(0x0, {0x44, 0x41});
  bool send(uint8_t destination, std::initializer_list<uint8_t> payload) {
    return this->send(destination, std::span<const uint8_t>(payload.begin(), payload.size()));
  }
  bool send(uint8_t source, uint8_t destination, std::initializer_list<uint8_t> payload) {
    return this->send(source, destination, std::span<const uint8_t>(payload.begin(), payload.size()));
  }

 protected:
  enum class ReceiverState : uint8_t {
    RECEIVER_STATE_IDLE,
    RECEIVER_STATE_RECEIVING_BYTE,
    RECEIVER_STATE_WAITING_FOR_EOM,
    RECEIVER_STATE_WAITING_FOR_ACK,
  };

  // Receive side, in the interrupt
  static void gpio_isr_s(HDMICEC *self);
  void gpio_isr_();
  void reset_receiver_();
  /// Pull the line low for the acknowledge bit of a frame addressed to us
  void send_ack_();
  // A hardware one-shot timer releases the line after the acknowledge bit (gptimer on the ESP32,
  // timer 1 on the ESP8266, a hardware alarm on the RP2040), so the interrupt returns at once;
  // without one the interrupt holds the line for the 1.5 ms itself
  bool setup_ack_timer_();
  void start_ack_timer_();
#ifdef USE_ESP32
  static bool ack_timer_isr_s(gptimer_handle_t timer, const gptimer_alarm_event_data_t *edata, void *arg);
#endif
#ifdef USE_ESP8266
  static void ack_timer_isr_s();
#endif
#ifdef USE_RP2040
  static void ack_timer_isr_s(uint alarm_num);
#endif

  /// The built-in replies to a frame directed at us that no automation claims
  void reply_builtin_(const Frame *frame);

  // Transmit side, in loop()
  void transmit_message_();
  /// Keep the frame for another attempt, or drop it once the attempts are used up
  void finish_attempt_(bool sent_ok);
  /// Drive the frame onto the line; false when another initiator sent at the same time
  bool transmit_frame_(const Frame *frame);
  bool send_start_bit_();
  /// Send one bit; false when a logical 1 found the line held low by another initiator
  bool send_bit_(bool bit_value);
  /// Drive the frame after the initiator address: bit-banged, or from the UART, five UART bits
  /// per CEC bit, while loop() goes on
  void transmit_body_(const Frame *frame);
  ESPHOME_ALWAYS_INLINE void set_pin_input_high_() { this->isr_pin_.pin_mode(gpio::FLAG_INPUT | gpio::FLAG_PULLUP); }
  ESPHOME_ALWAYS_INLINE void set_pin_output_low_() {
    this->isr_pin_.pin_mode(gpio::FLAG_OUTPUT | gpio::FLAG_OPEN_DRAIN);
    this->isr_pin_.digital_write(false);
  }
  void handle_received_message_(const Frame *frame);

  static constexpr size_t QUEUE_SIZE = 4;
  // Each queue is 70 bytes, so two single-byte fields follow each to fill the alignment gap
  FrameRingBuffer<QUEUE_SIZE> frames_queue_;  // received, interrupt to loop()
  uint8_t recv_bit_counter_{0};
  uint8_t recv_byte_{0};
  FrameRingBuffer<QUEUE_SIZE> send_queue_;  // to send, both ends on loop()
  uint8_t transmit_attempts_{0};
  uint8_t reported_dropped_frames_{0};
#ifdef HDMI_CEC_MESSAGE_CALLBACK_COUNT
  StaticCallbackManager<HDMI_CEC_MESSAGE_CALLBACK_COUNT, void(uint8_t, uint8_t, std::span<const uint8_t>)>
      message_callbacks_;
#endif
  InternalGPIOPin *pin_;
  ISRInternalGPIOPin isr_pin_;
#ifdef USE_HDMI_CEC_UART
  uart::UARTComponent *uart_{nullptr};
#endif
#ifdef USE_ESP32
  gptimer_handle_t ack_timer_{nullptr};
#endif
#ifdef USE_RP2040
  int ack_alarm_{-1};
#endif

  // The word-sized fields come first and the single-byte ones form one run, so nothing is padded
  std::atomic<uint32_t> last_edge_us_{0};  // the bus is busy until this is some time ago; interrupt writes
  Frame *recv_frame_{nullptr};             // interrupt only; null when the queue was full or the frame too long
  uint32_t last_falling_edge_us_{0};       // interrupt only
  uint32_t last_attempt_us_{0};            // loop() only; a refused start bit drives no edge, so it is timed here
  uint16_t required_idle_period_{0};       // loop() only
  uint16_t physical_address_{UNSET_PHYSICAL_ADDRESS};

  // Shared with the interrupt. The tally of our own frame is written by the interrupt while
  // transmitting_ is set and no end of message has passed yet; loop() reads it once eom_received_
  // says the frame is over
  std::atomic<bool> eom_received_{false};  // set for every frame, ours or not
  std::atomic<uint8_t> dropped_frames_{0};
  uint8_t n_bytes_received_{0};
  uint8_t n_acks_received_{0};
  bool transmitting_{false};

  // Receive state, interrupt only
  uint8_t recv_header_{0};  // kept outside the frame so a dropped frame can still be judged
  uint8_t recv_length_{0};
  ReceiverState receiver_state_{ReceiverState::RECEIVER_STATE_IDLE};
  bool recv_eom_{false};
  bool recv_ack_queued_{false};
  bool prev_pin_level_{true};

  uint8_t address_;  // logical address, Frame::BROADCAST_ADDRESS when only listening
  uint8_t device_type_;
  bool promiscuous_mode_{false};
  bool monitor_mode_{false};

  static constexpr uint16_t UNSET_PHYSICAL_ADDRESS = 0xFFFF;  // the bus reserves this value
};

}  // namespace esphome::hdmi_cec
