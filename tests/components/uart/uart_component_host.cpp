#include "esphome/components/uart/uart_component_host.h"

#ifdef USE_HOST

#include <gtest/gtest.h>

#include <stdlib.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace esphome::uart::testing {

namespace fs = std::filesystem;

// A copy of the part of sysfs that describes one USB serial device
class HostUsbInfoTest : public ::testing::Test {
 protected:
  void SetUp() override {
    std::string root = (fs::temp_directory_path() / "esphome-host-usb-info-XXXXXX").string();
    ASSERT_NE(mkdtemp(root.data()), nullptr);
    this->root_ = root;
    this->device_ = this->root_ / "usb1/1-1";
    this->interface_ = this->device_ / "1-1:1.2";
    fs::create_directories(this->interface_);
    write(this->device_ / "idVendor", "10c4");
    write(this->device_ / "idProduct", "ea60");
    write(this->device_ / "bcdDevice", "0100");
    write(this->device_ / "manufacturer", "Silicon Labs");
    write(this->device_ / "product", "CP2104 USB to UART Bridge Controller");
    write(this->interface_ / "bInterfaceNumber", "02");
    write(this->interface_ / "bInterfaceClass", "ff");
  }
  void TearDown() override { fs::remove_all(this->root_); }

  static void write(const fs::path &path, const std::string &value) { std::ofstream(path) << value << "\n"; }

  fs::path root_;
  fs::path device_;
  fs::path interface_;
};

TEST_F(HostUsbInfoTest, UsbSerialPortIsBelowTheInterface) {
  write(this->device_ / "serial", "01DB0D37");
  write(this->interface_ / "interface", "Port A");
  const fs::path port = this->interface_ / "ttyUSB0";
  fs::create_directories(port);
  write(port / "port_number", "1");

  HostUsbInfo info;
  ASSERT_TRUE(read_usb_info(port, info));
  EXPECT_EQ(info.vendor_id, 0x10C4);
  EXPECT_EQ(info.product_id, 0xEA60);
  EXPECT_EQ(info.bcd_device, 0x0100);
  EXPECT_EQ(info.interface_number, 2);
  EXPECT_EQ(info.interface_class, 0xFF);
  EXPECT_EQ(info.port_number, 1);
  EXPECT_EQ(info.interface_description, "Port A");
  EXPECT_EQ(info.manufacturer, "Silicon Labs");
  EXPECT_EQ(info.product, "CP2104 USB to UART Bridge Controller");
  EXPECT_EQ(info.serial_number, "01DB0D37");
}

TEST_F(HostUsbInfoTest, CdcPortIsTheInterfaceAndMissingStringsAreEmpty) {
  HostUsbInfo info;
  ASSERT_TRUE(read_usb_info(this->interface_, info));
  EXPECT_EQ(info.vendor_id, 0x10C4);
  EXPECT_EQ(info.interface_number, 2);
  EXPECT_EQ(info.port_number, 0);
  EXPECT_EQ(info.interface_description, "");
  EXPECT_EQ(info.serial_number, "");
}

TEST_F(HostUsbInfoTest, PortOutsideUsbHasNoInfo) {
  const fs::path port = this->root_ / "platform/serial8250";
  fs::create_directories(port);
  HostUsbInfo info;
  EXPECT_FALSE(read_usb_info(port, info));
  EXPECT_EQ(info.vendor_id, 0);
}

// A device that goes away while it is read loses its attributes
class HostUsbInfoMissingIdTest : public HostUsbInfoTest, public ::testing::WithParamInterface<const char *> {};

TEST_P(HostUsbInfoMissingIdTest, MissingIdHasNoInfo) {
  fs::remove(this->device_ / GetParam());
  HostUsbInfo info;
  info.vendor_id = 0x1234;
  EXPECT_FALSE(read_usb_info(this->interface_, info));
  EXPECT_EQ(info.vendor_id, 0x1234);
  EXPECT_EQ(info.product_id, 0);
  EXPECT_EQ(info.interface_number, 0);
  EXPECT_EQ(info.manufacturer, "");
}

INSTANTIATE_TEST_SUITE_P(MissingIds, HostUsbInfoMissingIdTest, ::testing::Values("idVendor", "idProduct"));

}  // namespace esphome::uart::testing

#endif  // USE_HOST
