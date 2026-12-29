#pragma once

#include "esphome/core/defines.h"

#ifdef USE_USB_AUDIO

#include <array>
#include <atomic>

#include "esphome/components/audio/audio.h"
#include "esphome/core/component.h"
#include "esphome/core/static_task.h"

extern "C" {
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "usb/uac_host.h"
}

namespace esphome::usb_audio {

enum class Endpoint : uint8_t {
  SPEAKER,
  MICROPHONE,
};

/// What the hub reports to a platform about its stream.
enum class StreamEvent : uint8_t {
  // The stream runs.
  RUNNING,
  // The device went away; the hub restarts the stream when it returns while the platform still wants it.
  LOST,
  // The stream failed to start; the platform goes back to stopped and its next start() retries.
  FAILED,
};

/// A speaker or microphone platform that streams through the hub. The hub calls it on the main loop only.
class USBAudioStream {
 public:
  explicit USBAudioStream(uint32_t buffer_size) : buffer_size_(buffer_size) {}

  uint32_t get_buffer_size() const { return this->buffer_size_; }
  /// The fixed format the hub opens the stream with.
  virtual audio::AudioStreamInfo get_usb_stream_info() = 0;
  virtual void on_stream_state(StreamEvent event) = 0;
  /// No platform task is inside a read or write call on the device; the hub closes a lost device only then.
  virtual bool stream_idle() const = 0;
  /// Speaker only: the driver tried to take its next transfer from the ring buffer, which it does each time a transfer
  /// completes and on each write, and takes it only when the ring buffer holds all of it. Called on the USB driver's
  /// task or inside a write.
  virtual void on_transfer_taken() {}

 protected:
  uint32_t buffer_size_;
};

/// Posted to the main loop, by the USB driver task (CONNECTED, DISCONNECTED) or the hub's worker (the results).
struct USBAudioEvent {
  enum class Type : uint8_t {
    CONNECTED,
    QUEUE_OPEN,  // The worker queue was full.
    // The driver reports disconnects through the device callback, not the driver callback.
    DISCONNECTED,
    OPENED,
    STARTED,
    RESUMED,
    CLOSED,
  };

  uac_host_device_handle_t handle{nullptr};
  uint8_t addr{0};
  uint8_t iface_num{0};
  // RESUMED: the request it answers; only the latest request's result is acted on.
  uint8_t seq{0};
  Type type{Type::CONNECTED};
  Endpoint endpoint{Endpoint::SPEAKER};
  bool ok{false};
  // STARTED: the start will fail the same way until the device reconnects: the device does not support the configured
  // format, or the host cannot allocate its pipe.
  bool rejected{false};
  // OPENED: the device is not the one the platform is configured for; the worker closed it again.
  bool ignored{false};
  // OPENED: closing the ignored device failed, so the main loop has to retry that.
  bool close_failed{false};
  // OPENED: reading the vid and pid of the ignored device failed, so it may still be the configured device.
  bool id_unread{false};
};

class USBAudioComponent : public Component {
 public:
  void setup() override;
  void dump_config() override;
  void loop() override;
  // Just after usb_host, which installs the USB host library that uac_host_install needs.
  float get_setup_priority() const override { return setup_priority::BUS - 1.0f; }
  bool teardown() override;

  /// A vid or pid of 0 matches any device.
  void register_speaker(USBAudioStream *speaker, uint16_t vid, uint16_t pid) {
    this->register_endpoint_(Endpoint::SPEAKER, speaker, vid, pid);
  }
  void register_microphone(USBAudioStream *microphone, uint16_t vid, uint16_t pid) {
    this->register_endpoint_(Endpoint::MICROPHONE, microphone, vid, pid);
  }

  /// Main loop only. An open speaker is available even while idle.
  /// If the initial open and the idle retry both fail, the speaker stays unavailable. A playback request or a
  /// reconnect retries the open. A permanent stream-start failure keeps the speaker unavailable until it reconnects.
  bool is_speaker_available() const {
    const auto &speaker = this->endpoint_(Endpoint::SPEAKER);
    return speaker.handle.load() != nullptr && !speaker.start_rejected;
  }

  /// Start streaming as soon as the device is connected; the platform hears back through on_stream_state().
  void resume(Endpoint endpoint);
  void suspend(Endpoint endpoint);

  /// Safe from any task; the worker sends the values to the device.
  void set_speaker_volume_level(float volume);
  void set_speaker_mute_state(bool mute_state);

  // Safe from any task. While the worker holds the driver for a control transfer, these wait for it within timeout_ms
  // and return ESP_ERR_TIMEOUT if it is still busy, instead of blocking on the driver's interface lock for seconds.
  esp_err_t read_microphone(uint8_t *buffer, size_t size, size_t *bytes_read, uint32_t timeout_ms);
  esp_err_t write_speaker(const uint8_t *data, size_t length, uint32_t timeout_ms);

 protected:
  static constexpr size_t EVENT_QUEUE_LENGTH = 16;
  static constexpr size_t OP_QUEUE_LENGTH = 8;
  // Extra driver ring buffer space above the speaker's buffer_size, see Op::Type::OPEN.
  static constexpr uint32_t SPEAKER_RING_SLACK = 4;
  static constexpr size_t MAX_CONNECTS = 4;

  struct Connect {
    uint8_t addr;
    uint8_t iface;
  };

  /// Connects to try later, oldest first, without duplicates.
  struct ConnectList {
    std::array<Connect, MAX_CONNECTS> items{};
    uint8_t count{0};
    /// When the list is full the oldest one is dropped.
    void add(Connect connect);
    /// The list must not be empty.
    Connect take_first();
  };

  struct EndpointState {
    // Read by the platform tasks and the worker; cleared first when the device goes away.
    std::atomic<uac_host_device_handle_t> handle{nullptr};
    // A lost device, closed by the worker once the platform reports stream_idle().
    uac_host_device_handle_t closing{nullptr};
    USBAudioStream *platform{nullptr};
    // The device the platform is configured for; 0 matches any.
    uint16_t vid{0};
    uint16_t pid{0};
    uint8_t iface{0};
    bool stream_started{false};
    // The platform asked for the stream and has not stopped it.
    bool active{false};
    // Starting the connected device failed for good (see USBAudioEvent::rejected); cleared when it is closed.
    bool start_rejected{false};
    // An open or start is queued on the worker; its result event clears it.
    bool open_pending{false};
    bool start_pending{false};
    bool close_queued{false};
    // Counts resume() and suspend() calls, so a RESUMED that a later suspend overtook is ignored.
    uint8_t request_seq{0};
    // Connects that arrived while the old handle was still opening or closing, oldest first; opened one at a time
    // once that finishes. When the opened device is not the configured one, the next one is tried.
    ConnectList deferred{};
    // Opens that failed since the last device that opened. Any of them can be the configured device, because its vid
    // and pid are only known once it is open, so a retry tries them all.
    ConnectList failed{};
    // A failed close keeps `closing` and is retried after this time, a limited number of times.
    uint8_t close_attempts{0};
    uint32_t close_retry_ms{0};
  };

  struct ControlState {
    std::atomic<bool> pending{false};
    // Only touched by the worker, and reset while the speaker is closed.
    bool supported{true};
    uint8_t attempts{0};
  };

  /// A blocking driver call, run on the worker.
  struct Op {
    enum class Type : uint8_t {
      OPEN,
      START,
      RESUME,
      SUSPEND,
      CLOSE,
      CONTROLS,
    };

    uac_host_device_handle_t handle{nullptr};
    // OPEN: the device the platform is configured for; 0 matches any.
    uint16_t vid{0};
    uint16_t pid{0};
    uint8_t addr{0};
    uint8_t iface_num{0};
    // RESUME: copied to the result, see EndpointState::request_seq.
    uint8_t seq{0};
    Type type{Type::OPEN};
    Endpoint endpoint{Endpoint::SPEAKER};
    // CLOSE: stop the stream before closing.
    bool stop{false};
  };

  EndpointState &endpoint_(Endpoint endpoint) { return this->endpoints_[static_cast<size_t>(endpoint)]; }
  const EndpointState &endpoint_(Endpoint endpoint) const { return this->endpoints_[static_cast<size_t>(endpoint)]; }
  void register_endpoint_(Endpoint endpoint, USBAudioStream *platform, uint16_t vid, uint16_t pid) {
    auto &ep = this->endpoint_(endpoint);
    ep.platform = platform;
    ep.vid = vid;
    ep.pid = pid;
  }
  void process_events_(uint32_t now);
  void process_event_(const USBAudioEvent &event, uint32_t now);
  void open_stream_(Endpoint endpoint, uint8_t addr, uint8_t iface_num);
  /// Open the oldest deferred connect, if there is one.
  bool open_deferred_(Endpoint endpoint);
  /// Try the devices again that failed to open.
  void retry_failed_(Endpoint endpoint);
  /// After a device that was not opened: try the next one, or report the failed opens and schedule their retry.
  void open_next_(Endpoint endpoint);
  /// Retry a failed speaker open once per connect.
  void schedule_speaker_retry_(Endpoint endpoint);
  void on_opened_(const USBAudioEvent &event, uint32_t now);
  void on_started_(const USBAudioEvent &event);
  void on_resumed_(const USBAudioEvent &event);
  void on_closed_(const USBAudioEvent &event, uint32_t now);
  void start_stream_(Endpoint endpoint);
  void stream_failed_(Endpoint endpoint);
  void handle_disconnect_(uac_host_device_handle_t handle);
  void begin_close_(Endpoint endpoint);
  bool finish_closes_(uint32_t now);
  bool queue_op_(const Op &op);
  void queue_controls_();
  void post_event_(const USBAudioEvent &event);

  // Worker side: the only place that makes blocking driver calls after setup().
  static void worker_task(void *param);
  void run_op_(const Op &op);
  /// Keep platform reads and writes out of the driver while the worker uses it.
  void lock_driver_();
  /// Platform side: wait, within timeout_ms, until the worker is not using the driver, and count the caller as a
  /// driver user; timeout_ms is reduced by the wait. Returns false when the worker still holds it.
  bool enter_driver_(uint32_t &timeout_ms);
  void unlock_driver_();
  bool populate_stream_config_(Endpoint endpoint, uac_host_device_handle_t handle,
                               uac_host_stream_config_t &stream_config, bool &rejected);
  /// Send pending volume and mute; returns true when one should be retried later.
  bool apply_pending_speaker_controls_();
  bool apply_control_(ControlState &control, esp_err_t err, const LogString *name);

  static void driver_event_stub(uint8_t addr, uint8_t iface_num, uac_host_driver_event_t event, void *user_data);
  static void device_event_stub(uac_host_device_handle_t handle, uac_host_device_event_t event, void *user_data);

  StaticTask worker_;
  // Filled from the USB driver task and the worker, drained on the main loop.
  QueueHandle_t event_queue_{nullptr};
  // Filled on the main loop (and by volume/mute changes from any task), drained by the worker.
  QueueHandle_t op_queue_{nullptr};
  std::array<EndpointState, 2> endpoints_{};
  // Disconnects for devices whose open is still running on the worker, one per endpoint since a speakerphone opens
  // two interfaces; each is closed once its OPENED arrives.
  std::array<uac_host_device_handle_t, 2> lost_while_opening_{};
  // Counted on the USB driver task, logged from loop().
  std::atomic<uint32_t> transfer_errors_{0};
  StaticQueue_t event_queue_struct_{};
  StaticQueue_t op_queue_struct_{};
  std::array<uint8_t, EVENT_QUEUE_LENGTH * sizeof(USBAudioEvent)> event_queue_storage_{};
  std::array<uint8_t, OP_QUEUE_LENGTH * sizeof(Op)> op_queue_storage_{};
  ControlState volume_{};
  ControlState mute_{};
  std::atomic<uint8_t> speaker_volume_{100};
  std::atomic<bool> speaker_muted_{false};
  // A CONTROLS op is queued; the pending flags carry the latest values, so one is enough.
  std::atomic<bool> controls_queued_{false};
  // Set while the worker runs a driver call; platform reads and writes counted in driver_users_ back off.
  std::atomic<bool> driver_busy_{false};
  std::atomic<uint8_t> driver_users_{0};
  bool uac_installed_{false};
  bool speaker_open_retry_allowed_{false};
};

}  // namespace esphome::usb_audio

#endif
