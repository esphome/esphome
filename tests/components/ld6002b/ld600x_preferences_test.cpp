#ifdef USE_HOST
#include <array>

#include "common.h"

namespace esphome::ld6002b::testing {

namespace {

class EntityIdentity : public EntityBase {
 public:
  static void configure(EntityBase &entity, const char *name, uint32_t hash) {
    auto configure = &EntityIdentity::configure_entity_;
    (entity.*configure)(name, hash, 0);
  }
};

/// A hub with only the OTA version text sensor and the area select, as after a reboot. Every instance gives the
/// two entities the same identities, which differ from each other, so each keeps its own preference key.
struct BootedHub {
  BootedHub() {
    EntityIdentity::configure(this->ota_version, "OTA Version", 0x0A000001);
    EntityIdentity::configure(this->area_id, "Area ID", 0x0A000002);
    this->area_options.fill("area");
    this->area_id.traits.set_options_static(this->area_options.data(), this->area_options.size());
    this->hub.set_uart_parent(&this->uart);
    this->hub.set_frame_buffer(this->frame_buffer, sizeof(this->frame_buffer));
    this->hub.set_ota_version_text_sensor(&this->ota_version);
    this->hub.set_area_id_select(&this->area_id);
    this->hub.setup();
    // The preferences load in setup()'s boot timeout
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    App.scheduler.call(millis());
  }

  void feed(const std::vector<uint8_t> &bytes) {
    this->uart.rx.insert(this->uart.rx.end(), bytes.begin(), bytes.end());
    this->hub.loop();
  }

  MockUARTComponent uart;
  uint8_t frame_buffer[ld600x::DEFAULT_MAX_DATA_LEN]{};
  std::array<const char *, ld600x::AREA_ID_COUNT> area_options{};
  text_sensor::TextSensor ota_version;
  TestSelect area_id;
  LD6002BComponent hub;
};

}  // namespace

TEST_F(LD6002BTest, OtaVersionAndAreaSelectionAreRestoredAfterReboot) {
  {
    BootedHub first;
    first.feed(tf_frame(TYPE_QUERY_VERSION, {0x00, 0x01, 0x02, 0x03}));
    // Index 1 is not the default the hub picks when nothing is stored
    ASSERT_TRUE(first.hub.set_select_value(&first.area_id, 1));
  }
  // Write the values to the preference file and start an empty manager that reads it back, as a reboot does
  ASSERT_TRUE(this->prefs_.sync());
  this->prefs_ = host::HostPreferences();

  BootedHub rebooted;
  EXPECT_EQ(rebooted.ota_version.get_state(), "1.2.3");
  EXPECT_EQ(rebooted.area_id.active_index(), 1u);
}

}  // namespace esphome::ld6002b::testing

#endif  // USE_HOST
