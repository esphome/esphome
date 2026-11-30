#pragma once

#include "esphome/core/defines.h"
#if defined(USE_WEBSERVER) && (defined(USE_ESP32) || defined(USE_ARDUINO))

#include "esphome/components/json/json_util.h"
#include "esphome/components/web_server_base/stream_response.h"
#include "esphome/core/helpers.h"
#include "list_entities.h"
#include "sse_chunk.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace esphome::web_server {

class WebServer;
class AsyncEventSource;
class AsyncEventSourceResponse;

using message_generator_t = void(WebServer *, void *, json::JsonBuilder &);

/*
  This class holds a pointer to the source component that wants to publish a state event, and a pointer to a function
  that will lazily generate that event.  The two pointers allow dedup in the deferred queue if multiple publishes for
  the same component are backed up, and take up only two pointers of memory.  The entry in the deferred queue (a
  std::vector) is the DeferredEvent instance itself (not a pointer to one elsewhere in heap) so still only two pointers
  per entry (and no heap fragmentation).  Even 100 backed up events (you'd have to have at least 100 sensors publishing
  because of dedup) would take up only 0.8 kB.
*/
struct DeferredEvent {
  friend class AsyncEventSourceResponse;

 protected:
  void *source_;
  message_generator_t *message_generator_;

 public:
  DeferredEvent(void *source, message_generator_t *message_generator)
      : source_(source), message_generator_(message_generator) {}
  bool operator==(const DeferredEvent &test) const {
    return (source_ == test.source_ && message_generator_ == test.message_generator_);
  }
};
static_assert(sizeof(DeferredEvent) == sizeof(void *) + sizeof(message_generator_t *),
              "DeferredEvent should have no padding");

class AsyncEventSourceResponse : public web_server_base::AsyncStreamResponse {
  friend class AsyncEventSource;

 public:
  bool try_send_nodefer(const char *message, size_t message_len, const char *event = nullptr, uint32_t id = 0,
                        uint32_t reconnect = 0);
  // A detail_all event from this session's own listing; state events go through AsyncEventSource
  void deferrable_send_state(void *source, message_generator_t *message_generator);
  void loop();

 protected:
  explicit AsyncEventSourceResponse(WebServer *ws);

  // Main-loop only: sends initial ping/config/sorting_groups, starts entity iterator.
  void start_session_main_loop_();

  void deq_push_back_with_dedup_(void *source, message_generator_t *message_generator);
  // Takes state events: connected and done listing, so the web UI never shows unnamed entries and initial
  // connect sends less
  bool wants_state_() const { return this->is_connected() && this->entities_iterator_.completed(); }
  // Nothing pending and not inside a send, so a state event can go straight out
  bool idle_() const {
    return !this->is_closing() && !this->sending_ && this->tail_len_ == 0 && this->deferred_queue_.empty();
  }
  // Send a framed state event another session built; a null chunk means none was built. False when the caller has
  // to queue it; a session that does not want state events or is closing never needs that.
  bool try_send_state_(const uint8_t *chunk, size_t len);
  // Send a framed chunk with nothing pending and outside a send (write() refuses a closed session); the rest goes
  // to tail_ when the socket takes only part of it
  bool write_chunk_(const uint8_t *chunk, size_t len);
  // Push the tail, then send queued events while the socket takes them
  void process_deferred_queue_();
  // Not re-entered from a log line and the session is alive after pushing the tail
  bool drain_if_idle_();
  // Push what is left of the chunk in tail_ to the socket
  void drain_tail_();
  // Grow tail_ to hold len bytes, kept at its high-water mark. False on OOM.
  bool reserve_tail_(size_t len);
  // Keep the whole chunk in tail_ and continue from sent; false when the tail cannot be allocated.
  bool stash_chunk_(const char *prefix, size_t prefix_len, const char *message, size_t message_len, size_t total,
                    size_t sent);
  // After write(): true once the whole chunk is out or the rest is kept in tail_
  bool finish_write_(ssize_t sent, const char *prefix, size_t prefix_len, const char *message, size_t message_len,
                     size_t total);
  // Queue a whole chunk behind the unsent part of the tail; false when it does not fit TAIL_QUEUE_SIZE or OOM
  bool append_chunk_(const char *prefix, size_t prefix_len, const char *message, size_t message_len, size_t total);
  // Send a state event to a session that can take it now, and the same bytes to others and every session after
  // it; each session that cannot take it queues it. JSON too large for the stack buffer is serialized into tail_
  // instead. False when this session did not send it.
  bool send_json_(void *source, message_generator_t *generator, AsyncEventSourceResponse *others = nullptr);
  enum class StateSendResult : uint8_t {
    STATE_SEND_RESULT_SENT,
    STATE_SEND_RESULT_NOT_SENT,
    // In tail_ or not built for lack of memory: the caller sends or queues it once the stack buffer is gone
    STATE_SEND_RESULT_PENDING,
  };
  // Holds the stack buffer: builds the event and sends one that fits it
  StateSendResult __attribute__((noinline)) send_json_from_stack_(void *source, message_generator_t *generator,
                                                                  AsyncEventSourceResponse *others);
  // Send a framed state event to others and then this session; a null chunk queues it everywhere. False when this
  // session did not send it.
  bool send_chunk_(const uint8_t *chunk, size_t len, void *source, message_generator_t *generator,
                   AsyncEventSourceResponse *others);
  enum class JsonPrepareResult : uint8_t {
    JSON_PREPARE_RESULT_BUFFER,
    JSON_PREPARE_RESULT_TAIL,
    JSON_PREPARE_RESULT_NO_MEMORY,
    JSON_PREPARE_RESULT_TOO_LARGE,
  };
  // Keep the arena out of the caller's frame so it is gone before the state send. The event is framed as a whole
  // chunk in buffer (STATE_BUF_SIZE) or, when the JSON does not fit, in tail_.
  // size_out: BUFFER and TAIL = chunk length, NO_MEMORY = requested tail capacity, TOO_LARGE = available JSON room.
  JsonPrepareResult __attribute__((noinline)) prepare_json_(void *source, message_generator_t *generator, char *buffer,
                                                            size_t *size_out);
  // Warn once per stall, and close the session once the stall timeout passes with no memory for the tail
  void tail_alloc_failed_(size_t cap);

  // A log line emitted inside a send re-enters try_send_nodefer on this session; refuse it
  struct SendGuard {
    AsyncEventSourceResponse &owner;
    explicit SendGuard(AsyncEventSourceResponse &owner) : owner(owner) { owner.sending_ = true; }
    ~SendGuard() { this->owner.sending_ = false; }
  };
  // Frees the tail and the queue's storage once the session is closing
  void release_buffers_();

  std::vector<DeferredEvent> deferred_queue_;
  WebServer *web_server_;
  // Next session in AsyncEventSource's sessions or pending list
  AsyncEventSourceResponse *next_{nullptr};
  ListEntitiesIterator entities_iterator_;
  // Chunks the socket did not take yet, allocated on the first stall; the only heap use on the
  // send path
  RAMUniquePtr<uint8_t[]> tail_;
  uint16_t tail_cap_{0};
  uint16_t tail_len_{0};  // Zero means nothing pending
  uint16_t tail_sent_{0};
  bool sending_{false};
  // The no-memory warning went out during the current stall; cleared on send progress
  bool no_memory_logged_{false};
#ifdef USE_ESP8266
  // The 4 KB loop stack: smaller send frames, anything larger goes through the tail
  static constexpr size_t MAX_SEND_LINES = 8;
  static constexpr size_t JSON_BUF_SIZE = 512;
#else
  // The longest multi line log message in the tree (a climate dump_config) has 22 lines; a
  // longer one goes through the tail
  static constexpr size_t MAX_SEND_LINES = 22;
  // Stack buffer for a state event's JSON; a larger document is serialized into the tail
  static constexpr size_t JSON_BUF_SIZE = 1024;
#endif
  static constexpr size_t MAX_SEND_IOV = 1 + 2 * MAX_SEND_LINES;
  // Chunk header, retry/id/event lines and the first "data: "
  static constexpr size_t PREFIX_BUF_SIZE = 128;
  // A state event's chunk header and fields, and the stack buffer that frames JSON_BUF_SIZE bytes of it
  static constexpr size_t STATE_PREFIX_LEN = CHUNK_HDR_LEN + SSE_STATE_FIELDS_LEN;
  static constexpr size_t STATE_BUF_SIZE = STATE_PREFIX_LEN + JSON_BUF_SIZE + SSE_SUFFIX_LEN;
  // Same ceiling JsonBuilder::serialize() applies (max_heap_size in json_util.cpp); a larger
  // document is dropped before anything is on the wire
  static constexpr size_t JSON_MAX_SIZE = 5120;
  // Most an unsent chunk and the events queued behind it may hold: about one TCP segment
  static constexpr size_t TAIL_QUEUE_SIZE = 1460;
  // Most RAM a stalled session keeps: the largest state document plus any accepted framing
  static constexpr size_t TAIL_MAX_SIZE = JSON_MAX_SIZE + PREFIX_BUF_SIZE + SSE_SUFFIX_LEN;
};

// Not an AsyncWebHandler: WebServer routes /events here, which keeps the handler base and its guard out of RAM
class AsyncEventSource {
 public:
  AsyncEventSource() = default;
  void handle_request(AsyncWebServerRequest *request, WebServer *ws);
  void try_send_nodefer(const char *message, size_t message_len, const char *event = nullptr, uint32_t id = 0,
                        uint32_t reconnect = 0);
  // State events to every session; each session's own listing sends the detail_all events
  void deferrable_send_state(void *source, message_generator_t *message_generator);
  /// Returns true if there are sessions remaining (including pending cleanup).
  bool loop();
  bool empty() const { return this->sessions_ == nullptr; }

 protected:
  // Cold path: move sessions from the pending list into sessions_ and greet each one.
  void __attribute__((noinline, cold)) adopt_pending_sessions_main_loop_();
  // Network context: queue a new session for the main loop
  void push_pending_(AsyncEventSourceResponse *rsp);

  // Main-loop only; intrusive list through AsyncEventSourceResponse::next_
  AsyncEventSourceResponse *sessions_{nullptr};
  // Network-context intake, guarded by pending_mutex_; non-null means work to adopt
  std::atomic<AsyncEventSourceResponse *> pending_sessions_{nullptr};
  [[no_unique_address]] Mutex pending_mutex_;
};

}  // namespace esphome::web_server

#endif  // USE_WEBSERVER && (USE_ESP32 || USE_ARDUINO)
