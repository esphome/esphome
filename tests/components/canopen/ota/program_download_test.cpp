#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

// the member definitions, instantiated here for the fake backend
#include "esphome/components/canopen/ota/program_download.cpp"  // NOLINT(bugprone-suspicious-include)
#include "../fake_canbus.h"

namespace esphome::canopen::testing {

// what the fake backends of a test did, and what they answer: each session creates a new backend
struct FakeBackendLog {
  std::vector<uint8_t> written;
  int begins{0};
  int aborts{0};
  int ends{0};
  size_t begin_size{1};
  ota::OTAResponseTypes begin_ret{ota::OTA_RESPONSE_OK};
  ota::OTAResponseTypes write_ret{ota::OTA_RESPONSE_OK};
  ota::OTAResponseTypes end_ret{ota::OTA_RESPONSE_OK};
};
FakeBackendLog fake_backend_log;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

struct FakeBackend {
  FakeBackendLog &log = fake_backend_log;

  ota::OTAResponseTypes begin(size_t size, ota::OTAType = ota::OTA_TYPE_UPDATE_APP) {
    this->log.begins++;
    this->log.begin_size = size;
    return this->log.begin_ret;
  }
  void set_update_md5(const char *) { ADD_FAILURE() << "the hub OTA has no MD5"; }
  ota::OTAResponseTypes write(uint8_t *data, size_t len) {
    if (this->log.write_ret == ota::OTA_RESPONSE_OK)
      this->log.written.insert(this->log.written.end(), data, data + len);
    return this->log.write_ret;
  }
  ota::OTAResponseTypes end() {
    this->log.ends++;
    return this->log.end_ret;
  }
  void abort() { this->log.aborts++; }
  static constexpr bool supports_compression() { return false; }
};

std::unique_ptr<FakeBackend> make_fake_backend() { return std::make_unique<FakeBackend>(); }

using Ota = ProgramDownload<FakeBackend, make_fake_backend>;

// the state notifications, as global OTA listeners (BLE trackers, media players) get them
struct StateLog : ota::OTAStateListener {
  std::vector<ota::OTAState> states;
  uint8_t last_error{0};
  void on_ota_state(ota::OTAState state, float, uint8_t error) override {
    this->states.push_back(state);
    this->last_error = error;
  }
};

// an automation writing program control from a state callback, through the OD as a lambda would
struct ControlWriter : ota::OTAStateListener {
  TestHub *hub;
  ota::OTAState on;
  uint8_t value;
  std::vector<OdResult> results;
  ControlWriter(TestHub *hub, ota::OTAState on, uint8_t value) : hub(hub), on(on), value(value) {}
  void on_ota_state(ota::OTAState state, float, uint8_t) override {
    if (state == this->on)
      this->results.push_back(this->hub->get_od().write(Ota::OD_PROGRAM_CONTROL, 1, &this->value, 1));
  }
};

class TestOta : public Ota {
 public:
  FakeBackendLog &backend() { return fake_backend_log; }
  int reboots{0};

 protected:
  void reboot() override { this->reboots++; }
};

class ProgramDownloadTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fake_backend_log = {};
    this->ota_.set_canopen(&this->hub_);
    this->listen_(&this->log_);
    this->hub_.setup();
    this->ota_.setup();
  }
  void listen_(ota::OTAStateListener *listener) {
    // the deprecated per-component listeners see only this component's states
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    this->ota_.add_state_listener(listener);
#pragma GCC diagnostic pop
  }
  OdResult control_(uint8_t value) { return this->hub_.get_od().write(Ota::OD_PROGRAM_CONTROL, 1, &value, 1); }
  // the image in chunks, as an SDO transfer delivers it: the size is 0 until the last chunk
  OdResult chunks_(const std::vector<uint8_t> &image, size_t chunk, bool finish = true) {
    OD_IO_t io;
    EXPECT_EQ(OD_getSub(this->hub_.get_od().find(Ota::OD_PROGRAM_DATA), 1, &io, false), ODR_OK);
    io.stream.dataLength = 0;
    size_t pos = 0;
    OdResult ret = OdResult::OD_RESULT_PARTIAL;
    while (pos < image.size()) {
      size_t n = std::min(chunk, image.size() - pos);
      if (finish && pos + n == image.size())
        io.stream.dataLength = image.size();
      OD_size_t written = 0;
      ret = static_cast<OdResult>(io.write(&io.stream, image.data() + pos, n, &written));
      if (ret != OdResult::OD_RESULT_PARTIAL && ret != OdResult::OD_RESULT_OK)
        return ret;
      pos += n;
    }
    return ret;
  }
  template<typename T> T read_(uint16_t index) {
    OD_IO_t io;
    EXPECT_EQ(OD_getSub(this->hub_.get_od().find(index), 1, &io, false), ODR_OK);
    T value{};
    OD_size_t n = 0;
    EXPECT_EQ(io.read(&io.stream, &value, sizeof(value), &n), ODR_OK);
    return value;
  }
  // a transfer that ends without a byte: the last write carries a size but no data
  OdResult empty_transfer_() {
    OD_IO_t io;
    EXPECT_EQ(OD_getSub(this->hub_.get_od().find(Ota::OD_PROGRAM_DATA), 1, &io, false), ODR_OK);
    io.stream.dataLength = 4;
    OD_size_t written = 0;
    return static_cast<OdResult>(io.write(&io.stream, nullptr, 0, &written));
  }
  uint8_t status_() { return this->read_<uint8_t>(Ota::OD_PROGRAM_CONTROL); }
  uint32_t crc_() { return this->read_<uint32_t>(Ota::OD_PROGRAM_ID); }
  uint32_t flash_() { return this->read_<uint32_t>(Ota::OD_FLASH_STATUS); }
  // the error field of 0x1F57 and the backend's response
  uint32_t error_() { return (this->flash_() >> 1) & 0x7F; }
  uint32_t response_() { return this->flash_() >> 16; }
  // the loop once the commit delay after "start" (or after end()) has passed
  void commit_loop_() {
    advance_loop_clock(Ota::COMMIT_DELAY_MS);
    this->ota_.loop();
  }
  void prepare_() {
    ASSERT_EQ(this->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_OK);
    ASSERT_EQ(this->control_(Ota::CONTROL_CLEAR), OdResult::OD_RESULT_OK);
  }

  FakeCanbus bus_;
  TestHub hub_{&this->bus_};
  TestOta ota_;
  StateLog log_;
  const std::vector<uint8_t> image_{'1', '2', '3', '4', '5', '6', '7', '8', '9'};
};

TEST_F(ProgramDownloadTest, InitialState) {
  EXPECT_EQ(this->status_(), Ota::CONTROL_START);
  EXPECT_EQ(this->crc_(), 0u);
  EXPECT_EQ(this->flash_(), 0u);
}

TEST_F(ProgramDownloadTest, WholeSequence) {
  this->prepare_();
  EXPECT_EQ(this->status_(), Ota::CONTROL_CLEAR);
  EXPECT_EQ(this->ota_.backend().begins, 1);
  EXPECT_EQ(this->ota_.backend().begin_size, 0u);
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->ota_.backend().written, this->image_);
  EXPECT_EQ(this->status_(), Ota::CONTROL_STOP);
  EXPECT_EQ(this->crc_(), 0xCBF43926u);
  EXPECT_EQ(this->flash_(), 0u);
  EXPECT_EQ(this->ota_.backend().ends, 0);

  EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_OK);
  // deferred: the reply to the write goes first
  EXPECT_EQ(this->ota_.backend().ends, 0);
  EXPECT_EQ(this->status_(), Ota::CONTROL_START);
  this->ota_.loop();
  EXPECT_EQ(this->ota_.backend().ends, 0);
  this->commit_loop_();
  EXPECT_EQ(this->ota_.backend().ends, 1);
  EXPECT_EQ(this->ota_.backend().aborts, 0);
  EXPECT_EQ(this->ota_.reboots, 0);
  this->commit_loop_();
  EXPECT_EQ(this->ota_.reboots, 1);
  EXPECT_EQ(this->log_.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_COMPLETED}));
}

TEST_F(ProgramDownloadTest, InProgressDuringDownload) {
  this->prepare_();
  EXPECT_EQ(this->chunks_(this->image_, 4, false), OdResult::OD_RESULT_PARTIAL);
  EXPECT_EQ(this->flash_(), Ota::FLASH_IN_PROGRESS);
  EXPECT_EQ(this->crc_(), 0u);
  EXPECT_EQ(this->status_(), Ota::CONTROL_CLEAR);
}

TEST_F(ProgramDownloadTest, ClearNeedsStop) {
  EXPECT_EQ(this->control_(Ota::CONTROL_CLEAR), OdResult::OD_RESULT_NO_DATA);
  EXPECT_EQ(this->ota_.backend().begins, 0);
}

TEST_F(ProgramDownloadTest, DataNeedsClear) {
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_HARDWARE);
  EXPECT_EQ(this->ota_.backend().written.size(), 0u);
  EXPECT_EQ(this->error_(), Ota::FLASH_NOT_CLEARED);
}

TEST_F(ProgramDownloadTest, StartNeedsWholeImage) {
  this->prepare_();
  EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_NO_DATA);
  EXPECT_EQ(this->chunks_(this->image_, 4, false), OdResult::OD_RESULT_PARTIAL);
  EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_NO_DATA);
  EXPECT_EQ(this->ota_.backend().ends, 0);
}

TEST_F(ProgramDownloadTest, StartWithoutImageOnlyRuns) {
  EXPECT_EQ(this->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->status_(), Ota::CONTROL_STOP);
  EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->status_(), Ota::CONTROL_START);
  this->ota_.loop();
  EXPECT_EQ(this->ota_.backend().ends, 0);
}

TEST_F(ProgramDownloadTest, StopAfterCrcMismatchDropsTheImage) {
  this->prepare_();
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->ota_.backend().aborts, 1);
  EXPECT_EQ(this->crc_(), 0u);
  // nothing left to start
  EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_OK);
  this->ota_.loop();
  EXPECT_EQ(this->ota_.backend().ends, 0);
}

TEST_F(ProgramDownloadTest, StopDuringDownload) {
  this->prepare_();
  EXPECT_EQ(this->chunks_(this->image_, 4, false), OdResult::OD_RESULT_PARTIAL);
  EXPECT_EQ(this->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->ota_.backend().aborts, 1);
  EXPECT_EQ(this->flash_(), 0u);
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_HARDWARE);
}

// a new SDO transfer (offset 0 again) during a session or a commit is refused; 0x1F57 keeps describing the session,
// which goes on
struct RefusedWriteCase {
  const char *name;
  bool finish;  // the whole image before the refused write
  bool start;
  uint8_t control;
  uint32_t flash;
  uint32_t crc;
};

class RefusedWriteTest : public ProgramDownloadTest, public ::testing::WithParamInterface<RefusedWriteCase> {};

TEST_P(RefusedWriteTest, KeepsTheSession) {
  const RefusedWriteCase &c = GetParam();
  this->prepare_();
  EXPECT_EQ(this->chunks_(this->image_, 4, c.finish), c.finish ? OdResult::OD_RESULT_OK : OdResult::OD_RESULT_PARTIAL);
  if (c.start)
    EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_HARDWARE);
  EXPECT_EQ(this->ota_.backend().written, this->image_);
  EXPECT_EQ(this->ota_.backend().aborts, 0);
  EXPECT_EQ(this->status_(), c.control);
  EXPECT_EQ(this->flash_(), c.flash);
  EXPECT_EQ(this->crc_(), c.crc);
  if (c.finish) {
    // the downloaded image is still committed
    if (!c.start)
      EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_OK);
    this->commit_loop_();
    EXPECT_EQ(this->ota_.backend().ends, 1);
    EXPECT_EQ(this->flash_(), 0u);
  }
}

INSTANTIATE_TEST_SUITE_P(
    ProgramDownload, RefusedWriteTest,
    ::testing::Values(RefusedWriteCase{"Receiving", false, false, Ota::CONTROL_CLEAR, Ota::FLASH_IN_PROGRESS, 0u},
                      RefusedWriteCase{"Downloaded", true, false, Ota::CONTROL_STOP, 0u, 0xCBF43926u},
                      RefusedWriteCase{"Committing", true, true, Ota::CONTROL_START, 0u, 0xCBF43926u}),
    [](const ::testing::TestParamInfo<RefusedWriteCase> &info) { return std::string(info.param.name); });

// a session that ended on its own leaves nothing to start: start fails instead of looking like a commit
TEST_F(ProgramDownloadTest, StartAfterSessionEndedFails) {
  using Self = std::remove_pointer_t<decltype(this)>;
  struct Case {
    const char *name;
    void (*end)(Self *t);
  };
  static constexpr Case CASES[] = {
      {"timeout",
       [](Self *t) {
         EXPECT_EQ(t->chunks_(t->image_, 4, false), OdResult::OD_RESULT_PARTIAL);
         advance_loop_clock(Ota::SESSION_TIMEOUT_MS);
         t->ota_.loop();
       }},
      {"downloaded image timeout",
       [](Self *t) {
         EXPECT_EQ(t->chunks_(t->image_, 4), OdResult::OD_RESULT_OK);
         advance_loop_clock(Ota::SESSION_TIMEOUT_MS);
         t->ota_.loop();
       }},
      {"write failure",
       [](Self *t) {
         t->ota_.backend().write_ret = ota::OTA_RESPONSE_ERROR_WRITING_FLASH;
         EXPECT_EQ(t->chunks_(t->image_, 4), OdResult::OD_RESULT_HARDWARE);
         t->ota_.backend().write_ret = ota::OTA_RESPONSE_OK;
       }},
      {"compressed image", [](Self *t) { EXPECT_EQ(t->chunks_({0x1F, 0x8B}, 1), OdResult::OD_RESULT_HARDWARE); }},
  };
  for (const Case &c : CASES) {
    SCOPED_TRACE(c.name);
    this->prepare_();
    c.end(this);
    EXPECT_EQ(this->status_(), Ota::CONTROL_STOP);
    EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_NO_DATA);
    EXPECT_EQ(this->status_(), Ota::CONTROL_STOP);
    // a stop keeps the error, a clear resets it
    EXPECT_EQ(this->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_OK);
    EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_NO_DATA);
    this->ota_.loop();
    EXPECT_EQ(this->ota_.backend().ends, 0);
  }
  this->prepare_();
  EXPECT_EQ(this->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_OK);
}

// refused writes don't keep a session alive: a host retrying them still loses it after SESSION_TIMEOUT_MS
TEST_F(ProgramDownloadTest, RefusedWritesDontExtendTheSession) {
  using Self = std::remove_pointer_t<decltype(this)>;
  struct Case {
    const char *name;
    OdResult (*write)(Self *t);
    OdResult result;
  };
  static constexpr Case CASES[] = {
      {"new transfer", [](Self *t) { return t->chunks_(t->image_, 4); }, OdResult::OD_RESULT_HARDWARE},
      {"start", [](Self *t) { return t->control_(Ota::CONTROL_START); }, OdResult::OD_RESULT_NO_DATA},
      {"clear", [](Self *t) { return t->control_(Ota::CONTROL_CLEAR); }, OdResult::OD_RESULT_NO_DATA},
      {"invalid control", [](Self *t) { return t->control_(2); }, OdResult::OD_RESULT_INVALID_VALUE},
  };
  for (const Case &c : CASES) {
    SCOPED_TRACE(c.name);
    this->prepare_();
    EXPECT_EQ(this->chunks_(this->image_, 4, false), OdResult::OD_RESULT_PARTIAL);
    int aborts = this->ota_.backend().aborts;
    advance_loop_clock(Ota::SESSION_TIMEOUT_MS - 1000);
    EXPECT_EQ(c.write(this), c.result);
    advance_loop_clock(2000);
    this->ota_.loop();
    EXPECT_EQ(this->ota_.backend().aborts, aborts + 1);
    EXPECT_EQ(this->status_(), Ota::CONTROL_STOP);
  }
}

// progress is reported at most once per PROGRESS_INTERVAL_MS, however many chunks arrive
TEST_F(ProgramDownloadTest, ProgressIsRateLimited) {
  this->prepare_();
  OD_IO_t io;
  ASSERT_EQ(OD_getSub(this->hub_.get_od().find(Ota::OD_PROGRAM_DATA), 1, &io, false), ODR_OK);
  io.stream.dataLength = 0;
  const std::vector<uint8_t> chunk(1024, 0x5A);
  auto write = [&]() {
    OD_size_t written = 0;
    EXPECT_EQ(io.write(&io.stream, chunk.data(), chunk.size(), &written), ODR_PARTIAL);
  };
  auto progress = [&]() {
    return std::count(this->log_.states.begin(), this->log_.states.end(), ota::OTA_IN_PROGRESS);
  };
  for (int i = 0; i < 20; i++)
    write();
  EXPECT_EQ(progress(), 0);
  advance_loop_clock(Ota::PROGRESS_INTERVAL_MS - 1);
  write();
  EXPECT_EQ(progress(), 0);
  advance_loop_clock(1);
  write();
  write();
  EXPECT_EQ(progress(), 1);
  advance_loop_clock(Ota::PROGRESS_INTERVAL_MS);
  write();
  write();
  EXPECT_EQ(progress(), 2);
  EXPECT_EQ(this->ota_.backend().written.size(), 25u * 1024u);
}

// a host that went away after clear or during the download: the session ends after SESSION_TIMEOUT_MS without writes,
// the backend is released and the listeners resume
TEST_F(ProgramDownloadTest, AbandonedSessionTimesOut) {
  this->prepare_();
  EXPECT_EQ(this->chunks_(this->image_, 4, false), OdResult::OD_RESULT_PARTIAL);
  advance_loop_clock(Ota::SESSION_TIMEOUT_MS - 1000);
  this->ota_.loop();
  EXPECT_EQ(this->ota_.backend().aborts, 0);
  EXPECT_EQ(this->flash_(), Ota::FLASH_IN_PROGRESS);
  advance_loop_clock(2000);
  this->ota_.loop();
  EXPECT_EQ(this->ota_.backend().aborts, 1);
  EXPECT_EQ(this->status_(), Ota::CONTROL_STOP);
  EXPECT_EQ(this->flash_(), uint32_t(Ota::FLASH_UNSPECIFIED) << 1);
  // an error, not an abort: micro_wake_word and the speaker media player resume only on OTA_ERROR
  EXPECT_EQ(this->log_.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_ERROR}));
  EXPECT_EQ(this->log_.last_error, uint8_t(ota::OTA_RESPONSE_ERROR_UNKNOWN));
  // a new session works
  EXPECT_EQ(this->control_(Ota::CONTROL_CLEAR), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->crc_(), 0xCBF43926u);
}

// a downloaded image waiting for start times out too; each write restarts the time
TEST_F(ProgramDownloadTest, DownloadedImageTimesOut) {
  this->prepare_();
  advance_loop_clock(Ota::SESSION_TIMEOUT_MS - 1000);
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_OK);
  advance_loop_clock(2000);
  this->ota_.loop();
  EXPECT_EQ(this->ota_.backend().aborts, 0);
  advance_loop_clock(Ota::SESSION_TIMEOUT_MS);
  this->ota_.loop();
  EXPECT_EQ(this->ota_.backend().aborts, 1);
  EXPECT_EQ(this->crc_(), 0u);
  EXPECT_EQ(this->log_.states.back(), ota::OTA_ERROR);
}

TEST_F(ProgramDownloadTest, ClearAgainRestarts) {
  this->prepare_();
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->control_(Ota::CONTROL_CLEAR), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->ota_.backend().aborts, 1);
  EXPECT_EQ(this->ota_.backend().begins, 2);
  EXPECT_EQ(this->crc_(), 0u);
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->crc_(), 0xCBF43926u);
  // the replaced session is ended for the listeners before the new one starts
  EXPECT_EQ(this->log_.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_ABORT, ota::OTA_STARTED}));
}

// writes from state callbacks are refused: they would change the session under the notification in progress
TEST_F(ProgramDownloadTest, StopFromStartedCallbackIsRefused) {
  ControlWriter writer(&this->hub_, ota::OTA_STARTED, Ota::CONTROL_STOP);
  this->listen_(&writer);
  this->prepare_();
  EXPECT_EQ(writer.results, (std::vector<OdResult>{OdResult::OD_RESULT_NO_DATA}));
  EXPECT_EQ(this->status_(), Ota::CONTROL_CLEAR);
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->log_.states, (std::vector<ota::OTAState>{ota::OTA_STARTED}));
}

TEST_F(ProgramDownloadTest, ControlFromAbortCallbackIsRefused) {
  ControlWriter writer(&this->hub_, ota::OTA_ABORT, Ota::CONTROL_STOP);
  this->listen_(&writer);
  for (uint8_t value : {Ota::CONTROL_STOP, Ota::CONTROL_CLEAR}) {
    SCOPED_TRACE(value);
    writer.value = value;
    writer.results.clear();
    this->log_.states.clear();
    this->prepare_();
    EXPECT_EQ(this->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_OK);
    // a clear replacing a downloaded session
    EXPECT_EQ(this->control_(Ota::CONTROL_CLEAR), OdResult::OD_RESULT_OK);
    EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_OK);
    EXPECT_EQ(this->control_(Ota::CONTROL_CLEAR), OdResult::OD_RESULT_OK);
    EXPECT_EQ(writer.results, (std::vector<OdResult>{OdResult::OD_RESULT_NO_DATA, OdResult::OD_RESULT_NO_DATA}));
    EXPECT_EQ(this->status_(), Ota::CONTROL_CLEAR);
    EXPECT_EQ(this->log_.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_ABORT, ota::OTA_STARTED,
                                                             ota::OTA_ABORT, ota::OTA_STARTED}));
    // the final stop's abort is refused too
    EXPECT_EQ(this->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_OK);
  }
}

TEST_F(ProgramDownloadTest, StopFromProgressCallbackIsRefused) {
  ControlWriter writer(&this->hub_, ota::OTA_IN_PROGRESS, Ota::CONTROL_STOP);
  this->listen_(&writer);
  this->prepare_();
  advance_loop_clock(Ota::PROGRESS_INTERVAL_MS);
  std::vector<uint8_t> image(1024, 0x5A);
  EXPECT_EQ(this->chunks_(image, 600), OdResult::OD_RESULT_OK);
  EXPECT_EQ(writer.results, (std::vector<OdResult>{OdResult::OD_RESULT_NO_DATA}));
  EXPECT_EQ(this->ota_.backend().aborts, 0);
  EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_OK);
  this->commit_loop_();
  EXPECT_EQ(this->ota_.backend().ends, 1);
}

// a failed begin, write or image check ends the session with the error and the backend's response in 0x1F57
TEST_F(ProgramDownloadTest, FailureIsInFlashStatus) {
  using Self = std::remove_pointer_t<decltype(this)>;
  struct Case {
    const char *name;
    OdResult (*fail)(Self *t);
    uint8_t error;
    ota::OTAResponseTypes response;
  };
  static constexpr Case CASES[] = {
      {"begin",
       [](Self *t) {
         t->ota_.backend().begin_ret = ota::OTA_RESPONSE_ERROR_NO_UPDATE_PARTITION;
         EXPECT_EQ(t->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_OK);
         return t->control_(Ota::CONTROL_CLEAR);
       },
       Ota::FLASH_UNSPECIFIED, ota::OTA_RESPONSE_ERROR_NO_UPDATE_PARTITION},
      {"write",
       [](Self *t) {
         t->prepare_();
         t->ota_.backend().write_ret = ota::OTA_RESPONSE_ERROR_WRITING_FLASH;
         return t->chunks_(t->image_, 4);
       },
       Ota::FLASH_WRITE_ERROR, ota::OTA_RESPONSE_ERROR_WRITING_FLASH},
      // the first byte of the gzip header is enough, a chunk may split it
      {"compressed image",
       [](Self *t) {
         t->prepare_();
         return t->chunks_({0x1F, 0x8B, 0x08, 0x00}, 1);
       },
       Ota::FLASH_FORMAT_UNKNOWN, ota::OTA_RESPONSE_ERROR_MAGIC},
      {"empty image",
       [](Self *t) {
         t->prepare_();
         return t->empty_transfer_();
       },
       Ota::FLASH_NO_VALID_PROGRAM, ota::OTA_RESPONSE_ERROR_UPDATE_END},
  };
  for (const Case &c : CASES) {
    SCOPED_TRACE(c.name);
    this->ota_.backend() = FakeBackendLog{};
    EXPECT_EQ(c.fail(this), OdResult::OD_RESULT_HARDWARE);
    EXPECT_TRUE(this->ota_.backend().written.empty());
    EXPECT_EQ(this->status_(), Ota::CONTROL_STOP);
    EXPECT_EQ(this->crc_(), 0u);
    EXPECT_EQ(this->error_(), c.error);
    EXPECT_EQ(this->response_(), uint32_t(c.response));
  }
}

TEST_F(ProgramDownloadTest, EmptyImageEndsTheSession) {
  this->prepare_();
  EXPECT_EQ(this->empty_transfer_(), OdResult::OD_RESULT_HARDWARE);
  EXPECT_EQ(this->ota_.backend().aborts, 1);
  ASSERT_FALSE(this->log_.states.empty());
  EXPECT_EQ(this->log_.states.back(), ota::OTA_ERROR);
  EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_NO_DATA);
}

// another OTA holds the backend: refused, without telling the listeners a session ended (theirs is still running)
TEST_F(ProgramDownloadTest, BusyBackendNotifiesNothing) {
  this->ota_.backend().begin_ret = ota::OTA_RESPONSE_ERROR_UPDATE_BUSY;
  EXPECT_EQ(this->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->control_(Ota::CONTROL_CLEAR), OdResult::OD_RESULT_HARDWARE);
  EXPECT_EQ(this->response_(), uint32_t(ota::OTA_RESPONSE_ERROR_UPDATE_BUSY));
  // the lock is another session's: not aborted
  EXPECT_EQ(this->ota_.backend().aborts, 0);
  EXPECT_TRUE(this->log_.states.empty());
}

TEST_F(ProgramDownloadTest, WriteFailureAbortsUntilClear) {
  this->prepare_();
  this->ota_.backend().write_ret = ota::OTA_RESPONSE_ERROR_WRITING_FLASH;
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_HARDWARE);
  EXPECT_EQ(this->ota_.backend().aborts, 1);
  EXPECT_EQ(this->log_.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_ERROR}));
  // a retried write is refused without replacing the recorded failure
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_HARDWARE);
  EXPECT_EQ(this->error_(), Ota::FLASH_WRITE_ERROR);
  EXPECT_EQ(this->response_(), uint32_t(ota::OTA_RESPONSE_ERROR_WRITING_FLASH));
  // a stop keeps the error readable, a clear resets it
  EXPECT_EQ(this->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->error_(), Ota::FLASH_WRITE_ERROR);
  this->ota_.backend().write_ret = ota::OTA_RESPONSE_OK;
  EXPECT_EQ(this->control_(Ota::CONTROL_CLEAR), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->flash_(), 0u);
}

TEST_F(ProgramDownloadTest, CompressedImageCheckedAtStartOnly) {
  this->prepare_();
  EXPECT_EQ(this->chunks_({0x1F, 0x8B}, 1), OdResult::OD_RESULT_HARDWARE);
  EXPECT_EQ(this->ota_.backend().aborts, 1);
  EXPECT_EQ(this->log_.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_ERROR}));
  this->prepare_();
  EXPECT_EQ(this->chunks_({'1', 0x1F, 0x8B}, 1), OdResult::OD_RESULT_OK);
}

TEST_F(ProgramDownloadTest, EndFailureIsInFlashStatus) {
  this->prepare_();
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_OK);
  this->ota_.backend().end_ret = ota::OTA_RESPONSE_ERROR_UPDATE_END;
  EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_OK);
  this->commit_loop_();
  EXPECT_EQ(this->ota_.backend().aborts, 1);
  EXPECT_EQ(this->status_(), Ota::CONTROL_STOP);
  EXPECT_EQ(this->crc_(), 0u);
  EXPECT_EQ(this->response_(), uint32_t(ota::OTA_RESPONSE_ERROR_UPDATE_END));
}

TEST_F(ProgramDownloadTest, InvalidControlValues) {
  EXPECT_EQ(this->control_(2), OdResult::OD_RESULT_INVALID_VALUE);
  EXPECT_EQ(this->control_(0x80), OdResult::OD_RESULT_INVALID_VALUE);
  EXPECT_EQ(this->status_(), Ota::CONTROL_START);
}

TEST_F(ProgramDownloadTest, ControlRefusedWhileFinishing) {
  this->prepare_();
  EXPECT_EQ(this->chunks_(this->image_, 4), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->control_(Ota::CONTROL_START), OdResult::OD_RESULT_OK);
  EXPECT_EQ(this->control_(Ota::CONTROL_STOP), OdResult::OD_RESULT_NO_DATA);
  EXPECT_EQ(this->control_(Ota::CONTROL_CLEAR), OdResult::OD_RESULT_NO_DATA);
  EXPECT_EQ(this->ota_.backend().aborts, 0);
}

}  // namespace esphome::canopen::testing
