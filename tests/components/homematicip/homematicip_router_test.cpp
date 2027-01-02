#ifdef USE_HOST
#include "fake_device.h"

#include "esphome/components/homematicip/switch/homematicip_switch.h"

namespace esphome::homematicip::testing {

/// A plug that passes on messages between the access point and other devices, as recorded.
struct FakePlug : public FakeSwitch {
  explicit FakePlug(Radio &radio) : FakeSwitch(radio) {
    this->type = BOSCH_SMART_PLUG;
    this->state_channel = 2;
  }
  void receive(const Bytes &packet, uint32_t now) override {
    RoutedFrame frame(packet);
    if (this->is_unplugged || (this->is_deaf && this->has_message_for_device() && frame.source() == this->access_point))
      return;
    if (!this->messages.empty() && this->messages.front().tries > 0 && frame.destination() == this->address &&
        frame.source() == this->messages.front().destination && this->is_acknowledged_by(frame)) {
      this->messages.pop_front();
      if (frame.is_acknowledgement())
        return;
    }
    if (!this->paired || !frame.is_to_router())
      return FakeSwitch::receive(packet, now);
    if ((frame.destination() != this->address && frame.destination() != 0xE00002) || !frame.decrypt(this->network_key))
      return;
    this->from_access_point += frame.source() == this->access_point;
    if (this->memory[{0, 10, 1}] != 1 || !this->knows_counter)
      return;
    if (frame.destination() != this->address)
      now += this->address % 7 * 20;  // Or several plugs would send at the same time
    this->radio.waiting.emplace_back(now + 10, to_packet(Frame::acknowledgement(frame)));
    uint32_t &last_counter = this->router_counters[frame.source()];
    if (frame.counter() <= last_counter)
      return;
    last_counter = frame.counter();
    const uint32_t destination = frame.final_destination();
    const bool is_unknown = destination != this->access_point && std::exchange(this->is_searching, false);
    const Bytes payload(frame.payload().begin(), frame.payload().end());
    const RoutedFrame forwarded(this->address, destination, frame.source(), frame.content(), payload, this->counter++,
                                this->network_key);
    this->messages.push_back({destination, to_packet(forwarded), now + (is_unknown ? 2500 : 50)});
  }
  // Also with a question for its counter, as recorded with the lamp
  bool is_acknowledged_by(RoutedFrame frame) const {
    return frame.is_acknowledgement() || frame.acknowledges() ||
           (!frame.is_to_router() && frame.decrypt(this->network_key) && frame.content() == Content::CONTENT_COUNTER &&
            frame.payload()[1] == 3);
  }
  void act(uint32_t now) override {
    FakeSwitch::act(now);
    if (this->is_unplugged || this->messages.empty() || now < this->messages.front().at)
      return;
    Message &message = this->messages.front();
    if (message.tries++ == 4) {
      this->messages.pop_front();
      return;
    }
    const bool is_for_device = message.destination != this->access_point;
    if (!is_for_device)
      this->last_forwarded = message.packet;
    if (!is_for_device || !this->reaches_no_device)
      this->radio.waiting.emplace_back(now, message.packet);
    // After the last try, it asks other routers for the device
    message.at = now + (is_for_device && message.tries == 4 ? 2800 : 150 + this->radio.random() % 50);
  }

  bool has_message_for_device() const {
    return !this->messages.empty() && this->messages.front().destination != this->access_point;
  }

  struct Message {
    uint32_t destination;
    Bytes packet;
    uint32_t at;
    int tries{0};
  };
  std::deque<Message> messages;
  Bytes last_forwarded;
  bool is_unplugged{false};
  bool reaches_no_device{false};
  bool is_searching{false};  // It does not know the device yet
  bool is_deaf{false};       // While it has something for a device. Not recorded, but not ruled out either.
  int from_access_point{0};
};

/// A shutter that moves until it gets a stop.
struct FakeMotor : public FakeDevice {
  explicit FakeMotor(Radio &radio) : FakeDevice(radio, 354) {}
  Bytes status() override { return {0x01, 0x80, 4, 8, uint8_t(this->is_moving ? 0x40 : 0)}; }
  Bytes command(const Bytes &command) override {
    this->is_moving = command[0] != COMMAND_STOP;
    if (!this->is_moving)
      this->stopped_at = this->radio.now;
    return this->status();
  }
  uint32_t stopped_at{0};
  bool is_moving{false};
};

/// It sleeps, so it only hears what follows its own messages.
struct FakeSleepingContact : public FakeDevice {
  explicit FakeSleepingContact(Radio &radio) : FakeDevice(radio, 257) {}
  Bytes status() override { return {0, 0x80, 2, 1, uint8_t(this->is_open ? 200 : 0)}; }
  Bytes command(const Bytes & /*command*/) override { return {}; }
  void tell(bool is_open) {
    this->is_open = is_open;
    this->report(this->status(), 0x05);
  }
  bool is_open{false};
};

/// What someone near the lamp can record: all that it sends, also what the hub does not hear.
struct Recorder : public FakeDevice {
  explicit Recorder(Radio &radio) : FakeDevice(radio, 1) {}
  Bytes status() override { return {}; }
  Bytes command(const Bytes &command) override { return {}; }
  void receive(const Bytes &packet, uint32_t now) override {
    RoutedFrame frame(packet);
    if (frame.source() == DEVICE && !frame.is_acknowledgement() && !frame.is_to_router() && frame.decrypt(NETWORK_KEY))
      this->last[{frame.content(), frame.payload()[frame.content() == Content::CONTENT_COUNTER]}] = packet;
  }
  std::map<std::pair<Content, uint8_t>, Bytes> last;  // Of each kind
};

static const char *const QR_CODE_3 = "XX01SG3014F711A000000000000003DLK00112233445566778899AABBCCDDEEFF";
static constexpr Sgtin SGTIN_3{0x30, 0x14, 0xF7, 0x11, 0xA0, 0, 0, 0, 0, 0, 0, 3};

// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
static bool is_connected;
static int presses;
static int opening;  // Of the contact. -1 if not known.
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

class RouterTest : public AccessPointTest {
 protected:
  void create() override {
    this->radio_.devices = {&this->lamp_, &this->plug_};
    this->radio_.has_router = true;
    this->plug_.label_key = LABEL_KEY_2;
    this->plug_.sgtin = SGTIN_2;
    this->lamp_device_ = std::make_unique<Device>(DEVICE, BOSCH_LIGHT_CONTROL, 3);
    this->plug_device_ = std::make_unique<Device>(DEVICE_2, BOSCH_SMART_PLUG, 2);
    this->range_extender_ = std::make_unique<Setting>(this->plug_device_.get(), 0, 10, 1, 1);
    this->range_extender_->set_value_publisher([](uint16_t value) { router->set_can_route(value != 0); });
    router = this->plug_device_.get();
    this->lamp_setting_ = std::make_unique<Setting>(this->lamp_device_.get(), 3, 1, 0x91, 1);
    this->lamp_device_->set_contact_publisher([](bool connected, float /*rssi*/) { is_connected = connected; });
    this->lamp_device_->set_button_publisher([](uint8_t /*channel*/, bool /*is_long*/) { presses++; });
    this->hub_->register_device(this->lamp_device_.get());
    this->hub_->register_device(this->plug_device_.get());
    this->relay_ = std::make_unique<HomematicIPSwitch>(this->lamp_device_.get());
    this->add_entity_<0>(this->lamp_device_.get(), this->relay_.get());
    this->add_entity_<0>(this->lamp_device_.get(), this);
  }
  void pair_number_(FakeDevice &device, uint32_t number, const char *code) {
    this->hub_->pair(number, code);
    device.next_request = millis() + 1;
    this->run_(15000);
    ASSERT_TRUE(device.paired);
  }
  void pair_both_() {
    is_connected = false;
    this->pair_(this->lamp_);
    this->pair_number_(this->plug_, 255, QR_CODE_2);
    this->range_extender_->set(1);
    this->run_(5000);
    this->lost_ = presses = 0;
  }
  // The motor, the contact or the other plug
  void add_third_(FakeDevice &device, uint8_t channel, bool is_sleeping = false) {
    device.sgtin = SGTIN_3;
    this->third_device_ = std::make_unique<Device>(DEVICE_3, device.type, channel, is_sleeping);
    this->hub_->register_device(this->third_device_.get());
    this->radio_.devices.push_back(&device);
    this->pair_number_(device, 2, QR_CODE_3);
  }
  // Only the plug hears it
  void add_distant_contact_() {
    this->pair_both_();
    this->add_third_(this->contact_, 1, true);
    this->watch_contact_();
    this->contact_.set_reach(false);
    this->contact_.tell(false);
    this->run_(3000);
    ASSERT_EQ(opening, 0);
  }
  // The plug is not verified yet afterwards
  void restart_with_contact_() {
    this->radio_.loss = 1;
    this->restart_();
    this->third_device_ = std::make_unique<Device>(DEVICE_3, this->contact_.type, 1, true);
    this->hub_->register_device(this->third_device_.get());
    this->radio_.devices.push_back(&this->contact_);
    this->watch_contact_();
    this->run_(20000);
    this->radio_.loss = 0;
  }
  void watch_contact_() {
    this->third_device_->set_status_publisher([](const Status &status) {
      const auto value = status.find(2, 1);
      opening = value.empty() ? -1 : value[0];
      return false;
    });
  }
  void set_reach_(bool hears_access_point, bool is_heard) {
    this->lamp_.hears_access_point = hears_access_point;
    this->lamp_.is_heard = is_heard;
  }
  void go_away_() { this->set_reach_(false, false); }
  // Only the plug hears it, so the way over the plug is known then
  void move_away_(FakeDevice &device) {
    device.set_reach(false);
    device.report_status();
    this->run_(3000);
  }
  // Until the hub has given it up
  void lose_plug_() {
    this->plug_.is_unplugged = true;
    this->plug_device_->request_status();
    this->run_(20000);
  }
  void go_away_and_report_() {
    this->move_away_(this->lamp_);
    this->plug_.from_access_point = this->lamp_.commands = 0;
  }
  void control_(bool on, uint32_t wait) {
    this->relay_->control(on);
    this->run_(wait);
  }
  void expect_state_(bool on) {
    EXPECT_EQ(this->lamp_.relay, on);
    EXPECT_EQ(this->relay_->state, on);
  }
  // How long it takes until the motor stops
  uint32_t stop_motor_(FakeMotor &motor) {
    motor.stopped_at = 0;
    const uint32_t start = this->radio_.now;
    this->third_device_->send_command({COMMAND_STOP, 4});
    this->run_until_([&motor] { return motor.stopped_at != 0; });
    return motor.stopped_at - start;
  }
  void replay_(const Bytes &recorded, uint32_t wait) {
    this->radio_.waiting.emplace_back(0, recorded);
    this->run_(wait);
  }
  // A plug passes on this message of the lamp, once the channel is free
  void forward_(FakePlug &plug, const Bytes &message, uint32_t wait) {
    this->radio_.is_polite = true;
    this->replay_(to_packet(RoutedFrame(plug.address, ACCESS_POINT, DEVICE, Content::CONTENT_APPLICATION, message,
                                        plug.counter++, NETWORK_KEY)),
                  wait);
  }
  // Of the hub. Empty if it only acknowledged something.
  Bytes last_message_() const {
    RoutedFrame frame(this->radio_.sent.back());
    if (frame.is_acknowledgement() || !frame.decrypt(NETWORK_KEY))
      return {};
    return {frame.payload().begin(), frame.payload().end()};
  }

 public:
  bool on_status(const Status &status) {
    this->lost_ += status.message.empty() && !status.command.empty();
    return false;
  }

 protected:
  static Device *router;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
  FakeSwitch lamp_{this->radio_};
  FakePlug plug_{this->radio_};
  FakeMotor motor_{this->radio_};
  FakeSleepingContact contact_{this->radio_};
  std::unique_ptr<Device> lamp_device_, plug_device_, third_device_;
  std::unique_ptr<Setting> range_extender_, lamp_setting_;
  std::unique_ptr<HomematicIPSwitch> relay_;
  int lost_{0};
};
Device *RouterTest::router{nullptr};

TEST_F(RouterTest, IsNotUsedWithoutNeed) {
  this->pair_both_();
  this->plug_.from_access_point = 0;
  for (const bool on : {true, false}) {
    this->control_(on, 1000);
    this->expect_state_(on);
  }
  this->run_(3600000);
  EXPECT_EQ(this->plug_.from_access_point, 0);
  this->lamp_.only_acknowledges = true;  // So the way is right
  this->control_(true, 20000);
  EXPECT_EQ(this->plug_.from_access_point, 0);
}

// It is out of reach of the hub at first, and the hub only unpairs a device that it reaches itself
TEST_F(RouterTest, ADistantDeviceIsUnpairedWhenItIsBack) {
  this->pair_both_();
  for (int i = 0; i < 3; i++) {
    this->go_away_and_report_();
    this->hub_->unpair(1);
    this->lamp_.answers.clear();
    this->lamp_.switch_by_hand(i % 2 == 0);
    this->run_(5000);
    this->expect_state_(i % 2 == 0);
    this->lamp_.report(this->lamp_.status(), 0x85);
    this->run_(5000);
    EXPECT_TRUE(this->lamp_.paired);
    EXPECT_TRUE(is_connected);
    EXPECT_EQ(this->lamp_.answers.size(), 1u);  // It still works
    this->control_(i % 2 != 0, 5000);
    this->expect_state_(i % 2 != 0);
    this->set_reach_(true, true);
    for (int j = 0; j < 2; j++) {  // After the first one, the hub may ask for the counter
      if (this->lamp_.paired)
        this->lamp_.report_status();
      this->run_(3000);
    }
    EXPECT_FALSE(this->lamp_.paired);
    EXPECT_FALSE(is_connected);
    this->hub_->pair(1, QR_CODE);
    this->run_(20000);
    ASSERT_TRUE(this->lamp_.paired);
    EXPECT_TRUE(is_connected);
    this->go_away_and_report_();  // The plug can also be used again
    this->control_(true, 5000);
    this->expect_state_(true);
    EXPECT_GT(this->plug_.from_access_point, 0);
    this->control_(false, 5000);
    this->wait_for_free_commands_();
  }
}

// It cannot be asked, so it has to send something itself
TEST_F(RouterTest, ADistantContactIsUnpairedWhenItIsBack) {
  this->add_distant_contact_();
  for (int i = 0; i < 3; i++) {
    this->contact_.set_reach(false);
    this->hub_->unpair(2);
    for (const bool is_open : {true, false}) {
      this->contact_.tell(is_open);
      this->run_(5000);
      EXPECT_TRUE(this->contact_.paired);
      EXPECT_EQ(opening, is_open ? 200 : 0);
    }
    this->contact_.set_reach(true);
    for (int j = 0; j < 2 && this->contact_.paired; j++) {
      this->contact_.tell(true);
      this->run_(3000);
    }
    EXPECT_FALSE(this->contact_.paired);
    EXPECT_EQ(opening, -1);
    this->hub_->pair(2, QR_CODE_3);
    this->run_(20000);
    ASSERT_TRUE(this->contact_.paired);
    for (const bool is_near : {true, false}) {
      this->contact_.set_reach(is_near);
      this->contact_.tell(is_near);
      this->run_(5000);
      EXPECT_EQ(opening, is_near ? 200 : 0);
    }
  }
}

// The plug is not known yet, so the hub keeps the message. Meanwhile, the contact is reset.
TEST_F(RouterTest, AMessageFromBeforeThePairingDoesNotCount) {
  this->add_distant_contact_();
  this->lose_plug_();
  this->plug_.is_unplugged = this->plug_.hears_access_point = false;
  this->contact_.tell(true);
  this->run_(2000);
  this->contact_.forget();
  this->contact_.set_reach(true);
  this->hub_->pair(2, QR_CODE_3);
  for (int i = 0; i < 10 && !this->contact_.paired; i++) {  // Its request can collide
    this->contact_.next_request = millis() + 1;
    this->run_(500);
  }
  ASSERT_TRUE(this->contact_.paired);
  this->plug_.hears_access_point = true;
  this->plug_device_->request_status();
  this->run_(3000);
  EXPECT_EQ(opening, 0);
}

// The plug got it before, and had to try it again
TEST_F(RouterTest, AMessageOverThePlugAfterTheEndDoesNotCount) {
  this->pair_both_();
  this->lamp_.next_request = 0;
  this->hub_->unpair(1);
  this->run_(3000);
  ASSERT_FALSE(this->lamp_.paired);
  ASSERT_FALSE(is_connected);
  this->forward_(this->plug_, {0x05, 0x50, 0x02, 0x80, 8, 3, LEVEL_ON}, 1000);
  EXPECT_FALSE(is_connected);
  EXPECT_FALSE(this->relay_->state);
}

// The lamp is out of reach, then the plug is unpaired
TEST_F(RouterTest, AnUnpairedPlugIsNotUsed) {
  this->pair_both_();
  FakePlug other{this->radio_};
  this->add_third_(other, 2);
  for (const bool has_other : {false, true}) {
    SCOPED_TRACE(has_other);
    this->go_away_and_report_();
    EXPECT_TRUE(is_connected);
    other.memory[{0, 10, 1}] = has_other;
    this->third_device_->set_can_route(has_other);
    this->plug_.next_request = 0;
    this->hub_->unpair(255);
    this->run_until_([this] { return !this->plug_.paired; });
    this->run_(50);
    this->radio_.sent.clear();
    this->run_(40000);
    EXPECT_EQ(is_connected, has_other);
    this->control_(has_other, 20000);
    EXPECT_EQ(this->lamp_.relay, has_other);
    for (const Bytes &packet : this->radio_.sent)
      EXPECT_NE(RoutedFrame(packet).destination(), DEVICE_2);
    this->set_reach_(true, true);
    this->pair_number_(this->plug_, 255, QR_CODE_2);
    this->run_(20000);
  }
  this->radio_.devices.pop_back();
  this->restart_();  // Before the other plug is gone
}

// The hub still waits for an answer over the plug when it is over
TEST_F(RouterTest, ACommandOverThePlugIsNotReportedAgainAfterTheEnd) {
  this->pair_both_();
  this->go_away_and_report_();
  this->lamp_.next_request = 0;
  this->plug_.reaches_no_device = true;
  this->relay_->control(true);
  this->run_(700);
  this->hub_->unpair(1);
  this->set_reach_(true, true);
  for (int i = 0; i < 4 && this->lamp_.paired; i++) {
    this->lamp_.report_status();
    this->run_(300);
  }
  ASSERT_FALSE(this->lamp_.paired);
  this->run_(200);
  EXPECT_EQ(this->lost_, 1);
  int failures = 0;
  entities[0].emplace_back([&failures](const Status &status) {
    failures += status.message.empty();
    return false;
  });
  this->run_(20000);
  EXPECT_EQ(failures, 0);
  entities[0].pop_back();
}

// The next device with its number must not get what the plug did not pass on yet
TEST_F(RouterTest, ACommandOverThePlugIsLostWhenTheDeviceIsPairedAgain) {
  this->pair_both_();
  for (const uint32_t pause : {100, 300, 700, 1500, 3000}) {
    SCOPED_TRACE(pause);
    this->go_away_and_report_();
    this->hub_->unpair(1);
    this->plug_.reaches_no_device = true;
    this->lost_ = 0;
    this->relay_->control(true);
    this->run_(pause);
    this->lamp_.forget();
    this->set_reach_(true, true);
    this->lamp_.relay = false;
    this->lamp_.commands = 0;
    this->hub_->pair(1, QR_CODE);
    this->lamp_.next_request = millis() + 1;
    this->run_(20000);
    ASSERT_TRUE(this->lamp_.paired);
    EXPECT_EQ(this->lamp_.commands, 0);
    EXPECT_EQ(this->lost_, 1);
    this->plug_.reaches_no_device = false;
    this->wait_for_free_commands_();
  }
}

// The hub does not try the direct way again for each message
TEST_F(RouterTest, StaysWithThePlug) {
  this->pair_both_();
  this->go_away_();
  this->radio_.sent.clear();
  this->plug_.counter_requests = 0;
  this->lamp_.switch_by_hand(true);
  this->run_(3000);
  this->expect_state_(true);
  this->radio_.jammed = true;  // Which says nothing about the plug
  this->control_(false, 2200);
  this->radio_.jammed = false;
  this->run_(3000);
  this->expect_state_(false);
  for (const Bytes &packet : this->radio_.sent)
    EXPECT_EQ(RoutedFrame(packet).destination(), DEVICE_2);
  EXPECT_EQ(this->plug_.counter_requests, 0);
}

// The plug may still look for the device
TEST_F(RouterTest, ANewerCommandDoesNotWait) {
  this->pair_both_();
  this->go_away_and_report_();
  this->plug_.reaches_no_device = true;
  this->control_(true, 1500);
  this->plug_.from_access_point = 0;
  this->control_(false, 300);
  EXPECT_EQ(this->plug_.from_access_point, 1);
}

// What it replaces is asked again if it was no command, and so is what waited with it
TEST_F(RouterTest, ANewerCommandReplacesOnlyACommand) {
  this->pair_both_();
  for (const bool has_command : {false, true}) {
    this->go_away_and_report_();
    this->lamp_.reads = 0;
    this->plug_.reaches_no_device = true;
    if (has_command)
      this->relay_->control(true);
    this->lamp_device_->read_settings(3, 1);
    this->run_(1500);
    this->plug_.reaches_no_device = false;
    this->control_(false, 5000);
    this->expect_state_(false);
    EXPECT_EQ(this->lamp_.reads, 1) << has_command;
  }
}

// The plug still has the command, which would be sent again
TEST_F(RouterTest, AQuestionWaitsForTheAnswerToACommand) {
  this->pair_both_();
  this->go_away_and_report_();
  this->plug_.is_searching = true;
  this->lamp_device_->turn_on_for(3000);
  this->run_(700);
  this->lamp_device_->request_status();
  this->run_(300);
  EXPECT_EQ(this->plug_.from_access_point, 1);
  this->set_reach_(true, true);
  this->lamp_.report_status();  // Not the answer
  this->run_(20000);
  EXPECT_EQ(this->lamp_.commands, 1);
}

// Although there were too many before
TEST_F(RouterTest, TheFirstCommandOfADeviceThatIsBackDoesNotWait) {
  this->pair_both_();
  this->go_away_();
  this->plug_.reaches_no_device = true;
  for (int i = 0; i < 40; i++)
    this->control_(i % 2 == 0, 500);
  this->run_(40000);
  this->plug_.reaches_no_device = false;
  this->lamp_.report_status();
  this->run_(3000);
  this->control_(true, 1000);
  this->expect_state_(true);
}

TEST_F(RouterTest, SwitchesADistantDeviceAndRemembersTheWay) {
  this->pair_both_();
  this->go_away_();
  this->control_(true, 3500);
  this->expect_state_(true);
  for (const bool on : {false, true}) {
    this->control_(on, 700);
    this->expect_state_(on);
  }
  EXPECT_EQ(this->lamp_.commands, 3);
  this->plug_.knows_counter = false;  // It had no power for a moment
  this->control_(false, 8000);
  this->expect_state_(false);
  this->expect_unique_counters_();
}

TEST_F(RouterTest, GetsTheMessagesOfADistantDevice) {
  this->pair_both_();
  this->go_away_();
  this->plug_device_->set_can_route(false);  // As with a new board, which does not know the setting
  for (const bool on : {true, false}) {
    this->lamp_.switch_by_hand(on);
    this->run_(3000);
    EXPECT_EQ(this->relay_->state, on);
  }
  this->lamp_.answers.clear();
  this->lamp_.press(1);
  this->run_(3000);
  EXPECT_EQ(presses, 1);
  EXPECT_EQ(this->lamp_.answers.size(), 1u);
  this->control_(true, 700);
  this->expect_state_(true);
  // The hub hears it, but it does not hear the hub
  this->lamp_.is_heard = true;
  this->lamp_.report_status();
  this->run_(5000);
  this->radio_.sent.clear();
  this->run_(10000);
  EXPECT_TRUE(this->radio_.sent.empty());
}

TEST_F(RouterTest, IsNotUsedWhileItIsOff) {
  this->pair_both_();
  this->go_away_and_report_();
  this->range_extender_->set(0);
  this->run_(5000);
  this->control_(true, 20000);  // The hub learns that the lamp is out of reach
  this->plug_.from_access_point = 0;
  this->control_(true, 20000);
  EXPECT_EQ(this->lost_, 2);
  EXPECT_EQ(this->plug_.from_access_point, 0);
}

TEST_F(RouterTest, AsksForADistantDeviceAsSoonAsItCanBeUsed) {
  this->pair_both_();
  this->go_away_();
  for (const bool is_unplugged : {false, true}) {
    this->run_(60000);  // The hub asks at most once in this time
    if (is_unplugged) {
      this->plug_.set_reach(false);
      this->plug_device_->request_status();
    } else {
      this->range_extender_->set(0);
    }
    this->run_(5000);
    this->control_(false, 30000);
    EXPECT_FALSE(is_connected) << is_unplugged;
    this->lamp_.relay = true;
    if (is_unplugged) {
      this->plug_.set_reach(true);
      this->plug_.report_status();
    } else {
      this->range_extender_->set(1);
    }
    this->run_(10000);
    EXPECT_TRUE(is_connected) << is_unplugged;
    EXPECT_TRUE(this->relay_->state) << is_unplugged;
  }
}

// The device gets the setting then, as it was not there before
TEST_F(RouterTest, KnowsTheStateOfADistantDeviceAfterARestart) {
  this->pair_both_();
  this->go_away_();
  this->lamp_.relay = true;
  this->plug_.reaches_no_device = true;
  this->lamp_setting_->set(2);
  this->run_(30000);
  EXPECT_FALSE(is_connected);
  this->plug_.reaches_no_device = false;
  this->restart_();
  this->run_(10000);
  EXPECT_TRUE(this->relay_->state);
  EXPECT_TRUE(is_connected);
  EXPECT_EQ((this->lamp_.memory[{3, 1, 0x91}]), 2);
}

TEST_F(RouterTest, GoesDirectlyAgainWhenTheDeviceIsBack) {
  this->pair_both_();
  for (const bool reports : {false, true}) {
    this->go_away_and_report_();
    this->set_reach_(true, true);
    if (reports) {
      this->lamp_.report_status();
      this->run_(2000);
    }
    this->control_(true, 1500);
    this->expect_state_(true);
    EXPECT_EQ(this->lamp_.commands, 1);
    this->control_(false, 500);
    this->expect_state_(false);
    EXPECT_EQ(this->plug_.from_access_point, !reports);  // Only the first command
  }
}

// Pairing works only directly, so the device was usually brought closer
TEST_F(RouterTest, ADevicePairedAgainGetsItsSettingsAndLinks) {
  this->lamp_device_->add_button(1);
  this->pair_both_();
  this->lamp_setting_->set(2);
  this->run_(5000);
  this->go_away_and_report_();
  this->set_reach_(true, true);
  this->lamp_.forget();
  this->lamp_.memory.clear();
  this->lamp_.links.clear();
  this->pair_number_(this->lamp_, 1, QR_CODE);
  this->run_(10000);
  EXPECT_EQ((this->lamp_.memory[{3, 1, 0x91}]), 2);
  EXPECT_EQ(this->lamp_.links, Bytes{1});
}

// It passes on nothing until it has its setting again
TEST_F(RouterTest, AResetPlugIsNotUsedUntilItHasItsSetting) {
  this->pair_both_();
  this->go_away_();
  for (const uint32_t pause : {0, 65000, 90000}) {
    SCOPED_TRACE(pause);
    this->lose_plug_();
    this->control_(this->lamp_.relay, 30000);  // Given up
    EXPECT_FALSE(is_connected);
    this->run_(pause);
    this->lamp_.relay = !this->lamp_.relay;
    this->plug_.is_unplugged = false;
    this->plug_.forget();
    this->plug_.memory.clear();
    this->plug_.messages.clear();
    this->pair_number_(this->plug_, 255, QR_CODE_2);
    this->run_(30000);
    EXPECT_TRUE(is_connected);
    EXPECT_EQ(this->relay_->state, this->lamp_.relay);
  }
}

// It had no power just then. Later it looks for routers, as always.
TEST_F(RouterTest, AResetPlugGetsItsSettingWhenItIsBack) {
  this->pair_both_();
  this->plug_.forget();
  this->plug_.memory.clear();
  this->plug_.messages.clear();
  this->hub_->pair(255, QR_CODE_2);
  this->plug_.next_request = millis() + 1;
  this->run_until_([this] { return this->plug_.paired && this->plug_.knows_counter; });
  this->plug_.is_unplugged = true;
  this->run_(60000);
  this->plug_.is_unplugged = false;
  ASSERT_TRUE(this->plug_.memory.empty());
  this->plug_.look_for_routers(NETWORK_KEY);
  this->run_(10000);
  EXPECT_EQ((this->plug_.memory[{0, 10, 1}]), 1);
}

TEST_F(RouterTest, GivesUpWhenNoOneReachesTheDevice) {
  this->pair_both_();
  this->go_away_and_report_();
  this->plug_.reaches_no_device = true;
  this->radio_.sent.clear();
  this->control_(true, 20000);
  EXPECT_EQ(this->lost_, 1);
  EXPECT_FALSE(is_connected);
  EXPECT_LE(this->radio_.sent.size(), 10u);  // Twice each way: one for the plug, and four for the lamp
  this->radio_.sent.clear();
  this->run_(60 * 60 * 1000);
  EXPECT_TRUE(this->radio_.sent.empty());
  // The first message only tells that it is back
  this->plug_.reaches_no_device = false;
  this->lamp_.relay = true;
  this->lamp_.press(1);
  this->run_(3000);
  EXPECT_TRUE(this->relay_->state);
}

// Whether the device is in reach again or not
TEST_F(RouterTest, AnUnpluggedPlugIsReplaced) {
  this->pair_both_();
  for (const bool is_back : {true, false}) {
    for (uint32_t pause = 0; pause < 300; pause += 20) {
      this->plug_.is_unplugged = false;
      this->plug_.look_for_routers(NETWORK_KEY);  // As it does every 10 minutes
      this->run_(3000);
      this->go_away_and_report_();
      this->wait_for_free_commands_();
      this->lost_ = 0;
      const bool on = !this->lamp_.relay;
      this->control_(on, pause);
      this->plug_.is_unplugged = true;
      this->plug_.messages.clear();
      this->set_reach_(is_back, is_back);
      this->run_(20000);
      EXPECT_LE(this->lamp_.commands, 1) << pause;
      EXPECT_EQ(this->lost_, !is_back) << pause;
      if (is_back)
        this->expect_state_(on);
    }
  }
}

// Also if the hub only has timers for the lamp
TEST_F(RouterTest, NoticesThatThePlugIsGoneWithATimer) {
  this->pair_both_();
  this->go_away_and_report_();
  this->plug_.is_unplugged = true;
  for (int i = 0; i < 2; i++) {
    this->lost_ = 0;
    this->plug_.from_access_point = 0;
    this->radio_.sent.clear();
    this->lamp_device_->turn_on_for(3000);
    this->run_(30000);
    EXPECT_EQ(this->lost_, 1);
  }
  EXPECT_TRUE(
      std::ranges::none_of(this->radio_.sent, [](const Bytes &packet) { return RoutedFrame(packet).is_to_router(); }));
}

// The plug did not get the other tries, but the channel was busy at the first one
TEST_F(RouterTest, ABusyChannelSaysNothingAboutThePlugWithATimer) {
  this->pair_both_();
  this->go_away_and_report_();
  this->plug_.counter_requests = 0;
  this->radio_.jammed = true;
  this->lamp_device_->turn_on_for(3000);
  this->run_(200);
  this->radio_.jammed = false;
  this->radio_.lose_from_access_point = 3;
  this->run_(8000);
  EXPECT_EQ(this->lamp_.commands, 1);
  EXPECT_EQ(this->plug_.counter_requests, 0);
}

// Its report comes over the second plug while the hub still tries it directly
TEST_F(RouterTest, TakesTheWayThatItJustLearned) {
  this->pair_both_();
  FakePlug other_plug{this->radio_};
  this->add_third_(other_plug, 2);
  other_plug.memory[{0, 10, 1}] = 1;
  this->third_device_->set_can_route(true);
  this->go_away_();
  this->relay_->control(true);
  this->run_(300);
  this->forward_(other_plug, {5, 200, 0x01, 0x80, 4, 8, 0}, 0);
  this->run_until_([this] { return RoutedFrame(this->radio_.sent.back()).is_to_router(); });
  EXPECT_EQ(RoutedFrame(this->radio_.sent.back()).destination(), DEVICE_3);
  this->run_(3000);
  this->expect_state_(true);
  this->restart_();  // Without the other plug
}

TEST_F(RouterTest, TriesEachPlug) {
  this->pair_both_();
  FakePlug other_plug{this->radio_};
  this->add_third_(other_plug, 2);
  other_plug.memory[{0, 10, 1}] = 1;
  this->third_device_->set_can_route(true);
  this->go_away_();
  for (const bool on : {true, false, true}) {
    this->plug_.reaches_no_device = on;
    other_plug.reaches_no_device = !on;
    this->control_(on, 12000);
    this->expect_state_(on);
    EXPECT_EQ(this->lost_, 0);
  }
  this->plug_.reaches_no_device = other_plug.reaches_no_device = true;
  this->control_(false, 60000);
  EXPECT_EQ(this->lost_, 1);
  this->plug_.is_unplugged = true;
  this->plug_device_->request_status();
  this->wait_for_free_commands_();
  other_plug.reaches_no_device = false;
  this->control_(false, 12000);
  this->expect_state_(false);
  this->restart_();  // Without the other plug
}

// While the plug still looks for another device, also if that one gets a stop itself
TEST_F(RouterTest, StopsAtOnce) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  this->motor_.set_reach(false);
  EXPECT_LT(this->stop_motor_(this->motor_), 1300u);  // Until the hub knows the way
  this->run_(3000);
  EXPECT_LT(this->stop_motor_(this->motor_), 200u);
  this->run_(3000);
  uint32_t passed = 0;
  for (int i = 0; i < 20; i++) {
    this->radio_.jammed = true;  // By the plug that passes on a message
    this->third_device_->send_command({COMMAND_STOP, 4});
    this->run_(250);
    this->radio_.jammed = false;
    passed += this->stop_motor_(this->motor_);
    this->run_(3000);
  }
  EXPECT_LT(passed / 20, 800u);
  this->motor_.set_reach(true);
  this->motor_.report_status();
  this->run_(3000);
  this->go_away_and_report_();
  this->plug_.reaches_no_device = true;
  for (const bool is_stop : {false, true}) {
    this->control_(true, 0);
    if (is_stop)
      this->lamp_device_->send_command({COMMAND_STOP, 4});
    this->run_(100);
    EXPECT_LT(this->stop_motor_(this->motor_), is_stop ? 1100u : 200u);  // Two stops would collide at the plug
    this->run_(20000);
  }
}

// Its other tasks as well, while it ignores a command
TEST_F(RouterTest, ChangesASettingOfADistantDevice) {
  this->pair_both_();
  this->go_away_and_report_();
  this->lamp_.ignored = 1000;
  this->relay_->control(true);
  this->lamp_setting_->set(2);
  this->run_(30000);
  EXPECT_EQ(this->lost_, 1);
  EXPECT_EQ((this->lamp_.memory[{3, 1, 0x91}]), 2);
}

// Without a report of the lamp, whose way is not known then
TEST_F(RouterTest, FindsThePlugAgain) {
  this->pair_both_();
  this->go_away_and_report_();
  this->lose_plug_();
  this->set_reach_(true, true);
  this->control_(true, 1000);  // Not over the plug first
  this->expect_state_(true);
  this->go_away_();
  this->control_(false, 30000);
  EXPECT_EQ(this->lost_, 1);
  this->plug_.is_unplugged = false;
  this->plug_.look_for_routers(NETWORK_KEY);
  this->run_(5000);
  EXPECT_TRUE(is_connected);
  this->control_(false, 5000);
  this->expect_state_(false);
}

// The lamp is in reach again, but the plug still has the command. Someone recorded an answer with the same number, or
// the lamp reports something else with it.
TEST_F(RouterTest, OnlyItsAnswerConfirmsACommand) {
  this->pair_both_();
  for (const bool is_recorded : {true, false}) {
    this->go_away_and_report_();
    this->set_reach_(true, true);
    this->plug_.is_searching = true;
    this->lamp_device_->turn_on_for(3000);
    this->run_(500);
    this->lamp_.sequence = this->lamp_.last_number + 1;
    const Bytes answer{5, this->lamp_.sequence, 0x21, 0x80, 4, 8, 0xC2};
    if (is_recorded) {
      this->replay_(
          to_packet(Frame::encrypted(DEVICE, ACCESS_POINT, Content::CONTENT_APPLICATION, answer, 5, NETWORK_KEY)), 0);
    } else {
      this->lamp_.report_status();
    }
    this->run_(20000);
    EXPECT_EQ(this->lamp_.commands, 1) << is_recorded;
  }
}

// Several shutters, also if the devices do not wait for a free channel, or if the plug had no power for a moment
TEST_F(RouterTest, StopsAllShuttersAtOnce) {
  this->pair_both_();
  std::vector<std::unique_ptr<FakeMotor>> motors;
  std::vector<std::unique_ptr<Device>> devices;
  for (uint32_t number = 2; number < 7; number++) {
    FakeMotor &motor = *motors.emplace_back(std::make_unique<FakeMotor>(this->radio_));
    motor.sgtin = SGTIN_3;
    this->hub_->register_device(
        devices.emplace_back(std::make_unique<Device>(ACCESS_POINT + number, motor.type, 3)).get());
    this->radio_.devices.push_back(&motor);
    this->pair_number_(motor, number, QR_CODE_3);
    this->move_away_(motor);
  }
  int late = 0;
  for (int i = 0; i < 60; i++) {
    this->radio_.is_polite = i % 2 == 0;
    delay(70 * 60 * 1000);  // Until all airtime is free again
    this->run_(5000 + i);
    if (i % 3 == 0)
      this->plug_.knows_counter = false;
    const uint32_t start = this->radio_.now;
    for (auto &motor : motors)
      motor->is_moving = true;
    for (auto &device : devices)
      device->send_command({COMMAND_STOP, 4});
    this->run_(20000);
    for (auto &motor : motors) {
      EXPECT_FALSE(motor->is_moving) << i;
      late += motor->stopped_at - start > (i % 3 == 0 ? 6000 : 3000);
    }
  }
  EXPECT_LE(late, 3);  // Of 300
  this->restart_();    // Without the shutters
}

// The plug still looks for the shutter, which is in reach again and proves it with a report
TEST_F(RouterTest, NothingMovesAfterAStop) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  for (uint32_t pause = 0; pause < 2300; pause += 100) {
    this->move_away_(this->motor_);
    this->wait_for_free_commands_();
    this->motor_.set_reach(true);
    this->plug_.is_searching = true;
    this->third_device_->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
    this->run_(300);
    this->motor_.report_status();
    this->run_(pause);
    this->third_device_->send_command({COMMAND_STOP, 4});
    this->run_(20000);
    EXPECT_FALSE(this->motor_.is_moving) << pause;
    this->plug_.is_searching = false;
  }
}

// The same with a lamp, whose commands are sent only once
TEST_F(RouterTest, TheLastCommandCounts) {
  this->pair_both_();
  for (uint32_t pause = 0; pause < 2300; pause += 100) {
    this->go_away_and_report_();
    this->wait_for_free_commands_();
    this->set_reach_(true, true);
    this->plug_.is_searching = true;
    this->control_(true, 300);
    this->lamp_.report_status();
    this->run_(pause);
    this->control_(false, 20000);
    this->expect_state_(false);
    this->plug_.is_searching = false;
  }
}

// The next move waits, as there were too many. Until then, the one before the stop must not count.
TEST_F(RouterTest, AStopWinsAlsoWhileTheNextMoveWaits) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  this->plug_.is_deaf = true;
  int overtaken = 0;
  for (uint32_t pause = 0; pause < 3000; pause += 200) {
    this->move_away_(this->motor_);
    this->wait_for_free_commands_();
    for (int i = 0; i < 9; i++) {
      this->third_device_->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
      this->run_(600);
    }
    this->motor_.set_reach(true);
    this->plug_.is_searching = true;
    this->plug_.is_heard = false;
    this->third_device_->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
    this->run_(100);
    this->plug_.is_heard = true;
    this->run_(pause);
    this->motor_.stopped_at = 0;
    this->third_device_->send_command({COMMAND_STOP, 4});
    this->run_(1);
    this->third_device_->send_command({COMMAND_SET_LEVEL, 4, 0});
    uint32_t moved_ms = 0;
    for (int ms = 0; ms < 15000; ms++) {
      this->run_(1);
      moved_ms += this->motor_.stopped_at != 0 && this->motor_.is_moving;
    }
    overtaken += moved_ms != 0;
    EXPECT_LT(moved_ms, 4000u) << pause;
    EXPECT_FALSE(this->motor_.is_moving) << pause;
    this->run_(90000);
    EXPECT_TRUE(this->motor_.is_moving) << pause;  // The next one is not lost
    this->plug_.is_searching = false;
  }
  EXPECT_GT(overtaken, 0);
}

// As a cover does when someone moves the shutter by hand, it drops the move that waits when the shutter starts to move
TEST_F(RouterTest, AStopWinsAlsoWhenTheNextMoveIsDropped) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  static Device *shutter;
  shutter = this->third_device_.get();
  shutter->set_status_publisher([](const Status &status) {
    const auto flags = status.find(8, 4);
    if (!flags.empty() && status.is_new_report && (flags[0] & 0x40) != 0)
      shutter->drop_limited_command();
    return false;
  });
  this->plug_.is_deaf = true;
  int dropped = 0;
  for (uint32_t pause = 0; pause < 3000; pause += 200) {
    SCOPED_TRACE(pause);
    this->move_away_(this->motor_);
    this->wait_for_free_commands_();
    for (int i = 0; i < 9; i++) {
      shutter->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
      this->run_(600);
    }
    this->motor_.set_reach(true);
    // The hub does not hear that the plug got the last move, so the stop can overtake it
    this->plug_.is_searching = true;
    this->plug_.is_heard = false;
    shutter->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
    this->run_(100);
    this->plug_.is_heard = true;
    this->run_(pause);
    this->motor_.stopped_at = 0;
    shutter->send_command({COMMAND_STOP, 4});
    this->run_(1);
    shutter->send_command({COMMAND_SET_LEVEL, 4, 0});
    bool was_moving = true;
    for (int ms = 0; ms < 15000; ms++) {
      this->run_(1);
      if (this->motor_.stopped_at != 0 && this->motor_.is_moving && !was_moving)
        this->motor_.report_status();
      was_moving = this->motor_.is_moving;
    }
    if (!shutter->has_waiting_command()) {
      dropped++;
      EXPECT_FALSE(this->motor_.is_moving);
    }
    this->run_(90000);
    this->plug_.is_searching = false;
    this->motor_.is_moving = false;
  }
  EXPECT_GT(dropped, 0);
}

// The plug acknowledges nothing until it has passed on the move, or not even the move. The shutter is out of reach, or
// back in reach, so that the stop can overtake the move.
TEST_F(RouterTest, AStopWinsAgainstAMoveThatThePlugStillHas) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  this->plug_.is_deaf = true;
  int moving = 0, moved_ms = 0;
  for (const bool is_back : {false, true}) {
    for (uint32_t pause = 0; pause < 3000; pause += 100) {
      this->move_away_(this->motor_);
      this->wait_for_free_commands_();
      this->plug_.look_for_routers(NETWORK_KEY);  // As it does every 10 minutes
      this->run_(3000);
      this->motor_.set_reach(is_back);
      this->plug_.is_searching = true;
      this->plug_.is_heard = pause % 200 == 0;
      this->third_device_->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
      this->run_(100);
      this->plug_.is_heard = true;
      this->run_(pause);
      this->motor_.stopped_at = 0;
      this->third_device_->send_command({COMMAND_STOP, 4});
      for (int ms = 0; ms < 20000; ms++) {
        this->run_(1);
        moved_ms += this->motor_.stopped_at != 0 && this->motor_.is_moving;
      }
      moving += this->motor_.is_moving;
      this->motor_.is_moving = this->plug_.is_searching = false;
    }
  }
  // Of 60. Very rarely, all frames collide. In a third of them, the move comes after the stop, for about 0.2 s.
  EXPECT_LE(moving, 1);
  EXPECT_LT(moved_ms, 20000);
}

// It may not listen while it looks for the shutter, so it is not gone
TEST_F(RouterTest, TriesAStopOverThePlugAgain) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  this->move_away_(this->motor_);
  this->plug_.is_deaf = this->plug_.is_searching = true;
  this->third_device_->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
  this->run_(100);
  this->radio_.sent.clear();
  this->third_device_->send_command({COMMAND_STOP, 4});
  this->run_(2400);
  EXPECT_GT(
      std::ranges::count_if(this->radio_.sent, [](const Bytes &packet) { return RoutedFrame(packet).is_to_router(); }),
      4);
}

// For 6 s after the move, as the plug may still pass it on
TEST_F(RouterTest, RepeatsAStopNowAndThen) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  this->move_away_(this->motor_);
  this->third_device_->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
  this->run_(500);
  this->motor_.commands = 0;
  this->third_device_->send_command({COMMAND_STOP, 4});
  this->run_(20000);
  EXPECT_GE(this->motor_.commands, 3);
  EXPECT_LE(this->motor_.commands, 5);
}

// The hub sends the stop again, but only until then
TEST_F(RouterTest, ACommandAfterAStopCounts) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  this->move_away_(this->motor_);
  for (const uint32_t pause : {0, 50, 100, 200, 1000, 3000}) {
    this->third_device_->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
    this->run_(500);
    this->third_device_->send_command({COMMAND_STOP, 4});
    this->run_(pause);
    this->third_device_->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
    this->run_(20000);
    EXPECT_TRUE(this->motor_.is_moving) << pause;
    this->third_device_->send_command({COMMAND_STOP, 4});
    this->run_(20000);
    EXPECT_FALSE(this->motor_.is_moving) << pause;
    this->radio_.sent.clear();
    this->run_(20000);
    EXPECT_TRUE(this->radio_.sent.empty());
  }
}

// The late answer of the lamp to a question, or its own stop would collide with that of the shutter at the plug
TEST_F(RouterTest, AnAnswerDoesNotEndTheTurnOfAStop) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  this->move_away_(this->motor_);
  this->go_away_and_report_();
  this->plug_.reaches_no_device = true;
  this->lamp_device_->request_status();
  this->run_(1000);
  const Bytes question = this->last_message_();
  ASSERT_EQ(question.at(0), 0xA1);
  this->third_device_->send_command({COMMAND_STOP, 4});
  this->lamp_device_->send_command({COMMAND_STOP, 4});
  this->run_(200);
  ASSERT_EQ(this->last_message_().at(0), 0x86);
  this->radio_.sent.clear();
  this->forward_(this->plug_, {5, question[1], 0x21, 0x80, 4, 8, 0}, 250);
  EXPECT_EQ(this->radio_.sent.size(), 1u);  // Only the acknowledgement
}

// It comes while the hub answers a report of the lamp, and the newer command waits for that
TEST_F(RouterTest, AnAnswerDoesNotConfirmANewerCommand) {
  this->pair_both_();
  this->go_away_and_report_();
  this->plug_.reaches_no_device = true;
  this->lamp_device_->turn_on_for(3000);
  this->run_(1000);
  const Bytes command = this->last_message_();
  ASSERT_EQ(command.at(0), 0x86);
  this->forward_(this->plug_, {0x85, 200, 0x02, 0x80, 4, 8, 0}, 60);
  this->lamp_device_->turn_on_for(60000);
  this->radio_.lose_from_access_point = 1;
  this->run_until_([this] { return this->last_message_() == Bytes{2, 200, 0}; });
  this->forward_(this->plug_, {5, command[1], 0x21, 0x80, 4, 8, 0xC2}, 60);
  this->plug_.from_access_point = 0;
  this->run_until_([this] { return this->plug_.from_access_point == 2; });  // The answer again, and the command
  const Bytes newer = this->last_message_();
  EXPECT_EQ(newer.at(0), 0x86);
  EXPECT_NE(newer.back(), command.back());
}

// Such as a lamp behind a wall switch
TEST_F(RouterTest, OthersDoNotWaitForADeviceThatIsGone) {
  this->pair_both_();
  FakeSwitch other{this->radio_};
  this->add_third_(other, 3);
  this->plug_.reaches_no_device = true;
  std::vector<uint32_t> times;
  for (uint32_t pause = 0; pause < 12000; pause += 100) {
    this->set_reach_(true, true);
    this->lamp_.report_status();
    this->run_(3000);
    this->wait_for_free_commands_();
    this->go_away_();
    this->relay_->control(true);
    this->run_(pause);
    other.commands = 0;
    const uint32_t start = this->radio_.now;
    this->third_device_->send_command({COMMAND_SET_LEVEL, 4, LEVEL_ON});
    this->run_until_([&other] { return other.commands != 0; });
    times.push_back(this->radio_.now - start);
    this->run_(30000);
  }
  std::ranges::sort(times);
  EXPECT_LT(times[times.size() / 2], 100u);
  EXPECT_LT(times.back(), 1300u);
  this->restart_();  // Without the other one
}

// Until then, a real device carries out no command
TEST_F(RouterTest, AnswersAReportWhenTheDeviceIsBack) {
  this->pair_both_();
  this->go_away_and_report_();
  this->set_reach_(true, true);
  this->lamp_.holds_back = true;
  this->lamp_.answers.clear();
  this->lamp_.report(this->lamp_.status(), 0x85);
  this->run_(1000);
  EXPECT_EQ(this->lamp_.answers.size(), 1u);
  this->control_(true, 500);
  this->expect_state_(true);
}

// The hub acknowledges what the plug passes on, so the plug does not send it again
TEST_F(RouterTest, KeepsAMessageUntilThePlugIsKnown) {
  this->pair_both_();
  this->go_away_and_report_();
  for (const bool is_press : {false, true}) {
    this->lose_plug_();
    this->plug_.is_unplugged = false;
    this->lamp_.answers.clear();
    if (is_press) {
      this->lamp_.press(1);
    } else {
      this->lamp_.switch_by_hand(true);
    }
    this->run_(2000);
    this->expect_state_(true);
    EXPECT_EQ(presses, is_press);
    EXPECT_EQ(this->lamp_.answers.size(), is_press ? 1u : 0u);
    this->run_(20000);
  }
}

// It acknowledges what the plug passes on, and cannot ask the contact
TEST_F(RouterTest, HearsAContactThatSleepsAfterARestart) {
  this->add_distant_contact_();
  this->restart_with_contact_();
  this->contact_.tell(true);
  this->run_(5000);
  EXPECT_EQ(opening, 200);
}

// Nobody knows then whether it is older
TEST_F(RouterTest, APressOfADeviceThatSleepsDoesNotCountAfterARestart) {
  this->add_distant_contact_();
  for (const bool is_restarted : {false, true}) {
    if (is_restarted)
      this->restart_with_contact_();
    this->third_device_->set_button_publisher([](uint8_t /*channel*/, bool /*is_long*/) { presses++; });
    presses = 0;
    this->contact_.press(1);
    this->run_(5000);
    EXPECT_EQ(presses, !is_restarted);
  }
}

// The lamp is asked for its state, but the contact cannot be asked
TEST_F(RouterTest, AnotherDeviceDoesNotReplaceTheMessageOfAContact) {
  this->add_distant_contact_();
  this->radio_.is_polite = true;
  for (uint32_t pause = 600; pause < 1400; pause += 20) {
    this->wait_for_free_commands_();
    this->contact_.tell(false);
    this->run_(20000);
    // Both are given up
    this->go_away_();
    this->lamp_device_->request_status();
    this->plug_.is_unplugged = true;
    this->plug_device_->request_status();
    this->run_(40000);
    this->plug_.is_unplugged = false;
    this->set_reach_(true, true);
    this->contact_.tell(true);
    this->run_(pause);
    this->lamp_.report_status();
    this->run_(20000);
    EXPECT_EQ(opening, 200) << pause;
  }
}

// It is back in reach before the plug is known, which also works if the hub knows its counter
TEST_F(RouterTest, AnOlderMessageOverThePlugDoesNotReplaceANewerOne) {
  this->add_distant_contact_();
  for (const bool is_known : {false, true}) {
    SCOPED_TRACE(is_known);
    this->contact_.set_reach(is_known);
    this->contact_.tell(false);
    this->run_(3000);
    this->contact_.set_reach(false);
    this->lose_plug_();
    this->plug_.is_unplugged = this->plug_.hears_access_point = false;
    this->contact_.tell(true);
    this->run_(3000);
    this->contact_.set_reach(true);
    this->contact_.tell(false);
    this->run_(1000);
    EXPECT_EQ(opening, 0);
    this->plug_.hears_access_point = true;
    this->plug_device_->request_status();
    this->run_(20000);
    EXPECT_EQ(opening, 0);
  }
}

// Each of two plugs passes on a message of the contact, and the one with the older message is known last
TEST_F(RouterTest, AnOlderMessageOverAnotherPlugDoesNotReplaceANewerOne) {
  this->add_distant_contact_();
  FakePlug other{this->radio_};
  other.sgtin = SGTIN_3;
  other.sgtin[11] = 4;
  Device other_device{ACCESS_POINT + 3, BOSCH_SMART_PLUG, 2};
  this->hub_->register_device(&other_device);
  this->radio_.devices.push_back(&other);
  this->pair_number_(other, 3, "XX01SG3014F711A000000000000004DLK00112233445566778899AABBCCDDEEFF");
  other.memory[{0, 10, 1}] = 1;
  this->radio_.is_polite = true;
  this->lose_plug_();
  other.is_unplugged = true;
  this->plug_.is_unplugged = this->plug_.hears_access_point = false;
  this->contact_.tell(true);
  this->run_(2500);
  this->plug_.is_unplugged = true;
  other.is_unplugged = false;
  for (const bool is_open : {true, false}) {
    this->contact_.tell(is_open);
    this->run_until_([is_open] { return opening == (is_open ? 200 : 0); }, 3000);  // Two frames can collide
  }
  this->plug_.is_unplugged = false;
  this->plug_.hears_access_point = true;
  this->plug_device_->request_status();
  this->run_(5000);
  EXPECT_EQ(opening, 0);
  this->radio_.devices.pop_back();
  this->restart_();  // Before the other plug is gone
}

// The plug sent nothing since then, so its proof has the next counter
TEST_F(RouterTest, ARecordingDoesNotReplaceWhatTheHubHeardSinceTheRestart) {
  this->add_distant_contact_();
  this->contact_.tell(true);
  this->run_(5000);
  ASSERT_EQ(opening, 200);
  const Bytes recorded = this->plug_.last_forwarded;
  this->plug_.is_unplugged = true;
  this->contact_.set_reach(true);
  this->restart_with_contact_();
  this->contact_.tell(false);
  this->run_(60000);
  ASSERT_EQ(opening, 0);
  ASSERT_EQ(this->plug_.counter, RoutedFrame(recorded).counter() + 1);
  this->plug_.is_unplugged = false;
  this->replay_(recorded, 5000);
  EXPECT_EQ(opening, 0);
}

// Not even if the contact had sent that one itself
TEST_F(RouterTest, ARecordingDoesNotReplaceAMessageOverThePlug) {
  this->add_distant_contact_();
  this->contact_.set_reach(true);
  this->contact_.tell(false);
  const Bytes recorded = to_packet(this->contact_.last);
  this->run_(3000);
  this->contact_.tell(false);
  this->run_(3000);
  this->move_away_(this->contact_);  // So it is not verified any more
  this->lose_plug_();
  this->plug_.is_unplugged = this->plug_.hears_access_point = false;
  this->contact_.tell(true);
  this->run_(3000);
  this->contact_.is_heard = true;  // The radio takes the recording for the contact
  this->replay_(recorded, 500);
  this->contact_.is_heard = false;
  this->plug_.hears_access_point = true;
  this->plug_device_->request_status();
  this->run_(5000);
  EXPECT_EQ(opening, 200);
}

// It is no state that a newer one replaces
TEST_F(RouterTest, APressOverThePlugCountsAfterANewerMessage) {
  this->pair_both_();
  this->go_away_and_report_();
  this->set_reach_(true, true);
  this->lamp_.report_status();
  this->run_(3000);
  this->go_away_();
  this->lose_plug_();
  this->plug_.is_unplugged = this->plug_.hears_access_point = false;
  presses = 0;
  this->lamp_.press(1);
  this->run_(5000);  // Until the lamp and the plug gave up
  EXPECT_EQ(presses, 0);
  this->set_reach_(true, true);
  this->lamp_device_->request_status();
  this->run_(1000);
  this->plug_.hears_access_point = true;
  this->plug_device_->request_status();
  this->run_(5000);
  EXPECT_EQ(presses, 1);
}

// It may start something, so it is not used afterwards, as without the plug
TEST_F(RouterTest, DoesNotKeepAMessageOfACustomDevice) {
  this->pair_both_();
  this->motor_.sgtin = SGTIN_3;
  this->third_device_ = std::make_unique<Device>(DEVICE_3, ANY_TYPE, 3);
  this->hub_->register_device(this->third_device_.get());
  this->radio_.devices.push_back(&this->motor_);
  this->pair_number_(this->motor_, 2, QR_CODE_3);
  static int reports;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
  this->third_device_->add_on_message_callback(
      [](std::span<const uint8_t> message) { reports += (message[2] & 0x20) == 0; });
  this->move_away_(this->motor_);
  for (const bool is_known : {true, false}) {
    if (!is_known) {
      this->lose_plug_();
      this->plug_.is_unplugged = false;
    }
    reports = 0;
    this->motor_.report_status();
    this->run_(5000);
    EXPECT_EQ(reports, is_known);
  }
}

// Its silence is the only sign that it is gone, so what the plug passes on has to count as well
TEST_F(RouterTest, HearsAContactThatSleeps) {
  this->pair_both_();
  this->add_third_(this->contact_, 1, true);
  static bool is_heard;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
  is_heard = false;      // The lamp sets the other one
  this->third_device_->set_contact_publisher([](bool connected, float /*rssi*/) { is_heard = connected; });
  this->watch_contact_();
  for (const bool is_near : {false, true, false}) {
    this->contact_.set_reach(is_near);
    for (int i = 0; i < 4; i++) {
      this->contact_.tell(i % 2 == 0);
      this->run_(3000);
      EXPECT_EQ(opening, i % 2 == 0 ? 200 : 0) << is_near;
      this->run_(10 * 60 * 1000);
      EXPECT_TRUE(is_heard) << is_near;
    }
  }
  this->run_(6 * 60 * 1000);
  EXPECT_FALSE(is_heard);
  EXPECT_EQ(opening, -1);
}

// The plug does not hear the hub for an hour, and sends nothing meanwhile, so its proof has the next counter
TEST_F(RouterTest, AnOldPressDoesNotCountWhenThePlugIsKnown) {
  this->pair_both_();
  this->go_away_and_report_();
  this->plug_.hears_access_point = false;
  this->plug_device_->request_status();
  this->plug_device_->send_command({COMMAND_SET_LEVEL, 3, 0});
  this->run_(20000);
  this->plug_.last_forwarded.clear();
  this->lamp_.press(1);
  this->run_(20000);
  ASSERT_FALSE(this->plug_.last_forwarded.empty());
  const uint32_t counter = RoutedFrame(this->plug_.last_forwarded).counter();
  EXPECT_EQ(presses, 0);
  delay(60 * 60 * 1000);
  ASSERT_EQ(this->plug_.counter, counter + 1);
  this->plug_.counter_requests = 0;
  this->plug_.hears_access_point = true;
  this->plug_device_->request_status();
  this->run_(5000);
  EXPECT_GE(this->plug_.counter_requests, 1);
  EXPECT_EQ(presses, 0);
}

// The hub only keeps the last message until the plug is known
TEST_F(RouterTest, AsksForTheOtherMessages) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  this->go_away_and_report_();
  this->motor_.set_reach(false);
  this->radio_.is_polite = true;  // Or all tries of both can collide
  for (uint32_t pause = 0; pause < 300; pause += 25) {
    const bool on = !this->lamp_.relay;
    this->lose_plug_();
    this->plug_.is_unplugged = false;
    this->lamp_.switch_by_hand(on);
    this->run_(pause);
    this->motor_.report_status();
    this->run_(10000);
    EXPECT_EQ(this->relay_->state, on) << pause;
  }
}

// The plug needs longer than the board until it is back, and the lamp says nothing by itself. A plug that forgot the
// counter of the hub, or that was given up, has to be noticed first.
TEST_F(RouterTest, KnowsTheStateAfterAPowerFailure) {
  this->pair_both_();
  this->go_away_and_report_();
  for (const uint32_t boot : {1000, 3000, 6000, 15000}) {
    this->plug_.is_unplugged = true;
    is_connected = this->plug_.knows_counter = false;
    this->lamp_.relay = !this->lamp_.relay;
    this->restart_();
    this->run_(boot);
    this->plug_.is_unplugged = false;
    this->plug_.messages.clear();
    this->run_(20000);
    if (boot == 3000) {
      this->plug_device_->send_command({COMMAND_SET_LEVEL, 3, LEVEL_ON});
    } else if (boot > 3000) {
      this->plug_.look_for_routers(NETWORK_KEY);  // As it does every 10 minutes
    }
    this->run_(10000);
    EXPECT_EQ(this->relay_->state, this->lamp_.relay) << boot;
    EXPECT_TRUE(is_connected) << boot;
  }
}

// The hub does not hear the lamp, which hears the hub and answers its question
TEST_F(RouterTest, ARecordedProofDoesNotCount) {
  this->pair_both_();
  Recorder recorder{this->radio_};
  this->set_reach_(true, false);
  this->restart_();
  this->radio_.devices.push_back(&recorder);
  this->run_(20000);
  this->lamp_.switch_by_hand(true);
  this->run_(3000);
  this->lamp_.holds_back = true;  // So it sends the press again if the hub asks for its counter just then
  this->lamp_.press(1);
  this->run_until_([] { return presses != 0; });
  this->run_(3000);
  EXPECT_EQ(presses, 1);
  const Bytes proof = recorder.last[{Content::CONTENT_COUNTER, 1}];
  const Bytes on = recorder.last[{Content::CONTENT_APPLICATION, 5}];
  const Bytes press = recorder.last[{Content::CONTENT_APPLICATION, 0x88}];
  this->lamp_.switch_by_hand(false);
  this->run_(60000);
  this->set_reach_(false, true);  // The radio takes the recordings for the lamp
  for (const Bytes &packet : {proof, press, on}) {
    ASSERT_FALSE(packet.empty());
    this->replay_(packet, 100);
  }
  EXPECT_EQ(presses, 1);
  EXPECT_FALSE(this->relay_->state);
  this->radio_.devices.pop_back();
}

// It counts its presses from 0. It was out of reach, or only the plug reached it.
TEST_F(RouterTest, TheFirstPressAfterAPowerFailureCounts) {
  this->pair_both_();
  for (const bool has_plug : {false, true}) {
    this->plug_.is_unplugged = !has_plug;
    this->set_reach_(true, true);
    this->restart_();
    this->run_(5000);
    this->go_away_();
    if (has_plug) {
      this->lamp_.report_status();
    } else {
      this->relay_->control(true);
    }
    this->run_(20000);
    this->set_reach_(true, true);
    presses = this->lamp_.sequence = 0;
    this->lamp_.press(1);
    this->run_(3000);
    EXPECT_EQ(presses, 1) << has_plug;
  }
}

// The one that came over the plug, or without it but was not heard. Neither the lamp nor the plug sent anything since.
TEST_F(RouterTest, ARecordedPressDoesNotCountAgain) {
  this->pair_both_();
  this->go_away_and_report_();
  this->lamp_.press(1);
  this->run_until_([] { return presses == 1; });
  this->restart_(0);
  this->replay_(this->plug_.last_forwarded, 5000);
  EXPECT_EQ(presses, 1);
  this->set_reach_(true, true);
  this->lamp_.report_status();
  this->run_(5000);
  this->go_away_and_report_();
  this->lamp_.press(1);
  const Bytes press = to_packet(this->lamp_.last);
  this->run_(60000);
  EXPECT_EQ(presses, 2);
  this->set_reach_(true, true);
  this->replay_(press, 3000);
  EXPECT_EQ(presses, 2);
}

// The plug starts to count anew, and its proof has the counter after that of the recording
TEST_F(RouterTest, ARecordedPressDoesNotCountWhenThePlugCountsAnew) {
  this->pair_both_();
  this->go_away_and_report_();
  this->lamp_.press(1);
  this->run_(5000);
  ASSERT_EQ(presses, 1);
  const Bytes recorded = this->plug_.last_forwarded;
  this->plug_device_->request_status();
  this->run_(40000);  // The same press would be ignored for 30 s
  this->lose_plug_();
  this->plug_.is_unplugged = false;
  this->plug_.counter = RoutedFrame(recorded).counter() + 1;
  this->replay_(recorded, 5000);
  EXPECT_EQ(presses, 1);
}

// The same with a contact, which the hub cannot ask afterwards
TEST_F(RouterTest, ARecordedReportDoesNotCountWhenThePlugCountsAnew) {
  this->add_distant_contact_();
  this->contact_.tell(true);
  this->run_(5000);
  ASSERT_EQ(opening, 200);
  const Bytes recorded = this->plug_.last_forwarded;
  this->contact_.tell(false);
  this->run_(5000);
  this->lose_plug_();
  this->plug_.is_unplugged = false;
  this->plug_.counter = RoutedFrame(recorded).counter() + 1;
  this->replay_(recorded, 5000);
  EXPECT_EQ(opening, 0);
}

// The hub heard it before it knew the counter of the plug, which it then asks for
TEST_F(RouterTest, ARecordingDoesNotMakeAnOldPressLookNew) {
  this->pair_both_();
  for (const uint32_t wait : {1000, 15000}) {
    this->go_away_and_report_();
    this->lose_plug_();
    this->plug_.is_unplugged = false;
    presses = 0;
    this->radio_.lose_from_access_point = 100000;
    this->lamp_.press(1);
    this->run_(wait);
    EXPECT_EQ(presses, 0);
    this->radio_.lose_from_access_point = 0;
    this->replay_(this->plug_.last_forwarded, 5000);
    EXPECT_EQ(presses, wait < 10000 ? 1 : 0);
    this->set_reach_(true, true);
    this->lamp_.report_status();
    this->run_(20000);
  }
}

// The plug is no other way to the plug
TEST_F(RouterTest, GivesUpThePlugItselfAtOnce) {
  this->pair_both_();
  this->plug_.is_unplugged = true;
  this->radio_.sent.clear();
  this->plug_device_->send_command({COMMAND_SET_LEVEL, 3, LEVEL_ON});
  this->run_(20000);
  EXPECT_EQ(this->radio_.sent.size(), 8u);
}

// Also when it only ignores a command
TEST_F(RouterTest, RepeatsACommandForThePlugAsOftenAsForOthers) {
  this->pair_both_();
  this->plug_.ignored = 1000;
  this->plug_.commands = 0;
  this->plug_device_->set_status_publisher(
      [](const Status &status) { return is_command_ignored(status, find_relay_state(router, status)); });
  this->plug_device_->send_command({COMMAND_SET_LEVEL, 3, LEVEL_ON});
  this->run_(60000);
  EXPECT_EQ(this->plug_.commands, 2);
}

// The plug still has the last step of a setting when a command replaces it. The lamp then waits for no other step.
TEST_F(RouterTest, StartsASettingAgainAfterACommand) {
  this->pair_both_();
  this->go_away_and_report_();
  this->lamp_setting_->set(2);
  this->run_until_([this] { return this->lamp_.last_kind == 8; });
  this->plug_.is_searching = true;
  this->run_(1000);
  this->control_(true, 20000);
  this->expect_state_(true);
  EXPECT_EQ((this->lamp_.memory[{3, 1, 0x91}]), 2);
}

// The lamp hears the hub, which does not hear it. So the answer comes over the plug, but not at once.
TEST_F(RouterTest, WaitsForTheAnswerToATimeOverThePlug) {
  this->pair_both_();
  int more = 0;
  for (int i = 0; i < 30; i++) {
    this->set_reach_(true, true);
    this->lamp_.report_status();
    this->run_(3000);
    this->wait_for_free_commands_();
    this->set_reach_(true, false);
    this->lamp_.commands = 0;
    this->lamp_device_->turn_on_for(3000);
    this->run_(20000);
    more += this->lamp_.commands - 1;
  }
  EXPECT_EQ(more, 0);
}

// The lamp is in reach again just before the last step, so its answer has to be proven
TEST_F(RouterTest, ARefusedSettingIsNotStored) {
  this->pair_both_();
  this->go_away_and_report_();
  this->lamp_setting_->set_value_publisher([](uint16_t /*value*/) { ADD_FAILURE(); });
  this->lamp_setting_->set(2);
  this->run_until_([this] { return this->lamp_.last_kind == 8; });
  this->lamp_.refuses = true;
  this->run_until_([this] { return this->lamp_.last_kind == 6; });
  this->set_reach_(true, true);
  this->run_(20000);
}

// Anyone can record a frame and send it again, also one that did not arrive
TEST_F(RouterTest, RecordedMessagesChangeNothing) {
  this->pair_both_();
  this->go_away_and_report_();
  std::vector<Bytes> recorded{this->lamp_.switch_by_hand(true)};
  this->run_(3000);
  recorded.push_back(this->plug_.last_forwarded);
  this->lamp_.switch_by_hand(false);
  this->run_(3000);
  this->lamp_.press(1);
  recorded.push_back(to_packet(this->lamp_.last));
  this->run_(60000);
  recorded.push_back(this->plug_.last_forwarded);
  EXPECT_EQ(presses, 1);
  for (int i = 0; i < 4; i++) {
    if (i == 1)
      std::ranges::reverse(recorded);
    this->set_reach_(i == 1, true);  // Then the lamp proves its counter. The hub always hears the recordings.
    if (i == 3) {                    // The hub does not know the counter of the plug any more
      this->lose_plug_();
    }
    for (const Bytes &packet : recorded) {
      this->replay_(packet, 5000);
      EXPECT_FALSE(this->relay_->state);
      EXPECT_EQ(presses, 1);
    }
  }
}

// Whether only one side hears the other, none or both
TEST_F(RouterTest, WorksWhenOneFrameInTenIsLost) {
  this->pair_both_();
  this->radio_.loss = 0.1;
  int wrong = 0;
  for (int i = 0; i < 200; i++) {
    this->set_reach_((i & 2) != 0, (i & 4) != 0);
    this->control_(i % 2 == 0, 40000);
    wrong += this->lamp_.relay != (i % 2 == 0) || this->relay_->state != this->lamp_.relay;
  }
  EXPECT_LE(wrong, 2);
  EXPECT_LE(this->lost_, 2);
  EXPECT_LE(this->lamp_.commands, 210);
}

// By an automation that got stuck. The plug does not reach the lamp, is gone, or passes on stops, which are not
// limited.
TEST_F(RouterTest, LeavesAirtimeAndKeepsToTheDutyCycle) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  this->motor_.set_reach(false);
  this->go_away_();
  for (int i = 0; i < 3; i++) {
    this->plug_.reaches_no_device = i == 0;
    this->plug_.is_unplugged = i == 1;
    this->plug_.look_for_routers(NETWORK_KEY);
    delay(70 * 60 * 1000);
    this->run_(5000);
    this->radio_.sent.clear();
    for (int ms = 0; ms < 40 * 60 * 1000; ms += 333) {
      if (i == 2)
        this->third_device_->send_command({COMMAND_STOP, 4});
      this->control_(ms % 2 == 0, 333);
    }
    static constexpr uint32_t LIMITS_MS[] = {5000, 9000, 36000};
    EXPECT_LT(this->radio_.sent_us() / 1000, LIMITS_MS[i]);
  }
}

// The answer can come directly, over the plug, or both. The plug can be slow, and a stop interrupts each of them.
TEST_F(RouterTest, ATimeDoesNotRunTwice) {
  this->pair_both_();
  this->add_third_(this->motor_, 3);
  int more = 0, late = 0;
  for (int i = 0; i < 16; i++) {
    for (uint32_t pause = 0; pause < 3000; pause += 230) {
      this->go_away_and_report_();
      this->wait_for_free_commands_();
      if ((i & 1) != 0) {  // The hub tries it directly first
        this->set_reach_(true, true);
        this->lamp_.report_status();
        this->run_(3000);
      }
      this->set_reach_((i & 2) != 0, (i & 4) != 0);
      this->plug_.is_searching = (i & 8) != 0;
      this->lamp_.commands = 0;
      this->lamp_device_->turn_on_for(3000);
      this->run_(pause);
      late += this->stop_motor_(this->motor_) > 700;
      this->run_(20000);
      EXPECT_GE(this->lamp_.commands, 1) << i << ", " << pause;
      this->expect_state_(false);
      more += this->lamp_.commands - 1;
      this->plug_.is_searching = false;
      this->run_(3000);
    }
  }
  // Of 224. Very rarely, all answers collide until the time is over, or all tries of a stop.
  EXPECT_LE(more, 3);
  EXPECT_LE(late, 11);
}

// Nothing in it counts for the router itself
TEST(HomematicIPFrame, IsPassedOn) {
  const auto to_router = [](size_t size) {
    return Frame::encrypted(ACCESS_POINT, DEVICE, Content::CONTENT_APPLICATION, Bytes(size, 1), 1, NETWORK_KEY,
                            DEVICE_2);
  };
  EXPECT_EQ(to_router(41).destination(), DEVICE_2);
  EXPECT_EQ(to_packet(to_router(41)).size(), Frame::MAX_SIZE);
  EXPECT_TRUE(to_router(42).empty());
  Frame frame;
  EXPECT_FALSE(frame.decode(to_packet(to_router(3))));  // An access point is no router
  const Bytes message{0x30, 1, 2};
  ASSERT_TRUE(frame.decode(to_packet(
      RoutedFrame(DEVICE_2, ACCESS_POINT, DEVICE, Content::CONTENT_NETWORK_MANAGEMENT, message, 1, NETWORK_KEY))));
  ASSERT_TRUE(frame.decrypt(NETWORK_KEY));
  EXPECT_EQ(frame.source(), DEVICE_2);
  EXPECT_EQ(frame.origin(), DEVICE);
  EXPECT_TRUE(std::ranges::equal(frame.payload(), message));
  EXPECT_EQ(frame.forwarded_content(), Content::CONTENT_NETWORK_MANAGEMENT);
  EXPECT_FALSE(confirms_pairing(frame));
}

}  // namespace esphome::homematicip::testing
#endif  // USE_HOST
