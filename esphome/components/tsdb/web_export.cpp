// GET /history.csv: the stored history, streamed one chunk at a time.
//
// The httpd task only sends the response head and publishes the request. The main loop
// sends chunks without blocking, and asks the storage task to read the next one, so the
// database keeps a single owner and writes continue between chunks.
#include "tsdb.h"

#if defined(USE_ESP_IDF) && defined(USE_TSDB_WEB_EXPORT)

#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <new>
#include <utility>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::tsdb {

ESPHOME_LOG_TAG(TAG, "tsdb");

static constexpr const char *const EXPORT_PATH = "/history.csv";
static constexpr char LAST_CHUNK[] = "0\r\n\r\n";

class TsdbExportHandler final : public AsyncWebHandler {
 public:
  explicit TsdbExportHandler(TsdbComponent *parent) : parent_(parent) {}

  bool canHandle(AsyncWebServerRequest *request) const override {
    char url[AsyncWebServerRequest::URL_BUF_SIZE];
    return request->method() == HTTP_GET && request->url_to(url) == EXPORT_PATH;
  }
  void handleRequest(AsyncWebServerRequest *request) override { this->parent_->handle_export_request(request); }

 protected:
  TsdbComponent *parent_;
};

void TsdbComponent::register_export_() {
  this->export_workspace_ = new (std::nothrow) CsvExport();  // NOLINT(cppcoreguidelines-owning-memory)
  // Lives as long as the server, like the component it serves.
  this->web_base_->add_handler(new TsdbExportHandler(this));  // NOLINT(cppcoreguidelines-owning-memory)
}

// Runs on the httpd task, which handles one request at a time.
void TsdbComponent::handle_export_request(AsyncWebServerRequest *request) {
  static constexpr const char *const TEXT = "text/plain; charset=utf-8";
  uint32_t from = 0;
  uint32_t to = UINT32_MAX;
  for (auto [name, bound] : {std::pair<const char *, uint32_t *>{"from", &from}, {"to", &to}}) {
    if (!request->hasArg(name))
      continue;
    const auto value = parse_number<uint32_t>(request->arg(name).c_str());
    if (!value.has_value()) {
      request->send(400, TEXT, "from and to are Unix timestamps in seconds");
      return;
    }
    *bound = *value;
  }
  if (!this->available_) {
    request->send(503, TEXT, "The history is not available");
    return;
  }
  if (this->export_.load(std::memory_order_acquire) != nullptr) {
    request->send(503, TEXT, "A history download is already running");
    return;
  }
  CsvExport *job = this->export_workspace_;
  auto *stream = new (std::nothrow) AsyncStreamResponse();  // NOLINT(cppcoreguidelines-owning-memory)
  if (job == nullptr || stream == nullptr) {
    delete stream;  // NOLINT(cppcoreguidelines-owning-memory)
    request->send(503, TEXT, "Out of memory");
    return;
  }
  job->reset();
  job->next = from;
  job->to = to;

  const HttpHeader headers[] = {
      {"Transfer-Encoding", "chunked"},
      {"Content-Disposition", "attachment; filename=\"history.csv\""},
      {"Cache-Control", "no-store"},
      {"Connection", "close"},
  };
  job->stream = stream;
  job->stream->begin(request, HTTPD_200, "text/csv; charset=utf-8", headers);
  this->export_.store(job, std::memory_order_release);
  this->enable_loop_soon_any_context();
}

// Main loop. Returns true while a download needs further passes.
bool TsdbComponent::service_export_() {
  CsvExport *job = this->export_.load(std::memory_order_acquire);
  if (job == nullptr)
    return false;
  // The storage task writes into the buffer while its job runs.
  const bool reading = this->busy_() && this->job_ == StorageJob::STORAGE_JOB_EXPORT;
  AsyncStreamResponse *stream = job->stream;
  if (!stream->is_closing()) {
    if (!stream->is_connected() || this->shutting_down_) {
      stream->close();
    } else if (stream->is_attached() && !this->busy_()) {
      this->send_export_(job);
    }
  }
  stream->loop();
  if (!reading && stream->is_closing() && stream->safe_to_delete()) {
    delete stream;  // NOLINT(cppcoreguidelines-owning-memory)
    this->export_.store(nullptr, std::memory_order_release);
    return false;
  }
  return true;
}

void TsdbComponent::send_export_(CsvExport *job) {
  if (job->sent < job->length) {
    const ssize_t sent = job->stream->write(job->data + job->sent, job->length - job->sent);
    if (sent > 0)
      job->sent += sent;
    return;
  }
  // A download that cannot be completed is closed without the last chunk, so the client
  // sees it as incomplete.
  if (job->done || job->failed || this->db_ == nullptr) {
    job->stream->close();
    return;
  }
  this->start_job_(StorageJob::STORAGE_JOB_EXPORT);
}

// Storage task: the next chunk of rows, framed for chunked transfer encoding.
void TsdbComponent::fill_export_chunk_() {
  CsvExport &job = *this->export_.load(std::memory_order_acquire);
  char *const payload = job.data + CsvExport::HEAD_SIZE;
  size_t used = 0;
  const bool first = !job.header_written;
  if (first) {
    job.header_written = true;
    used = snprintf(payload, CsvExport::PAYLOAD_SIZE, "timestamp");
    for (const TsdbColumn &column : this->columns_)
      used += snprintf(payload + used, CsvExport::PAYLOAD_SIZE - used, ",%s", column.name.c_str());
    used += snprintf(payload + used, CsvExport::PAYLOAD_SIZE - used, "\r\n");
  }

  // A full ring drops its oldest rows as it goes: rows not sent yet must not be among them.
  auto *db = static_cast<tsdb_t *>(this->db_);
  tsdb_stats_t stats = {};
  if (tsdb_get_stats_h(db, &stats) != ESP_OK) {
    job.failed = true;
  } else if (!first && stats.total_evictions != job.evictions && stats.oldest_timestamp >= job.next) {
    ESP_LOGW(TAG, "%s: the history overtook a download", this->file_.c_str());
    job.failed = true;
  }
  job.evictions = stats.total_evictions;

  bool full = false;
  if (!job.failed && job.next <= job.to) {
    // Static, like the other queries: the handle is large and the engine lock serializes them.
    static tsdb_query_t query = {};
    if (tsdb_query_init_h(db, &query, job.next, job.to, nullptr, 0) != ESP_OK) {
      ESP_LOGW(TAG, "%s: reading the history for a download failed", this->file_.c_str());
      job.failed = true;
    } else {
      int16_t values[TSDB_COLUMN_COUNT];
      uint32_t timestamp = 0;
      uint32_t passed = 0;  // rows of job.next met in this query
      while (!(full = used + CsvExport::ROW_SIZE > CsvExport::PAYLOAD_SIZE) &&
             tsdb_query_next(&query, &timestamp, values) == ESP_OK) {
        // Several rows can share a second: skip those of the resume point already sent.
        if (timestamp != job.next) {
          job.next = timestamp;
          job.sent_at_next = 0;
          passed = 0;
        }
        if (passed++ < job.sent_at_next)
          continue;
        job.sent_at_next++;
        used += snprintf(payload + used, CsvExport::PAYLOAD_SIZE - used, "%" PRIu32, timestamp);
        for (size_t index = 0; index < this->columns_.size(); index++) {
          const TsdbColumn &column = this->columns_[index];
          used += tsdbmath::format_csv_field(payload + used, CsvExport::PAYLOAD_SIZE - used, values[index],
                                             column.scale, column.offset);
        }
        used += snprintf(payload + used, CsvExport::PAYLOAD_SIZE - used, "\r\n");
      }
      if (!full && query_truncated(query)) {
        ESP_LOGW(TAG, "%s: reading the history for a download failed", this->file_.c_str());
        job.failed = true;
      }
      tsdb_query_close(&query);
    }
  }
  job.done = !full && !job.failed;

  // The size line has a fixed width (leading zeros are valid), so the rows never move.
  job.sent = 0;
  job.length = 0;
  if (used > 0) {
    char head[CsvExport::HEAD_SIZE + 1];
    snprintf(head, sizeof(head), "%04x\r\n", static_cast<unsigned>(used & 0xFFFF));
    memcpy(job.data, head, CsvExport::HEAD_SIZE);
    payload[used] = '\r';
    payload[used + 1] = '\n';
    job.length = CsvExport::HEAD_SIZE + used + 2;
  } else {
    job.sent = CsvExport::HEAD_SIZE;  // nothing before the last chunk
    job.length = CsvExport::HEAD_SIZE;
  }
  if (job.done) {
    memcpy(job.data + job.length, LAST_CHUNK, sizeof(LAST_CHUNK) - 1);
    job.length += sizeof(LAST_CHUNK) - 1;
  }
}

}  // namespace esphome::tsdb

#endif  // USE_ESP_IDF && USE_TSDB_WEB_EXPORT
