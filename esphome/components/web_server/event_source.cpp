#include "event_source.h"
#if defined(USE_WEBSERVER) && (defined(USE_ESP32) || defined(USE_ARDUINO))

#include <algorithm>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "web_server.h"

namespace esphome::web_server {

ESPHOME_LOG_TAG(TAG, "web_server");

// Only prepare_json_() may hold the JSON arena: every other frame in this file is capped below one
// arena. Measured at -Os on GCC 14; newer toolchains stay checked on purpose, older ones skip it.
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 14 && defined(__OPTIMIZE_SIZE__)
#pragma GCC diagnostic error "-Wstack-usage=2048"
#endif

void AsyncEventSource::handle_request(AsyncWebServerRequest *request, WebServer *ws) {
  // Network context: start the stream and park the session; the main loop does the rest. On an HTTPS server the
  // ESP-IDF begin() answers 501 and the session is freed unattached.
  // NOLINTNEXTLINE(cppcoreguidelines-owning-memory,clang-analyzer-cplusplus.NewDeleteLeaks)
  auto *rsp = new AsyncEventSourceResponse(ws);
  rsp->begin(request, SSE_STATUS, SSE_CONTENT_TYPE, SSE_HEADERS, SSE_FIRST_CHUNK);
  this->push_pending_(rsp);
}

void AsyncEventSource::push_pending_(AsyncEventSourceResponse *rsp) {
  // Read first: once published, the main loop may free the session
  WebServer *ws = rsp->web_server_;
  {
    web_server_base::StreamIntakeGuard guard{this->pending_mutex_};
    rsp->next_ = this->pending_sessions_.load(std::memory_order_relaxed);
    this->pending_sessions_.store(rsp, std::memory_order_release);
  }
  ws->enable_loop_soon_any_context();
}

// clang-analyzer traces a false-positive leak path from loop() through
// adopt_pending_sessions_main_loop_() into start_session_main_loop_() and
// finally ArduinoJson. Suppress along the entire in-our-code call chain.
// NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
bool AsyncEventSource::loop() {
  // Fast path: one atomic load per tick. Slow path is out-of-line on connect.
  if (this->pending_sessions_.load(std::memory_order_acquire) != nullptr) {
    this->adopt_pending_sessions_main_loop_();
  }

  // The network side only marks a session dead; the main loop frees it, so nothing races the free
  for (AsyncEventSourceResponse **link = &this->sessions_; *link != nullptr;) {
    auto *ses = *link;
    if (ses->safe_to_delete()) {
      *link = ses->next_;
      delete ses;  // NOLINT(cppcoreguidelines-owning-memory)
    } else {
      ses->loop();
      link = &ses->next_;
    }
  }
  // A session still waiting for its connection keeps the loop alive too
  return this->sessions_ != nullptr || this->pending_sessions_.load(std::memory_order_acquire) != nullptr;
}

void AsyncEventSource::adopt_pending_sessions_main_loop_() {
  AsyncEventSourceResponse *incoming;
  {
    web_server_base::StreamIntakeGuard guard{this->pending_mutex_};
    // Plain load and store under the guard: RP2040 has no atomic read-modify-write
    incoming = this->pending_sessions_.load(std::memory_order_acquire);
    this->pending_sessions_.store(nullptr, std::memory_order_relaxed);
  }
  while (incoming != nullptr) {
    auto *rsp = incoming;
    incoming = rsp->next_;
    // Already disconnected? Drop it; skip session start on a dead session.
    if (rsp->safe_to_delete()) {
      delete rsp;  // NOLINT(cppcoreguidelines-owning-memory)
      continue;
    }
    // The server attaches a stream after the creating handler returns (or frees it), so it stays pending until then
    if (!rsp->is_attached()) {
      web_server_base::StreamIntakeGuard guard{this->pending_mutex_};
      rsp->next_ = this->pending_sessions_.load(std::memory_order_relaxed);
      this->pending_sessions_.store(rsp, std::memory_order_release);
      continue;
    }
    rsp->next_ = this->sessions_;
    this->sessions_ = rsp;
    rsp->start_session_main_loop_();
  }
}
// NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)

void AsyncEventSource::try_send_nodefer(const char *message, size_t message_len, const char *event, uint32_t id,
                                        uint32_t reconnect) {
  for (auto *ses = this->sessions_; ses != nullptr; ses = ses->next_) {
    if (ses->is_connected()) {
      ses->try_send_nodefer(message, message_len, event, id, reconnect);
    }
  }
}

void AsyncEventSource::deferrable_send_state(void *source, message_generator_t *message_generator) {
  // Each session first sends what it has queued, so the event keeps its place behind it
  for (auto *ses = this->sessions_; ses != nullptr; ses = ses->next_) {
    if (ses->wants_state_()) {
      ses->process_deferred_queue_();
    }
  }
  // The first session that can take the event now builds it once for itself and every session after it; the
  // ones before it queue it
  auto *ses = this->sessions_;
  for (; ses != nullptr && !(ses->wants_state_() && ses->idle_()); ses = ses->next_) {
    // Without a document this only decides whether the session queues it
    if (!ses->try_send_state_(nullptr, 0)) {
      ses->deq_push_back_with_dedup_(source, message_generator);
    }
  }
  if (ses != nullptr) {
    ses->send_json_(source, message_generator, ses->next_);
  }
}

// Network context only. start_session_main_loop_() sends the greeting and starts the iterator.
AsyncEventSourceResponse::AsyncEventSourceResponse(WebServer *ws) : web_server_(ws), entities_iterator_(this) {}
static_assert(web_server_base::stream_head_iov_count(SSE_HEADERS_COUNT + WEB_SERVER_DEFAULT_HEADERS_COUNT) <=
                  web_server_base::STREAM_HEAD_MAX_IOV,
              "the event stream head must go out in one write");

// NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks) false positive with ArduinoJson
void AsyncEventSourceResponse::start_session_main_loop_() {
  auto *ws = this->web_server_;

  // The tcp send buffer is empty on connect. A refusal is a closing session or a failed tail
  // allocation; nothing retries the greeting, so close and let the client reconnect.
  auto message = ws->get_config_json();
  if (!this->try_send_nodefer(message.c_str(), message.size(), "ping", millis(), 30000)) {
    // A stream already closing (its head did not go out whole) is not a failed greeting
    if (!this->is_closing()) {
      ESP_LOGW(TAG, "Config not sent to stream %d", this->log_id());
    }
    this->close();
    return;
  }

#ifdef USE_WEBSERVER_SORTING
  for (auto &group : ws->sorting_groups_) {
    json::JsonBuilder builder;
    JsonObject root = builder.root();
    root["name"] = json::linked(group.second.name);
    root["sorting_weight"] = group.second.weight;
    message = builder.serialize();

    // Groups the socket does not take yet queue in the tail behind the ping. A refusal means the
    // tail is full or the stream is closing; the remaining groups are not sent. The session stays
    // up on purpose: partial grouping beats a reconnect loop on a slow link.
    if (!this->try_send_nodefer(message.c_str(), message.size(), "sorting_group")) {
      // A stream closing mid-greeting is not a failed send
      if (!this->is_closing()) {
        ESP_LOGW(TAG, "Sorting groups not sent to stream %d", this->log_id());
      }
      break;
    }
  }
#endif

  this->entities_iterator_.begin(ws->include_internal_);
}
// NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)

// helper for allowing only unique entries in the queue
void AsyncEventSourceResponse::deq_push_back_with_dedup_(void *source, message_generator_t *message_generator) {
  DeferredEvent item(source, message_generator);

  // Use range-based for loop instead of std::find_if to reduce template instantiation overhead and binary size
  for (auto &event : this->deferred_queue_) {
    if (event == item) {
      return;  // Already in queue, no need to update since items are equal
    }
  }
  this->deferred_queue_.push_back(item);
}

bool AsyncEventSourceResponse::try_send_state_(const uint8_t *chunk, size_t len) {
  // A send error closes the session and clears the queue; nothing is queued after that
  return !this->wants_state_() || (chunk != nullptr && this->idle_() && this->write_chunk_(chunk, len)) ||
         this->is_closing();
}

bool AsyncEventSourceResponse::write_chunk_(const uint8_t *chunk, size_t len) {
  SendGuard guard{*this};
  web_server_base::StreamIovec iov{const_cast<uint8_t *>(chunk), len};
  const ssize_t sent = this->write(&iov, 1);
  // Kept as everything but the suffix and an empty (non-null) message; copy_chunk() adds the suffix back
  const char *text = reinterpret_cast<const char *>(chunk);
  return this->finish_write_(sent, text, len - SSE_SUFFIX_LEN, text, 0, len);
}

bool AsyncEventSourceResponse::finish_write_(ssize_t sent, const char *prefix, size_t prefix_len, const char *message,
                                             size_t message_len, size_t total) {
  if (sent < 0) {
    return false;
  }
  if (sent > 0) {
    this->no_memory_logged_ = false;
  }
  if (static_cast<size_t>(sent) == total) {
    return true;
  }
  // The caller's buffers do not outlive this call, so keep the chunk and continue from loop()
  return this->stash_chunk_(prefix, prefix_len, message, message_len, total, sent);
}

void AsyncEventSourceResponse::process_deferred_queue_() {
  // drain_if_idle_() pushes the tail first, even with nothing queued
  while (this->drain_if_idle_() && this->tail_len_ == 0 && !this->deferred_queue_.empty()) {
    DeferredEvent &de = deferred_queue_.front();
    if (this->send_json_(de.source_, de.message_generator_)) {
      if (this->is_closing() || deferred_queue_.empty()) {
        return;
      }
      // O(n) but memory efficiency is more important than speed here which is why std::vector was chosen
      deferred_queue_.erase(deferred_queue_.begin());
    } else {
      break;
    }
  }
}

void AsyncEventSourceResponse::release_buffers_() {
  std::vector<DeferredEvent>().swap(this->deferred_queue_);
  this->tail_.reset();
  this->tail_cap_ = 0;
  this->tail_len_ = 0;
  this->tail_sent_ = 0;
}

void AsyncEventSourceResponse::drain_tail_() {
  if (this->sending_ || this->is_closing() || this->tail_len_ == 0) {
    return;
  }
  SendGuard guard{*this};

  const size_t remaining = this->tail_len_ - this->tail_sent_;
  const ssize_t sent = this->write(this->tail_.get() + this->tail_sent_, remaining);
  if (sent <= 0) {
    return;  // write() owns the stall clock and the close
  }
  this->no_memory_logged_ = false;
  this->tail_sent_ += sent;
  if (this->tail_sent_ < this->tail_len_) {
    ESP_LOGV(TAG, "Partial send: %zd/%zu bytes (total: %u/%u)", sent, remaining, this->tail_sent_, this->tail_len_);
    return;
  }
  // Fully sent; the storage stays for the next stall
  this->tail_len_ = 0;
}

bool AsyncEventSourceResponse::reserve_tail_(size_t len) {
  if (this->tail_cap_ >= len) {
    return true;
  }
  if (len > TAIL_MAX_SIZE) {
    return false;
  }
  // Nothing is pending while the tail grows, so free the old block first. PREFER_INTERNAL keeps
  // the tail where plain new put it.
  this->tail_.reset();
  this->tail_ = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::PREFER_INTERNAL).make_unique_array_for_overwrite(len);
  this->tail_cap_ = this->tail_ ? len : 0;
  return this->tail_cap_ != 0;
}

bool AsyncEventSourceResponse::stash_chunk_(const char *prefix, size_t prefix_len, const char *message,
                                            size_t message_len, size_t total, size_t sent) {
  // A log event of nothing but line breaks is the largest chunk; reserve_tail_() must never
  // refuse it for size, only for memory
  static_assert(SSE_SEP_LEN * LOG_EVENT_MAX_LEN + PREFIX_BUF_SIZE + SSE_SUFFIX_LEN <= TAIL_MAX_SIZE,
                "the log cut in web_server.h must keep a worst case log event inside the tail ceiling");
  if (!this->reserve_tail_(total)) {
    if (sent != 0) {
      // Part of the chunk is on the wire, so the stream is broken and the client has to go
      ESP_LOGW(TAG, "Cannot buffer a %zu byte chunk, closing", total);
      this->close();
    } else {
      this->tail_alloc_failed_(total);  // nothing on the wire, the caller retries on the stall clock
    }
    return false;
  }
  copy_chunk(this->tail_.get(), prefix, prefix_len, message, message_len);
  this->tail_len_ = total;
  this->tail_sent_ = sent;
  return true;
}

bool AsyncEventSourceResponse::append_chunk_(const char *prefix, size_t prefix_len, const char *message,
                                             size_t message_len, size_t total) {
  const size_t cap = tail_queue_cap(this->tail_len_ - this->tail_sent_ + total, this->tail_cap_, TAIL_QUEUE_SIZE);
  if (cap == 0) {
    return false;
  }
  uint8_t *src = this->tail_.get();
  RAMUniquePtr<uint8_t[]> grown;
  if (cap != this->tail_cap_) {
    // Kept once grown, so a burst does not allocate per event
    grown = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::PREFER_INTERNAL).make_unique_array_for_overwrite(cap);
    if (!grown) {
      return false;
    }
  }
  uint8_t *dst = grown ? grown.get() : src;
  this->tail_len_ = queue_chunk(dst, src, this->tail_len_, this->tail_sent_, prefix, prefix_len, message, message_len);
  this->tail_sent_ = 0;
  if (grown) {
    this->tail_ = std::move(grown);
    this->tail_cap_ = cap;
  }
  return true;
}

void AsyncEventSourceResponse::loop() {
  AsyncStreamResponse::loop();
  // A client that left may wait for httpd's queued work before it can be freed; stop filling it meanwhile
  if (this->is_closing() || !this->is_connected()) {
    if (this->tail_cap_ != 0 || this->deferred_queue_.capacity() != 0) {
      this->release_buffers_();
    }
    return;
  }
  process_deferred_queue_();
  if (this->is_closing())
    return;
  // One step per loop; refusals retry next pass
  this->entities_iterator_.try_advance(1);
}

#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 14 && defined(__OPTIMIZE_SIZE__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstack-usage="  // the one frame that holds the JSON arena
#endif
AsyncEventSourceResponse::JsonPrepareResult AsyncEventSourceResponse::prepare_json_(void *source,
                                                                                    message_generator_t *generator,
                                                                                    char *buffer, size_t *size_out) {
  // Log lines emitted while the generator runs are dropped for this session: on the large path they would fill
  // tail_ before it is overwritten, and on the small path they would go out ahead of the event being built.
  SendGuard guard{*this};
#ifdef USE_JSON_ARENA
  json::JsonArena<json::JSON_ARENA_SIZE> arena;
  json::JsonBuilder builder(&arena);
#else
  json::JsonBuilder builder;
#endif
  generator(this->web_server_, source, builder);
  // The same bytes try_send_nodefer() sends for a one line "state" event, framed around the JSON in place
  char *dst = buffer;
  size_t json_len = builder.serialize_to(dst + STATE_PREFIX_LEN, JSON_BUF_SIZE);
  if (json_len >= JSON_BUF_SIZE) {
    // Nothing reaches the wire until the complete document and its framing are owned by the caller.
    size_t cap = std::max<size_t>(JSON_BUF_SIZE * 2, this->tail_cap_);
    for (;;) {
      if (!this->reserve_tail_(cap)) {
        *size_out = cap;
        return JsonPrepareResult::JSON_PREPARE_RESULT_NO_MEMORY;
      }
      const size_t room = cap - STATE_PREFIX_LEN - SSE_SUFFIX_LEN;
      dst = reinterpret_cast<char *>(this->tail_.get());
      json_len = builder.serialize_to(dst + STATE_PREFIX_LEN, room);
      if (json_len < room) {
        break;
      }
      if (cap >= TAIL_MAX_SIZE) {
        *size_out = room;
        return JsonPrepareResult::JSON_PREPARE_RESULT_TOO_LARGE;
      }
      cap = std::min<size_t>(cap * 2, TAIL_MAX_SIZE);
    }
  }

  const size_t total = STATE_PREFIX_LEN + json_len + SSE_SUFFIX_LEN;
  write_chunk_header(dst, total - CHUNK_HDR_LEN - CHUNK_END_LEN);
  progmem_memcpy(dst + CHUNK_HDR_LEN, SSE_STATE_FIELDS, SSE_STATE_FIELDS_LEN);
  progmem_memcpy(dst + STATE_PREFIX_LEN + json_len, SSE_SUFFIX, SSE_SUFFIX_LEN);
  *size_out = total;
  if (dst == buffer) {
    return JsonPrepareResult::JSON_PREPARE_RESULT_BUFFER;
  }
  this->tail_len_ = total;
  this->tail_sent_ = 0;
  return JsonPrepareResult::JSON_PREPARE_RESULT_TAIL;
}
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 14 && defined(__OPTIMIZE_SIZE__)
#pragma GCC diagnostic pop
#endif

bool AsyncEventSourceResponse::send_json_(void *source, message_generator_t *generator,
                                          AsyncEventSourceResponse *others) {
  const auto result = this->send_json_from_stack_(source, generator, others);
  if (result != StateSendResult::STATE_SEND_RESULT_PENDING) {
    return result == StateSendResult::STATE_SEND_RESULT_SENT;
  }
  // Framed in tail_, or not built for lack of memory; the stack buffer is gone before anything is sent
  const uint8_t *chunk = this->tail_len_ != 0 ? this->tail_.get() : nullptr;
  return this->send_chunk_(chunk, this->tail_len_, source, generator, others);
}

AsyncEventSourceResponse::StateSendResult AsyncEventSourceResponse::send_json_from_stack_(
    void *source, message_generator_t *generator, AsyncEventSourceResponse *others) {
  char buffer[STATE_BUF_SIZE];
  size_t size;
  switch (this->prepare_json_(source, generator, buffer, &size)) {
    case JsonPrepareResult::JSON_PREPARE_RESULT_BUFFER:
      return this->send_chunk_(reinterpret_cast<const uint8_t *>(buffer), size, source, generator, others)
                 ? StateSendResult::STATE_SEND_RESULT_SENT
                 : StateSendResult::STATE_SEND_RESULT_NOT_SENT;
    case JsonPrepareResult::JSON_PREPARE_RESULT_TAIL:
      break;
    case JsonPrepareResult::JSON_PREPARE_RESULT_NO_MEMORY: {
      // Every session queues it and builds it again later
      SendGuard guard{*this};
      this->tail_alloc_failed_(size);
      break;
    }
    case JsonPrepareResult::JSON_PREPARE_RESULT_TOO_LARGE: {
      // Too large for every session alike
      SendGuard guard{*this};
      ESP_LOGW(TAG, "State event does not fit %zu bytes, dropped", size);
      this->tail_.reset();
      this->tail_cap_ = 0;
      this->stall_.clear();
      this->no_memory_logged_ = false;
      return StateSendResult::STATE_SEND_RESULT_SENT;
    }
  }
  return StateSendResult::STATE_SEND_RESULT_PENDING;
}

bool AsyncEventSourceResponse::send_chunk_(const uint8_t *chunk, size_t len, void *source,
                                           message_generator_t *generator, AsyncEventSourceResponse *others) {
  if (others != nullptr) {
    // This session goes last: a log line from these sends must not reach its tail while the others read the
    // document from it
    SendGuard guard{*this};
    for (auto *ses = others; ses != nullptr; ses = ses->next_) {
      if (!ses->try_send_state_(chunk, len)) {
        ses->deq_push_back_with_dedup_(source, generator);
      }
    }
  }
  bool sent = false;
  if (chunk == nullptr) {
    // Not built; queued below
  } else if (chunk == this->tail_.get()) {
    this->drain_tail_();
    sent = true;
  } else {
    sent = this->write_chunk_(chunk, len);
  }
  // Called from the queue, this finds the event already there
  if (!sent && !this->is_closing()) {
    this->deq_push_back_with_dedup_(source, generator);
  }
  return sent;
}

void AsyncEventSourceResponse::tail_alloc_failed_(size_t cap) {
  // Same stall clock as a socket that stops draining, so a session cannot retry forever. A refused write may
  // already have started it, so the warning keeps its own flag.
  if (!this->no_memory_logged_) {
    this->no_memory_logged_ = true;
    ESP_LOGW(TAG, "No memory for a %zu byte chunk", cap);
  }
  this->stall_or_close_(LOG_STR("without memory"));
}

bool AsyncEventSourceResponse::drain_if_idle_() {
  if (this->sending_ || !this->is_connected() || this->is_closing()) {
    return false;
  }
  drain_tail_();
  return !this->is_closing();
}

bool AsyncEventSourceResponse::try_send_nodefer(const char *message, size_t message_len, const char *event, uint32_t id,
                                                uint32_t reconnect) {
  if (!this->drain_if_idle_()) {
    return false;
  }
  SendGuard guard{*this};

  // Everything after the prefix goes out straight from the caller's buffer
  char prefix[PREFIX_BUF_SIZE];
  const size_t prefix_len = build_chunk_prefix(prefix, sizeof(prefix), event, id, reconnect, message != nullptr);
  if (message == nullptr && prefix_len == CHUNK_HDR_LEN) {
    return true;  // Match ESPAsyncWebServer: nothing to send
  }
  if (prefix_len >= PREFIX_BUF_SIZE - 1) {
    // The appenders truncate silently, which would put a malformed event on the wire
    ESP_LOGW(TAG, "Event name too long, dropped");
    return true;
  }

  // Gather list: the prefix, then the data lines and their separators from the message
  struct Gather {
    web_server_base::StreamIovec iov[MAX_SEND_IOV];  // left uninitialized on purpose
    int iovcnt{1};
    size_t total{0};
    bool fits{true};
  } g;
  g.total = prefix_len;
  for_each_chunk_piece(
      message, message_len,
      [](void *ctx, const char *piece, size_t len) {
        auto &g = *static_cast<Gather *>(ctx);
        g.total += len;
        if (len == 0) {
          return;
        }
        if (g.iovcnt == MAX_SEND_IOV) {
          g.fits = false;
          return;
        }
        g.iov[g.iovcnt++] = {const_cast<char *>(piece), len};
      },
      &g);
  // The header and the terminator are not part of the chunk length
  write_chunk_header(prefix, g.total - CHUNK_HDR_LEN - CHUNK_END_LEN);
  g.iov[0] = {prefix, prefix_len};

  if (this->tail_len_ != 0) {
    // Behind an unsent chunk (on ESP8266, one waiting for its ACK): queue it rather than drop it
    return this->append_chunk_(prefix, prefix_len, message, message_len, g.total);
  }
  // A message with more lines than the list holds skips straight to the tail
  const ssize_t sent = g.fits ? this->write(g.iov, g.iovcnt) : 0;
  return this->finish_write_(sent, prefix, prefix_len, message, message_len, g.total);
}

void AsyncEventSourceResponse::deferrable_send_state(void *source, message_generator_t *message_generator) {
  // loop() pushed the tail and sent the queue right before it listed this entity
  if (this->idle_()) {
    this->send_json_(source, message_generator);
  } else if (!this->is_closing()) {
    // The socket has not taken what is pending yet, so there is no point trying to send first
    this->deq_push_back_with_dedup_(source, message_generator);
  }
}

}  // namespace esphome::web_server

#endif  // USE_WEBSERVER && (USE_ESP32 || USE_ARDUINO)
