#ifdef USE_HOST
#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_pb2.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/media_player/media_player.h"
#include "esphome/components/microphone/microphone_source.h"
#include "esphome/components/socket/socket.h"
#include "esphome/core/application.h"
#include "esphome/core/automation.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

// The ring buffer and the audio source that reads it only exist for the ESP32. Compile them in this
// translation unit against the FreeRTOS double; everything else stays as the host build has it.
#define USE_ESP32
#ifdef VOICE_ASSISTANT_TEST_COMPILES_RING_BUFFER
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise production code with the host FreeRTOS double.
#include "esphome/components/ring_buffer/ring_buffer.cpp"
#endif
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise production code with the host FreeRTOS double.
#include "esphome/components/audio/audio_transfer_buffer.cpp"
#undef USE_ESP32
// voice_assistant.cpp, which the build does not compile by itself; see __init__.py
#include "esphome/components/voice_assistant/voice_assistant.cpp.inc"

// microphone_source.cpp needs esp-audio-libs, which only builds for the ESP32. These pass the audio through.
namespace esphome::microphone {

void MicrophoneSource::start() {
  this->enabled_ = true;
  this->mic_->start();
}
void MicrophoneSource::stop() {
  this->enabled_ = false;
  this->mic_->stop();
}
void MicrophoneSource::process_audio_(std::span<const uint8_t> data, const audio::AudioStreamInfo &source_info,
                                      std::vector<uint8_t> &filtered_data) {
  filtered_data.assign(data.begin(), data.end());
}

}  // namespace esphome::microphone

namespace esphome::voice_assistant::testing {

using api::APIConnection;
using media_player::MediaPlayerState;

class FakeMicrophone : public microphone::Microphone {
 public:
  void start() override { this->state_ = microphone::STATE_RUNNING; }
  void stop() override { this->state_ = microphone::STATE_STOPPED; }
  /// Deliver 32 ms of 16 kHz mono audio.
  void capture() {
    std::vector<uint8_t> samples(1024, 1);
    this->publish_audio_(samples, audio::AudioStreamInfo(16, 1, 16000));
  }
};

/// Records the URLs it is asked to play; the test decides when it reports a state.
class FakePlayer : public media_player::MediaPlayer {
 public:
  media_player::MediaPlayerTraits get_traits() override { return {}; }
  void report(MediaPlayerState state) {
    this->state = state;
    this->publish_state();
  }
  std::vector<std::string> urls;

 protected:
  void control(const media_player::MediaPlayerCall &call) override {
    if (call.get_media_url().has_value())
      this->urls.push_back(*call.get_media_url());
  }
};

class CountAction : public Action<> {
 public:
  explicit CountAction(int *count) : count_(count) {}

 protected:
  void play() override { (*this->count_)++; }
  int *count_;
};

/// The device: one voice assistant with a microphone and a media player. It lives as long as the test
/// binary, because the voice assistant registers itself as the global one and every API connection asks
/// that one whether it is its client when the connection goes away.
struct Device {
  Device() {
    this->voice_assistant.set_microphone_source(&this->microphone_source);
    this->voice_assistant.set_media_player(&this->player);
    this->voice_assistant.set_conversation_timeout(300000);
    this->voice_assistant.setup();
    this->on_end.add_action(&this->count_end);
    this->on_client_disconnected.add_action(&this->count_client_disconnected);
  }
  FakeMicrophone microphone;
  microphone::MicrophoneSource microphone_source{&this->microphone, 16, 1, false};
  FakePlayer player;
  VoiceAssistant voice_assistant;
  int ends{0};
  int client_disconnects{0};
  Automation<> on_end{this->voice_assistant.get_end_trigger()};
  CountAction count_end{&this->ends};
  Automation<> on_client_disconnected{this->voice_assistant.get_client_disconnected_trigger()};
  CountAction count_client_disconnected{&this->client_disconnects};
};
static Device device;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

/// One message as a program on the other end of the connection reads it.
struct Frame {
  uint16_t type;
  std::vector<uint8_t> payload;
};

/// An API client: the device's end of the connection, and the socket of the program on the other end.
struct Client {
  ~Client() {
    this->conn.reset();
    if (this->fd >= 0)
      ::close(this->fd);
  }
  void announce(const char *url, bool start_conversation = false) const {
    api::VoiceAssistantAnnounceRequest msg;
    msg.media_id = StringRef(url);
    msg.start_conversation = start_conversation;
    this->conn->on_voice_assistant_announce_request(msg);
  }
  void event(api::enums::VoiceAssistantEvent type, const char *name = nullptr, const char *value = nullptr) const {
    api::VoiceAssistantEventResponse msg;
    msg.event_type = type;
    if (name != nullptr) {
      msg.data.emplace_back();
      msg.data.back().name = StringRef(name);
      msg.data.back().value = StringRef(value);
    }
    this->conn->on_voice_assistant_event_response(msg);
  }
  /// The messages the device has sent to this client since the last call, read off the socket. Each
  /// plaintext frame is a zero byte, the payload size and the message type; all fit in one or two bytes here.
  std::vector<Frame> received() {
    pollfd pfd{this->fd, POLLIN, 0};
    while (::poll(&pfd, 1, 20) > 0) {
      uint8_t buf[4096];
      ssize_t n = ::recv(this->fd, buf, sizeof(buf), MSG_DONTWAIT);
      if (n <= 0)
        break;
      this->unread_.insert(this->unread_.end(), buf, buf + n);
    }
    std::vector<Frame> frames;
    size_t pos = 0;
    auto varint = [&]() {
      uint32_t value = 0;
      for (int shift = 0; pos < this->unread_.size(); shift += 7) {
        uint8_t byte = this->unread_[pos++];
        value |= static_cast<uint32_t>(byte & 0x7F) << shift;
        if ((byte & 0x80) == 0)
          break;
      }
      return value;
    };
    while (pos < this->unread_.size()) {
      EXPECT_EQ(this->unread_[pos++], 0);
      uint32_t size = varint();
      uint16_t type = varint();
      EXPECT_LE(pos + size, this->unread_.size());
      frames.push_back({type, {this->unread_.begin() + pos, this->unread_.begin() + pos + size}});
      pos += size;
    }
    this->unread_.clear();
    return frames;
  }
  /// Whether the next message is a request to start a run that carries this text, a conversation ID here.
  bool is_asked_to_start_with(const std::string &text) {
    auto frames = this->received();
    if (frames.empty() || frames[0].type != api::VoiceAssistantRequest::MESSAGE_TYPE)
      return false;
    const std::string payload(frames[0].payload.begin(), frames[0].payload.end());
    return payload.find(text) != std::string::npos;
  }
  std::vector<uint16_t> received_types() {
    std::vector<uint16_t> types;
    for (const auto &frame : this->received())
      types.push_back(frame.type);
    return types;
  }

  std::unique_ptr<APIConnection> conn;
  int fd{-1};

 protected:
  std::vector<uint8_t> unread_;
};

static constexpr uint16_t REQUEST = api::VoiceAssistantRequest::MESSAGE_TYPE;
static constexpr uint16_t AUDIO = api::VoiceAssistantAudio::MESSAGE_TYPE;
static constexpr uint16_t ANNOUNCE_FINISHED = api::VoiceAssistantAnnounceFinished::MESSAGE_TYPE;
/// VoiceAssistantAnnounceFinished with success set: field 1, varint, true.
static const std::vector<uint8_t> SUCCESS{0x08, 0x01};
/// The same message with nothing set: the announcement was refused.
static const std::vector<uint8_t> REFUSED{};

class AnnounceFromAnyClient : public ::testing::Test {
 protected:
  void SetUp() override {
    this->connect_(this->home_);
    this->connect_(this->guest_);
    this->connect_(this->other_);
    device.player.urls.clear();
    device.ends = 0;
    device.client_disconnects = 0;
  }
  /// Takes the device back to idle with nobody subscribed, as the next test expects to find it.
  void TearDown() override {
    this->home_.conn.reset();
    this->guest_.conn.reset();
    this->other_.conn.reset();
    device.player.report(MediaPlayerState::MEDIA_PLAYER_STATE_IDLE);
    this->run_loop_();
    EXPECT_FALSE(device.voice_assistant.is_running());
    EXPECT_EQ(device.voice_assistant.get_subscriber(), nullptr);
    api::global_api_server = nullptr;
  }

  // void so the setup checks can ASSERT: a failed connect would otherwise block in accept()
  void connect_(Client &client) {
    // Loopback TCP, as the frame helper sets TCP options on its socket
    int listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(listen_fd, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    ASSERT_EQ(::bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), len), 0);
    ASSERT_EQ(::listen(listen_fd, 1), 0);
    ASSERT_EQ(::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&addr), &len), 0);
    client.fd = ::socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(client.fd, 0);
    ASSERT_EQ(::connect(client.fd, reinterpret_cast<sockaddr *>(&addr), len), 0);
    int device_fd = ::accept(listen_fd, nullptr, nullptr);
    ASSERT_GE(device_fd, 0);
    ::close(listen_fd);
    client.conn = std::make_unique<APIConnection>(std::make_unique<socket::Socket>(device_fd), &this->server_);
    client.conn->start();
  }
  /// Runs the voice assistant's loop enough times to settle, and what it deferred.
  void run_loop_() {
    for (int i = 0; i < 8; i++) {
      device.voice_assistant.loop();
      App.scheduler.call(millis());
    }
  }
  void subscribe_home_() {
    api::SubscribeVoiceAssistantRequest msg;
    msg.subscribe = true;
    msg.flags = api::enums::VOICE_ASSISTANT_SUBSCRIBE_API_AUDIO;
    this->home_.conn->on_subscribe_voice_assistant_request(msg);
    ASSERT_EQ(device.voice_assistant.get_api_connection(), this->home_.conn.get());
  }
  /// The media player plays what it was given, from start to end.
  void play_() {
    device.player.report(MediaPlayerState::MEDIA_PLAYER_STATE_ANNOUNCING);
    this->run_loop_();
    device.player.report(MediaPlayerState::MEDIA_PLAYER_STATE_IDLE);
    this->run_loop_();
  }
  /// The guest announces and starts a conversation; returns with the microphone streaming to it.
  void guest_starts_a_conversation_() {
    this->subscribe_home_();
    this->guest_.announce("http://guest/question.flac", true);
    this->play_();
    auto frames = this->guest_.received();
    ASSERT_EQ(frames.size(), 2u);
    ASSERT_EQ(frames[0].type, ANNOUNCE_FINISHED);
    ASSERT_EQ(frames[1].type, REQUEST);
    this->start_request_ = frames[1].payload;
    api::VoiceAssistantResponse response;
    this->guest_.conn->on_voice_assistant_response(response);
    this->guest_.event(api::enums::VOICE_ASSISTANT_RUN_START);
    this->guest_.event(api::enums::VOICE_ASSISTANT_STT_START);
    this->run_loop_();
    ASSERT_TRUE(device.microphone.is_running());
  }

  /// The request that started the guest's run, as it arrived.
  std::vector<uint8_t> start_request_;
  api::APIServer server_;
  Client home_;   // subscribed, as Home Assistant is
  Client guest_;  // not subscribed
  Client other_;  // not subscribed either
};

TEST_F(AnnounceFromAnyClient, AClientThatIsNotSubscribedAnnounces) {
  this->subscribe_home_();
  this->guest_.announce("http://guest/hello.flac");
  EXPECT_EQ(device.player.urls, (std::vector<std::string>{"http://guest/hello.flac"}));
  // The guest stands in for the subscribed client, which stays subscribed
  EXPECT_EQ(device.voice_assistant.get_api_connection(), this->guest_.conn.get());
  EXPECT_EQ(device.voice_assistant.get_subscriber(), this->home_.conn.get());

  this->play_();
  auto frames = this->guest_.received();
  ASSERT_EQ(frames.size(), 1u);
  EXPECT_EQ(frames[0].type, ANNOUNCE_FINISHED);
  EXPECT_EQ(frames[0].payload, SUCCESS);
  // Idle again: the subscribed client is back, and was told nothing
  EXPECT_FALSE(device.voice_assistant.is_running());
  EXPECT_EQ(device.voice_assistant.get_api_connection(), this->home_.conn.get());
  EXPECT_TRUE(this->home_.received().empty());
}

TEST_F(AnnounceFromAnyClient, TheConversationItStartsIsItsOwn) {
  this->guest_starts_a_conversation_();
  device.microphone.capture();
  this->run_loop_();
  auto types = this->guest_.received_types();
  ASSERT_FALSE(types.empty());
  for (uint16_t type : types)
    EXPECT_EQ(type, AUDIO);

  this->guest_.event(api::enums::VOICE_ASSISTANT_RUN_END);
  this->run_loop_();
  EXPECT_FALSE(device.microphone.is_running());
  EXPECT_FALSE(device.voice_assistant.is_running());
  EXPECT_EQ(device.voice_assistant.get_api_connection(), this->home_.conn.get());
  EXPECT_TRUE(this->home_.received().empty());
}

TEST_F(AnnounceFromAnyClient, RefusedWhileTheDeviceIsBusy) {
  this->subscribe_home_();
  this->guest_.announce("http://guest/hello.flac");
  this->other_.announce("http://other/hello.flac");
  // The subscribed client cannot announce during the loan either
  this->home_.announce("http://home/hello.flac");
  EXPECT_EQ(device.player.urls, (std::vector<std::string>{"http://guest/hello.flac"}));
  EXPECT_EQ(device.voice_assistant.get_api_connection(), this->guest_.conn.get());
  // Nor the guest a second time
  this->guest_.announce("http://guest/again.flac");
  EXPECT_EQ(device.player.urls, (std::vector<std::string>{"http://guest/hello.flac"}));
  for (Client *refused : {&this->other_, &this->home_, &this->guest_}) {
    auto frames = refused->received();
    ASSERT_EQ(frames.size(), 1u);
    EXPECT_EQ(frames[0].type, ANNOUNCE_FINISHED);
    EXPECT_EQ(frames[0].payload, REFUSED);
  }
}

TEST_F(AnnounceFromAnyClient, RefusedWhenNobodyIsSubscribed) {
  this->guest_.announce("http://guest/hello.flac");
  EXPECT_TRUE(device.player.urls.empty());
  EXPECT_EQ(device.voice_assistant.get_api_connection(), nullptr);
  auto frames = this->guest_.received();
  ASSERT_EQ(frames.size(), 1u);
  EXPECT_EQ(frames[0].type, ANNOUNCE_FINISHED);
  EXPECT_EQ(frames[0].payload, REFUSED);
}

TEST_F(AnnounceFromAnyClient, TheSubscribedClientAnnouncesAsBefore) {
  this->subscribe_home_();
  this->home_.announce("http://home/hello.flac");
  EXPECT_EQ(device.player.urls, (std::vector<std::string>{"http://home/hello.flac"}));
  EXPECT_EQ(device.voice_assistant.get_api_connection(), this->home_.conn.get());
  this->play_();
  auto frames = this->home_.received();
  ASSERT_EQ(frames.size(), 1u);
  EXPECT_EQ(frames[0].type, ANNOUNCE_FINISHED);
  EXPECT_EQ(frames[0].payload, SUCCESS);
}

TEST_F(AnnounceFromAnyClient, OnEndFiresWhenTheGuestLeavesMidRun) {
  this->guest_starts_a_conversation_();
  // The speaker has finished; the run itself has not been ended
  this->guest_.event(api::enums::VOICE_ASSISTANT_STT_VAD_END);
  this->run_loop_();
  ASSERT_TRUE(device.voice_assistant.is_running());
  int ends = device.ends;

  this->guest_.conn.reset();
  this->run_loop_();
  EXPECT_EQ(device.ends, ends + 1);
  EXPECT_FALSE(device.voice_assistant.is_running());
  EXPECT_FALSE(device.microphone.is_running());
  EXPECT_EQ(device.voice_assistant.get_api_connection(), this->home_.conn.get());
  EXPECT_EQ(device.client_disconnects, 0);
  EXPECT_EQ(this->home_.received_types(), std::vector<uint16_t>{});
}

TEST_F(AnnounceFromAnyClient, ARunThatIsEndedFiresOnEndOnce) {
  this->guest_starts_a_conversation_();
  int ends = device.ends;
  this->guest_.event(api::enums::VOICE_ASSISTANT_RUN_END);
  this->run_loop_();
  EXPECT_EQ(device.ends, ends + 1);
}

TEST_F(AnnounceFromAnyClient, OnEndDoesNotWaitForARunEndThatCannotArrive) {
  this->guest_starts_a_conversation_();
  int ends = device.ends;
  // Stopped on the device: it is idle, and the subscribed client back, before the guest can send RUN_END
  device.voice_assistant.request_stop();
  this->run_loop_();
  EXPECT_FALSE(device.voice_assistant.is_running());
  EXPECT_EQ(device.voice_assistant.get_api_connection(), this->home_.conn.get());
  EXPECT_EQ(device.ends, ends + 1);
}

TEST_F(AnnounceFromAnyClient, AnAnnouncementItsClientLeftDoesNotEndOnTheSubscribedClient) {
  this->subscribe_home_();
  // Playback gets 10 ms to start; after that the announcement counts as finished
  device.voice_assistant.set_tts_playback_start_timeout(10);
  this->guest_.announce("http://guest/question.flac", true);
  device.voice_assistant.set_tts_playback_start_timeout(15000);
  this->guest_.conn.reset();
  this->run_loop_();
  ASSERT_EQ(device.voice_assistant.get_api_connection(), this->home_.conn.get());
  delay(20);
  this->run_loop_();
  EXPECT_FALSE(device.voice_assistant.is_running());
  EXPECT_FALSE(device.microphone.is_running());
  EXPECT_EQ(this->home_.received_types(), std::vector<uint16_t>{});
}

TEST_F(AnnounceFromAnyClient, AFollowUpItsClientAskedForIsForgotten) {
  this->subscribe_home_();
  this->guest_.announce("http://guest/question.flac", true);
  this->guest_.conn.reset();
  this->run_loop_();

  // The subscribed client's next run is a wake word run, not the follow-up of a conversation
  device.voice_assistant.set_use_wake_word(true);
  device.voice_assistant.request_start(false, true);
  this->run_loop_();
  device.voice_assistant.set_use_wake_word(false);
  auto frames = this->home_.received();
  ASSERT_EQ(frames.size(), 1u);
  EXPECT_EQ(frames[0].type, REQUEST);
  // start, and the flags for silence detection and wake word
  EXPECT_EQ(frames[0].payload, (std::vector<uint8_t>{0x08, 0x01, 0x18, 0x03}));
  this->home_.event(api::enums::VOICE_ASSISTANT_RUN_END);
  this->run_loop_();
}

TEST_F(AnnounceFromAnyClient, NobodyCanSubscribeUntilTheLoanIsOver) {
  this->subscribe_home_();
  this->guest_.announce("http://guest/hello.flac");
  api::SubscribeVoiceAssistantRequest subscribe;
  subscribe.subscribe = true;
  this->other_.conn->on_subscribe_voice_assistant_request(subscribe);
  EXPECT_EQ(device.voice_assistant.get_api_connection(), this->guest_.conn.get());
  EXPECT_EQ(device.voice_assistant.get_subscriber(), this->home_.conn.get());
  // Nor in the moment between the guest leaving and the device going idle
  this->guest_.conn.reset();
  this->other_.conn->on_subscribe_voice_assistant_request(subscribe);
  EXPECT_EQ(device.voice_assistant.get_subscriber(), this->home_.conn.get());
  this->run_loop_();
  EXPECT_EQ(device.voice_assistant.get_api_connection(), this->home_.conn.get());
}

TEST_F(AnnounceFromAnyClient, TheSubscribedClientKeepsItsConversation) {
  this->subscribe_home_();
  this->home_.event(api::enums::VOICE_ASSISTANT_INTENT_END, "conversation_id", "conversation-of-home");

  this->guest_.announce("http://guest/question.flac", true);
  this->play_();
  auto frames = this->guest_.received();
  ASSERT_EQ(frames.size(), 2u);
  ASSERT_EQ(frames[1].type, REQUEST);
  const std::string request(frames[1].payload.begin(), frames[1].payload.end());
  EXPECT_EQ(request.find("conversation-of-home"), std::string::npos);
  this->guest_.event(api::enums::VOICE_ASSISTANT_RUN_START);
  this->guest_.event(api::enums::VOICE_ASSISTANT_INTENT_END, "conversation_id", "conversation-of-guest");
  this->guest_.event(api::enums::VOICE_ASSISTANT_RUN_END);
  this->run_loop_();
  ASSERT_FALSE(device.voice_assistant.is_running());

  device.voice_assistant.request_start(false, true);
  this->run_loop_();
  EXPECT_TRUE(this->home_.is_asked_to_start_with("conversation-of-home"));
  this->home_.event(api::enums::VOICE_ASSISTANT_RUN_END);
  this->run_loop_();
  device.voice_assistant.reset_conversation_id();
}

TEST_F(AnnounceFromAnyClient, TheSubscribedClientLeavingEndsTheLoan) {
  this->subscribe_home_();
  this->guest_.announce("http://guest/hello.flac");
  this->home_.conn.reset();
  EXPECT_EQ(device.client_disconnects, 1);
  EXPECT_EQ(device.voice_assistant.get_subscriber(), nullptr);
  EXPECT_EQ(device.voice_assistant.get_api_connection(), nullptr);
  // The guest is told that its announcement did not finish
  auto frames = this->guest_.received();
  ASSERT_EQ(frames.size(), 1u);
  EXPECT_EQ(frames[0].type, ANNOUNCE_FINISHED);
  EXPECT_EQ(frames[0].payload, REFUSED);
  this->run_loop_();
  EXPECT_FALSE(device.voice_assistant.is_running());
}

TEST_F(AnnounceFromAnyClient, TheSubscribedClientLeavingStopsTheGuestsConversation) {
  this->guest_starts_a_conversation_();
  this->home_.conn.reset();
  this->run_loop_();
  // A request without start: the run is stopped
  auto frames = this->guest_.received();
  ASSERT_FALSE(frames.empty());
  EXPECT_EQ(frames.back().type, REQUEST);
  EXPECT_NE(frames.back().payload, this->start_request_);
  EXPECT_FALSE(device.voice_assistant.is_running());
  EXPECT_FALSE(device.microphone.is_running());
}

TEST_F(AnnounceFromAnyClient, TheSubscribedClientsTimersAreKeptDuringALoan) {
  this->subscribe_home_();
  this->guest_.announce("http://guest/hello.flac");
  size_t timers = device.voice_assistant.get_timers().size();
  api::VoiceAssistantTimerEventResponse timer;
  timer.event_type = api::enums::VOICE_ASSISTANT_TIMER_STARTED;
  timer.timer_id = StringRef("announce-from-any-client");
  timer.total_seconds = 60;
  timer.seconds_left = 60;
  timer.is_active = true;
  // Not from the guest, which only borrows the device
  this->guest_.conn->on_voice_assistant_timer_event_response(timer);
  EXPECT_EQ(device.voice_assistant.get_timers().size(), timers);
  this->home_.conn->on_voice_assistant_timer_event_response(timer);
  EXPECT_EQ(device.voice_assistant.get_timers().size(), timers + 1);
}

}  // namespace esphome::voice_assistant::testing
#endif  // USE_HOST
