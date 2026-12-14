#pragma once

#include "esphome/core/defines.h"

#ifdef USE_NOISE_STREAM

#include "noise.h"
#include "noise_handshake.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#ifdef USE_NOISE_STREAM_RUNTIME_KEY
#include "esphome/core/preferences.h"
#endif

// The api key can change at runtime, so the api asks the streams before it takes one
#if defined(USE_API_NOISE) && !defined(USE_API_NOISE_PSK_FROM_YAML)
#define USE_NOISE_STREAM_KEY_REGISTRY
#endif

#include <sys/types.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#ifdef USE_NOISE_STREAM_RUNTIME_KEY
#include <string>
#endif

namespace esphome::noise {

/** Noise_NNpsk0 session for a byte stream between two devices that share a key, in the api's frame format.
 * The Link methods take any type with TcpClientLink's calls. Plaintext written between two flush() calls is
 * encrypted in place in the link's buffer as one frame.
 */
class NoiseStream {
 public:
  /// tag names the owner's log lines.
  NoiseStream(const char *tag, const uint8_t *psk, bool initiator) : tag_(tag), initiator_(initiator) {
    this->ctx_.set_psk(psk);
  }
#ifdef USE_NOISE_STREAM_RUNTIME_KEY
  /// No key from yaml: set_key() saves one under key_hash, and no session starts without it.
  NoiseStream(const char *tag, uint32_t key_hash, bool initiator)
      : tag_(tag), key_hash_(key_hash), initiator_(initiator) {}
#endif
  ~NoiseStream();
  NoiseStream(const NoiseStream &) = delete;
  NoiseStream &operator=(const NoiseStream &) = delete;
  bool ready() const { return this->state_ == State::STATE_READY; }
  /// The encryption line of the owner's dump_config().
  void dump_config() const;

  /// Call once from setup() of every stream, with a key from yaml or not, so the preference slot is taken in both
  /// modes as the api does. With a runtime key it loads the saved one before set_key(); false without a usable key.
  bool load_key();
#ifdef USE_NOISE_STREAM_KEY_REGISTRY
  /// Whether a stream, once load_key() ran, uses this key; the api refuses a key a link peer already holds.
  static bool uses_key(const psk_t &psk);
#endif
#ifdef USE_NOISE_STREAM_RUNTIME_KEY
  /// The api and ota keys a runtime key must differ from, as the peer holds it; the api's may come at runtime.
  void set_api_context(const NoiseContext &api) { this->api_ctx_ = &api; }
  void set_ota_key(const uint8_t *key) { this->ota_key_ = key; }
  bool has_key() const { return this->ctx_.has_psk(); }
  /// Save a base64 key and close the link for the next session; false, with the link kept, when it is not saved.
  template<typename Link> bool set_key(Link &link, const std::string &key) {
    if (!this->save_key_(key)) {
      return false;
    }
    link.close();
    return true;
  }
#endif

  /// True once the session is secure and both Hellos are through. Runs the handshake while the link is up and
  /// closes the link when it fails or stalls; a down link resets the session. Call it every loop.
  template<typename Link> ESPHOME_ALWAYS_INLINE bool up(Link &link) {
    if (!link.connected()) {
      this->idle_(link);
      return false;
    }
    if (this->state_ == State::STATE_READY) {
      return true;
    }
    return this->up_slow_(link);
  }

  /// Plaintext out of the link. Same returns as TcpClientLink::read(); a frame that fails to decrypt
  /// closes the link.
  template<typename Link> ssize_t read(Link &link, uint8_t *buf, size_t len) {
    // A drop that an earlier partial read returned data for is reported here
    if (this->state_ != State::STATE_READY && !link.connected())
      return -1;
    size_t got = this->take_plain_(buf, len);
    while (got < len && this->state_ == State::STATE_READY) {
      size_t want = 0;
      uint8_t *space = this->rx_space_(want);
      ssize_t count = link.read(space, want);
      if (count <= 0) {
        if (count < 0) {
          this->reset();
          return got != 0 ? static_cast<ssize_t>(got) : -1;
        }
        break;
      }
      const LogString *error = this->rx_commit_(static_cast<size_t>(count));
      if (error != nullptr) {
        this->fail_(link, error, nullptr);
        return got != 0 ? static_cast<ssize_t>(got) : -1;
      }
      got += this->take_plain_(buf + got, len - got);
    }
    if (got != 0) {
      // Plaintext taken from a frame read earlier involves no socket read, so note it for the idle timeout
      link.note_io();
    }
    return static_cast<ssize_t>(got);
  }

  /// Plaintext into the open frame; returns how many bytes fit.
  template<typename Link> size_t queue(Link &link, const uint8_t *data, size_t len) {
    if (this->state_ != State::STATE_READY || !link.connected()) {
      return 0;
    }
    size_t taken = 0;
    while (taken < len) {
      size_t count = std::min(len - taken, this->tx_free(link));
      if (count == 0) {
        break;
      }
      if (this->open_len_ == 0) {
        // The header is written when the frame is sealed
        link.tx_commit(FRAME_HEADER_SIZE);
      }
      std::memcpy(link.tx_tail(), data + taken, count);
      link.tx_commit(count);
      this->open_len_ += static_cast<uint16_t>(count);
      taken += count;
      if (this->open_len_ == MAX_PLAIN && !this->seal_(link)) {
        // The link closed and dropped its buffer, with every frame of this call
        return 0;
      }
    }
    return taken;
  }

  /// The plaintext room queue() grants in one call.
  template<typename Link> size_t tx_free(const Link &link) const {
    if (this->state_ != State::STATE_READY) {
      return 0;
    }
    size_t free = link.tx_free();
    if (this->open_len_ != 0) {
      return free > MAC_SIZE ? std::min(MAX_PLAIN - this->open_len_, free - MAC_SIZE) : 0;
    }
    return free > FRAME_OVERHEAD ? std::min(MAX_PLAIN, free - FRAME_OVERHEAD) : 0;
  }

  /// The plaintext room across the frames queue() fills in one call: the open frame, then whole frames.
  template<typename Link> size_t tx_room(const Link &link) const {
    if (this->state_ != State::STATE_READY) {
      return 0;
    }
    size_t free = link.tx_free();
    size_t room = 0;
    if (this->open_len_ != 0) {
      if (free <= MAC_SIZE) {
        return 0;
      }
      size_t count = std::min(MAX_PLAIN - this->open_len_, free - MAC_SIZE);
      room = count;
      free -= count + MAC_SIZE;
    }
    while (free > FRAME_OVERHEAD) {
      size_t count = std::min(MAX_PLAIN, free - FRAME_OVERHEAD);
      room += count;
      free -= count + FRAME_OVERHEAD;
    }
    return room;
  }

  /// Seal the open frame and send; true once the link's buffer is empty. False before the session is up.
  template<typename Link> ESPHOME_ALWAYS_INLINE bool flush(Link &link) {
    if (this->open_len_ != 0) {
      return this->flush_slow_(link);
    }
    // Only up() moves handshake bytes, so it sees every drop and resets
    return this->ready() && link.flush_tx();
  }

  /// Forget the session. up() does this when it finds the link closed, flush() under an open frame; an owner
  /// calls it only when it closes the link and may reopen it before the next up().
  void reset();

#ifdef USE_NOISE_STREAM_INITIATOR
  /// An initiator's hold after a failed handshake has not run out. The owner starts no connection meanwhile:
  /// the link's own interval can be shorter than a loop pass, and up() closes a connection made in the hold.
  bool holding() const { return this->is_initiator_() && this->holding_(); }
#endif

 protected:
  enum class State : uint8_t {
    STATE_IDLE,
    STATE_HANDSHAKE,
    // Encrypted from here on
    STATE_HELLO_SEND,
    STATE_HELLO_WAIT,
    STATE_READY,
  };
  enum class Step : uint8_t {
    STEP_WRITE,
    STEP_READ,
    STEP_DONE,
    STEP_FAILED,
  };

  // Two full frames fit a 1 KiB link buffer; a longer write is split.
  static constexpr size_t MAX_PLAIN = 480;
  static constexpr size_t FRAME_OVERHEAD = FRAME_HEADER_SIZE + MAC_SIZE;
  static constexpr size_t HANDSHAKE_FRAME_SIZE = FRAME_HEADER_SIZE + 1 + MAX_HANDSHAKE_SIZE;
  static constexpr size_t RX_SIZE = FRAME_HEADER_SIZE + MAX_PLAIN + MAC_SIZE;
  static_assert(RX_SIZE >= HANDSHAKE_FRAME_SIZE, "a handshake frame must fit the receive buffer");
  // Longest wait between an initiator's failed handshakes, as the api's outgoing connection
  static constexpr uint32_t BACKOFF_MAX_MS = 300000;

#if defined(USE_NOISE_STREAM_INITIATOR) && defined(USE_NOISE_STREAM_RESPONDER)
  bool is_initiator_() const { return this->initiator_; }
#else
  // Only one role is compiled in, so the other role's branches drop out
  constexpr bool is_initiator_() const {
#ifdef USE_NOISE_STREAM_INITIATOR
    return true;
#else
    return false;
#endif
  }
#endif

  template<typename Link> bool up_slow_(Link &link) {
    if (this->state_ == State::STATE_IDLE) {
#ifdef USE_NOISE_STREAM_INITIATOR
      if (this->is_initiator_() && this->holding_()) {
        // A loop pass longer than the link's interval let it connect before the hold ran out
        link.close();
        link.note_attempt();
        return false;
      }
#endif
      const LogString *error = this->start_();
      if (error != nullptr) {
        this->fail_(link, error, nullptr);
        return false;
      }
    } else if (this->timed_out_()) {
      this->fail_(link, LOG_STR("Handshake timed out"), nullptr);
      return false;
    }
    for (;;) {
      switch (this->next_step_()) {
        case Step::STEP_WRITE: {
          if (link.tx_free() < HANDSHAKE_FRAME_SIZE) {
            link.flush_tx();
            // A peer that reads nothing hits the link's idle timeout, as one that sends nothing does
            return this->stall_(link);
          }
          size_t frame = this->write_handshake_(link.tx_tail());
          if (frame == 0) {
            this->fail_(link, LOG_STR("Handshake write failed"), nullptr);
            return false;
          }
          link.tx_commit(frame);
          link.flush_tx();
          break;
        }
        case Step::STEP_READ: {
          // What the last write left in the buffer goes out first
          link.flush_tx();
          size_t want = 0;
          uint8_t *space = this->rx_space_(want);
          ssize_t count = link.read(space, want);
          if (count <= 0) {
            // The link's idle timeout also holds while the handshake waits for the peer
            return this->stall_(link);
          }
          const LogString *reject = nullptr;
          const LogString *error = this->rx_commit_(static_cast<size_t>(count), &reject);
          if (error != nullptr) {
            this->fail_(link, error, reject);
            return false;
          }
          break;
        }
        case Step::STEP_DONE:
          // up() and the end of every step checked the link
          return true;
        default:
          this->fail_(link, LOG_STR("Handshake failed"), nullptr);
          return false;
      }
      if (!link.connected()) {
        this->abort_(link.reconnect_interval());
        return false;
      }
    }
  }

  /// The handshake waits on the peer: check the link's idle timeout and abort when the link closed.
  template<typename Link> bool stall_(Link &link) {
    link.check_idle();
    if (!link.connected()) {
      this->abort_(link.reconnect_interval());
    }
    return false;
  }

  template<typename Link> bool flush_slow_(Link &link) {
    // Closing the link dropped the open frame with its buffer
    if (!link.connected()) {
      this->reset();
      return false;
    }
    return this->seal_(link) && link.flush_tx();
  }

  /// Log, send a responder's reject reason when there is one, close the link and abort.
  template<typename Link> void fail_(Link &link, const LogString *error, [[maybe_unused]] const LogString *reject) {
    this->log_failure_(error);
#ifdef USE_NOISE_STREAM_RESPONDER
    if (reject != nullptr && !this->is_initiator_() && link.tx_free() >= HANDSHAKE_FRAME_SIZE) {
      link.tx_commit(this->write_reject_(link.tx_tail(), reject));
      link.flush_tx();
    }
#endif
    link.close();
    link.note_attempt();
    this->abort_(link.reconnect_interval());
  }

  /// Encrypt the open frame in place at the link's tail and append its MAC.
  template<typename Link> bool seal_(Link &link) {
    size_t len = this->open_len_;
    this->open_len_ = 0;
    if (!this->seal_frame_(link.tx_tail() - len - FRAME_HEADER_SIZE, len)) {
      this->fail_(link, LOG_STR("Encrypt failed"), nullptr);
      return false;
    }
    link.tx_commit(MAC_SIZE);
    return true;
  }

  /// No link: reset, hold an initiator's next attempt after a failed handshake, and without the api a
  /// responder prepares the spare key for its next peer.
  template<typename Link> void idle_([[maybe_unused]] Link &link) {
    if (this->state_ != State::STATE_IDLE) {
      this->reset();
    }
#ifdef USE_NOISE_STREAM_INITIATOR
    if (this->hold_ms_ != 0) {
      if (!this->holding_()) {
        this->hold_ms_ = 0;
      } else {
        // The link retries one interval after its last attempt, so the hold keeps that clock at now
        link.note_attempt();
      }
    }
#endif
#if defined(USE_NOISE_SPARE_EPHEMERAL) && defined(USE_NOISE_STREAM_RESPONDER) && !defined(USE_API)
    // With the api, APIServer::loop refills it under its connect grace; a failed try is retried next pass
    if (!this->is_initiator_() && !has_spare_ephemeral()) {
      // Generating the key pair cannot be split across loop passes
      UnavoidableBlockingScope scope;
      prepare_spare_ephemeral();
    }
#endif
  }
  const LogString *start_();
  int init_handshake_(const uint8_t *prologue);
  bool timed_out_() const;
  /// The handshake ended without a session: reset, and an initiator holds its next attempt for the next
  /// retry wait. interval is the link's own wait, part of the hold and the shortest one.
  void abort_(uint32_t interval);
#ifdef USE_NOISE_STREAM_INITIATOR
  bool holding_() const;
  /// The wait after one more failed handshake: the backoff with +/-20% jitter, then the backoff doubles.
  uint32_t next_retry_wait_(uint32_t interval);
#endif
  Step next_step_();
  /// Frame the next handshake message or the Hello at out (room for HANDSHAKE_FRAME_SIZE); 0 on error.
  size_t write_handshake_(uint8_t *out);
#ifdef USE_NOISE_STREAM_RESPONDER
  size_t write_reject_(uint8_t *out, const LogString *reason);
#endif
  /// Where the next received bytes go and how many the current frame still needs.
  uint8_t *rx_space_(size_t &want);
  /// Count bytes landed in rx_space_(). A complete frame is processed; non-null is the failure.
  const LogString *rx_commit_(size_t count, const LogString **reject = nullptr);
  size_t take_plain_(uint8_t *buf, size_t len);
  bool seal_frame_(uint8_t *frame, size_t len);
  void log_failure_(const LogString *error);
#ifdef USE_NOISE_STREAM_RUNTIME_KEY
  bool save_key_(const std::string &key);
  bool key_in_use_(const psk_t &psk) const;
#endif

  NoiseContext ctx_;
  NoiseResponderHandshake handshake_;
  NoiseCipherState *send_{nullptr};
  NoiseCipherState *recv_{nullptr};
  const char *tag_;
  // Start of the handshake or of a hold.
  uint32_t started_ms_{0};
#ifdef USE_NOISE_STREAM_INITIATOR
  // Hold time past the link's own interval; 0 when no hold runs.
  uint32_t hold_ms_{0};
  // Backoff for the next hold; 0 starts at the link's interval.
  uint32_t backoff_ms_{0};
#endif
#ifdef USE_NOISE_STREAM_RUNTIME_KEY
  ESPPreferenceObject pref_;
  const NoiseContext *api_ctx_{nullptr};
  const uint8_t *ota_key_{nullptr};
  uint32_t key_hash_{0};
#endif
#ifdef USE_NOISE_STREAM_KEY_REGISTRY
  // The streams after load_key(), as a chain from the newest
  NoiseStream *next_{nullptr};
  bool registered_{false};
#endif
  // rx_ holds the frame being read, then its plaintext at [plain_off_, plain_end_).
  uint16_t rx_have_{0};
  uint16_t rx_need_{FRAME_HEADER_SIZE};
  uint16_t plain_off_{0};
  uint16_t plain_end_{0};
  // Plaintext bytes of the open frame at the link's tail; 0 means no frame is open.
  uint16_t open_len_{0};
  State state_{State::STATE_IDLE};
  bool initiator_;
#ifdef USE_NOISE_STREAM_RUNTIME_KEY
  // load_key() made pref_; it is never made later, as esp8266 places flash records in creation order.
  bool loaded_{false};
  // The runtime key ctx_ points at once there is one.
  psk_t key_{};
#endif
  uint8_t rx_[RX_SIZE]{};
};

}  // namespace esphome::noise

#endif  // USE_NOISE_STREAM
