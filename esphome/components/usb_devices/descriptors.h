#pragma once

// Reads the class codes and the name of a device from its descriptors. Works on the raw descriptor bytes, so it
// needs neither the USB Host library nor an ESP32 and the unit tests run it on the host.

#include "esphome/core/helpers.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace esphome::usb_devices {

static constexpr size_t USB_DEVICES_NAME_SIZE = 64;

// Bits of DeviceDescription::class_bits, in the order the labels are shown
enum ClassBit : uint8_t {
  CLASS_BIT_KEYBOARD,
  CLASS_BIT_MOUSE,
  CLASS_BIT_HID,
  CLASS_BIT_AUDIO,
  CLASS_BIT_SERIAL,
  CLASS_BIT_PRINTER,
  CLASS_BIT_MASS_STORAGE,
  CLASS_BIT_HUB,
  CLASS_BIT_SMART_CARD,
  CLASS_BIT_VIDEO,
  CLASS_BIT_WIRELESS,
  CLASS_BIT_VENDOR,
  CLASS_BIT_COUNT,
};

// USB-IF class codes
static constexpr uint8_t USB_CLASS_CODE_PER_INTERFACE = 0x00;
static constexpr uint8_t USB_CLASS_CODE_AUDIO = 0x01;
static constexpr uint8_t USB_CLASS_CODE_COMM = 0x02;
static constexpr uint8_t USB_CLASS_CODE_HID = 0x03;
static constexpr uint8_t USB_CLASS_CODE_PRINTER = 0x07;
static constexpr uint8_t USB_CLASS_CODE_MASS_STORAGE = 0x08;
static constexpr uint8_t USB_CLASS_CODE_HUB = 0x09;
static constexpr uint8_t USB_CLASS_CODE_CDC_DATA = 0x0A;
static constexpr uint8_t USB_CLASS_CODE_SMART_CARD = 0x0B;
static constexpr uint8_t USB_CLASS_CODE_VIDEO = 0x0E;
static constexpr uint8_t USB_CLASS_CODE_WIRELESS = 0xE0;
static constexpr uint8_t USB_CLASS_CODE_VENDOR = 0xFF;
// HID interface with the boot subclass: protocol 1 is a keyboard, 2 a mouse
static constexpr uint8_t HID_SUBCLASS_BOOT = 0x01;
static constexpr uint8_t HID_PROTOCOL_KEYBOARD = 0x01;
static constexpr uint8_t HID_PROTOCOL_MOUSE = 0x02;

// Byte offsets in the standard descriptors (USB 2.0 chapter 9)
static constexpr size_t DESC_HEADER_SIZE = 2;  // bLength, bDescriptorType
static constexpr uint8_t DESC_TYPE_INTERFACE = 0x04;
static constexpr size_t DEVICE_DESC_CLASS = 4;         // bDeviceClass, bDeviceSubClass, bDeviceProtocol
static constexpr size_t CONFIG_DESC_TOTAL_LENGTH = 2;  // wTotalLength, little endian
static constexpr size_t INTF_DESC_SIZE = 9;
static constexpr size_t INTF_DESC_CLASS = 5;  // bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol

struct ClassCode {
  uint8_t code;
  uint8_t bit;
};

static constexpr ClassCode CLASS_CODES[] = {
    {USB_CLASS_CODE_AUDIO, CLASS_BIT_AUDIO},
    {USB_CLASS_CODE_COMM, CLASS_BIT_SERIAL},
    {USB_CLASS_CODE_HID, CLASS_BIT_HID},
    {USB_CLASS_CODE_PRINTER, CLASS_BIT_PRINTER},
    {USB_CLASS_CODE_MASS_STORAGE, CLASS_BIT_MASS_STORAGE},
    {USB_CLASS_CODE_HUB, CLASS_BIT_HUB},
    {USB_CLASS_CODE_CDC_DATA, CLASS_BIT_SERIAL},
    {USB_CLASS_CODE_SMART_CARD, CLASS_BIT_SMART_CARD},
    {USB_CLASS_CODE_VIDEO, CLASS_BIT_VIDEO},
    {USB_CLASS_CODE_WIRELESS, CLASS_BIT_WIRELESS},
    {USB_CLASS_CODE_VENDOR, CLASS_BIT_VENDOR},
};

// What the descriptors say about a device
struct DeviceDescription {
  uint16_t class_bits;  // one bit per ClassBit
  uint8_t other_class;  // first interface class without a label, 0 when there is none
  char name[USB_DEVICES_NAME_SIZE];

  bool is_hub() const { return (this->class_bits & (1u << CLASS_BIT_HUB)) != 0; }
};

inline void add_class(DeviceDescription &desc, uint8_t code, uint8_t subclass, uint8_t protocol) {
  if (code == USB_CLASS_CODE_HID && subclass == HID_SUBCLASS_BOOT &&
      (protocol == HID_PROTOCOL_KEYBOARD || protocol == HID_PROTOCOL_MOUSE)) {
    desc.class_bits |= 1u << (protocol == HID_PROTOCOL_KEYBOARD ? CLASS_BIT_KEYBOARD : CLASS_BIT_MOUSE);
    return;
  }
  for (const auto &c : CLASS_CODES) {
    if (c.code == code) {
      desc.class_bits |= 1u << c.bit;
      return;
    }
  }
  if (desc.other_class == 0)
    desc.other_class = code;
}

/// Reads the classes from the device descriptor `dev` and every interface descriptor of the configuration
/// descriptor `cfg` (null when it could not be read): composite devices report class 0 or 0xEF on device level and
/// have their functions in the interfaces. Returns the offset of a malformed descriptor in `cfg`, whose interfaces
/// after it are ignored, or -1.
inline int read_classes(DeviceDescription &desc, const uint8_t *dev, const uint8_t *cfg) {
  int malformed = -1;
  if (dev[DEVICE_DESC_CLASS] == USB_CLASS_CODE_HUB)
    add_class(desc, USB_CLASS_CODE_HUB, 0, 0);
  if (cfg != nullptr) {
    // Walked by hand: the esp-usb helper does not check that a descriptor's bLength fits in the bytes left
    const size_t total = encode_uint16(cfg[CONFIG_DESC_TOTAL_LENGTH + 1], cfg[CONFIG_DESC_TOTAL_LENGTH]);
    for (size_t offset = 0; offset + DESC_HEADER_SIZE <= total;) {
      const uint8_t *d = cfg + offset;
      const uint8_t length = d[0];
      const bool interface = d[1] == DESC_TYPE_INTERFACE;
      if (length < DESC_HEADER_SIZE || length > total - offset || (interface && length < INTF_DESC_SIZE)) {
        malformed = static_cast<int>(offset);
        break;
      }
      if (interface)
        add_class(desc, d[INTF_DESC_CLASS], d[INTF_DESC_CLASS + 1], d[INTF_DESC_CLASS + 2]);
      offset += length;
    }
  }
  if (desc.class_bits == 0 && desc.other_class == 0 && dev[DEVICE_DESC_CLASS] != USB_CLASS_CODE_PER_INTERFACE)
    add_class(desc, dev[DEVICE_DESC_CLASS], dev[DEVICE_DESC_CLASS + 1], dev[DEVICE_DESC_CLASS + 2]);
  return malformed;
}

/// Copies the UTF-16 string descriptor `str` (may be null) as ASCII and returns its length. Control characters (some
/// devices pad with NULs) and the no-break space become one space, without leading or trailing spaces; other
/// characters become '?'.
inline size_t copy_string(char *buf, size_t size, const uint8_t *str) {
  size_t pos = 0;
  if (str == nullptr || str[0] <= DESC_HEADER_SIZE)
    return pos;
  const size_t chars = (str[0] - DESC_HEADER_SIZE) / 2;
  for (size_t i = 0; i < chars && pos + 1 < size; i++) {
    const uint16_t c = encode_uint16(str[DESC_HEADER_SIZE + 2 * i + 1], str[DESC_HEADER_SIZE + 2 * i]);
    if (c <= ' ' || c == 0x00A0) {
      if (pos > 0 && buf[pos - 1] != ' ')
        buf[pos++] = ' ';
    } else {
      buf[pos++] = c < 127 ? static_cast<char>(c) : '?';
    }
  }
  while (pos > 0 && buf[pos - 1] == ' ')
    pos--;
  buf[pos] = '\0';
  return pos;
}

/// Sets the name to the product string, with the manufacturer in front when the product does not contain it
inline void read_name(DeviceDescription &desc, const uint8_t *manufacturer, const uint8_t *product_str) {
  char product[USB_DEVICES_NAME_SIZE] = "";
  copy_string(product, sizeof(product), product_str);
  size_t pos = copy_string(desc.name, sizeof(desc.name), manufacturer);
  if (pos > 0 && strstr(product, desc.name) != nullptr)
    pos = 0;
  if (pos > 0 && product[0] != '\0' && pos + 1 < sizeof(desc.name))
    desc.name[pos++] = ' ';
  snprintf(desc.name + pos, sizeof(desc.name) - pos, "%s", product);
  if (desc.name[0] == '\0')
    snprintf(desc.name, sizeof(desc.name), "%s", desc.is_hub() ? "USB Hub" : "Unknown device");
}

}  // namespace esphome::usb_devices
