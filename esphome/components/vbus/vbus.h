#pragma once

#include "esphome/core/component.h"
#include "esphome/components/uart/uart.h"
#ifdef USE_VBUS_TX
#include "vbus_tx.h"
#endif
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cstddef>
#include <utility>
#include <vector>

namespace esphome::vbus {

class VBus;

class VBusListener {
 public:
  // Called from the hub's dump_config(); not dump_config() so Component children don't print twice
  virtual void dump_child_config() {}
  void set_command(uint16_t command) { this->command_ = command; }
  void set_source(uint16_t source) { this->source_ = source; }
  void set_dest(uint16_t dest) { this->dest_ = dest; }

  void on_message(uint16_t command, uint16_t source, uint16_t dest, const std::vector<uint8_t> &message);

 protected:
  static constexpr uint32_t SHORT_PAYLOAD_LOG_INTERVAL_MS = 60000;

  RateLimiter<SHORT_PAYLOAD_LOG_INTERVAL_MS> short_payload_log_;
  uint16_t command_{0xffff};
  uint16_t source_{0xffff};
  uint16_t dest_{0xffff};

  bool check_payload_size_(size_t actual, size_t expected);
  // Logs the source, destination and command filter; 0xffff means any.
  void dump_filter_();
  virtual void handle_message(const std::vector<uint8_t> &message) = 0;
};

class VBus final : public uart::UARTDevice, public Component {
 public:
  void dump_config() override;
  void loop() override;

  bool can_request_bus() const {
#ifdef USE_VBUS_TX
    return this->transmitter_ != nullptr && this->transmitter_->can_request_bus();
#else
    return false;
#endif
  }

  SLOT_LIST(VBusListener, listeners_, register_listener, VBUS_LISTENER_COUNT)
#ifdef USE_VBUS_TX
  void set_transmitter(VBusTransmitter *transmitter) { this->transmitter_ = transmitter; }
#ifdef USE_VBUS_SEND_ACTION
  bool request_datagram(uint16_t command, uint16_t value_id, uint32_t value, bool expect_reply = true,
                        std::optional<uint16_t> destination = {}, DatagramResponseHandler response = nullptr,
                        DatagramErrorHandler error = nullptr) {
    return this->transmitter_ != nullptr &&
           this->transmitter_->request_datagram(command, value_id, value, expect_reply, destination, response, error);
  }
#endif
#endif
#ifdef USE_VBUS_DATAGRAM
  template<typename F> void add_on_datagram_callback(F &&callback) {
    this->datagram_callback_.add(std::forward<F>(callback));
  }
#endif

 protected:
  // A telegram is <sync 0xaa> <9 or 15 byte header> [<6 byte frame> ...]; every other byte is 7-bit,
  // so a byte with bit 7 set that is not the sync byte always aborts the telegram in progress.
  enum class ParseState : uint8_t { PARSE_STATE_IDLE, PARSE_STATE_HEADER, PARSE_STATE_FRAMES };

#ifdef USE_VBUS_TX
  friend class VBusTransmitter;
  // No telegram is being parsed.
  bool rx_idle_() const { return this->state_ == ParseState::PARSE_STATE_IDLE; }
  VBusTransmitter *transmitter_{nullptr};
#endif
  uint32_t last_rx_ms_{0};
  std::vector<uint8_t> buffer_;
#ifdef USE_VBUS_DATAGRAM
  CallbackManager<void(uint16_t, uint16_t, uint16_t, uint16_t, uint32_t)> datagram_callback_;
#endif
  uint16_t source_{0};
  uint16_t dest_{0};
  uint16_t command_{0};
  ParseState state_{ParseState::PARSE_STATE_IDLE};
  uint8_t protocol_{0};
  uint8_t frames_{0};
  uint8_t cframe_{0};
  uint8_t fbcount_{0};
  uint8_t fbytes_[6]{};
};

// A built-in model: each configured entity reads one field of the payload. Code generation passes
// the model name, the payload size the model needs and a flash table with one Field per entity, from
// the tables in the platform's Python file. Format says how the field is decoded and is platform specific.
template<typename Entity, typename Format> class DeltaSolListener final : public VBusListener {
 public:
  struct Field {
    Entity *entity;
    uint8_t offset;
    Format format;
  };

  DeltaSolListener(const LogString *model, uint8_t payload_size) : payload_size_(payload_size), model_(model) {}
  // Defined by each entity platform, which knows how to log and decode its entity type.
  void dump_child_config() override;

  // The generated flash table must outlive the listener.
  template<size_t N> void set_fields(const Field (&fields)[N]) {
    static_assert(N <= UINT8_MAX);
    this->fields_ = fields;
    this->field_count_ = N;
  }

 protected:
  uint8_t payload_size_;
  uint8_t field_count_{0};
  const LogString *model_;
  const Field *fields_{nullptr};

  // `stored` is still in flash, so each platform reads it with progmem_load().
  void publish_field_(const Field &stored, const std::vector<uint8_t> &message);
  void handle_message(const std::vector<uint8_t> &message) override {
    if (!this->check_payload_size_(message.size(), this->payload_size_))
      return;
    for (size_t i = 0; i < this->field_count_; i++)
      this->publish_field_(this->fields_[i], message);
  }
};

// A `custom` model entity whose value comes from a lambda run on the payload.
template<typename Entity, typename Value> class VBusCustomSubEntity final : public Entity {
 public:
  using message_parser_t = Value (*)(const std::vector<uint8_t> &);
  void set_message_parser(message_parser_t parser) { this->message_parser_ = parser; }
  void parse_message(const std::vector<uint8_t> &message) { this->publish_state(this->message_parser_(message)); }

 protected:
  message_parser_t message_parser_{nullptr};
};

// The `custom` model: any number of lambda entities fed from telegrams that match the filter.
template<typename Sub> class VBusCustomListener final : public VBusListener {
 public:
  // Defined by each entity platform, which knows how to log its entity type.
  void dump_child_config() override;
  void set_entities(std::vector<Sub *> entities) { this->entities_ = std::move(entities); }

 protected:
  std::vector<Sub *> entities_;
  void handle_message(const std::vector<uint8_t> &message) override {
    for (Sub *entity : this->entities_)
      entity->parse_message(message);
  }
};

}  // namespace esphome::vbus
