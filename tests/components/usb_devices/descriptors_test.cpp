#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "esphome/components/usb_devices/descriptors.h"

namespace esphome::usb_devices::testing {

using Bytes = std::vector<uint8_t>;

static constexpr uint16_t class_bit(ClassBit b) { return 1u << b; }

// A device descriptor with only the class fields filled in
static Bytes device(uint8_t cls, uint8_t subclass = 0, uint8_t protocol = 0) {
  Bytes d(18, 0);
  d[0] = 18;
  d[1] = 0x01;
  d[4] = cls;
  d[5] = subclass;
  d[6] = protocol;
  return d;
}

static Bytes interface(uint8_t cls, uint8_t subclass = 0, uint8_t protocol = 0) {
  return {9, DESC_TYPE_INTERFACE, 0, 0, 1, cls, subclass, protocol, 0};
}

static Bytes endpoint() { return {7, 0x05, 0x81, 0x03, 8, 0, 10}; }

// A configuration descriptor holding the given descriptors, wTotalLength set to its size
static Bytes config(const std::vector<Bytes> &descriptors) {
  Bytes c{9, 0x02, 0, 0, 1, 1, 0, 0x80, 50};
  for (const auto &d : descriptors)
    c.insert(c.end(), d.begin(), d.end());
  c[2] = c.size() & 0xFF;
  c[3] = c.size() >> 8;
  return c;
}

// A string descriptor of UTF-16 code units
static Bytes string_desc(const std::u16string &s) {
  Bytes d{static_cast<uint8_t>(2 + 2 * s.size()), 0x03};
  for (char16_t c : s) {
    d.push_back(c & 0xFF);
    d.push_back(c >> 8);
  }
  return d;
}

static const uint8_t *ptr(const Bytes &b) { return b.empty() ? nullptr : b.data(); }

struct ClassCase {
  const char *name;
  Bytes dev;
  Bytes cfg;  // empty: the configuration descriptor could not be read
  uint16_t class_bits;
  uint8_t other_class;
  int malformed;
};

static const ClassCase CLASS_CASES[] = {
    {"composite_device", device(0xEF, 0x02, 0x01),
     config({interface(USB_CLASS_CODE_AUDIO), endpoint(), interface(USB_CLASS_CODE_HID), endpoint(),
             interface(USB_CLASS_CODE_COMM), interface(USB_CLASS_CODE_CDC_DATA), endpoint()}),
     class_bit(CLASS_BIT_AUDIO) | class_bit(CLASS_BIT_HID) | class_bit(CLASS_BIT_SERIAL), 0, -1},
    {"boot_keyboard", device(0),
     config({interface(USB_CLASS_CODE_HID, HID_SUBCLASS_BOOT, HID_PROTOCOL_KEYBOARD), endpoint()}),
     class_bit(CLASS_BIT_KEYBOARD), 0, -1},
    {"boot_mouse", device(0),
     config({interface(USB_CLASS_CODE_HID, HID_SUBCLASS_BOOT, HID_PROTOCOL_MOUSE), endpoint()}),
     class_bit(CLASS_BIT_MOUSE), 0, -1},
    {"hub", device(USB_CLASS_CODE_HUB), config({interface(USB_CLASS_CODE_HUB), endpoint()}), class_bit(CLASS_BIT_HUB),
     0, -1},
    {"unlabelled_class", device(0), config({interface(0xDC), interface(0xFE)}), 0, 0xDC, -1},
    {"no_config_uses_device_class", device(USB_CLASS_CODE_MASS_STORAGE), {}, class_bit(CLASS_BIT_MASS_STORAGE), 0, -1},
    {"no_config_per_interface", device(USB_CLASS_CODE_PER_INTERFACE), {}, 0, 0, -1},
    // The descriptor at offset 18 is malformed; the mass storage interface after it is ignored
    {"length_zero", device(0),
     config({interface(USB_CLASS_CODE_HID, HID_SUBCLASS_BOOT, HID_PROTOCOL_KEYBOARD),
             {0, 0x05},
             interface(USB_CLASS_CODE_MASS_STORAGE)}),
     class_bit(CLASS_BIT_KEYBOARD), 0, 18},
    {"length_one", device(0),
     config({interface(USB_CLASS_CODE_HID, HID_SUBCLASS_BOOT, HID_PROTOCOL_KEYBOARD),
             {1, 0x05},
             interface(USB_CLASS_CODE_MASS_STORAGE)}),
     class_bit(CLASS_BIT_KEYBOARD), 0, 18},
    {"length_past_end", device(0),
     config(
         {interface(USB_CLASS_CODE_HID, HID_SUBCLASS_BOOT, HID_PROTOCOL_KEYBOARD), {9, DESC_TYPE_INTERFACE, 0, 0, 1}}),
     class_bit(CLASS_BIT_KEYBOARD), 0, 18},
    {"cut_off_interface", device(0),
     config({interface(USB_CLASS_CODE_HID, HID_SUBCLASS_BOOT, HID_PROTOCOL_KEYBOARD),
             {5, DESC_TYPE_INTERFACE, 0, 0, 1},
             interface(USB_CLASS_CODE_MASS_STORAGE)}),
     class_bit(CLASS_BIT_KEYBOARD), 0, 18},
    // Nothing readable in the interfaces, so the device class is used
    {"malformed_first_falls_back_to_device_class", device(USB_CLASS_CODE_VENDOR), config({{0, 0x05}}),
     class_bit(CLASS_BIT_VENDOR), 0, 9},
};

class ReadClassesTest : public ::testing::TestWithParam<ClassCase> {};

TEST_P(ReadClassesTest, ReadsTheClasses) {
  const auto &c = GetParam();
  DeviceDescription desc{};
  EXPECT_EQ(read_classes(desc, c.dev.data(), ptr(c.cfg)), c.malformed);
  EXPECT_EQ(desc.class_bits, c.class_bits);
  EXPECT_EQ(desc.other_class, c.other_class);
}

INSTANTIATE_TEST_SUITE_P(UsbDevices, ReadClassesTest, ::testing::ValuesIn(CLASS_CASES),
                         [](const ::testing::TestParamInfo<ClassCase> &info) { return info.param.name; });

struct StringCase {
  const char *name;
  Bytes desc;  // empty: no string descriptor
  std::string expected;
};

static const StringCase STRING_CASES[] = {
    {"plain", string_desc(u"Receiver"), "Receiver"},
    {"nul_padding", string_desc(std::u16string(u"Pad\0\0\0", 6)), "Pad"},
    {"no_break_space_and_control_padding", string_desc(u"\u00A0 Two\u00A0\u00A0\tWords \u00A0"), "Two Words"},
    {"non_ascii", string_desc(u"Caf\u00E9 \u2122\u007F~"), "Caf? ??~"},
    {"empty", string_desc(u""), ""},
    {"missing", {}, ""},
    // Fills the 64-byte buffer: 63 characters and the terminator
    {"fills_buffer", string_desc(std::u16string(100, u'A')), std::string(USB_DEVICES_NAME_SIZE - 1, 'A')},
};

class CopyStringTest : public ::testing::TestWithParam<StringCase> {};

TEST_P(CopyStringTest, CopiesAsAscii) {
  const auto &c = GetParam();
  char buf[USB_DEVICES_NAME_SIZE];
  memset(buf, 'x', sizeof(buf));
  buf[0] = '\0';
  EXPECT_EQ(copy_string(buf, sizeof(buf), ptr(c.desc)), c.expected.size());
  EXPECT_EQ(std::string(buf), c.expected);
}

INSTANTIATE_TEST_SUITE_P(UsbDevices, CopyStringTest, ::testing::ValuesIn(STRING_CASES),
                         [](const ::testing::TestParamInfo<StringCase> &info) { return info.param.name; });

struct NameCase {
  const char *name;
  Bytes manufacturer;
  Bytes product;
  uint16_t class_bits;
  std::string expected;
};

static const NameCase NAME_CASES[] = {
    {"manufacturer_and_product", string_desc(u"Logitech"), string_desc(u"USB Receiver"), 0, "Logitech USB Receiver"},
    {"product_contains_manufacturer", string_desc(u"Logitech"), string_desc(u"Logitech USB Receiver"), 0,
     "Logitech USB Receiver"},
    {"manufacturer_only", string_desc(u"Logitech"), {}, 0, "Logitech"},
    {"product_only", {}, string_desc(u"USB Receiver"), 0, "USB Receiver"},
    {"padding_only", string_desc(std::u16string(u"\0\0", 2)), string_desc(u"\u00A0"), 0, "Unknown device"},
    {"unnamed_device", {}, {}, 0, "Unknown device"},
    {"unnamed_hub", {}, {}, class_bit(CLASS_BIT_HUB), "USB Hub"},
    // 40 + space + 40 characters, cut at the 64-byte buffer
    {"fills_buffer", string_desc(std::u16string(40, u'M')), string_desc(std::u16string(40, u'P')), 0,
     std::string(40, 'M') + " " + std::string(USB_DEVICES_NAME_SIZE - 42, 'P')},
    // The manufacturer fills the buffer, so no room for a space or the product
    {"manufacturer_fills_buffer", string_desc(std::u16string(70, u'M')), string_desc(u"Receiver"), 0,
     std::string(USB_DEVICES_NAME_SIZE - 1, 'M')},
};

class ReadNameTest : public ::testing::TestWithParam<NameCase> {};

TEST_P(ReadNameTest, BuildsTheName) {
  const auto &c = GetParam();
  DeviceDescription desc{};
  desc.class_bits = c.class_bits;
  read_name(desc, ptr(c.manufacturer), ptr(c.product));
  EXPECT_EQ(std::string(desc.name), c.expected);
}

INSTANTIATE_TEST_SUITE_P(UsbDevices, ReadNameTest, ::testing::ValuesIn(NAME_CASES),
                         [](const ::testing::TestParamInfo<NameCase> &info) { return info.param.name; });

}  // namespace esphome::usb_devices::testing
