#include "esphome/core/defines.h"

// The UART read path is compiled only where USE_IMPROV_SERIAL_UART is set (host in defines.h)
#ifdef USE_IMPROV_SERIAL_UART

#include <gtest/gtest.h>

#include <cstdint>
#include <deque>
#include <initializer_list>
#include <string>
#include <vector>

#include <improv.h>

#include "esphome/components/improv_serial/improv_serial_component.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"

namespace esphome::improv_serial::testing {

namespace {

class FakeUART : public uart::UARTComponent {
 public:
  std::deque<uint8_t> rx;
  std::vector<uint8_t> tx;

  void write_array(const uint8_t *data, size_t len) override { this->tx.insert(this->tx.end(), data, data + len); }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->rx.size() < len)
      return false;
    for (size_t i = 0; i < len; i++) {
      data[i] = this->rx.front();
      this->rx.pop_front();
    }
    return true;
  }
  bool peek_byte(uint8_t *data) override {
    if (this->rx.empty())
      return false;
    *data = this->rx.front();
    return true;
  }
  size_t available() override { return this->rx.size(); }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  void check_logger_conflict() override {}
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif
};

using Bytes = std::vector<uint8_t>;

Bytes frame(improv::ImprovSerialType type, std::initializer_list<uint8_t> payload) {
  Bytes out = {'I', 'M', 'P', 'R', 'O', 'V', improv::IMPROV_SERIAL_VERSION, type, static_cast<uint8_t>(payload.size())};
  out.insert(out.end(), payload);
  out.push_back(sum_bytes(out.data(), out.size()));
  return out;
}

Bytes join(std::initializer_list<Bytes> parts) {
  Bytes out;
  for (const auto &part : parts)
    out.insert(out.end(), part.begin(), part.end());
  return out;
}

// GET_CURRENT_STATE with no data; without Wi-Fi it is answered with STATE_STOPPED
const Bytes REQUEST = frame(improv::TYPE_RPC, {improv::GET_CURRENT_STATE, 0});
const Bytes ANSWER = join({frame(improv::TYPE_CURRENT_STATE, {improv::STATE_STOPPED}), {'\n'}});
// A stale partial frame ("IMPRO"); the request that follows it is lost unless it was dropped first
const Bytes PARTIAL(REQUEST.begin(), REQUEST.begin() + 5);
const Bytes MIDDLE(REQUEST.begin() + 5, REQUEST.begin() + 8);
const Bytes END(REQUEST.begin() + 8, REQUEST.end());
const Bytes REST = join({MIDDLE, END});

/// One loop() pass: the loop start time and the bytes waiting in the UART.
struct Pass {
  uint32_t now;
  Bytes rx;
};

struct RxCase {
  std::string name;
  std::vector<Pass> passes;
  size_t answers;
};

constexpr uint32_t WRAP = 0xFFFFFFF0;
constexpr uint32_t PAST_TIMEOUT = IMPROV_SERIAL_TIMEOUT + 1;

const std::vector<RxCase> CASES = {
    {"StalePartialFromTimeZeroTimesOut", {{0, PARTIAL}, {PAST_TIMEOUT, {}}, {PAST_TIMEOUT + 16, REQUEST}}, 1},
    {"StalePartialTimesOut", {{1000, PARTIAL}, {1000 + PAST_TIMEOUT, {}}, {1000 + PAST_TIMEOUT + 16, REQUEST}}, 1},
    {"StalePartialTimesOutAcrossWrap",
     {{WRAP, PARTIAL}, {WRAP + PAST_TIMEOUT, {}}, {WRAP + PAST_TIMEOUT + 16, REQUEST}},
     1},
    {"StalePartialTimesOutInRequestPass", {{0, PARTIAL}, {PAST_TIMEOUT, REQUEST}}, 1},
    {"PartialFromTimeZeroContinuedInTime", {{0, PARTIAL}, {IMPROV_SERIAL_TIMEOUT, REST}}, 1},
    {"PartialContinuedInTime", {{1000, PARTIAL}, {1050, {}}, {1000 + IMPROV_SERIAL_TIMEOUT, REST}}, 1},
    {"PartialContinuedAcrossWrap", {{WRAP, PARTIAL}, {WRAP + IMPROV_SERIAL_TIMEOUT, REST}}, 1},
    // Each gap is within the timeout but the whole frame is not: every byte restarts it
    {"PartialRefreshedByLaterBytes",
     {{1000, PARTIAL}, {1000 + IMPROV_SERIAL_TIMEOUT, MIDDLE}, {1000 + 2 * IMPROV_SERIAL_TIMEOUT, END}},
     1},
    {"PartialRefreshedAcrossWrap",
     {{WRAP, PARTIAL}, {WRAP + IMPROV_SERIAL_TIMEOUT, MIDDLE}, {WRAP + 2 * IMPROV_SERIAL_TIMEOUT, END}},
     1},
    {"PartialContinuedTooLateIsDropped", {{1000, PARTIAL}, {1000 + PAST_TIMEOUT, REST}}, 0},
    {"BackToBackRequestsInOnePass", {{1000, join({REQUEST, REQUEST})}}, 2},
    {"StrayBytesBeforeRequest", {{1000, join({{0x00, '\n', 'x', 0xFF}, REQUEST})}}, 1},
    {"StrayBytesBetweenRequests", {{1000, join({REQUEST, {'\r', '\n'}, REQUEST})}}, 2},
};

class ImprovSerialRxTest : public ::testing::TestWithParam<RxCase> {};

}  // namespace

TEST_P(ImprovSerialRxTest, AnswersRequests) {
  FakeUART uart;
  ImprovSerialComponent component;
  component.set_uart(&uart);

  for (const auto &pass : GetParam().passes) {
    uart.rx.insert(uart.rx.end(), pass.rx.begin(), pass.rx.end());
    LoopBlockingGuard guard{nullptr, nullptr, pass.now};
    component.loop();
    EXPECT_TRUE(uart.rx.empty()) << "pass at " << pass.now << " left bytes unread";
  }

  Bytes expected;
  for (size_t i = 0; i < GetParam().answers; i++)
    expected.insert(expected.end(), ANSWER.begin(), ANSWER.end());
  EXPECT_EQ(uart.tx, expected);
}

INSTANTIATE_TEST_SUITE_P(Cases, ImprovSerialRxTest, ::testing::ValuesIn(CASES),
                         [](const ::testing::TestParamInfo<RxCase> &info) { return info.param.name; });

}  // namespace esphome::improv_serial::testing

#endif  // USE_IMPROV_SERIAL_UART
