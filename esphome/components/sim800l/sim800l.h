#pragma once

#include <utility>

#include "esphome/core/defines.h"
#include "esphome/core/component.h"
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#include "esphome/core/line_reader.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/automation.h"

namespace esphome::sim800l {

const uint16_t SIM800L_READ_BUFFER_LENGTH = 1024;
// Total text of a USSD reply; the network sends far less, so more means the closing quote was lost
static constexpr uint16_t SIM800L_MAX_USSD_LENGTH = 1024;

enum State {
  STATE_IDLE = 0,
  STATE_INIT,
  STATE_SETUP_CMGF,
  STATE_SETUP_CLIP,
  STATE_CREG,
  STATE_CREG_WAIT,
  STATE_CSQ,
  STATE_CSQ_RESPONSE,
  STATE_SENDING_SMS_1,
  STATE_SENDING_SMS_2,
  STATE_SENDING_SMS_3,
  STATE_CHECK_SMS,
  STATE_PARSE_SMS_RESPONSE,
  STATE_RECEIVE_SMS,
  STATE_RECEIVED_SMS,
  STATE_DISABLE_ECHO,
  STATE_DIALING1,
  STATE_DIALING2,
  STATE_PARSE_CLIP,
  STATE_ATA_SENT,
  STATE_CHECK_CALL,
  STATE_SETUP_USSD,
  STATE_SEND_USSD1,
  STATE_SEND_USSD2,
  STATE_CHECK_USSD,
  STATE_RECEIVED_USSD,
  STATE_SETUP_DDET,
  STATE_DDET_SENT,
  STATE_RECEIVE_USSD_TEXT
};

class Sim800LComponent final : public uart::UARTDevice, public PollingComponent {
#ifdef USE_BINARY_SENSOR
  SUB_BINARY_SENSOR(registered)
#endif
#ifdef USE_SENSOR
  SUB_SENSORS((rssi, "Rssi"))
#endif

 public:
  /// Retrieve the latest sensor values. This operation takes approximately 16ms.
  void update() override;
  void loop() override;
  void dump_config() override;
  template<typename F> void add_on_sms_received_callback(F &&callback) {
    this->sms_received_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_incoming_call_callback(F &&callback) {
    this->incoming_call_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_call_connected_callback(F &&callback) {
    this->call_connected_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_call_disconnected_callback(F &&callback) {
    this->call_disconnected_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_ussd_received_callback(F &&callback) {
    this->ussd_received_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_dtmf_received_callback(F &&callback) {
    // DTMF detection is only enabled on the module when someone listens for it
    this->dtmf_enabled_ = true;
    this->dtmf_received_callback_.add(std::forward<F>(callback));
  }
  void send_sms(const std::string &recipient, const std::string &message);
  void send_ussd(const std::string &ussd_code);
  void dial(const std::string &recipient);
  void connect();
  void disconnect();

 protected:
  void send_cmd_(const std::string &message);
  void parse_cmd_(std::string message);
  void set_registered_(bool registered);
  /// Warn about and drop a USSD reply whose text is still being received.
  void drop_ussd_reply_(const LogString *reason);
  void drop_notice_blank_line_();

  std::string sender_;
  // Text of the SMS being read, or of a USSD reply until its closing quote
  std::string message_;
  LineReader<SIM800L_READ_BUFFER_LENGTH> line_reader_;
  uint8_t parse_index_{0};
  uint8_t watch_dog_{0};
  bool expect_ack_{false};
  sim800l::State state_{STATE_IDLE};
  bool registered_{false};

  std::string recipient_;
  std::string outgoing_message_;
  std::string ussd_;
  bool send_pending_{false};
  bool dial_pending_{false};
  bool connect_pending_{false};
  bool disconnect_pending_{false};
  bool send_ussd_pending_{false};
  bool dtmf_enabled_{false};
  bool dtmf_ready_{false};
  uint8_t call_state_{6};

  CallbackManager<void(const std::string &, const std::string &)> sms_received_callback_;
  CallbackManager<void(const std::string &)> incoming_call_callback_;
  CallbackManager<void()> call_connected_callback_;
  CallbackManager<void()> call_disconnected_callback_;
  CallbackManager<void(const std::string &)> ussd_received_callback_;
  CallbackManager<void(const std::string &)> dtmf_received_callback_;
};

}  // namespace esphome::sim800l
