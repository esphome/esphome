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
#include <wolfssh/version.h>
#include <wolfssl/wolfcrypt/asn_public.h>
#include <wolfssl/wolfcrypt/ecc.h>
#include <wolfssl/wolfcrypt/ed25519.h>
#include <wolfssl/wolfcrypt/error-crypt.h>
#include <wolfssl/wolfcrypt/random.h>

#include <mbedtls/platform_util.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <cstddef>
#include <cstring>
#include <string>

namespace esphome::uart_ssh {

ESPHOME_LOG_TAG(TAG, "uart_ssh");

namespace {

/// What a host key type is called in SSH, and how wolfCrypt makes it.
struct HostKeySpec {
  const char *name;
  // The public key blob (RFC 5656, RFC 8709) up to the key itself: its strings and the key's length.
  const char *blob_prefix;
  uint8_t blob_prefix_len;
  uint8_t public_size;
  uint8_t private_size;
  int curve_id;     // ECDSA only.
  uint8_t der_max;  // Room for the key in flash. Changing it loses the stored keys.
};

#define HOST_KEY_BLOB_PREFIX(prefix) prefix, sizeof(prefix) - 1
// In HostKeyType order. In DER, with their public keys, a P-384 key is 167 bytes and a P-521 key 223.
constexpr HostKeySpec HOST_KEY_SPECS[] = {
    {"ssh-ed25519", HOST_KEY_BLOB_PREFIX("\0\0\0\013ssh-ed25519\0\0\0\040"), ED25519_PUB_KEY_SIZE, ED25519_KEY_SIZE, 0,
     176},
    {"ecdsa-sha2-nistp384", HOST_KEY_BLOB_PREFIX("\0\0\0\023ecdsa-sha2-nistp384\0\0\0\010nistp384\0\0\0\141"),
     1 + 2 * 48, 48, ECC_SECP384R1, 176},
    {"ecdsa-sha2-nistp521", HOST_KEY_BLOB_PREFIX("\0\0\0\023ecdsa-sha2-nistp521\0\0\0\010nistp521\0\0\0\205"),
     1 + 2 * 66, 66, ECC_SECP521R1, 232},
};
#undef HOST_KEY_BLOB_PREFIX
constexpr size_t HOST_KEY_DER_MAX = 232;
constexpr size_t HOST_KEY_BLOB_MAX = 39 + 1 + 2 * 66;  // P-521's prefix and point.
static_assert(std::ranges::all_of(HOST_KEY_SPECS, [](const HostKeySpec &spec) {
  return spec.der_max <= HOST_KEY_DER_MAX && spec.blob_prefix_len + spec.public_size <= HOST_KEY_BLOB_MAX;
}));

struct HostKeyRecord {
  uint8_t der_len;
  uint8_t der[HOST_KEY_DER_MAX];  // Only the type's der_max bytes are stored.
} PACKED;                         // NOLINT

#ifdef USE_UART_SSH_HOST_KEY_ED25519
struct Ed25519HostKey {
  ed25519_key key;
  Ed25519HostKey() { wc_ed25519_init(&this->key); }  // Only fails for a null key.
  ~Ed25519HostKey() { wc_ed25519_free(&this->key); }
  int decode(const HostKeyRecord &record, const HostKeySpec & /*spec*/) {
    word32 idx = 0;
    return wc_Ed25519PrivateKeyDecode(record.der, &idx, &this->key, record.der_len);
  }
  int generate(WC_RNG *rng, const HostKeySpec &spec) {
    wc_ed25519_free(&this->key);
    wc_ed25519_init(&this->key);
    return wc_ed25519_make_key(rng, spec.private_size, &this->key);
  }
  int to_der(uint8_t *der, size_t size) { return wc_Ed25519KeyToDer(&this->key, der, size); }
  int export_public(uint8_t *out, word32 *len) { return wc_ed25519_export_public(&this->key, out, len); }
};
#endif

#ifdef USE_UART_SSH_HOST_KEY_ECDSA
struct EcdsaHostKey {
  ecc_key key;
  EcdsaHostKey() { wc_ecc_init(&this->key); }  // Only fails for a null key.
  ~EcdsaHostKey() { wc_ecc_free(&this->key); }
  int decode(const HostKeyRecord &record, const HostKeySpec &spec) {
    word32 idx = 0;
    int err = wc_EccPrivateKeyDecode(record.der, &idx, &this->key, record.der_len);
    return err == 0 && wc_ecc_get_curve_id(this->key.idx) != spec.curve_id ? ECC_CURVE_OID_E : err;
  }
  int generate(WC_RNG *rng, const HostKeySpec &spec) {
    wc_ecc_free(&this->key);
    wc_ecc_init(&this->key);
    return wc_ecc_make_key_ex(rng, spec.private_size, &this->key, spec.curve_id);
  }
  int to_der(uint8_t *der, size_t size) { return wc_EccKeyToDer(&this->key, der, size); }
  int export_public(uint8_t *out, word32 *len) { return wc_ecc_export_x963(&this->key, out, len); }
};
#endif

/// Loads the stored key into record, or makes and stores one, also when the stored key is of another type. blob gets
/// the public key blob; blob_len stays 0 if that fails.
template<typename Key>
bool load_host_key(const HostKeySpec &spec, uint32_t hash, HostKeyRecord &record, uint8_t *blob, size_t &blob_len) {
  const size_t record_size = offsetof(HostKeyRecord, der) + spec.der_max;
  ESPPreferenceObject pref = global_preferences->make_preference(record_size, hash, true);
  Key key;
  // A failed read, no record and a type with another record size look the same here; there is no key to keep.
  bool stored = pref.load(reinterpret_cast<uint8_t *>(&record), record_size) && record.der_len != 0;
  int decoded = !stored ? ASN_PARSE_E : record.der_len > spec.der_max ? BUFFER_E : key.decode(record, spec);
  if (decoded == MEMORY_E) {
    // Not the key's fault: keep it for the next boot.
    ESP_LOGE(TAG, "Out of memory reading the host key");
    return false;
  }
  if (decoded != 0) {
    if (stored) {
      ESP_LOGW(TAG, "Stored host key is unreadable or of another type (%d): clients will see a new host key", decoded);
    }
    ESP_LOGI(TAG, "Generating host key");
    WC_RNG rng;
    int len = wc_InitRng(&rng);
    if (len == 0) {
      len = key.generate(&rng, spec);
      wc_FreeRng(&rng);
    }
    if (len == 0) {
      len = key.to_der(record.der, spec.der_max);
    }
    if (len <= 0) {
      ESP_LOGE(TAG, "Host key generation failed: %d", len);
      return false;
    }
    record.der_len = static_cast<uint8_t>(len);
    // A key that cannot be stored still serves this boot.
    if (!pref.save(reinterpret_cast<const uint8_t *>(&record), record_size) || !pref.sync()) {
      ESP_LOGE(TAG, "Could not store the host key");
    }
  }
  std::memcpy(blob, spec.blob_prefix, spec.blob_prefix_len);
  word32 public_len = spec.public_size;
  if (key.export_public(blob + spec.blob_prefix_len, &public_len) == 0 && public_len == spec.public_size) {
    blob_len = spec.blob_prefix_len + public_len;
  }
  return true;
}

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
    return static_cast<UartSsh *>(ctx)->session_io_(static_cast<uint8_t *>(buf), size, false);
  }

  static int send(WOLFSSH * /*ssh*/, void *buf, word32 size, void *ctx) {
    return static_cast<UartSsh *>(ctx)->session_io_(static_cast<uint8_t *>(buf), size, true);
  }

  static int user_auth_types(WOLFSSH * /*ssh*/, void * /*ctx*/) { return WOLFSSH_USERAUTH_PUBLICKEY; }

  /// Only an interactive shell reaches the UART; run_session_() closes a session that asked for more.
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
    self->handshake_deadline_ms_ = self->session_start_ms_ + UartSsh::HANDSHAKE_TIMEOUT_MS;
    return WOLFSSH_USERAUTH_SUCCESS;
  }
};

void UartSsh::setup() {
  this->link_.begin(TAG);
  this->link_.set_reconnect_interval(RELISTEN_INTERVAL_MS);
  this->listener_.begin(TAG);
#ifdef USE_BINARY_SENSOR
  PUBLISH_STATE(this->connected_binary_sensor_, false);
#endif

  this->to_uart_ = xStreamBufferCreate(STREAM_BUFFER_SIZE, 1);
  this->from_uart_ = xStreamBufferCreate(STREAM_BUFFER_SIZE, 1);
  if (this->to_uart_ == nullptr || this->from_uart_ == nullptr) {
    ESP_LOGE(TAG, "Out of memory");
    this->fail_setup_();
    return;
  }
  if (wolfSSH_Init() != WS_SUCCESS) {
    ESP_LOGE(TAG, "wolfSSH init failed");
    this->fail_setup_();
    return;
  }
  this->ctx_ = wolfSSH_CTX_new(WOLFSSH_ENDPOINT_SERVER, nullptr);
  if (this->ctx_ == nullptr) {
    ESP_LOGE(TAG, "Out of memory");
    this->fail_setup_();
    return;
  }
  if (!this->init_host_key_()) {
    this->fail_setup_();  // init_host_key_() logged why.
    return;
  }
  wolfSSH_SetIORecv(this->ctx_, UartSshCallbacks::recv);
  wolfSSH_SetIOSend(this->ctx_, UartSshCallbacks::send);
  wolfSSH_SetUserAuth(this->ctx_, UartSshCallbacks::user_auth);
  wolfSSH_SetUserAuthTypes(this->ctx_, UartSshCallbacks::user_auth_types);
  wolfSSH_CTX_SetChannelReqExecCb(this->ctx_, UartSshCallbacks::refuse_channel_request);
  wolfSSH_CTX_SetChannelReqSubsysCb(this->ctx_, UartSshCallbacks::refuse_channel_request);
}

void UartSsh::fail_setup_() {
  // A failed component never runs again: give back what setup took. The message form of mark_failed() allocates, and
  // setup may have run out of memory.
  if (this->ctx_ != nullptr) {
    wolfSSH_CTX_free(this->ctx_);
    this->ctx_ = nullptr;
  }
  for (StreamBufferHandle_t *buffer : {&this->to_uart_, &this->from_uart_}) {
    if (*buffer != nullptr) {
      vStreamBufferDelete(*buffer);
      *buffer = nullptr;
    }
  }
  this->mark_failed();
}

bool UartSsh::init_host_key_() {
  const HostKeySpec &spec = HOST_KEY_SPECS[static_cast<uint8_t>(this->host_key_type_)];
  HostKeyRecord record{};
  uint8_t blob[HOST_KEY_BLOB_MAX];
  size_t blob_len = 0;
  bool ok = false;
  if (this->host_key_type_ == HostKeyType::HOST_KEY_TYPE_ED25519) {
#ifdef USE_UART_SSH_HOST_KEY_ED25519
    ok = load_host_key<Ed25519HostKey>(spec, this->host_key_hash_, record, blob, blob_len);
#endif
  } else {
#ifdef USE_UART_SSH_HOST_KEY_ECDSA
    ok = load_host_key<EcdsaHostKey>(spec, this->host_key_hash_, record, blob, blob_len);
#endif
  }
#ifdef USE_TEXT_SENSOR
  if (ok && this->host_key_text_sensor_ != nullptr) {
    if (blob_len == 0) {
      ESP_LOGW(TAG, "Could not export the host public key");
    } else {
      // "type base64", as in known_hosts; built once, at boot.
      std::string line = spec.name;
      line += ' ';
      line += base64_encode(blob, blob_len);  // NOLINT
      this->host_key_text_sensor_->publish_state(line);
    }
  }
#endif
  // It decodes the key as above, so only a lack of memory makes it fail.
  int used = ok ? wolfSSH_CTX_UsePrivateKey_buffer(this->ctx_, record.der, record.der_len, WOLFSSH_FORMAT_ASN1) : 0;
  mbedtls_platform_zeroize(&record, sizeof(record));
  if (used != WS_SUCCESS) {
    ESP_LOGE(TAG, "Host key not loaded: %s", wolfSSH_ErrorToName(used));
  }
  return ok && used == WS_SUCCESS;
}

void UartSsh::dump_config() {
  ESP_LOGCONFIG(TAG,
                "UART SSH:\n"
                "  Port: %u\n"
                "  Host key type: %s",
                this->link_.port(), HOST_KEY_SPECS[static_cast<uint8_t>(this->host_key_type_)].name);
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
  if (this->state_ != SessionState::SESSION_STATE_ACTIVE) {
    return;
  }
  // The task sends the disconnect; a handshake busy with crypto is left to the reboot.
  this->task_abort_.store(1, std::memory_order_relaxed);
  for (uint32_t waited = 0; waited < SHUTDOWN_WAIT_MS && !this->task_done_.load(std::memory_order_acquire);
       waited += SESSION_WAIT_SLICE_MS) {
    vTaskDelay(pdMS_TO_TICKS(SESSION_WAIT_SLICE_MS));
  }
}

void UartSsh::accept_() {
  if (this->link_.in_backoff() || !this->listener_.poll_listen(this->link_)) {
    return;
  }
  auto client = this->listener_.accept(this->link_);
  if (client != nullptr) {
    this->start_session_(std::move(client));
  }
}

void UartSsh::start_session_(std::unique_ptr<socket::Socket> client) {
  // Blocking I/O that gives up every slice, so the task can check its deadline, the UART and for shutdown.
  timeval slice{0, static_cast<suseconds_t>(HANDSHAKE_WAIT_SLICE_MS * 1000)};
  if (client->setblocking(true) != 0 || client->setsockopt(SOL_SOCKET, SO_RCVTIMEO, &slice, sizeof(slice)) != 0 ||
      client->setsockopt(SOL_SOCKET, SO_SNDTIMEO, &slice, sizeof(slice)) != 0) {
    ESP_LOGI(TAG, "Closing connection: socket setup failed");
    client->close();
    this->link_.note_attempt();
    return;
  }
  this->ssh_ = wolfSSH_new(this->ctx_);
  if (this->ssh_ == nullptr) {
    ESP_LOGW(TAG, "Closing connection: out of memory");
    client->close();
    this->link_.note_attempt();
    return;
  }
  this->sock_ = std::move(client);
  wolfSSH_SetIOReadCtx(this->ssh_, this);
  wolfSSH_SetIOWriteCtx(this->ssh_, this);
  wolfSSH_SetUserAuthCtx(this->ssh_, this);
  wolfSSH_SetChannelReqCtx(this->ssh_, this);
  // Bytes a previous session left behind are not this client's.
  xStreamBufferReset(this->to_uart_);
  xStreamBufferReset(this->from_uart_);
  this->request_refused_ = false;
  this->handshake_timed_out_ = false;
  this->task_open_ = false;
  this->sending_disconnect_ = false;
  this->write_deadline_ms_ = 0;
  this->end_reason_ = nullptr;
  this->end_error_ = WS_SUCCESS;
  this->end_failed_ = false;
  this->user_[0] = '\0';
  this->opened_ = false;
  this->session_open_.store(0, std::memory_order_relaxed);
  this->task_abort_.store(0, std::memory_order_relaxed);
  this->task_done_.store(0, std::memory_order_relaxed);
  this->session_start_ms_ = millis();
  this->handshake_deadline_ms_ = this->session_start_ms_ + PREAUTH_TIMEOUT_MS;
  this->state_ = SessionState::SESSION_STATE_ACTIVE;
  // The software crypto takes hundreds of milliseconds, at login and at every key re-exchange: keep it off the main
  // loop.
#if CONFIG_FREERTOS_UNICORE
  BaseType_t created = xTaskCreate(&UartSsh::session_task, "uart_ssh", SESSION_TASK_STACK_SIZE, this,
                                   HANDSHAKE_TASK_PRIORITY, &this->task_);
#else
  // The main loop runs on core 1; on core 0 the session never takes its time.
  BaseType_t created = xTaskCreatePinnedToCore(&UartSsh::session_task, "uart_ssh", SESSION_TASK_STACK_SIZE, this,
                                               HANDSHAKE_TASK_PRIORITY, &this->task_, 0);
#endif
  if (created != pdPASS) {
    this->end_(LOG_STR("could not start the session task"), true, WS_SUCCESS);
    this->finish_session_();
  }
}

void UartSsh::session_task(void *arg) {
  auto *self = static_cast<UartSsh *>(arg);
  self->run_session_();
  // Everything the task wrote is visible to the main loop once it sees the flag.
  self->task_done_.store(1, std::memory_order_release);
  App.wake_loop_threadsafe();
  // The main loop deletes it: a task that deletes itself is freed by the idle task, which a fast loop never lets run
  // on a single core.
  vTaskSuspend(nullptr);
}

void UartSsh::end_(const LogString *reason, bool failed, int err) {
  if (this->end_reason_ == nullptr) {
    this->end_reason_ = reason;
    this->end_failed_ = failed;
    this->end_error_ = err;
  }
}

void UartSsh::run_session_() {
  int ret = wolfSSH_accept(this->ssh_);
  this->handshake_ms_ = millis() - this->session_start_ms_;
  // First: a client told its command is refused may hang up before the handshake returns.
  if (this->request_refused_) {
    this->end_(LOG_STR("only interactive sessions are supported"), true, WS_SUCCESS);
    return;
  }
  if (ret != WS_SUCCESS) {  // Decided by ret alone.
    this->end_(this->handshake_timed_out_ ? LOG_STR("handshake timed out") : LOG_STR("handshake failed"), true,
               error_code(this->ssh_, ret));
    return;
  }
  const char *user = wolfSSH_GetUsername(this->ssh_);
  snprintf(this->user_, sizeof(this->user_), "%s", user != nullptr ? user : "");
  this->task_open_ = true;
#if !CONFIG_FREERTOS_UNICORE
  vTaskPrioritySet(nullptr, SESSION_TASK_PRIORITY);  // On one core loop() sets it.
#endif
  // Short slices, so UART output does not wait long behind a read that has nothing to take.
  timeval slice{0, static_cast<suseconds_t>(SESSION_WAIT_SLICE_MS * 1000)};
  int yes = 1;
  int idle = 30;
  int interval = 10;
  int count = 3;
  int err = this->sock_->setsockopt(SOL_SOCKET, SO_RCVTIMEO, &slice, sizeof(slice));
  err |= this->sock_->setsockopt(SOL_SOCKET, SO_SNDTIMEO, &slice, sizeof(slice));
  if (err != 0) {
    this->end_(LOG_STR("socket setup failed"), true, WS_SUCCESS);
    return;
  }
  if (this->sock_->setsockopt(IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes)) != 0) {
    ESP_LOGV(TAG, "Nodelay not applied");
  }
  // Keepalive drops a client that disappears without closing, even when the console is quiet; without it, such a
  // client holds the session until the device restarts.
  err = this->sock_->setsockopt(SOL_SOCKET, SO_KEEPALIVE, &yes, sizeof(yes));
  err |= this->sock_->setsockopt(IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
  err |= this->sock_->setsockopt(IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
  err |= this->sock_->setsockopt(IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
  if (err != 0) {
    ESP_LOGW(TAG, "Keepalive not fully applied: errno %d", errno);
  }
  this->session_open_.store(1, std::memory_order_release);
  App.wake_loop_threadsafe();
  this->bridge_();
  if (this->task_abort_.load(std::memory_order_relaxed)) {
    // Within the main loop's wait for the task.
    this->sending_disconnect_ = true;
    this->write_deadline_ms_ = millis() + SHUTDOWN_WAIT_MS / 2;
    wolfSSH_SendDisconnect(this->ssh_, WOLFSSH_DISCONNECT_BY_APPLICATION);
    this->end_(LOG_STR("shutting down"), false, WS_SUCCESS);
  }
}

int UartSsh::session_io_(uint8_t *buf, size_t size, bool write) {
  socket::Socket *sock = this->sock_.get();
  while (true) {
    if (this->task_abort_.load(std::memory_order_relaxed) && !this->sending_disconnect_) {
      return WS_CBIO_ERR_CONN_CLOSE;
    }
    // On every call: a client that keeps sending must not outlast the deadline.
    if (!this->task_open_ && static_cast<int32_t>(this->handshake_deadline_ms_ - millis()) <= 0) {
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
    if (write && this->write_deadline_ms_ != 0) {
      // A sequence of messages that must go out whole: wait for the socket, up to the deadline.
      if (static_cast<int32_t>(this->write_deadline_ms_ - millis()) <= 0) {
        return WS_CBIO_ERR_TIMEOUT;
      }
      continue;
    }
    if (this->task_open_) {
      // The bridge has other work: the UART, the exit, shutdown.
      return write ? WS_CBIO_ERR_WANT_WRITE : WS_CBIO_ERR_WANT_READ;
    }
  }
}

void UartSsh::bridge_() {
  uint8_t in[READ_CHUNK];
  uint8_t out[WRITE_CHUNK];
  size_t out_len = 0;
  size_t out_off = 0;
  bool stalled = false;  // wolfSSH holds output the socket could not take yet.
  bool eof = false;      // The client sent EOF: what it sent before still reaches the UART, and output stops.
  bool drained = false;  // After EOF: the channel holds no more input, which the EOF follows.
  bool exit_sent = false;
  bool keying = false;            // A key exchange is under way; only reading the socket moves it on.
  size_t eof_pending = SIZE_MAX;  // After EOF: input still waiting for the UART.
  uint32_t last_progress = millis();
  while (!this->task_abort_.load(std::memory_order_relaxed)) {
    bool progress = false;
    bool waited = false;  // A call above waited on the socket, so the loop does not spin.
    size_t space = xStreamBufferSpacesAvailable(this->to_uart_);
    size_t pending = xStreamBufferBytesAvailable(this->to_uart_);
    if (pending != 0) {
      // Input a paced pump pass left behind needs the next pass soon, whatever the loop interval: the client is
      // throttled meanwhile, and after its EOF the session waits for it. Once a pass, so the loop never spins.
      App.wake_loop_threadsafe();
    }
    if (eof) {
      // The UART taking the input counts.
      progress = pending < eof_pending;
      eof_pending = pending;
      // Output is nobody's now: keep dropping it, so what sends on the UART never blocks on it and stops taking the
      // input.
      out_len = 0;
      while (xStreamBufferReceive(this->from_uart_, out, sizeof(out), 0) != 0) {
      }
    }

    // UART to SSH first, so output does not wait behind a read with nothing to take.
    for (size_t pass = 0; pass < 4 && !eof && !stalled; pass++) {
      if (out_len == 0) {
        out_off = 0;
        out_len = xStreamBufferReceive(this->from_uart_, out, sizeof(out), 0);
        if (out_len == 0) {
          break;
        }
      }
      int ret = wolfSSH_stream_send(this->ssh_, out + out_off, out_len);
      if (ret > 0) {
        // wolfSSH took these bytes, even when the socket could not take all of its packet.
        out_off += static_cast<size_t>(ret);
        out_len -= static_cast<size_t>(ret);
        stalled = wolfSSH_get_error(this->ssh_) == WS_WANT_WRITE;
        progress = true;
        continue;
      }
      int err = error_code(this->ssh_, ret);
      if (err == WS_WANT_WRITE) {
        stalled = true;
        waited = true;
      } else if (err == WS_EOF || err == WS_CHANNEL_CLOSED) {
        // The client's EOF or close came in while sending; the read below handles it.
      } else if (err != WS_WINDOW_FULL && err != WS_REKEYING && err != WS_WANT_READ) {
        // A full window or a key exchange: reading below takes the adjustment or the exchange.
        this->end_(LOG_STR("write failed"), true, err);
        return;
      }
      break;
    }

    // SSH to UART. With no room for it, or output held up, or input that is all read but not yet on the UART, or after
    // the exit, the worker still reads one message, so a close, an EOF, a window adjustment or a key exchange gets
    // through.
    int ret;
    int err = WS_SUCCESS;
    if (stalled || exit_sent || keying || space == 0 || (drained && pending != 0)) {
      ret = wolfSSH_worker(this->ssh_, nullptr);
      keying = false;
      stalled = wolfSSH_get_error(this->ssh_) == WS_WANT_WRITE;
      err = error_code(this->ssh_, ret);
      if (err == WS_SUCCESS || err == WS_CHAN_RXD) {
        progress = true;
        err = WS_SUCCESS;
      } else if (would_block(err) || err == WS_REKEYING) {
        keying = err == WS_REKEYING;
        waited = true;
        err = WS_SUCCESS;
      } else if (err == WS_EOF) {
        // The client's EOF, found below; or, with the channel gone, its close.
        err = wolfSSH_ChannelNext(this->ssh_, nullptr) != nullptr ? WS_SUCCESS : WS_CHANNEL_CLOSED;
        progress = true;
      }
      WOLFSSH_CHANNEL *channel = wolfSSH_ChannelNext(this->ssh_, nullptr);
      if (err == WS_SUCCESS && !eof && channel != nullptr && wolfSSH_ChannelGetEof(channel) != 0) {
        // The worker took the client's EOF.
        eof = true;
        progress = true;
      }
    } else {
      if (eof) {
        // stream_read() reports the EOF before the data that came ahead of it; that is still in the channel. Read
        // only with no output held up, so the window adjustment a read sends cannot block after it took the bytes.
        WOLFSSH_CHANNEL *channel = wolfSSH_ChannelNext(this->ssh_, nullptr);
        // Called on every pass: it also reports a key exchange under way, which the exit must not go out in.
        ret = channel != nullptr ? wolfSSH_ChannelRead(channel, in, std::min(space, sizeof(in))) : 0;
        drained = ret == 0;
        // The exit waits until the UART has taken the input; a slow UART is not a stalled client, but one that never
        // takes it times out below.
        if (drained && pending == 0) {
          // The exit status and channel close let the client exit cleanly; then read until it closes too.
          // wolfSSH stops at the first of its messages the socket does not take, so they are sent whole.
          this->write_deadline_ms_ = millis() + EOF_FLUSH_TIMEOUT_MS;
          ret = wolfSSH_stream_exit(this->ssh_, 0);
          this->write_deadline_ms_ = 0;
          if (ret == WS_SUCCESS) {
            exit_sent = true;
            progress = true;
            ret = 0;
          }
        }
      } else {
        ret = wolfSSH_stream_read(this->ssh_, in, std::min(space, sizeof(in)));
      }
      if (ret > 0) {
        xStreamBufferSend(this->to_uart_, in, static_cast<size_t>(ret), 0);
        App.wake_loop_threadsafe();
        progress = true;
        stalled = wolfSSH_get_error(this->ssh_) == WS_WANT_WRITE;  // The read's window adjustment may be held.
      } else {
        err = error_code(this->ssh_, ret);
        if (err == WS_WANT_WRITE) {
          stalled = true;  // A window adjustment is waiting to be sent; read again once it is.
          err = WS_SUCCESS;
        } else if (err == WS_WANT_READ || err == WS_REKEYING) {
          keying = err == WS_REKEYING;
          waited = err == WS_WANT_READ;
          err = WS_SUCCESS;
        } else if (err == WS_EOF && !eof && wolfSSH_get_error(this->ssh_) != WS_CHANNEL_CLOSED) {
          // A closed channel also reads as EOF; it is handled below.
          eof = true;
          stalled = wolfSSH_get_error(this->ssh_) == WS_WANT_WRITE;  // wolfSSH's EOF reply may be waiting to be sent.
          progress = true;
          err = WS_SUCCESS;
        } else if (err == WS_EOF) {
          err = WS_CHANNEL_CLOSED;
        }
      }
    }
    if (err == WS_CHANNEL_CLOSED) {
      this->end_(LOG_STR("client closed the channel"), false, WS_SUCCESS);
      return;
    }
#if LIBWOLFSSH_VERSION_HEX >= 0x01006000  // clang-tidy reads the registry's wolfSSH 1.4.20 headers.
    if (err == WS_DISCONNECT) {
      this->end_(LOG_STR("client disconnected"), false, WS_SUCCESS);
      return;
    }
#endif
    if (err != WS_SUCCESS) {
      // After the exit, any end of the connection is the client finishing.
      this->end_(exit_sent ? LOG_STR("client done") : LOG_STR("connection failed"), !exit_sent, err);
      return;
    }
    uint32_t now = millis();
    if (progress) {
      last_progress = now;
    } else if (eof && now - last_progress >= EOF_FLUSH_TIMEOUT_MS) {
      // A client that stops taking output, or never closes, after its EOF.
      this->end_(LOG_STR("client stopped after EOF"), true, WS_SUCCESS);
      return;
    }
    if (!progress && !waited) {
      vTaskDelay(pdMS_TO_TICKS(SESSION_WAIT_SLICE_MS));
    }
  }
}

void UartSsh::finish_session_() {
  if (this->end_reason_ != nullptr) {
    if (this->end_error_ != WS_SUCCESS) {
      ESP_LOGD(TAG, "Session error: %s", wolfSSH_ErrorToName(this->end_error_));
    }
    ESP_LOGI(TAG, "Closing connection: %s", LOG_STR_ARG(this->end_reason_));
  }
  if (this->end_failed_) {
    // Failing clients cannot follow each other without a pause.
    this->link_.note_attempt();
  }
  if (this->ssh_ != nullptr) {
    wolfSSH_free(this->ssh_);
    this->ssh_ = nullptr;
  }
  if (this->sock_ != nullptr) {
    this->sock_->close();
    this->sock_.reset();
  }
  if (this->task_ != nullptr) {
    vTaskDelete(this->task_);
    this->task_ = nullptr;
  }
  if (this->opened_) {
    ESP_LOGI(TAG, "Session closed");
#ifdef USE_BINARY_SENSOR
    PUBLISH_STATE(this->connected_binary_sensor_, false);
#endif
  }
  this->opened_ = false;
  this->state_ = SessionState::SESSION_STATE_IDLE;
}

void UartSsh::pump_uart_() {
  // SSH to UART, paced so a slow UART leaves the input in the stream buffer, and the SSH window throttles the client.
  uint8_t buf[READ_CHUNK];
  // At most UART_WRITE_PER_LOOP per pass, so one pass never writes for long.
  size_t room = std::min(this->parent_->paced_write_room(this->last_write_ms_), UART_WRITE_PER_LOOP);
  while (room > 0) {
    size_t got = xStreamBufferReceive(this->to_uart_, buf, std::min(room, sizeof(buf)), 0);
    if (got == 0) {
      break;
    }
    this->write_array(buf, got);
    room -= got;
    this->last_write_ms_ = App.get_loop_component_start_time();
  }
  // UART to SSH: what the stream buffer has no room for stays in the UART until it has. After the client's EOF the
  // task drops what arrives here, so this keeps reading and the sender never blocks.
  while (true) {
    size_t want =
        std::min({static_cast<size_t>(this->available()), xStreamBufferSpacesAvailable(this->from_uart_), sizeof(buf)});
    if (want == 0 || !this->read_array(buf, want)) {
      break;
    }
    xStreamBufferSend(this->from_uart_, buf, want, 0);
  }
}

void UartSsh::discard_uart_(size_t limit) {
  // With no session open the UART output is nobody's: dropping it lets each session start from nothing, and keeps
  // whatever sends on the UART from waiting on a full buffer.
  uint8_t buf[READ_CHUNK];
  size_t left = limit;
  while (left > 0) {
    size_t want = std::min({static_cast<size_t>(this->available()), sizeof(buf), left});
    if (want == 0 || !this->read_array(buf, want)) {
      break;
    }
    left -= want;
  }
}

void UartSsh::loop() {
  switch (this->state_) {
    case SessionState::SESSION_STATE_IDLE:
      this->discard_uart_();
      // A client that arrives while a session is open waits in the listen backlog.
      this->accept_();
      return;
    case SessionState::SESSION_STATE_ACTIVE:
      break;
  }
  // Only once suspended: the task may still be on its way there, and deleting it there could leave a lock held.
  bool done = false;
  bool ending = this->task_done_.load(std::memory_order_acquire);
  if (ending) {
    done = eTaskGetState(this->task_) == eSuspended;
    if (!done) {
#if CONFIG_FREERTOS_UNICORE
      // At idle priority it would get no time to reach its suspend while this loop runs.
      if (uxTaskPriorityGet(this->task_) != HANDSHAKE_TASK_PRIORITY)
        vTaskPrioritySet(this->task_, HANDSHAKE_TASK_PRIORITY);
#endif
      // Its wake may already be used up: come back soon rather than after a whole loop interval.
      App.wake_loop_threadsafe();
    }
  }
  if (!this->opened_ && this->session_open_.load(std::memory_order_acquire)) {
    // All of it, not one pass's worth: anything left over would reach the client as old output.
    this->discard_uart_(this->available());
    this->opened_ = true;
    ESP_LOGI(TAG, "Session opened for '%s' in %" PRIu32 "ms", this->user_, this->handshake_ms_);
#ifdef USE_BINARY_SENSOR
    PUBLISH_STATE(this->connected_binary_sensor_, true);
#endif
  }
  if (this->opened_) {
#if CONFIG_FREERTOS_UNICORE
    // Set from here: at idle priority the task gets no time from a main loop held fast, so it could not raise itself.
    if (!ending) {
      UBaseType_t priority =
          HighFrequencyLoopRequester::is_high_frequency() ? HANDSHAKE_TASK_PRIORITY : SESSION_TASK_PRIORITY;
      if (uxTaskPriorityGet(this->task_) != priority)
        vTaskPrioritySet(this->task_, priority);
    }
#endif
    this->pump_uart_();
  } else {
    this->discard_uart_();  // The handshake: nothing on the UART is the client's yet.
  }
  if (done) {
    if (!this->opened_ && this->end_error_ != WS_SUCCESS) {
      ESP_LOGD(TAG, "Handshake ended after %" PRIu32 "ms: %s", this->handshake_ms_,
               wolfSSH_ErrorToName(this->end_error_));
      this->end_error_ = WS_SUCCESS;
    }
    this->finish_session_();
  }
}

}  // namespace esphome::uart_ssh

#endif  // USE_ESP_IDF
