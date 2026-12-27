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
  /// Key exchange and authentication, in the handshake task.
  SESSION_STATE_HANDSHAKE,
  SESSION_STATE_OPEN,
};

/// An SSH server that bridges each session to a UART, with public key authentication only.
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
  void set_host_key_hash(uint32_t hash) { this->host_key_hash_ = hash; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

 protected:
  friend struct UartSshCallbacks;

  /// Loads the P-384 host key, or makes and stores one on first boot, and publishes its public key.
  bool init_host_key_();
  void accept_();
  void start_handshake_(std::unique_ptr<socket::Socket> client);
  /// Runs wolfSSH_accept(); the task owns the session until it sets handshake_done_.
  static void handshake_task(void *arg);
  int handshake_io_(uint8_t *buf, size_t size, bool write);
  void finish_handshake_();
  void end_session_();
  /// Also ends a handshake. After a failure, the next client waits for the link's backoff.
  void close_session_(const LogString *reason, bool failed);
  void pump_();
  /// Each moves one chunk; true when another may follow at once.
  bool read_channel_(size_t &room);
  bool write_channel_();

  static constexpr size_t READ_CHUNK = 128;
  static constexpr size_t WRITE_CHUNK = 256;
  // 1 KB of UART output per 16 ms loop pass keeps up with 460800 baud.
  static constexpr size_t CHUNKS_PER_LOOP = 4;
  // Until the client offers an authorized key, with time for its prompt about an unknown host key.
  static constexpr uint32_t PREAUTH_TIMEOUT_MS = 30000;
  // OpenSSH's LoginGraceTime: room for the client's passphrase prompt.
  static constexpr uint32_t HANDSHAKE_TIMEOUT_MS = 120000;
  static constexpr uint32_t HANDSHAKE_WAIT_SLICE_MS = 100;  // How often the task checks for shutdown.
  static constexpr uint32_t HANDSHAKE_TASK_STACK_SIZE = 8192;
  static constexpr uint8_t HANDSHAKE_TASK_PRIORITY = 1;   // The main loop's, so they share a core fairly.
  static constexpr uint32_t RELISTEN_INTERVAL_MS = 1000;  // Also the wait after a failed handshake.
  static constexpr uint32_t EOF_FLUSH_TIMEOUT_MS = 5000;  // After EOF: how long the session may stall.

  socket::TcpClientLink link_;
  socket::TcpListener listener_;
  // Owned by the handshake task; the link adopts it once the session opens.
  std::unique_ptr<socket::Socket> handshake_sock_;
  WOLFSSH_CTX *ctx_{nullptr};
  WOLFSSH *ssh_{nullptr};
  const uint8_t *authorized_keys_{nullptr};
  size_t authorized_keys_len_{0};
  uint32_t host_key_hash_{0};
  uint32_t handshake_start_ms_{0};
  uint32_t handshake_deadline_ms_{0};
  int handshake_result_{0};
  uint32_t last_write_ms_{0};
  // UART bytes the channel has not taken yet.
  uint8_t tx_buf_[WRITE_CHUNK];
  uint16_t tx_len_{0};
  SessionState state_{SessionState::SESSION_STATE_IDLE};
  bool rx_pending_{false};  // wolfSSH may hold more channel data.
  bool tx_stalled_{false};  // wolfSSH holds output the socket could not take yet.
  // The client sent EOF; what it sent before is still read.
  bool eof_received_{false};
  bool exit_sent_{false};
  // Written by the handshake task, read after handshake_done_. The client asked for a command or subsystem.
  bool request_refused_{false};
  bool handshake_timed_out_{false};
  // uint8_t: std::atomic<bool> is an out-of-line call on Xtensa.
  std::atomic<uint8_t> handshake_done_{0};
  std::atomic<uint8_t> handshake_abort_{0};
};

}  // namespace esphome::uart_ssh

#endif  // USE_ESP_IDF
