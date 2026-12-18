#include "uart_ssh.h"

#ifdef USE_ESP_IDF

#if !defined(USE_SOCKET_IMPL_BSD_SOCKETS) && !defined(USE_SOCKET_IMPL_LWIP_SOCKETS)
#error "uart_ssh needs the bsd_sockets or lwip_sockets socket implementation"
#endif

#include "authorized_keys.h"

#include "esphome/core/alloc_helpers.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

// Read the library headers with the settings the libraries are built with.
#ifndef WOLFSSL_USER_SETTINGS
#define WOLFSSL_USER_SETTINGS
#endif
#ifndef WOLFSSH_USER_SETTINGS
#define WOLFSSH_USER_SETTINGS
#endif
#ifndef WOLFSSL_ESPIDF
#define WOLFSSL_ESPIDF
#endif
#include <wolfssl/wolfcrypt/settings.h>
#include <wolfssh/ssh.h>
#include <wolfssl/wolfcrypt/asn_public.h>
#include <wolfssl/wolfcrypt/ecc.h>
#include <wolfssl/wolfcrypt/random.h>

#include <mbedtls/platform_util.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cerrno>
#include <cinttypes>
#include <cstring>
#include <string>

namespace esphome::uart_ssh {

ESPHOME_LOG_TAG(TAG, "uart_ssh");

namespace {

constexpr char HOST_KEY_TYPE[] = "ecdsa-sha2-nistp384";
// The public key blob (RFC 5656) up to the point: type, curve and point length, each length-prefixed.
constexpr char HOST_KEY_BLOB_PREFIX[] = "\0\0\0\023ecdsa-sha2-nistp384\0\0\0\010nistp384\0\0\0\141";
constexpr size_t HOST_KEY_BLOB_PREFIX_LEN = sizeof(HOST_KEY_BLOB_PREFIX) - 1;
// A SEC1 DER P-384 key with its public key is 167 bytes.
constexpr size_t HOST_KEY_DER_MAX = 176;
constexpr size_t HOST_KEY_POINT_SIZE = 1 + 2 * 48;

struct HostKeyRecord {
  uint8_t der_len;
  uint8_t der[HOST_KEY_DER_MAX];
} PACKED;  // NOLINT

/// The error of a failed wolfSSH call: its return value, or the session's error for the generic WS_ERROR.
int error_code(WOLFSSH *ssh, int ret) {
  int err = ret == WS_ERROR ? wolfSSH_get_error(ssh) : ret;
  return err != WS_SUCCESS ? err : ret;
}

/// Whether a failed wolfSSH call only has to be repeated later.
bool would_block(int err) { return err == WS_WANT_READ || err == WS_WANT_WRITE; }

}  // namespace

/// The C callbacks wolfSSH calls; ctx is the UartSsh that owns the session.
struct UartSshCallbacks {
  static int recv(WOLFSSH * /*ssh*/, void *buf, word32 size, void *ctx) {
    auto *self = static_cast<UartSsh *>(ctx);
    if (self->state_ == SessionState::SESSION_STATE_HANDSHAKE) {
      return self->handshake_io_(static_cast<uint8_t *>(buf), size, false);
    }
    ssize_t count = self->link_.read(static_cast<uint8_t *>(buf), size);
    if (count > 0) {
      return static_cast<int>(count);
    }
    return count == 0 ? WS_CBIO_ERR_WANT_READ : WS_CBIO_ERR_CONN_CLOSE;
  }

  static int send(WOLFSSH * /*ssh*/, void *buf, word32 size, void *ctx) {
    auto *self = static_cast<UartSsh *>(ctx);
    if (self->state_ == SessionState::SESSION_STATE_HANDSHAKE) {
      return self->handshake_io_(static_cast<uint8_t *>(buf), size, true);
    }
    if (!self->link_.connected()) {
      return WS_CBIO_ERR_CONN_CLOSE;
    }
    // Make room first, so a full buffer only blocks when the socket does.
    self->link_.flush_tx();
    size_t queued = self->link_.queue(static_cast<const uint8_t *>(buf), size);
    if (queued == 0) {
      return self->link_.connected() ? WS_CBIO_ERR_WANT_WRITE : WS_CBIO_ERR_CONN_CLOSE;
    }
    return static_cast<int>(queued);
  }

  static int user_auth_types(WOLFSSH * /*ssh*/, void * /*ctx*/) { return WOLFSSH_USERAUTH_PUBLICKEY; }

  /// Only an interactive shell reaches the UART; finish_handshake_() closes a session that asked for more.
  static int refuse_channel_request(WOLFSSH_CHANNEL * /*channel*/, void *ctx) {
    static_cast<UartSsh *>(ctx)->request_refused_ = true;
    return 1;
  }

  static int user_auth(byte type, WS_UserAuthData *data, void *ctx) {
    auto *self = static_cast<UartSsh *>(ctx);
    if (type != WOLFSSH_USERAUTH_PUBLICKEY) {
      return WOLFSSH_USERAUTH_INVALID_AUTHTYPE;
    }
    const auto &key = data->sf.publicKey;
    if (!is_authorized_key(self->authorized_keys_, self->authorized_keys_len_, key.publicKey, key.publicKeySz)) {
      ESP_LOGD(TAG, "Offered key not authorized");  // Clients offer every key they hold: routine.
      return WOLFSSH_USERAUTH_INVALID_PUBLICKEY;
    }
    // wolfSSH checks the signature after this returns. Leave time for the client's passphrase prompt.
    self->handshake_deadline_ms_ = self->handshake_start_ms_ + UartSsh::HANDSHAKE_TIMEOUT_MS;
    return WOLFSSH_USERAUTH_SUCCESS;
  }
};

void UartSsh::setup() {
  this->link_.begin(TAG);
  this->link_.set_reconnect_interval(RELISTEN_INTERVAL_MS);
  this->link_.set_idle_timeout(EOF_FLUSH_TIMEOUT_MS);
  this->listener_.begin(TAG);
#ifdef USE_BINARY_SENSOR
  PUBLISH_STATE(this->connected_binary_sensor_, false);
#endif

  if (wolfSSH_Init() != WS_SUCCESS) {
    this->mark_failed(LOG_STR("wolfSSH init failed"));
    return;
  }
  this->ctx_ = wolfSSH_CTX_new(WOLFSSH_ENDPOINT_SERVER, nullptr);
  if (this->ctx_ == nullptr) {
    this->mark_failed(LOG_STR("Out of memory"));
    return;
  }
  if (!this->init_host_key_()) {
    this->mark_failed(LOG_STR("Host key unavailable"));
    return;
  }
  wolfSSH_SetIORecv(this->ctx_, UartSshCallbacks::recv);
  wolfSSH_SetIOSend(this->ctx_, UartSshCallbacks::send);
  wolfSSH_SetUserAuth(this->ctx_, UartSshCallbacks::user_auth);
  wolfSSH_SetUserAuthTypes(this->ctx_, UartSshCallbacks::user_auth_types);
  wolfSSH_CTX_SetChannelReqExecCb(this->ctx_, UartSshCallbacks::refuse_channel_request);
  wolfSSH_CTX_SetChannelReqSubsysCb(this->ctx_, UartSshCallbacks::refuse_channel_request);
}

bool UartSsh::init_host_key_() {
  ESPPreferenceObject pref = global_preferences->make_preference<HostKeyRecord>(this->host_key_hash_, true);
  HostKeyRecord record{};
  ecc_key key;
  WC_RNG rng;
  int err = wc_InitRng(&rng);
  if (err != 0) {
    ESP_LOGE(TAG, "RNG init failed: %d", err);
    return false;
  }
  wc_ecc_init(&key);  // Only fails for a null key.
  word32 idx = 0;
  bool stored = pref.load(&record) && record.der_len != 0;
  bool ok = stored && record.der_len <= sizeof(record.der) &&
            wc_EccPrivateKeyDecode(record.der, &idx, &key, record.der_len) == 0;
  if (!ok) {
    if (stored) {
      ESP_LOGW(TAG, "Stored host key is unreadable");
    }
    ESP_LOGI(TAG, "Generating host key");
    wc_ecc_free(&key);
    wc_ecc_init(&key);
    int len = wc_ecc_make_key_ex(&rng, 48, &key, ECC_SECP384R1);
    if (len == 0) {
      len = wc_EccKeyToDer(&key, record.der, sizeof(record.der));
    }
    ok = len > 0;
    if (!ok) {
      ESP_LOGE(TAG, "Host key generation failed: %d", len);
    }
    record.der_len = ok ? static_cast<uint8_t>(len) : 0;
    // A key that cannot be stored still serves this boot.
    if (ok && (!pref.save(&record) || !pref.sync())) {
      ESP_LOGE(TAG, "Could not store the host key");
    }
  }
#ifdef USE_TEXT_SENSOR
  uint8_t blob[HOST_KEY_BLOB_PREFIX_LEN + HOST_KEY_POINT_SIZE];
  word32 point_len = HOST_KEY_POINT_SIZE;
  bool publish = ok && this->host_key_text_sensor_ != nullptr;
  if (publish && (wc_ecc_export_x963(&key, blob + HOST_KEY_BLOB_PREFIX_LEN, &point_len) != 0 ||
                  point_len != HOST_KEY_POINT_SIZE)) {
    ESP_LOGW(TAG, "Could not export the host public key");
    publish = false;
  }
  if (publish) {
    std::memcpy(blob, HOST_KEY_BLOB_PREFIX, HOST_KEY_BLOB_PREFIX_LEN);
    // "type base64", as in known_hosts; built once, at boot.
    std::string line = HOST_KEY_TYPE;
    line += ' ';
    line += base64_encode(blob, sizeof(blob));  // NOLINT
    this->host_key_text_sensor_->publish_state(line);
  }
#endif
  wc_ecc_free(&key);
  wc_FreeRng(&rng);
  // It decodes the key as above, so only a lack of memory makes it fail.
  int used = ok ? wolfSSH_CTX_UsePrivateKey_buffer(this->ctx_, record.der, record.der_len, WOLFSSH_FORMAT_ASN1) : 0;
  mbedtls_platform_zeroize(&record, sizeof(record));
  if (used != WS_SUCCESS) {
    ESP_LOGE(TAG, "Host key not loaded: %s", wolfSSH_ErrorToName(used));
  }
  return ok && used == WS_SUCCESS;
}

void UartSsh::dump_config() {
  ESP_LOGCONFIG(TAG, "UART SSH:\n  Port: %u", this->link_.port());
  this->listener_.dump_config();
#ifdef USE_BINARY_SENSOR
  LOG_BINARY_SENSOR("  ", "Connected", this->connected_binary_sensor_);
#endif
#ifdef USE_TEXT_SENSOR
  LOG_TEXT_SENSOR("  ", "Host Key", this->host_key_text_sensor_);
#endif
}

void UartSsh::on_shutdown() {
  this->listener_.close();
  if (this->state_ == SessionState::SESSION_STATE_HANDSHAKE) {
    this->handshake_abort_.store(true, std::memory_order_relaxed);  // The task owns the session until it stops.
    return;
  }
  if (this->ssh_ != nullptr) {
    wolfSSH_SendDisconnect(this->ssh_, WOLFSSH_DISCONNECT_BY_APPLICATION);
    this->link_.flush_tx();
  }
  this->link_.close();
  this->end_session_();
}

void UartSsh::accept_() {
  if (this->link_.in_backoff() || !this->listener_.poll_listen(this->link_)) {
    return;
  }
  auto client = this->listener_.accept(this->link_);
  if (client != nullptr) {
    this->start_handshake_(std::move(client));
  }
}

void UartSsh::start_handshake_(std::unique_ptr<socket::Socket> client) {
  this->handshake_sock_ = std::move(client);
  this->state_ = SessionState::SESSION_STATE_HANDSHAKE;
  // Blocking I/O that gives up every slice, so the task can check its deadline and for shutdown.
  timeval slice{0, static_cast<suseconds_t>(HANDSHAKE_WAIT_SLICE_MS * 1000)};
  if (this->handshake_sock_->setblocking(true) != 0 ||
      this->handshake_sock_->setsockopt(SOL_SOCKET, SO_RCVTIMEO, &slice, sizeof(slice)) != 0 ||
      this->handshake_sock_->setsockopt(SOL_SOCKET, SO_SNDTIMEO, &slice, sizeof(slice)) != 0) {
    this->close_session_(LOG_STR("socket setup failed"), true);
    return;
  }
  this->ssh_ = wolfSSH_new(this->ctx_);
  if (this->ssh_ == nullptr) {
    this->close_session_(LOG_STR("out of memory"), true);
    return;
  }
  wolfSSH_SetIOReadCtx(this->ssh_, this);
  wolfSSH_SetIOWriteCtx(this->ssh_, this);
  wolfSSH_SetUserAuthCtx(this->ssh_, this);
  wolfSSH_SetChannelReqCtx(this->ssh_, this);
  this->request_refused_ = false;
  this->handshake_timed_out_ = false;
  this->handshake_abort_.store(false, std::memory_order_relaxed);
  this->handshake_done_.store(false, std::memory_order_relaxed);
  this->handshake_start_ms_ = App.get_loop_component_start_time();
  this->handshake_deadline_ms_ = this->handshake_start_ms_ + PREAUTH_TIMEOUT_MS;
  // The software crypto takes hundreds of milliseconds; keep it off the main loop.
  if (xTaskCreate(&UartSsh::handshake_task, "uart_ssh", HANDSHAKE_TASK_STACK_SIZE, this, HANDSHAKE_TASK_PRIORITY,
                  nullptr) != pdPASS) {
    this->close_session_(LOG_STR("could not start the handshake task"), true);
  }
}

void UartSsh::handshake_task(void *arg) {
  auto *self = static_cast<UartSsh *>(arg);
  int ret = wolfSSH_accept(self->ssh_);
  self->handshake_result_ = ret == WS_SUCCESS ? WS_SUCCESS : error_code(self->ssh_, ret);  // Decided by ret alone.
  // Everything above is visible to the main loop once it sees the flag.
  self->handshake_done_.store(true, std::memory_order_release);
  App.wake_loop_threadsafe();
  vTaskDelete(nullptr);
}

int UartSsh::handshake_io_(uint8_t *buf, size_t size, bool write) {
  socket::Socket *sock = this->handshake_sock_.get();
  while (true) {
    // On every call: a client that keeps sending must not outlast the deadline.
    if (this->handshake_abort_.load(std::memory_order_relaxed)) {
      return WS_CBIO_ERR_CONN_CLOSE;
    }
    if (static_cast<int32_t>(this->handshake_deadline_ms_ - millis()) <= 0) {
      this->handshake_timed_out_ = true;
      return WS_CBIO_ERR_TIMEOUT;
    }
    ssize_t count = write ? sock->write(buf, size) : sock->read(buf, size);
    if (count > 0) {
      return static_cast<int>(count);
    }
    // EAGAIN: the slice passed with nothing to read or no room to write.
    if ((count == 0 && !write) || (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
      return WS_CBIO_ERR_CONN_CLOSE;
    }
  }
}

void UartSsh::finish_handshake_() {
  uint32_t elapsed = App.get_loop_component_start_time() - this->handshake_start_ms_;
  if (this->handshake_result_ != WS_SUCCESS) {
    ESP_LOGD(TAG, "Handshake ended after %" PRIu32 "ms: %s", elapsed, wolfSSH_ErrorToName(this->handshake_result_));
    this->close_session_(this->handshake_timed_out_ ? LOG_STR("handshake timed out") : LOG_STR("handshake failed"),
                         true);
    return;
  }
  if (this->request_refused_) {
    this->close_session_(LOG_STR("only interactive sessions are supported"), true);
    return;
  }
  this->link_.adopt(std::move(this->handshake_sock_));
  this->state_ = SessionState::SESSION_STATE_OPEN;
  this->rx_pending_ = true;  // Channel data may have come with the last handshake message.
  const char *user = wolfSSH_GetUsername(this->ssh_);
  ESP_LOGI(TAG, "Session opened for '%s' in %" PRIu32 "ms", user != nullptr ? user : "", elapsed);
#ifdef USE_BINARY_SENSOR
  PUBLISH_STATE(this->connected_binary_sensor_, true);
#endif
}

void UartSsh::end_session_() {
  if (this->ssh_ != nullptr) {
    wolfSSH_free(this->ssh_);
    this->ssh_ = nullptr;
  }
  if (this->state_ == SessionState::SESSION_STATE_OPEN) {
    ESP_LOGI(TAG, "Session closed");
#ifdef USE_BINARY_SENSOR
    PUBLISH_STATE(this->connected_binary_sensor_, false);
#endif
  }
  this->state_ = SessionState::SESSION_STATE_IDLE;
  this->tx_len_ = 0;
  this->rx_pending_ = false;
  this->tx_stalled_ = false;
  this->eof_received_ = false;
  this->exit_sent_ = false;
}

void UartSsh::close_session_(const LogString *reason, bool failed) {
  ESP_LOGI(TAG, "Closing connection: %s", LOG_STR_ARG(reason));
  if (failed) {
    // Failing clients cannot follow each other without a pause.
    this->link_.note_attempt();
  }
  if (this->handshake_sock_ != nullptr) {
    this->handshake_sock_->close();
    this->handshake_sock_.reset();
  }
  this->link_.flush_tx();
  this->link_.close();
  this->end_session_();
}

bool UartSsh::read_channel_(size_t &room) {
  // Leave what the UART cannot take in wolfSSH, so the SSH window throttles the client.
  if (room == 0 && !this->exit_sent_) {
    this->link_.note_io();  // A slow UART is not a stalled client.
    this->rx_pending_ = true;
    return false;
  }
  uint8_t tmp[READ_CHUNK];
  size_t want = std::min(room, sizeof(tmp));
  int ret;
  if (this->eof_received_) {
    // Only with all output sent: a held-up window adjustment would lose the count of bytes a read took.
    if (this->exit_sent_ || this->tx_stalled_ || !this->link_.flush_tx()) {
      this->rx_pending_ = true;  // After the exit, pump_() reads until the client closes.
      return false;
    }
    // stream_read() reports the EOF before the data that came ahead of it; that is still in the channel.
    WOLFSSH_CHANNEL *channel = wolfSSH_ChannelNext(this->ssh_, nullptr);
    ret = channel != nullptr ? wolfSSH_ChannelRead(channel, tmp, want) : 0;
    if (ret == 0) {
      // wolfSSH answered the client's EOF; the exit status and channel close let the client exit cleanly.
      ret = wolfSSH_stream_exit(this->ssh_, 0);
      this->tx_stalled_ = ret == WS_WANT_WRITE;
      this->exit_sent_ = true;
      if (ret == WS_SUCCESS || this->tx_stalled_) {
        return false;
      }  // Any other error: the read error handling below.
    }
  } else {
    ret = wolfSSH_stream_read(this->ssh_, tmp, want);
  }
  if (ret > 0) {
    this->write_array(tmp, static_cast<size_t>(ret));
    room -= static_cast<size_t>(ret);
    this->link_.note_io();
    this->last_write_ms_ = App.get_loop_component_start_time();
    this->rx_pending_ = true;
    return true;
  }
  this->rx_pending_ = false;
  if (!this->link_.connected()) {
    return false;
  }
  int err = error_code(this->ssh_, ret);
  if (would_block(err)) {
    if (err == WS_WANT_WRITE) {
      // A window adjustment is waiting to be sent; read again once it is.
      this->rx_pending_ = true;
      this->tx_stalled_ = true;
    }
    return false;
  }
  if (err == WS_REKEYING) {
    // Reading on processes the key re-exchange.
    this->rx_pending_ = true;
  } else if (err == WS_CHANNEL_CLOSED) {
    // Checked first: a closed channel also reads as EOF.
    this->close_session_(LOG_STR("client closed the channel"), false);
  } else if (err == WS_EOF) {
    this->eof_received_ = true;
    this->link_.note_io();
    // wolfSSH's EOF reply may be waiting to be sent.
    this->tx_stalled_ = wolfSSH_get_error(this->ssh_) == WS_WANT_WRITE;
    this->rx_pending_ = true;
  } else {
    ESP_LOGW(TAG, "Read failed: %s", wolfSSH_ErrorToName(err));
    this->close_session_(LOG_STR("read failed"), true);
  }
  return false;
}

bool UartSsh::write_channel_() {
  if (this->tx_len_ == 0) {
    size_t want = std::min<size_t>(this->available(), sizeof(this->tx_buf_));
    if (want == 0 || !this->read_array(this->tx_buf_, want)) {
      return false;
    }
    this->tx_len_ = static_cast<uint16_t>(want);
  }
  int ret = wolfSSH_stream_send(this->ssh_, this->tx_buf_, this->tx_len_);
  if (ret > 0) {
    // wolfSSH took these bytes, even when the socket could not take all of its packet.
    this->tx_len_ -= static_cast<uint16_t>(ret);
    if (this->tx_len_ != 0) {
      std::memmove(this->tx_buf_, this->tx_buf_ + ret, this->tx_len_);
    }
    this->tx_stalled_ = wolfSSH_get_error(this->ssh_) == WS_WANT_WRITE;
    return this->tx_len_ == 0 && !this->tx_stalled_;
  }
  if (!this->link_.connected()) {
    return false;
  }
  int err = error_code(this->ssh_, ret);
  if (err == WS_WINDOW_FULL || err == WS_REKEYING) {
    // The read path processes the window adjustment or the key exchange.
    this->rx_pending_ = true;
    return false;
  }
  if (would_block(err)) {
    this->tx_stalled_ = true;
    return false;
  }
  ESP_LOGW(TAG, "Write failed: %s", wolfSSH_ErrorToName(err));
  this->close_session_(LOG_STR("write failed"), true);
  return false;
}

void UartSsh::pump_() {
  size_t room = this->parent_->paced_write_room(this->last_write_ms_);  // One budget for every chunk of this pass.
  // Flushes output the socket refused and reads one message, so a full UART or the exit still sees the close.
  if (this->tx_stalled_ || ((room == 0 || this->exit_sent_) && (this->rx_pending_ || this->link_.ready()))) {
    int ret = wolfSSH_worker(this->ssh_, nullptr);
    this->tx_stalled_ = wolfSSH_get_error(this->ssh_) == WS_WANT_WRITE;
    int err = error_code(this->ssh_, ret);
    if (err == WS_SUCCESS || err == WS_CHAN_RXD) {
      this->rx_pending_ = true;
    } else if (err == WS_CHANNEL_CLOSED) {
      this->close_session_(LOG_STR("client closed the channel"), false);
      return;
    } else if (err != WS_REKEYING && !would_block(err)) {
      if (this->link_.connected()) {
        ESP_LOGD(TAG, "Connection ended: %s", wolfSSH_ErrorToName(err));  // After the exit, the client finished.
        this->close_session_(this->exit_sent_ ? LOG_STR("client done") : LOG_STR("failed"), !this->exit_sent_);
      }
      return;
    }
    // The worker may have taken the client's EOF, and wolfSSH answered it: send nothing more.
    WOLFSSH_CHANNEL *channel = wolfSSH_ChannelNext(this->ssh_, nullptr);
    if (channel != nullptr && wolfSSH_ChannelGetEof(channel) != 0 && !this->eof_received_) {
      this->eof_received_ = this->rx_pending_ = true;
      this->link_.note_io();
    }
  }
  for (size_t pass = 0; pass < CHUNKS_PER_LOOP; pass++) {
    if (this->state_ != SessionState::SESSION_STATE_OPEN || !(this->rx_pending_ || this->link_.ready()) ||
        !this->read_channel_(room)) {
      break;
    }
  }
  for (size_t pass = 0; pass < CHUNKS_PER_LOOP; pass++) {
    if (this->state_ != SessionState::SESSION_STATE_OPEN || this->eof_received_ || !this->link_.connected() ||
        this->tx_stalled_ || !this->write_channel_()) {
      break;
    }
  }
}

void UartSsh::loop() {
  if (this->ctx_ == nullptr) {
    return;
  }
  switch (this->state_) {
    case SessionState::SESSION_STATE_IDLE:
      // A client that arrives while a session is open waits in the listen backlog.
      this->accept_();
      return;
    case SessionState::SESSION_STATE_HANDSHAKE:
      if (this->handshake_done_.load(std::memory_order_acquire)) {
        this->finish_handshake_();
      }
      return;
    case SessionState::SESSION_STATE_OPEN:
      break;
  }
  if (this->link_.connected()) {
    this->pump_();
  }
  if (this->state_ != SessionState::SESSION_STATE_OPEN) {
    return;
  }
  this->link_.flush_tx();
  if (this->eof_received_) {
    this->link_.check_idle();  // Closes when a client stops taking the output before the close.
  }
  if (!this->link_.connected()) {
    this->end_session_();
  }
}

}  // namespace esphome::uart_ssh

#endif  // USE_ESP_IDF
