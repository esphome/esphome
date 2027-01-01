#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP_IDF

#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#include "esphome/components/socket/tcp_client_link.h"
#include "esphome/components/socket/tcp_listener.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"

#include <freertos/FreeRTOS.h>
#include <freertos/stream_buffer.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

// wolfSSH types stay out of this header: its settings only apply where the library is built.
struct WOLFSSH_CTX;
struct WOLFSSH;

namespace esphome::uart_ssh {

struct UartSshCallbacks;

enum class SessionState : uint8_t {
  SESSION_STATE_IDLE,
  /// The session task owns the connection: the handshake, then the open session.
  SESSION_STATE_ACTIVE,
};

enum class HostKeyType : uint8_t {
  HOST_KEY_TYPE_ED25519,
  HOST_KEY_TYPE_ECDSA_NISTP384,
  HOST_KEY_TYPE_ECDSA_NISTP521,
};

/// An SSH server that bridges each session to a UART, with public key authentication only.
///
/// All of a session's SSH work, including its key exchanges, runs in its own task; the main loop only moves bytes
/// between the UART and two stream buffers.
class UartSsh final : public Component, public uart::UARTDevice {
#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(connected)
#endif
#ifdef USE_TEXT_SENSOR
  SUB_TEXT_SENSOR(host_key)
#endif

 public:
  void set_port(uint16_t port) { this->link_.set_port(port); }
  /// keys: the key blobs as consecutive SSH strings.
  void set_authorized_keys(const uint8_t *keys, size_t len) {
    this->authorized_keys_ = keys;
    this->authorized_keys_len_ = len;
  }
  void set_host_key_type(HostKeyType type) { this->host_key_type_ = type; }
  void set_host_key_hash(uint32_t hash) { this->host_key_hash_ = hash; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

 protected:
  friend struct UartSshCallbacks;

  /// Frees what setup() took and marks the component failed.
  void fail_setup_();
  /// Loads the host key, or makes and stores one on first boot, and publishes its public key.
  bool init_host_key_();
  void accept_();
  void start_session_(std::unique_ptr<socket::Socket> client);
  /// Runs the session; it owns ssh_ and sock_ until it sets task_done_, then waits to be deleted.
  static void session_task(void *arg);
  void run_session_();
  /// Moves the open session's data until it ends.
  void bridge_();
  /// Records why the session ended, for the main loop to log once the task is done. Task only.
  void end_(const LogString *reason, bool failed, int err);
  int session_io_(uint8_t *buf, size_t size, bool write);
  /// Main loop: deletes the task and frees what it left, once it is done and suspended.
  void finish_session_();
  void pump_uart_();
  void discard_uart_(size_t limit = UART_DISCARD_PER_LOOP);

  static constexpr size_t READ_CHUNK = 128;
  static constexpr size_t WRITE_CHUNK = 256;
  // Per direction: covers a 16 ms loop pass at 460800 baud.
  static constexpr size_t STREAM_BUFFER_SIZE = 1024;
  // 512 bytes per 16 ms loop pass keeps up with 256000 baud.
  static constexpr size_t UART_WRITE_PER_LOOP = 512;
  static constexpr size_t UART_DISCARD_PER_LOOP = 1024;  // Bounds a loop pass; more waits for the next.
  // Until the client offers an authorized key, with time for its prompt about an unknown host key.
  static constexpr uint32_t PREAUTH_TIMEOUT_MS = 30000;
  // OpenSSH's LoginGraceTime: room for the client's passphrase prompt.
  static constexpr uint32_t HANDSHAKE_TIMEOUT_MS = 120000;
  // How long the task waits on the socket before it checks the UART and for shutdown.
  static constexpr uint32_t HANDSHAKE_WAIT_SLICE_MS = 100;
  static constexpr uint32_t SESSION_WAIT_SLICE_MS = 10;
  // An ML-KEM key exchange peaks at about 10.3 KB on an ESP32-S3.
  static constexpr uint32_t SESSION_TASK_STACK_SIZE = 12288;
  // The main loop's for the handshake, so the login's crypto is not starved. The open session then drops to idle
  // priority: busy moving data, it must not leave other tasks that wake only the main loop's core to run on. On one
  // core it is back at the main loop's priority only while a fast loop is requested; kept there, it lost UART data.
  static constexpr uint8_t HANDSHAKE_TASK_PRIORITY = 1;
  static constexpr uint8_t SESSION_TASK_PRIORITY = tskIDLE_PRIORITY;
  static constexpr uint32_t RELISTEN_INTERVAL_MS = 1000;  // Also the wait after a failed session.
  static constexpr uint32_t EOF_FLUSH_TIMEOUT_MS = 5000;  // After EOF: how long the session may stall.
  static constexpr uint32_t SHUTDOWN_WAIT_MS = 200;       // For the task to send its disconnect.

  // Only its listen backoff is used: the session task owns the client socket.
  socket::TcpClientLinkBase link_;
  socket::TcpListener listener_;
  std::unique_ptr<socket::Socket> sock_;
  WOLFSSH_CTX *ctx_{nullptr};
  WOLFSSH *ssh_{nullptr};
  TaskHandle_t task_{nullptr};
  // SSH to UART, written by the task; UART to SSH, read by the task.
  StreamBufferHandle_t to_uart_{nullptr};
  StreamBufferHandle_t from_uart_{nullptr};
  const uint8_t *authorized_keys_{nullptr};
  size_t authorized_keys_len_{0};
  uint32_t host_key_hash_{0};
  uint32_t last_write_ms_{0};
  HostKeyType host_key_type_{HostKeyType::HOST_KEY_TYPE_ECDSA_NISTP384};
  SessionState state_{SessionState::SESSION_STATE_IDLE};
  bool opened_{false};  // Main loop: the open session was reported.

  // Written by the task, read by the main loop after session_open_ or task_done_.
  uint32_t session_start_ms_{0};
  uint32_t handshake_deadline_ms_{0};
  uint32_t handshake_ms_{0};
  const LogString *end_reason_{nullptr};
  int end_error_{0};
  bool end_failed_{false};
  bool request_refused_{false};  // The client asked for a command or subsystem.
  bool handshake_timed_out_{false};
  bool task_open_{false};           // Task only: the handshake is over.
  bool sending_disconnect_{false};  // Task only: the disconnect goes out despite the abort.
  uint32_t write_deadline_ms_{0};   // Task only: when set, writes wait for the socket until then.
  char user_[33]{};
  // uint8_t: std::atomic<bool> is an out-of-line call on Xtensa.
  std::atomic<uint8_t> session_open_{0};
  std::atomic<uint8_t> task_done_{0};
  std::atomic<uint8_t> task_abort_{0};
};

}  // namespace esphome::uart_ssh

#endif  // USE_ESP_IDF
