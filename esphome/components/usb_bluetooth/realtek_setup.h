#pragma once

#include "esphome/core/defines.h"

#ifdef USE_USB_BLUETOOTH_REALTEK

#include "esphome/core/helpers.h"
#include "vendor_setup.h"

#include <span>

namespace esphome::usb_bluetooth {

/// Downloads firmware into a Realtek controller that still runs its ROM, as Linux
/// drivers/bluetooth/btrtl.c does.
class RealtekSetup final : public VendorSetup {
 public:
  /// hci_revision: the HCI revision the chip the firmware is for reports on its ROM, or 0 to not check it.
  explicit RealtekSetup(uint16_t hci_revision = 0) : hci_revision_(hci_revision) {}

  /// The bytes downloaded into a controller with this LMP subversion and ROM version.
  struct Image {
    const uint8_t *data;
    size_t length;
    uint16_t lmp_subversion;
    uint8_t rom_version;
  };

  /// Storage for the images, sized by code generation.
  void set_firmware_storage(std::span<Image> storage) { this->images_.init(storage); }
  /// The image for one ROM version of the chip with this LMP subversion, prepared by realtek.py.
  void add_firmware(uint16_t lmp_subversion, uint8_t rom_version, const uint8_t *data, size_t length) {
    this->images_.push_back({data, length, lmp_subversion, rom_version});
  }

  Result start(HciCommandSender &sender, const HciVersion &version) override;
  Result on_command_complete(HciCommandSender &sender, const uint8_t *params, size_t len) override;
  void on_version_changed(const HciVersion &version) override;
  void dump_config() override;

 protected:
  void send_fragment_(HciCommandSender &sender);

  StaticFixedVector<Image> images_;
  // The image being downloaded; null while the ROM version is read
  const Image *image_{nullptr};
  uint32_t fragment_{0};
  uint32_t fragment_count_{0};
  // The LMP subversion of the ROM, to check that the download took
  uint16_t rom_lmp_subversion_{0};
  // The ROM HCI revision of the chip the firmware is for; 0 when not checked
  const uint16_t hci_revision_;
  // The ROM version of the controller connected last, or -1 when it was not read
  int16_t rom_version_{-1};
  // The index byte of the fragment sent last
  uint8_t index_{0};
};

}  // namespace esphome::usb_bluetooth

#endif
