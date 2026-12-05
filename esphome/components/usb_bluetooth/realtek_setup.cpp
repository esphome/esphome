#include "realtek_setup.h"

#ifdef USE_USB_BLUETOOTH_REALTEK

#include "esphome/core/log.h"

#include <cstring>

namespace esphome::usb_bluetooth {

ESPHOME_LOG_TAG(TAG, "usb_bluetooth.realtek");

// Vendor commands, as used by Linux drivers/bluetooth/btrtl.c
static constexpr uint16_t OP_DOWNLOAD = 0xFC20;
static constexpr uint16_t OP_READ_ROM_VERSION = 0xFC6D;
static constexpr size_t FRAGMENT_SIZE = 252;

VendorSetup::Result RealtekSetup::start(HciCommandSender &sender, const HciVersion &version) {
  this->image_ = nullptr;
  this->rom_version_ = -1;
  if (version.manufacturer != HCI_MANUFACTURER_REALTEK) {
    ESP_LOGI(TAG, "Not a Realtek controller (manufacturer %u): firmware not downloaded", version.manufacturer);
    return Result::RESULT_SKIPPED;
  }
  // A controller on its ROM reports the LMP subversion of its chip, a patched one that of its firmware
  bool for_chip = false;
  for (const auto &image : this->images_)
    for_chip |= image.lmp_subversion == version.lmp_subversion;
  if (!for_chip) {
    ESP_LOGW(TAG,
             "Controller reports LMP subversion 0x%04X, the firmware is for 0x%04X: not downloaded. Expected if it "
             "already runs this firmware, otherwise the file is for another chip",
             version.lmp_subversion, this->images_.empty() ? 0 : this->images_[0].lmp_subversion);
    return Result::RESULT_SKIPPED;
  }
  this->rom_lmp_subversion_ = version.lmp_subversion;
  sender.send_vendor_command(OP_READ_ROM_VERSION, nullptr, 0);
  return Result::RESULT_PENDING;
}

VendorSetup::Result RealtekSetup::on_command_complete(HciCommandSender &sender, const uint8_t *params, size_t len) {
  if (len < 1) {
    ESP_LOGE(TAG, "Empty answer from the controller");
    return Result::RESULT_FAILED;
  }
  if (this->image_ == nullptr) {
    const uint8_t rom_version = params[0];
    this->rom_version_ = rom_version;
    for (const auto &image : this->images_) {
      if (image.lmp_subversion == this->rom_lmp_subversion_ && image.rom_version == rom_version)
        this->image_ = &image;
    }
    if (this->image_ == nullptr) {
      // On its ROM the controller does not work on the air
      ESP_LOGE(TAG, "The firmware has no patch for ROM version %u", rom_version);
      return Result::RESULT_FAILED;
    }
    ESP_LOGD(TAG, "ROM version %u: downloading %u bytes", rom_version, static_cast<unsigned>(this->image_->length));
    this->fragment_ = 0;
    this->fragment_count_ = this->image_->length / FRAGMENT_SIZE + 1;
    this->send_fragment_(sender);
    return Result::RESULT_PENDING;
  }
  // The answer carries the index of the fragment taken. Every fragment has the same opcode, so a
  // stale answer would otherwise skip a fragment.
  if ((params[0] & 0x7F) != (this->index_ & 0x7F)) {
    ESP_LOGE(TAG, "Download fragment %u not acknowledged", static_cast<unsigned>(this->fragment_));
    return Result::RESULT_FAILED;
  }
  if (++this->fragment_ < this->fragment_count_) {
    this->send_fragment_(sender);
    return Result::RESULT_PENDING;
  }
  this->image_ = nullptr;
  return Result::RESULT_DONE;
}

// Fragments of FRAGMENT_SIZE bytes, the last one flagged 0x80 and carrying the remainder; the
// index runs 0..0x7F and then wraps to 1, as rtl_download_firmware() in btrtl.c does.
void RealtekSetup::send_fragment_(HciCommandSender &sender) {
  const uint32_t i = this->fragment_;
  this->index_ = i <= 0x7F ? static_cast<uint8_t>(i) : static_cast<uint8_t>((i - 0x80) % 0x7F + 1);
  size_t take = FRAGMENT_SIZE;
  if (i + 1 == this->fragment_count_) {
    this->index_ |= 0x80;
    take = this->image_->length % FRAGMENT_SIZE;
  }
  uint8_t params[1 + FRAGMENT_SIZE];
  params[0] = this->index_;
  memcpy(params + 1, this->image_->data + i * FRAGMENT_SIZE, take);
  sender.send_vendor_command(OP_DOWNLOAD, params, 1 + take);
}

void RealtekSetup::on_version_changed(const HciVersion &version) {
  if (version.lmp_subversion == this->rom_lmp_subversion_) {
    // Linux btrtl does not check this either; the controller may still work
    ESP_LOGW(TAG, "Controller still reports its ROM version after the download (LMP subversion 0x%04X)",
             version.lmp_subversion);
  } else {
    ESP_LOGI(TAG, "Firmware loaded: revision 0x%04X, LMP subversion 0x%04X", version.hci_revision,
             version.lmp_subversion);
  }
}

void RealtekSetup::dump_config() {
  ESP_LOGCONFIG(TAG, "  Realtek firmware images: %u", static_cast<unsigned>(this->images_.size()));
  if (this->rom_version_ >= 0) {
    ESP_LOGCONFIG(TAG, "  Realtek ROM: LMP subversion 0x%04X, ROM version %d", this->rom_lmp_subversion_,
                  this->rom_version_);
  }
}

}  // namespace esphome::usb_bluetooth

#endif
