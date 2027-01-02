#pragma once

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/string_ref.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/components/usb_host/usb_host.h"
#include "esphome/core/lock_free_queue.h"
#include "esphome/core/event_pool.h"
#include "esphome/core/log.h"
#include <array>
#include <atomic>

namespace esphome::usb_uart {

class USBUartTypeCdcAcm;
class USBUartComponent;
class USBUartChannelBase;
class USBUartTypeCH934X;
class CH934XChannel;
class USBUartTypePL2303;

ESPHOME_LOG_TAG(TAG, "usb_uart");

static constexpr uint8_t USB_CDC_SUBCLASS_ACM = 0x02;
static constexpr uint8_t USB_SUBCLASS_COMMON = 0x02;
static constexpr uint8_t USB_SUBCLASS_NULL = 0x00;
static constexpr uint8_t USB_PROTOCOL_NULL = 0x00;
static constexpr uint8_t USB_DEVICE_PROTOCOL_IAD = 0x01;
static constexpr uint8_t USB_VENDOR_IFC = usb_host::USB_TYPE_VENDOR | usb_host::USB_RECIP_INTERFACE;
static constexpr uint8_t USB_VENDOR_DEV = usb_host::USB_TYPE_VENDOR | usb_host::USB_RECIP_DEVICE;

struct CdcEps {
  const usb_ep_desc_t *notify_ep;
  const usb_ep_desc_t *in_ep;
  const usb_ep_desc_t *out_ep;
  // NO_INTERFACE marks a channel that was never matched to a CDC function on the device
  uint8_t bulk_interface_number{usb_host::NO_INTERFACE};
  // Also the wIndex target for CDC class requests (SET_LINE_CODING etc.), so it
  // must remain valid even when the interface itself is not claimed.
  uint8_t interrupt_interface_number{usb_host::NO_INTERFACE};
  bool interrupt_interface_claimed{false};
  // bInterfaceClass of each interface above, which decides how a host binds the port
  uint8_t bulk_interface_class{0};
  uint8_t interrupt_interface_class{0};
  // Position among the device's ports, for chips that address ports this way on one interface (CH34x);
  // drivers whose ports are separate interfaces use the interface number
  uint8_t device_port{0};
};

enum CH34xChipType : uint8_t {
  CHIP_CH342F = 0,
  CHIP_CH342K,
  CHIP_CH343GP,
  CHIP_CH343G_AUTOBAUD,
  CHIP_CH343K,
  CHIP_CH343J,
  CHIP_CH344L,
  CHIP_CH344L_V2,
  CHIP_CH344Q,
  CHIP_CH347TF,
  CHIP_CH9101UH,
  CHIP_CH9101RY,
  CHIP_CH9102F,
  CHIP_CH9102X,
  CHIP_CH9103M,
  CHIP_CH9104L,
  CHIP_CH340B,
  CHIP_CH339W,
  CHIP_CH9111L_M0,
  CHIP_CH9111L_M1,
  CHIP_CH9114L,
  CHIP_CH9114W,
  CHIP_CH9114F,
  CHIP_CH346C_M0,
  CHIP_CH346C_M1,
  CHIP_CH346C_M2,
  CHIP_UNKNOWN = 0xFF,
};

struct Ch934xEps {
  const usb_ep_desc_t *in_ep{nullptr};
  const usb_ep_desc_t *out_ep{nullptr};
  const usb_ep_desc_t *ep_cmd_read{nullptr};
  const usb_ep_desc_t *ep_cmd_write{nullptr};
  uint8_t data_interface{usb_host::NO_INTERFACE};
  uint8_t data_interface_class{0};
};

// clang-format off
enum CH934xChipType : uint8_t {
  CHIP_CH9344L = 0,
  CHIP_CH9344Q,
  CHIP_CH348L,
  CHIP_CH348Q,
  CHIP_CH934X_UNKNOWN = 0xFF,
};
// clang-format on

// 1 and 2 are the stop bit count the uart component uses, so a count set through the
// UARTComponent API (as serial_proxy does) means the same here. 1.5 has no count.
enum UARTStopBitsOptions {
  UART_CONFIG_STOP_BITS_1 = 1,
  UART_CONFIG_STOP_BITS_2 = 2,
  UART_CONFIG_STOP_BITS_1_5 = 3,
};

// Stop bits and parity as adapters take them on the wire: CDC SET_LINE_CODING, and the
// CP210x, FTDI and PL2303 requests, all use these values
enum class LineStopBits : uint8_t {
  LINE_STOP_BITS_1 = 0,
  LINE_STOP_BITS_1_5 = 1,
  LINE_STOP_BITS_2 = 2,
};

enum class LineParity : uint8_t {
  LINE_PARITY_NONE = 0,
  LINE_PARITY_ODD = 1,
  LINE_PARITY_EVEN = 2,
  LINE_PARITY_MARK = 3,
  LINE_PARITY_SPACE = 4,
};

// Indexed by LineParity
static const char *const PARITY_NAMES[] = {"NONE", "ODD", "EVEN", "MARK", "SPACE"};
// Indexed by LineStopBits
static const char *const STOP_BITS_NAMES[] = {"1", "1.5", "2"};

/// What the config state machine is applying
enum class ConfigMode : uint8_t {
  CONFIG_MODE_INIT,    ///< Full initialisation of every channel after the device connected
  CONFIG_MODE_RELOAD,  ///< Re-apply the line settings of one already-open channel
  CONFIG_MODE_MODEM,   ///< Apply the DTR/RTS state of one already-open channel
};

// Structure for queuing received USB data chunks
struct UsbDataChunk {
  uint8_t data[usb_host::USB_MAX_PACKET_SIZE];
  uint16_t length;
  USBUartChannelBase *channel;

  // Required for EventPool - no cleanup needed for POD types
  void release() {}
};

// Structure for queuing outgoing USB data chunks (one per USB packet)
struct UsbOutputChunk {
  static constexpr size_t MAX_CHUNK_SIZE = usb_host::USB_MAX_PACKET_SIZE;
  // Lets the transfer callback capture only the chunk and still find its channel
  USBUartChannelBase *channel{nullptr};
  uint8_t data[MAX_CHUNK_SIZE];
  uint16_t length;

  // Required for EventPool - no cleanup needed for POD types
  void release() {}
};

// Common, non-final base for all USB UART channel implementations.
// Concrete channel types (USBUartChannel for CDC-style devices, vendor-specific
// multiplexed channels like CH934X) derive from this and are themselves final,
// per the "configurable classes are final" convention.
class USBUartChannelBase : public uart::UARTComponent, public Parented<USBUartComponent> {
  friend class USBUartComponent;
  friend class USBUartTypeCdcAcm;
  friend class USBUartTypeCP210X;
  friend class USBUartTypeCH34X;
  friend class USBUartTypeFT23XX;
  friend class USBUartTypePL2303;
  friend class USBUartTypeCH934X;
  friend class CH934XChannel;

 public:
  // Number of output chunk slots per channel, derived from the buffer_size config and set
  // by codegen. A multiplexed device sums ceil(buffer_size / (mps - TX_HEADER_SIZE)) over
  // its channels, since they all draw on channel 0's pool; every other device takes
  // max(buffer_size / mps, 2) + 1 over its own channels. The largest device wins, capped at
  // 255 because the value has to fit this uint8_t. Defaults to 5.
  static constexpr uint8_t USB_OUTPUT_CHUNK_COUNT = USB_UART_OUTPUT_CHUNK_COUNT;

  void write_array(const uint8_t *data, size_t len) override;
  bool peek_byte(uint8_t *data) override;
  bool read_array(uint8_t *data, size_t len) override;
  size_t available() override { return this->input_buffer_.size(); }
  /// True once every channel of the device has been set up
  bool is_connected() override;
  uart::UARTFlushResult flush() override;
  // Re-apply the current line settings (baud, parity, etc) to this already-open channel.
  void load_settings(bool dump_config) override;
  using UARTComponent::load_settings;  // also bring in the no-arg overload for convenience
  void set_debug(bool debug) { this->debug_ = debug; }
  void set_dummy_receiver(bool dummy_receiver) { this->dummy_receiver_ = dummy_receiver; }
  void set_debug_prefix(const char *prefix) { this->debug_prefix_ = StringRef(prefix); }
  void set_flush_timeout(uint32_t flush_timeout_ms) override { this->flush_timeout_ms_ = flush_timeout_ms; }

  /// Register a callback invoked immediately after data is pushed to the input ring buffer.
  /// Called from USBUartComponent::loop() in the main loop context.
  /// Allows consumers (e.g. ZigbeeProxy) to process bytes in the same loop iteration
  /// they arrive, eliminating one full main-loop-wakeup cycle of latency.
  template<typename F> void set_rx_callback(F &&callback) {
    static_assert(
        Callback<void()>::fits_inline<F>(),
        "pass a non-mutable lambda capturing at most one pointer, such as [this]; keep other state in members");
    this->rx_callback_ = Callback<void()>::create(std::forward<F>(callback));
  }

  /// Register a callback for the end of each run that sends this channel's line settings:
  /// a load_settings() call, or the setup of a newly connected device. The argument is false
  /// when the settings did not reach the device. A load_settings() call made while a run is
  /// already busy is reported once, by the run that follows it. Called from the main loop.
  template<typename F> void add_on_settings_applied_callback(F &&callback) {
    this->settings_applied_callback_.add(std::forward<F>(callback));
  }

  /// Whether the device has the current line settings. Set when a run sends them, and cleared
  /// by load_settings(), a failed run, or a disconnect.
  bool settings_applied() const { return this->settings_applied_; }

  /// USB interface number a host driver binds to for this channel: the communication
  /// interface of a CDC ACM function, otherwise the data interface.
  uint8_t get_interface_number() const {
    return this->cdc_dev_.interrupt_interface_number != usb_host::NO_INTERFACE
               ? this->cdc_dev_.interrupt_interface_number
               : this->cdc_dev_.bulk_interface_number;
  }

  /// bInterfaceClass of the interface `get_interface_number()` names
  uint8_t get_interface_class() const {
    return this->cdc_dev_.interrupt_interface_number != usb_host::NO_INTERFACE
               ? this->cdc_dev_.interrupt_interface_class
               : this->cdc_dev_.bulk_interface_class;
  }

  /// Index of this port among the ports on its interface: 0, except on a multiplexed
  /// device, where every channel shares one interface.
  virtual uint8_t get_port_number() const { return 0; }

  /// The iInterface string of the interface `get_interface_number()` names, read when the
  /// device connected. Empty when it has none, or while no device is connected.
  const char *get_interface_description() const { return this->interface_description_; }

  /// Store DTR/RTS and send them to the device. False when not connected.
  bool set_modem_control(bool dtr, bool rts);
  bool get_dtr() const { return this->dtr_; }
  bool get_rts() const { return this->rts_; }

 protected:
  // Not directly instantiable; construct a concrete channel type instead.
  USBUartChannelBase(uint8_t index, uint16_t buffer_size) : index_(index) {
    this->input_buffer_.init(buffer_size);
    this->set_rx_buffer_size(buffer_size);
  }
  void check_logger_conflict() override {}
  LineStopBits line_stop_bits_() const;
  LineParity line_parity_() const;
  // Larger structures first (8+ bytes)
  char interface_description_[usb_host::DESC_STRING_BUF_SIZE]{};
  // Only the main loop touches it; the USB task hands data over through usb_data_queue_
  FixedRingBuffer<uint8_t> input_buffer_;
  LockFreeQueue<UsbOutputChunk, USB_OUTPUT_CHUNK_COUNT> output_queue_;
  // Pool sized to queue capacity (SIZE-1) because LockFreeQueue<T,N> is a ring
  // buffer that holds N-1 elements. This guarantees allocate() returns nullptr
  // before push() can fail, preventing a pool slot leak.
  EventPool<UsbOutputChunk, USB_OUTPUT_CHUNK_COUNT - 1> output_pool_;
  Callback<void()> rx_callback_{};
  LazyCallbackManager<void(bool)> settings_applied_callback_;
  CdcEps cdc_dev_{};
  StringRef debug_prefix_{};
  // 4-byte fields
  uint32_t flush_timeout_ms_{100};
  // millis() at which loop() restarts the input after a failed submit or chunk allocation, 0 when none
  std::atomic<uint32_t> input_retry_at_{0};
  // 1-byte fields (no padding between groups). Flags are bytes: atomic<bool> does not inline on Xtensa
  std::atomic<uint8_t> input_started_{1};
  std::atomic<uint8_t> input_paused_{0};  // stopped because the queue was full, loop() restarts it
  std::atomic<uint8_t> output_started_{1};
  std::atomic<uint8_t> initialised_{0};
  const uint8_t index_;
  bool debug_{};
  bool dummy_receiver_{};
  // Asserted whenever a device connects, as a host driver does when it opens the port
  bool dtr_{true};
  bool rts_{true};
  // Line settings or DTR/RTS changed while the config machine was busy; sent once it is idle
  bool reload_pending_{false};
  bool modem_pending_{false};
  bool settings_applied_{false};
};

// Concrete channel type for CDC-style USB serial devices (2 bulk endpoints per
// channel). All shared behavior lives in USBUartChannelBase.
class USBUartChannel final : public USBUartChannelBase {
 public:
  USBUartChannel(uint8_t index, uint16_t buffer_size) : USBUartChannelBase(index, buffer_size) {}
};

class USBUartComponent : public usb_host::USBClient {
 public:
  USBUartComponent(uint16_t vid, uint16_t pid) : usb_host::USBClient(vid, pid) {}
  void setup() override;
  void loop() override;
  void dump_config() override;
  const auto &get_channels() const { return this->channels_; }

  SLOT_LIST(USBUartChannelBase, channels_, add_channel, USB_UART_CHANNEL_COUNT)

  virtual void start_input(USBUartChannelBase *channel);
  void start_output(USBUartChannelBase *channel);

  // Begin configuring all channels (full initialisation). Called from on_connected().
  void enable_channels();
  // Re-apply line settings to a single, already-open channel (used by
  // USBUartChannelBase::load_settings()).
  void apply_channel_settings(USBUartChannelBase *channel);
  // Apply the DTR/RTS state of a single, already-open channel (used by
  // USBUartChannelBase::set_modem_control()).
  void apply_modem_control(USBUartChannelBase *channel);

  // Called from loop() when input_buffer_ has insufficient space for the incoming chunk.
  // Default is a no-op; override in device-specific subclasses that need resync on overflow.
  virtual void on_rx_overflow(USBUartChannelBase *channel) {}

  // Lock-free data transfer from USB task to main loop
  static constexpr int USB_DATA_QUEUE_SIZE = 32;
  LockFreeQueue<UsbDataChunk, USB_DATA_QUEUE_SIZE> usb_data_queue_;
  // Pool sized to queue capacity (SIZE-1) — see USBUartChannelBase::output_pool_ comment.
  EventPool<UsbDataChunk, USB_DATA_QUEUE_SIZE - 1> chunk_pool_;

 protected:
  // True when the data of one more IN transfer is sure to get a chunk. Otherwise marks the channel
  // as paused, for loop() to restart. Safe from any thread.
  bool has_input_room_(USBUartChannelBase *channel);
  // Marks the channel's input as started when it may submit an IN transfer now: initialised, no
  // transfer or retry pending, and room for the data. Safe from any thread.
  bool claim_input_(USBUartChannelBase *channel);
  // Have loop() restart the input after a delay, when its transfer could not be submitted or its data
  // got no chunk. Allocates nothing, since it runs when memory may be exhausted. Safe from any thread.
  void retry_input_later_(USBUartChannelBase *channel);
  // Issue one control transfer as part of the setup state machine. The completion
  // callback (USB-task context) records the result/IN data, marks the step done and
  // wakes the loop so run_config_machine_() advances on the loop thread. Call exactly
  // once from config_step_()/config_device_step_() when issuing a step.
  // An IN reply goes to cfg_response_, or to `dest` when set. A `dest` reply must be
  // exactly data.size() bytes, else the step fails.
  void config_transfer_(uint8_t type, uint8_t request, uint16_t value, uint16_t index,
                        const std::vector<uint8_t> &data = {}, uint8_t *dest = nullptr);
  // (Re)start the config state machine. INIT runs over all channels; the other modes act
  // on cfg_single_ only.
  void start_config_(ConfigMode mode);
  // Advance the config state machine; called from loop(). Returns true if it did work.
  bool run_config_machine_();

  // Per-subclass per-channel settings sequence. For the given zero-based step, issue the
  // next control transfer via config_transfer_() and return true, or return false when the
  // channel has no more steps; set cfg_ok_ to false first to reject the settings. reload=true ⇒
  // apply only baud/parity/stop/data (skip enable/reset/DTR-RTS). ok/response carry the
  // previous step's result and IN data.
  virtual bool config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok,
                           const uint8_t *response) = 0;
  // Optional one-time device-level setup run before the per-channel phase on init only
  // (e.g. CH34x chip detection). Same contract as config_step_(). Default: no steps.
  virtual bool config_device_step(uint8_t step, bool ok, const uint8_t *response) { return false; }
  // Issue the one control transfer, via config_transfer_(), that puts the channel's dtr_
  // and rts_ on the wire.
  virtual void modem_control_transfer(USBUartChannelBase *channel) = 0;

  // The device is only usable once the config machine has applied every channel's line
  // settings, so the connected report waits for run_config_machine_() to finish the init
  bool reports_connection_itself() const override { return true; }

  // Copy each channel's interface string, one read at a time, then enable the channels.
  // Called at the end of on_connected(); continues in on_interface_string().
  void read_interface_descriptions_();
  void on_interface_string(uint8_t interface_number, const usb_str_desc_t *desc) override;

  // Config state machine
  USBUartChannelBase *cfg_single_{nullptr};  // non-null: single-channel run (RELOAD or MODEM)
  uint8_t *cfg_read_dest_{nullptr};          // where the step in flight stores its reply, if not cfg_response_
  size_t cfg_read_len_{0};                   // and the exact length it then expects
  // synchronizes cfg_ok_/cfg_response_ across threads; a byte, since atomic<bool> does not inline on Xtensa
  std::atomic<uint8_t> cfg_done_{0};
  uint8_t cfg_response_[8]{};  // last IN transfer payload
  uint8_t cfg_channel_idx_{0};
  uint8_t cfg_step_{0};
  uint8_t string_channel_{0};  // the channel whose interface string is being read
  ConfigMode cfg_mode_{ConfigMode::CONFIG_MODE_INIT};
  bool cfg_active_{false};
  bool cfg_device_phase_{false};
  bool cfg_in_flight_{false};
  bool cfg_ok_{true};
};

class USBUartTypeCdcAcm : public USBUartComponent {
 public:
  USBUartTypeCdcAcm(uint16_t vid, uint16_t pid) : USBUartComponent(vid, pid) {}
  void set_claim_comm_interface(bool claim) { this->claim_comm_interface_ = claim; }

 protected:
  virtual std::vector<CdcEps> parse_descriptors(usb_device_handle_t dev_hdl);
  void on_connected() override;
  void on_disconnected() override;
  bool config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok, const uint8_t *response) override;
  void modem_control_transfer(USBUartChannelBase *channel) override;
  // Each claimed interface pins one host hardware channel per endpoint; skipping
  // the comm (interrupt) interface frees one on channel-poor hosts (ESP32-S3: 8).
  bool claim_comm_interface_{true};
};

// The block GET_FLOW and SET_FLOW transfer, little-endian on the wire as in memory
struct CP210xFlowBlock {
  uint32_t control_handshake;
  uint32_t flow_replace;
  uint32_t xon_limit;
  uint32_t xoff_limit;
};

class USBUartTypeCP210X : public USBUartTypeCdcAcm {
 public:
  USBUartTypeCP210X(uint16_t vid, uint16_t pid) : USBUartTypeCdcAcm(vid, pid) {}

 protected:
  // Matches max_channels of the CP210X type in __init__.py
  static constexpr uint8_t MAX_CHANNELS = 3;

  std::vector<CdcEps> parse_descriptors(usb_device_handle_t dev_hdl) override;
  bool config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok, const uint8_t *response) override;
  void modem_control_transfer(USBUartChannelBase *channel) override;
  bool config_device_step(uint8_t step, bool ok, const uint8_t *response) override;
  void set_flow_transfer_(USBUartChannelBase *channel);

  // The block last read for each channel, so a DTR/RTS change under RTS/CTS is a single SET_FLOW
  std::array<CP210xFlowBlock, MAX_CHANNELS> flow_blocks_{};
  // A CP2102N whose firmware has erratum E104
  bool no_flow_control_{false};
};
class USBUartTypeCH34X : public USBUartTypeCdcAcm {
 public:
  USBUartTypeCH34X(uint16_t vid, uint16_t pid) : USBUartTypeCdcAcm(vid, pid) {
    // ch34x doesn't use the interrupt endpoint, and we don't have endpoints to spare. The
    // comm interface is left in place unclaimed: on the CDC-style chips it is still the
    // interface a host binds, and so the one the port is identified by.
    this->claim_comm_interface_ = false;
  }
  void dump_config() override;

 protected:
  bool config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok, const uint8_t *response) override;
  void modem_control_transfer(USBUartChannelBase *channel) override;
  bool config_device_step(uint8_t step, bool ok, const uint8_t *response) override;

 private:
  CH34xChipType chiptype_{CHIP_UNKNOWN};
  const char *chip_name_{"unknown"};
  uint8_t num_ports_{1};
};

class USBUartTypeCH934X : public USBUartComponent {
 public:
  // Size a caller must provide for build_channel_write_()'s output buffer. The longest
  // register write is the CH348 R_INIT packet; every other write is 3 bytes.
  static constexpr uint8_t MAX_CHANNEL_WRITE_LEN = 12;

  USBUartTypeCH934X(uint16_t vid, uint16_t pid) : USBUartComponent(vid, pid) {}

  void start_input(USBUartChannelBase *channel) override;
  void dump_config() override;
  // Max number of channels initialised in parallel (one in-flight command write each).
  // Set from codegen and capped at the usb_host transfer-request pool size.
  void set_init_lanes(uint8_t lanes) { this->init_lanes_ = lanes; }

 protected:
  void on_connected() override;
  void on_disconnected() override;
  // Chip detection + one-time device/channel register setup. The CH934x configures its
  // ports via fire-and-forget bulk writes on a command endpoint (not control transfers),
  // so all init work is done here once detection completes; config_step() only re-applies
  // per-channel settings for load_settings(), one register write per step.
  bool config_device_step(uint8_t step, bool ok, const uint8_t *response) override;
  bool config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok, const uint8_t *response) override;
  void modem_control_transfer(USBUartChannelBase *channel) override;

  bool parse_descriptors_(usb_device_handle_t dev_hdl);
  // Build the idx-th init register write for a channel into a stack buffer. Stateless and
  // deterministic, so the paced config machine can re-derive any write per round without
  // storing them. Returns false when idx is past this chip's per-channel write count.
  //
  // buffer must have room for MAX_CHANNEL_WRITE_LEN bytes; there is no length argument to
  // check against, so a longer register write added here overruns both call sites silently.
  bool build_channel_write_(USBUartChannelBase *channel, uint8_t idx, uint8_t *buffer, uint8_t *len);
  // Submit one register write on the shared command endpoint as part of a round of
  // init_pending_ writes. channel is null for a device-level write.
  void config_bulk_write_(USBUartChannelBase *channel, const uint8_t *data, uint16_t len);
  // Account for one finished write. The last one of the round releases the config machine
  // (cfg_done_). Safe from any thread.
  void config_write_done_(USBUartChannelBase *channel, bool success);
  // Whether the port has DTR and RTS lines: ports 4 to 7 of the CH348Q have none.
  bool has_modem_lines_(uint8_t portnum) const { return this->chiptype_ != CHIP_CH348Q || portnum < 4; }
  // Wire the shared TX endpoint/routing, mark successfully-configured channels initialised,
  // and start the RX/CMD readers. Runs once, after every channel's registers are written.
  void finalize_init_();
  uint8_t get_reg_address_(uint8_t portnum);

  void start_rx_reader_();
  bool demux_rx_data_(const uint8_t *data, size_t len);
  void start_command_reader_();
  void handle_command_data_(const uint8_t *data, size_t len);

  Ch934xEps uart_host_dev_{};
  CH934xChipType chiptype_{CHIP_CH934X_UNKNOWN};
  uint8_t num_ports_{0};
  uint8_t port_offset_{0};
  std::atomic<bool> rx_running_{false};
  std::atomic<bool> cmd_running_{false};

  // Paced parallel init state (see config_device_step()).
  uint8_t init_lanes_{1};                        // max channels configured in parallel per round
  uint8_t channel_write_count_{0};               // register writes per channel for the detected chip
  uint8_t init_group_start_{0};                  // first channel index of the current parallel group
  uint8_t init_write_idx_{0};                    // write index within the current group's lockstep rounds
  std::atomic<int> init_pending_{0};             // command writes still outstanding in the current round
  std::atomic<uint8_t> init_failed_mask_{0};     // per-port failure bits (bit N = port N failed)
  std::atomic<bool> init_device_failed_{false};  // a device-level init write failed
};

// Concrete channel type for CH934x multiplexed devices: all channels share one
// bulk IN/OUT endpoint pair; a 3-byte TX header routes data to the right port.
class CH934XChannel final : public USBUartChannelBase {
  friend class USBUartTypeCH934X;

 public:
  // TX header is 3 bytes: [port, len_lo, len_hi] — max data per packet is reduced accordingly
  static constexpr size_t TX_HEADER_SIZE = 3;
  // Codegen sizes the shared output pool from this same constant (payload = mps -
  // header). If they drift apart the pool is under-sized and writes disappear through
  // the "Output pool full" path with nothing catching it at build time.
  static_assert(TX_HEADER_SIZE == USB_UART_CH934X_TX_HEADER_SIZE,
                "TX_HEADER_SIZE must match CH934X_TX_HEADER_SIZE in usb_uart/__init__.py");
  static constexpr size_t TX_MAX_DATA = UsbOutputChunk::MAX_CHUNK_SIZE - TX_HEADER_SIZE;

  CH934XChannel(uint8_t index, uint16_t buffer_size) : USBUartChannelBase(index, buffer_size) {}
  void write_array(const uint8_t *data, size_t len) override;
  uart::UARTFlushResult flush() override;
  uint8_t get_port_number() const override { return this->index_; }

 protected:
  USBUartChannelBase *tx_shared_channel_{nullptr};
  uint8_t tx_port_byte_{0};
};

class USBUartTypeFT23XX : public USBUartTypeCdcAcm {
 public:
  USBUartTypeFT23XX(uint16_t vid, uint16_t pid) : USBUartTypeCdcAcm(vid, pid) {}

  void start_input(USBUartChannelBase *channel) override;
  void on_rx_overflow(USBUartChannelBase *channel) override;

 protected:
  std::vector<CdcEps> parse_descriptors(usb_device_handle_t dev_hdl) override;
  bool config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok, const uint8_t *response) override;
  void modem_control_transfer(USBUartChannelBase *channel) override;

  uint8_t chip_type_{255};
};

enum Pl2303ChipType : uint8_t {
  PL2303_TYPE_H = 0,  // Legacy, max 1.2Mbaud
  PL2303_TYPE_HX,     // max 6Mbaud, divisor encoding
  PL2303_TYPE_TA,     // max 6Mbaud, alt divisor encoding
  PL2303_TYPE_TB,     // max 12Mbaud, alt divisor encoding
  PL2303_TYPE_HXD,    // max 12Mbaud, divisor encoding
  PL2303_TYPE_HXN,    // G-series, max 12Mbaud, direct encoding only
  PL2303_TYPE_UNKNOWN = 0xFF,
};

class USBUartTypePL2303 : public USBUartTypeCdcAcm {
  friend class USBUartChannelBase;

 public:
  USBUartTypePL2303(uint16_t vid, uint16_t pid) : USBUartTypeCdcAcm(vid, pid) {}

 protected:
  std::vector<CdcEps> parse_descriptors(usb_device_handle_t dev_hdl) override;
  bool config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok, const uint8_t *response) override;
  void modem_control_transfer(USBUartChannelBase *channel) override;

  Pl2303ChipType chip_type_{PL2303_TYPE_UNKNOWN};
};

}  // namespace esphome::usb_uart

#endif  // USE_ESP32_VARIANT_ESP32P4 || USE_ESP32_VARIANT_ESP32S2 || USE_ESP32_VARIANT_ESP32S3 ||
        // USE_ESP32_VARIANT_ESP32S31 || USE_ESP32_VARIANT_ESP32H4
