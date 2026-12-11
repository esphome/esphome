#pragma once

#include "esphome/components/modbus/modbus.h"
#include "esphome/components/modbus/modbus_helpers.h"
#include "esphome/core/automation.h"

#include <span>
#include <vector>

namespace esphome::modbus_client {

/// The generated handler for on_sent, on_no_response and on_not_sent: the request's address and PDU.
using request_callback_t = void (*)(const uint8_t &, const std::span<const uint8_t> &);
/// The generated on_error handler: the request's address and PDU, then the exception code.
using error_callback_t = void (*)(const uint8_t &, const std::span<const uint8_t> &, const modbus::ExceptionCode &);

/// Shared base for the modbus_client actions. Each ACTION INSTANCE is its own modbus::ModbusClientDevice:
/// the hub routes every reply (or its lack) straight back to the action that sent it, so there is no
/// central client object and no request matching. The device address is templatable; it is stamped on the
/// device at play() time; the hub routes each reply by device pointer, so a changed address never
/// mis-routes an earlier reply. The handlers wired here and send's on_response get `address` first: the
/// address of their own request, which the hub takes from its frame, so overlapping sends each report their own.
template<typename... Ts> class ClientActionBase : public Action<Ts...>, public modbus::ModbusClientDevice {
 public:
  TEMPLATABLE_VALUE(uint8_t, target_address)  // the modbus device address

#ifdef USE_MODBUS_CLIENT_ON_SENT
  void set_on_sent(request_callback_t callback) { this->on_sent_ = callback; }
#endif
#ifdef USE_MODBUS_CLIENT_ON_ERROR
  void set_on_error(error_callback_t callback) { this->on_error_ = callback; }
#endif
#ifdef USE_MODBUS_CLIENT_ON_NO_RESPONSE
  void set_on_no_response(request_callback_t callback) { this->on_no_response_ = callback; }
#endif
#ifdef USE_MODBUS_CLIENT_ON_NOT_SENT
  void set_on_not_sent(request_callback_t callback) { this->on_not_sent_ = callback; }
#endif

  /// The retry decision for on_no_response: given the request (address, PDU), return true to have the hub re-queue
  /// the frame. Set from the lambda form or a then: automation's nested retry lambda; may coexist with
  /// the on_no_response handler (actions run, then this decides the retry).
  using retry_func_t = bool (*)(uint8_t, std::span<const uint8_t>);
  void set_retry(retry_func_t f) { this->retry_func_ = f; }

  /// The frame was written to the wire: fires once per transmission, before any reply, and never for a
  /// send that ended in on_not_sent. request_pdu is the PDU sent (function code + data).
  void on_sent(uint8_t address, std::span<const uint8_t> request_pdu) override {
#ifdef USE_MODBUS_CLIENT_ON_SENT
    if (this->on_sent_ != nullptr)
      this->on_sent_(address, request_pdu);
#endif
  }
  /// Never reached the wire, from either of two sources. The hub calls this for a request it accepted
  /// and then dropped, which happens only when clear_tx_queue_for_address() retires it - a modbus
  /// device going offline, say. Everything the hub refuses at the door instead returns false from
  /// queue_pdu() with no callback at all, so send_or_resolve_() below turns those into this same
  /// callback: a full queue, a duplicate write, or an empty PDU from a rejecting builder.
  void on_not_sent(uint8_t address, std::span<const uint8_t> request_pdu) override {
#ifdef USE_MODBUS_CLIENT_ON_NOT_SENT
    if (this->on_not_sent_ != nullptr)
      this->on_not_sent_(address, request_pdu);
#endif
  }
  /// A Modbus exception reply. Lives here beside its handler so every action subclass gets the pairing:
  /// register_client_action() wires on_error for all of them, so a derived class must not have to
  /// remember the override.
  void on_error(uint8_t address, std::span<const uint8_t> request_pdu, modbus::ExceptionCode exception_code) override {
#ifdef USE_MODBUS_CLIENT_ON_ERROR
    if (this->on_error_ != nullptr)
      this->on_error_(address, request_pdu, exception_code);
#endif
  }
  /// No reply within send_wait_time. Run the on_no_response actions (empty in the pure-lambda form),
  /// then let the retry lambda, if set, decide whether the hub re-queues the frame (true = retry). The
  /// two coexist: a then: automation can also carry a retry lambda. No lambda = no retry.
  bool on_no_response(uint8_t address, std::span<const uint8_t> request_pdu) override {
#ifdef USE_MODBUS_CLIENT_ON_NO_RESPONSE
    if (this->on_no_response_ != nullptr)
      this->on_no_response_(address, request_pdu);
#endif
    if (this->retry_func_ != nullptr)
      return this->retry_func_(address, request_pdu);
    return false;
  }
  /// Stamp the templated device address before every play(): subclasses cannot forget it, and the hub
  /// routes each reply by device pointer, so a changed address never mis-routes earlier replies.
  void play_complex(const Ts &...x) override {
    this->set_address(this->target_address_.value(x...));
    Action<Ts...>::play_complex(x...);
  }

 protected:
  /// The hub refuses some sends at the door with no callback (a duplicate write already pending, a full
  /// queue, or an empty PDU - which is how the create_*_pdu() builders reject out-of-spec input). Every
  /// send still gets exactly one outcome (a broadcast (address 0) is the exception - never answered, it
  /// resolves through on_sent() alone), so resolve refusals here via on_not_sent.
  /// Takes a span, not a PduBuffer: the builders return right-sized buffers (a read PDU is 5 bytes), and
  /// a PduBuffer parameter would widen each one to the 253-byte maximum just to cross the call.
  void send_or_resolve_(std::span<const uint8_t> pdu, modbus::CommandOptions options = {}) {
    if (!this->queue_pdu(pdu, options))
      this->on_not_sent(this->address_, pdu);
  }

#ifdef USE_MODBUS_CLIENT_ON_SENT
  request_callback_t on_sent_{nullptr};
#endif
#ifdef USE_MODBUS_CLIENT_ON_ERROR
  error_callback_t on_error_{nullptr};
#endif
#ifdef USE_MODBUS_CLIENT_ON_NO_RESPONSE
  request_callback_t on_no_response_{nullptr};
#endif
#ifdef USE_MODBUS_CLIENT_ON_NOT_SENT
  request_callback_t on_not_sent_{nullptr};
#endif
  retry_func_t retry_func_{nullptr};
};

/// The read-side per-command options (modbus::CommandOptions), declared once for every action that
/// sends a read. Each option is templatable, so it cannot be built in Python the way modbus_controller
/// builds its static struct; declaring the values here instead of per action means a new read option
/// costs one TEMPLATABLE_VALUE plus one field below, and every read action picks it up.
/// The read/write split mirrors _COMMAND_OPTIONS in the modbus component's Python
/// (command_options_schema(direction="read") adds exactly these keys); WriteCommandOptions is the twin.
template<typename... Ts> class ReadCommandOptions {
 public:
  // Poll: re-queue after each success until downgraded (replay with false) or failed. The hub strips
  // it for mutating function codes at the door (see modbus::CommandOptions).
  TEMPLATABLE_VALUE(bool, continuous)
  TEMPLATABLE_VALUE(bool, allow_broadcast_read)

 protected:
  /// The options for this send, with every templatable value resolved against the action's arguments.
  modbus::CommandOptions command_options_(const Ts &...x) const {
    return {.continuous = this->continuous_.value(x...),
            .allow_broadcast_read = this->allow_broadcast_read_.value(x...)};
  }
};

/// The write-side per-command options (command_options_schema(direction="write") adds exactly these keys).
template<typename... Ts> class WriteCommandOptions {
 public:
  TEMPLATABLE_VALUE(bool, expect_broadcast_write_response)

 protected:
  /// Resolves every write option into `options`, so send's merge of both sets stays exhaustive.
  void apply_write_command_options_(modbus::CommandOptions &options, const Ts &...x) const {
    options.expect_broadcast_write_response = this->expect_broadcast_write_response_.value(x...);
  }
  modbus::CommandOptions write_command_options_(const Ts &...x) const {
    modbus::CommandOptions options{};
    this->apply_write_command_options_(options, x...);
    return options;
  }
};

/// modbus_client.send: fire a raw PDU (function code + data; the hub adds address and CRC). The reply is
/// delivered raw - on_response(address, request, response) - deliberately bypassing the typed dispatch, so
/// non-standard/custom transactions pass through untouched.
/// The PDU is a stack-allocated modbus::helpers::PduBuffer, so a pdu lambda can build one with the
/// modbus::helpers::create_*_pdu() builders and return it directly (smaller builder results convert).
/// A PduBuffer drops bytes past modbus::MAX_PDU_SIZE without reporting it (the hub's oversize check
/// cannot fire - that limit is the capacity), so an over-long lambda-built PDU is silently truncated.
/// A raw PDU may be a read or a write, so this action carries both option sets.
template<typename... Ts>
class ModbusClientSendAction : public ClientActionBase<Ts...>,
                               public ReadCommandOptions<Ts...>,
                               public WriteCommandOptions<Ts...> {
 public:
  TEMPLATABLE_VALUE(modbus::helpers::PduBuffer, pdu)

#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  using response_callback_t = void (*)(const uint8_t &, const std::span<const uint8_t> &,
                                       const std::span<const uint8_t> &);
  void set_on_response(response_callback_t callback) { this->on_response_ = callback; }
#endif

  void play(const Ts &...x) override {
    modbus::CommandOptions options = this->command_options_(x...);
    this->apply_write_command_options_(options, x...);
    this->send_or_resolve_(this->pdu_.value(x...), options);
  }

  void on_response(uint8_t address, std::span<const uint8_t> request_pdu,
                   std::span<const uint8_t> response_pdu) override {
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
    if (this->on_response_ != nullptr)
      this->on_response_(address, request_pdu, response_pdu);
#endif
  }

#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
 protected:
  response_callback_t on_response_{nullptr};
#endif
};

// PDU builders for the static values tables, shared by every action instantiation. On ESP8266 the tables
// are in PROGMEM, which the builders cannot read directly, so these copy them to the stack first.
modbus::helpers::PduBuffer static_write_registers_pdu(uint16_t start, const uint16_t *values, size_t len);
modbus::helpers::PduBuffer static_write_coils_pdu(uint16_t start, const uint8_t *packed, uint16_t count);
modbus::helpers::PduBuffer static_read_write_registers_pdu(uint16_t read_start, uint16_t read_count,
                                                           uint16_t write_start, const uint16_t *values, size_t len);

/// Typed actions: these do NOT override the raw on_response, so the base ModbusClientDevice default runs
/// the shared dispatch (validation gate + decode) and the typed callbacks below fire directly on the
/// action. A reply the gate diverts (not a standard-conformant transaction) runs the on_custom_response
/// handler with the raw request/response PDUs, so non-standard replies stay handleable; the spans are only
/// valid for the duration of the handler. (For a typed-built request the gate can only divert on the
/// response, never with an exception status - real device exceptions arrive via on_error, which
/// ClientActionBase already routes straight to its handler, so the typed callbacks below only ever see a
/// success status.) Each typed callback still checks succeeded() before running its handler: that branch
/// is unreachable today, and is kept so a future change to that interception cannot silently deliver an
/// exception as a successful reply.
template<typename... Ts> class TypedClientActionBase : public ClientActionBase<Ts...> {
 public:
#ifdef USE_MODBUS_CLIENT_ON_CUSTOM_RESPONSE
  using custom_response_callback_t = void (*)(const std::span<const uint8_t> &, const std::span<const uint8_t> &);
  void set_on_custom_response(custom_response_callback_t callback) { this->on_custom_response_ = callback; }

  /// Without a handler the base's warn-once diagnostic reports the diverted reply.
  void on_custom_response(std::span<const uint8_t> request_pdu, std::span<const uint8_t> response_pdu,
                          modbus::ResponseStatus status) override {
    if (this->on_custom_response_ == nullptr) {
      modbus::ModbusClientDevice::on_custom_response(request_pdu, response_pdu, status);
      return;
    }
    this->on_custom_response_(request_pdu, response_pdu);
  }

 protected:
  custom_response_callback_t on_custom_response_{nullptr};
#endif
};

/// modbus_client.read_holding_registers / read_input_registers: on_response delivers the registers in
/// host byte order as `values` (only valid for the duration of the handler).
template<typename... Ts>
class ReadRegistersAction : public TypedClientActionBase<Ts...>, public ReadCommandOptions<Ts...> {
 public:
  explicit ReadRegistersAction(bool holding) : holding_(holding) {}
  TEMPLATABLE_VALUE(uint16_t, start_address)
  TEMPLATABLE_VALUE(uint16_t, count)

#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  using response_callback_t = void (*)(const std::span<const uint16_t> &);
  void set_on_response(response_callback_t callback) { this->on_response_ = callback; }
#endif

  void play(const Ts &...x) override {
    const auto function_code =
        this->holding_ ? modbus::FunctionCode::READ_HOLDING_REGISTERS : modbus::FunctionCode::READ_INPUT_REGISTERS;
    this->send_or_resolve_(
        modbus::helpers::create_read_pdu(function_code, this->start_address_.value(x...), this->count_.value(x...)),
        this->command_options_(x...));
  }
  void on_read_registers(modbus::EntityType entity_type, uint16_t start_address, std::span<const uint16_t> registers,
                         modbus::ResponseStatus status) override {
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
    if (this->on_response_ != nullptr && modbus::succeeded(status))
      this->on_response_(registers);
#endif
  }

 protected:
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  response_callback_t on_response_{nullptr};
#endif
  bool holding_;
};

/// modbus_client.read_coils / read_discrete_inputs: on_response delivers the bits as a PackedBits view
/// (bit 0 = the bit at start_address; only valid for the duration of the handler).
template<typename... Ts> class ReadBitsAction : public TypedClientActionBase<Ts...>, public ReadCommandOptions<Ts...> {
 public:
  explicit ReadBitsAction(bool coils) : coils_(coils) {}
  TEMPLATABLE_VALUE(uint16_t, start_address)
  TEMPLATABLE_VALUE(uint16_t, count)

#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  using response_callback_t = void (*)(const modbus::PackedBits &);
  void set_on_response(response_callback_t callback) { this->on_response_ = callback; }
#endif

  void play(const Ts &...x) override {
    const auto function_code =
        this->coils_ ? modbus::FunctionCode::READ_COILS : modbus::FunctionCode::READ_DISCRETE_INPUTS;
    this->send_or_resolve_(
        modbus::helpers::create_read_pdu(function_code, this->start_address_.value(x...), this->count_.value(x...)),
        this->command_options_(x...));
  }
  void on_read_bits(modbus::EntityType entity_type, uint16_t start_address, modbus::PackedBits bits,
                    modbus::ResponseStatus status) override {
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
    if (this->on_response_ != nullptr && modbus::succeeded(status))
      this->on_response_(bits);
#endif
  }

 protected:
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  response_callback_t on_response_{nullptr};
#endif
  bool coils_;
};

/// modbus_client.write_single_register: on_response is the acknowledgement (the ack only echoes the
/// request, so it carries no arguments).
template<typename... Ts>
class WriteSingleRegisterAction : public TypedClientActionBase<Ts...>, public WriteCommandOptions<Ts...> {
 public:
  TEMPLATABLE_VALUE(uint16_t, start_address)
  TEMPLATABLE_VALUE(uint16_t, value)

#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  void set_on_response(void (*callback)()) { this->on_response_ = callback; }
#endif

  void play(const Ts &...x) override {
    this->send_or_resolve_(
        modbus::helpers::create_write_single_register_pdu(this->start_address_.value(x...), this->value_.value(x...)),
        this->write_command_options_(x...));
  }
  void on_write_single_register(uint16_t address, uint16_t value, modbus::ResponseStatus status) override {
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
    if (this->on_response_ != nullptr && modbus::succeeded(status))
      this->on_response_();
#endif
  }

 protected:
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  void (*on_response_)(){nullptr};
#endif
};

/// modbus_client.write_single_coil: on_response is the acknowledgement (no arguments). A coil holds one
/// bit, so the value is a bool - the wire only ever carries 0x0000 or 0xFF00.
template<typename... Ts>
class WriteSingleCoilAction : public TypedClientActionBase<Ts...>, public WriteCommandOptions<Ts...> {
 public:
  TEMPLATABLE_VALUE(uint16_t, start_address)
  TEMPLATABLE_VALUE(bool, value)

#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  void set_on_response(void (*callback)()) { this->on_response_ = callback; }
#endif

  void play(const Ts &...x) override {
    this->send_or_resolve_(
        modbus::helpers::create_write_single_coil_pdu(this->start_address_.value(x...), this->value_.value(x...)),
        this->write_command_options_(x...));
  }
  void on_write_single_coil(uint16_t address, bool value, modbus::ResponseStatus status) override {
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
    if (this->on_response_ != nullptr && modbus::succeeded(status))
      this->on_response_();
#endif
  }

 protected:
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  void (*on_response_)(){nullptr};
#endif
};

/// modbus_client.write_multiple_registers: on_response is the acknowledgement (no arguments).
/// A `values:` list is a shared flash table (staged on the stack on ESP8266); only a lambda builds a
/// vector, and only when it runs. Same split as canbus's send action, and for the same reason: a static
/// list must not allocate on every play().
template<typename... Ts>
class WriteMultipleRegistersAction : public TypedClientActionBase<Ts...>, public WriteCommandOptions<Ts...> {
 public:
  TEMPLATABLE_VALUE(uint16_t, start_address)

  /// Static config: the registers are a shared flash table.
  void set_values_static(const uint16_t *values, size_t len) {
    this->values_.data = values;
    this->len_ = static_cast<ssize_t>(len);
  }
  /// Lambda config: the registers are only known at play() time. Stateless lambdas (all ESPHome
  /// generates) convert to a plain function pointer, so this stays pointer-sized.
  void set_values_template(std::vector<uint16_t> (*func)(Ts...)) {
    this->values_.func = func;
    this->len_ = -1;  // sentinel: template mode
  }

#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  void set_on_response(void (*callback)()) { this->on_response_ = callback; }
#endif

  void play(const Ts &...x) override {
    const uint16_t start = this->start_address_.value(x...);
    // An empty or over-long set rejects into an empty PDU inside the builder, which logs the reason;
    // the empty PDU then resolves via on_not_sent like any refused send.
    this->send_or_resolve_(this->len_ >= 0
                               ? static_write_registers_pdu(start, this->values_.data, static_cast<size_t>(this->len_))
                               : modbus::helpers::create_write_registers_pdu(start, this->values_.func(x...)),
                           this->write_command_options_(x...));
  }
  void on_write_multiple_registers(uint16_t start_address, std::span<const uint16_t> registers,
                                   modbus::ResponseStatus status) override {
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
    if (this->on_response_ != nullptr && modbus::succeeded(status))
      this->on_response_();
#endif
  }

 protected:
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  void (*on_response_)(){nullptr};
#endif
  ssize_t len_{-1};  // -1 = template mode, >= 0 = static mode with this many registers
  union Values {
    std::vector<uint16_t> (*func)(Ts...);
    const uint16_t *data;
  } values_;
};

/// modbus_client.write_multiple_coils: on_response is the acknowledgement (no arguments).
/// A `values:` list is packed into wire layout at code-generation time and stored in flash, so play()
/// neither allocates nor packs. A lambda returns std::vector<bool> - already a bit per coil rather than
/// a byte - and is packed into a stack buffer on the way to the builder.
template<typename... Ts>
class WriteMultipleCoilsAction : public TypedClientActionBase<Ts...>, public WriteCommandOptions<Ts...> {
 public:
  TEMPLATABLE_VALUE(uint16_t, start_address)

  /// Static config: `packed` is the wire layout (LSB first) held in flash, `count` the number of coils.
  void set_values_static(const uint8_t *packed, size_t count) {
    this->values_.packed = packed;
    this->count_ = static_cast<ssize_t>(count);
  }
  /// Lambda config: the coils are only known at play() time.
  void set_values_template(std::vector<bool> (*func)(Ts...)) {
    this->values_.func = func;
    this->count_ = -1;  // sentinel: template mode
  }

#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  void set_on_response(void (*callback)()) { this->on_response_ = callback; }
#endif

  void play(const Ts &...x) override {
    const uint16_t start = this->start_address_.value(x...);
    // For a lambda the builder packs and bound-checks; an over-long set is rejected and logged there.
    this->send_or_resolve_(
        this->count_ >= 0 ? static_write_coils_pdu(start, this->values_.packed, static_cast<uint16_t>(this->count_))
                          : modbus::helpers::create_write_coils_pdu(start, this->values_.func(x...)),
        this->write_command_options_(x...));
  }
  void on_write_multiple_coils(uint16_t start_address, modbus::PackedBits bits,
                               modbus::ResponseStatus status) override {
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
    if (this->on_response_ != nullptr && modbus::succeeded(status))
      this->on_response_();
#endif
  }

 protected:
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  void (*on_response_)(){nullptr};
#endif
  ssize_t count_{-1};  // -1 = template mode, >= 0 = static mode with this many coils
  union Values {
    std::vector<bool> (*func)(Ts...);
    const uint8_t *packed;
  } values_;
};

/// modbus_client.read_write_multiple_registers (FC 0x17): writes one register block and reads another back in
/// one transaction (write first, per Modbus 6.17). on_response delivers the read-back words as `values`.
template<typename... Ts>
class ReadWriteMultipleRegistersAction : public TypedClientActionBase<Ts...>, public ReadCommandOptions<Ts...> {
 public:
  TEMPLATABLE_VALUE(uint16_t, read_address)
  TEMPLATABLE_VALUE(uint16_t, read_count)
  TEMPLATABLE_VALUE(uint16_t, write_address)

  /// Static config: the write registers are a shared flash table.
  void set_values_static(const uint16_t *values, size_t len) {
    this->values_.data = values;
    this->len_ = static_cast<ssize_t>(len);
  }
  /// Lambda config: the write registers are only known at play() time.
  void set_values_template(std::vector<uint16_t> (*func)(Ts...)) {
    this->values_.func = func;
    this->len_ = -1;  // sentinel: template mode
  }

#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  using response_callback_t = void (*)(const std::span<const uint16_t> &);
  void set_on_response(response_callback_t callback) { this->on_response_ = callback; }
#endif

  void play(const Ts &...x) override {
    const uint16_t read_start = this->read_address_.value(x...);
    const uint16_t read_count = this->read_count_.value(x...);
    const uint16_t write_start = this->write_address_.value(x...);
    // An out-of-range read/write count builds an empty PDU (the builder logs why), resolving via on_not_sent.
    this->send_or_resolve_(this->len_ >= 0
                               ? static_read_write_registers_pdu(read_start, read_count, write_start,
                                                                 this->values_.data, static_cast<size_t>(this->len_))
                               : modbus::helpers::create_read_write_multiple_registers_pdu(
                                     read_start, read_count, write_start, this->values_.func(x...)),
                           this->command_options_(x...));
  }
  // The 0x17 response carries only the read block, so the hub dispatch delivers it as a holding-register read.
  void on_read_registers(modbus::EntityType entity_type, uint16_t start_address, std::span<const uint16_t> registers,
                         modbus::ResponseStatus status) override {
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
    if (this->on_response_ != nullptr && modbus::succeeded(status))
      this->on_response_(registers);
#endif
  }

 protected:
#ifdef USE_MODBUS_CLIENT_ON_RESPONSE
  response_callback_t on_response_{nullptr};
#endif
  ssize_t len_{-1};  // -1 = template mode, >= 0 = static mode with this many write registers
  union Values {
    std::vector<uint16_t> (*func)(Ts...);
    const uint16_t *data;
  } values_;
};

}  // namespace esphome::modbus_client
