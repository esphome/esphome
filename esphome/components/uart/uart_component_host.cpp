#ifdef USE_HOST
#include "uart_component_host.h"
#include "esphome/core/application.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#if !(defined(__linux__) || defined(__APPLE__))
#error This HostUartComponent implementation is not supported on this host OS
#endif

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <sys/ioctl.h>
#ifdef __linux__
#include <sys/stat.h>
#include <sys/sysmacros.h>
#endif

#ifdef USE_LOGGER
#include "esphome/components/logger/logger.h"
#endif

namespace {

speed_t get_baud(int baud) {
#ifdef __APPLE__
  return baud;
#else
  switch (baud) {
    case 50:
      return B50;
    case 75:
      return B75;
    case 110:
      return B110;
    case 134:
      return B134;
    case 150:
      return B150;
    case 200:
      return B200;
    case 300:
      return B300;
    case 600:
      return B600;
    case 1200:
      return B1200;
    case 1800:
      return B1800;
    case 2400:
      return B2400;
    case 4800:
      return B4800;
    case 9600:
      return B9600;
    case 19200:
      return B19200;
    case 38400:
      return B38400;
    case 57600:
      return B57600;
    case 115200:
      return B115200;
    case 230400:
      return B230400;
    case 460800:
      return B460800;
    case 500000:
      return B500000;
    case 576000:
      return B576000;
    case 921600:
      return B921600;
    case 1000000:
      return B1000000;
    case 1152000:
      return B1152000;
    case 1500000:
      return B1500000;
    case 2000000:
      return B2000000;
    case 2500000:
      return B2500000;
    case 3000000:
      return B3000000;
    case 3500000:
      return B3500000;
    case 4000000:
      return B4000000;
    default:
      return B0;
  }
#endif
}

// A missing attribute reads as an empty string, or 0
std::string read_attribute(const std::filesystem::path &path) {
  std::ifstream file(path);
  std::string value;
  std::getline(file, value);
  return value;
}

uint32_t read_number(const std::filesystem::path &path, int base) {
  return strtoul(read_attribute(path).c_str(), nullptr, base);
}

// False for a missing or unreadable attribute, as when the device goes away during the read
bool read_id(const std::filesystem::path &path, uint16_t &value) {
  const std::string text = read_attribute(path);
  char *end;
  const auto number = strtoul(text.c_str(), &end, 16);
  if (end == text.c_str()) {
    return false;
  }
  value = number;
  return true;
}

}  // namespace

namespace esphome::uart {

ESPHOME_LOG_TAG(TAG, "uart");

HostUartComponent::~HostUartComponent() {
  if (this->file_descriptor_ != -1) {
    close(this->file_descriptor_);
    this->file_descriptor_ = -1;
  }
}

void HostUartComponent::setup() {
  ESP_LOGCONFIG(TAG, "Opening UART port");
  speed_t baud = get_baud(this->baud_rate_);
  if (baud == B0) {
    ESP_LOGE(TAG, "Unsupported baud rate: %d", this->baud_rate_);
    this->mark_failed();
    return;
  }
  this->file_descriptor_ = ::open(this->port_name_.c_str(), O_RDWR | O_NOCTTY | O_NDELAY);
  if (this->file_descriptor_ == -1) {
    this->update_error_(strerror(errno));
    this->mark_failed();
    return;
  }
  fcntl(this->file_descriptor_, F_SETFL, 0);
  // Zeroed, since tcgetattr() leaves it untouched for a path that is not a terminal
  struct termios options{};
  tcgetattr(this->file_descriptor_, &options);
  cfmakeraw(&options);
  options.c_cflag &= ~CRTSCTS;
  options.c_cflag |= CREAD | CLOCAL;
  options.c_iflag &= ~(IXOFF | IXANY);
  // Set data bits
  options.c_cflag &= ~CSIZE;  // Mask the character size bits
  switch (this->data_bits_) {
    case 5:
      options.c_cflag |= CS5;
      break;
    case 6:
      options.c_cflag |= CS6;
      break;
    case 7:
      options.c_cflag |= CS7;
      break;
    case 8:
    default:
      options.c_cflag |= CS8;
      break;
  }
  // Set parity
  switch (this->parity_) {
    case UART_CONFIG_PARITY_NONE:
      options.c_cflag &= ~PARENB;
      break;
    case UART_CONFIG_PARITY_EVEN:
      options.c_cflag |= PARENB;
      options.c_cflag &= ~PARODD;
      break;
    case UART_CONFIG_PARITY_ODD:
      options.c_cflag |= PARENB;
      options.c_cflag |= PARODD;
      break;
    default:
      break;
  };
  // Set stop bits
  assign_bits(options.c_cflag, CSTOPB, this->stop_bits_ == 2);
  cfsetispeed(&options, baud);
  cfsetospeed(&options, baud);
  tcsetattr(this->file_descriptor_, TCSANOW, &options);
}

void HostUartComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "UART:");
  ESP_LOGCONFIG(TAG, "  Port: %s", this->port_name_.c_str());
  if (this->file_descriptor_ == -1) {
    ESP_LOGCONFIG(TAG, "  Port status: Not opened");
    if (!this->first_error_.empty()) {
      ESP_LOGCONFIG(TAG, "  Error: %s", this->first_error_.c_str());
    }
    return;
  }
  ESP_LOGCONFIG(TAG,
                "  Port status: opened\n"
                "  Baud Rate: %d\n"
                "  Data Bits: %d\n"
                "  Parity: %s\n"
                "  Stop Bits: %d",
                this->baud_rate_, this->data_bits_,
                this->parity_ == UART_CONFIG_PARITY_NONE   ? "None"
                : this->parity_ == UART_CONFIG_PARITY_EVEN ? "Even"
                                                           : "Odd",
                this->stop_bits_);
  this->check_logger_conflict();
}

void HostUartComponent::write_array(const uint8_t *data, size_t len) {
  if (this->file_descriptor_ == -1) {
    return;
  }
  size_t written = ::write(this->file_descriptor_, data, len);
  if (written != len) {
    this->update_error_(strerror(errno));
    return;
  }
#ifdef USE_UART_DEBUGGER
  for (size_t i = 0; i < len; i++) {
    this->debug_callback_.call(UART_DIRECTION_TX, data[i]);
  }
#endif
}

bool HostUartComponent::peek_byte(uint8_t *data) {
  if (this->file_descriptor_ == -1) {
    return false;
  }
  if (!this->has_peek_) {
    if (!this->check_read_timeout_()) {
      return false;
    }
    if (::read(this->file_descriptor_, &this->peek_byte_, 1) != 1) {
      this->update_error_(strerror(errno));
      return false;
    }
    this->has_peek_ = true;
  }
  *data = this->peek_byte_;
  return true;
}

bool HostUartComponent::read_array(uint8_t *data, size_t len) {
  if ((this->file_descriptor_ == -1) || (len == 0)) {
    return false;
  }
  if (!this->check_read_timeout_(len))
    return false;
  size_t length_to_read = len;
  if (this->has_peek_) {
    length_to_read--;
    *data = this->peek_byte_;
    this->has_peek_ = false;
  }
  if (length_to_read > 0) {
    int sz = ::read(this->file_descriptor_, data + (len - length_to_read), length_to_read);
    if (sz == -1) {
      this->update_error_(strerror(errno));
      return false;
    }
  }
#ifdef USE_UART_DEBUGGER
  for (size_t i = 0; i < len; i++) {
    this->debug_callback_.call(UART_DIRECTION_RX, data[i]);
  }
#endif
  return true;
}

size_t HostUartComponent::available() {
  if (this->file_descriptor_ == -1) {
    return 0;
  }
  int available;
  int res = ioctl(this->file_descriptor_, FIONREAD, &available);
  if (res == -1) {
    this->update_error_(strerror(errno));
    return 0;
  }
  size_t result = available;
  if (this->has_peek_)
    result++;
  return result;
};

UARTFlushResult HostUartComponent::flush() {
  if (this->file_descriptor_ == -1) {
    return UARTFlushResult::UART_FLUSH_RESULT_ASSUMED_SUCCESS;
  }
  ESP_LOGV(TAG, "    Flushing");
  if (tcdrain(this->file_descriptor_) == -1) {
    this->update_error_(strerror(errno));
    return UARTFlushResult::UART_FLUSH_RESULT_FAILED;
  }
  return UARTFlushResult::UART_FLUSH_RESULT_SUCCESS;
}

bool HostUartComponent::set_modem_control(bool dtr, bool rts) {
  if (this->file_descriptor_ == -1) {
    return false;
  }
  // One TIOCMSET so the device never sees a state in between the old and the new one
  int bits;
  if (ioctl(this->file_descriptor_, TIOCMGET, &bits) == -1) {
    this->update_error_(strerror(errno));
    return false;
  }
  bits = (bits & ~(TIOCM_DTR | TIOCM_RTS)) | (dtr ? TIOCM_DTR : 0) | (rts ? TIOCM_RTS : 0);
  if (ioctl(this->file_descriptor_, TIOCMSET, &bits) == -1) {
    this->update_error_(strerror(errno));
    return false;
  }
  return true;
}

bool HostUartComponent::get_dtr() const { return (this->get_modem_bits_() & TIOCM_DTR) != 0; }

bool HostUartComponent::get_rts() const { return (this->get_modem_bits_() & TIOCM_RTS) != 0; }

int HostUartComponent::get_modem_bits_() const {
  int bits = 0;
  if (this->file_descriptor_ != -1) {
    ioctl(this->file_descriptor_, TIOCMGET, &bits);
  }
  return bits;
}

bool HostUartComponent::is_connected() {
  if (this->file_descriptor_ == -1) {
    return false;
  }
  // The descriptor outlives a removed device, but every call on it then fails. A port that
  // is not a terminal, such as /dev/null, fails with ENOTTY and is still there.
  struct termios options;
  return tcgetattr(this->file_descriptor_, &options) == 0 || (errno != EIO && errno != ENXIO && errno != ENODEV);
}

bool HostUartComponent::get_usb_info(HostUsbInfo &info) const {
#ifdef __linux__
  // Look the port up by device number: its path may be a symlink, or a device node that a
  // container runtime gave another name than the kernel's
  struct stat status;
  if (fstat(this->file_descriptor_, &status) != 0) {
    return false;
  }
  char link[48];
  snprintf(link, sizeof(link), "/sys/dev/char/%u:%u/device", major(status.st_rdev), minor(status.st_rdev));
  std::error_code ec;
  const std::filesystem::path directory = std::filesystem::canonical(link, ec);
  return !ec && read_usb_info(directory, info);
#else
  return false;
#endif
}

bool read_usb_info(const std::filesystem::path &port, HostUsbInfo &info) {
  namespace fs = std::filesystem;
  std::error_code ec;
  // A CDC ACM port belongs directly to its USB interface; the USB serial drivers put a
  // port device in between
  fs::path interface = port;
  while (!fs::exists(interface / "bInterfaceNumber", ec)) {
    if (!interface.has_relative_path()) {
      return false;
    }
    interface = interface.parent_path();
  }
  const fs::path device = interface.parent_path();
  uint16_t vendor_id;
  uint16_t product_id;
  if (!read_id(device / "idVendor", vendor_id) || !read_id(device / "idProduct", product_id)) {
    // Also seen when the device is removed during the read
    ESP_LOGD(TAG, "No USB IDs readable in %s", device.c_str());
    return false;
  }
  info.vendor_id = vendor_id;
  info.product_id = product_id;
  info.bcd_device = read_number(device / "bcdDevice", 16);
  info.interface_number = read_number(interface / "bInterfaceNumber", 16);
  info.interface_class = read_number(interface / "bInterfaceClass", 16);
  info.port_number = read_number(port / "port_number", 10);
  info.interface_description = read_attribute(interface / "interface");
  info.manufacturer = read_attribute(device / "manufacturer");
  info.product = read_attribute(device / "product");
  info.serial_number = read_attribute(device / "serial");
  return true;
}

void HostUartComponent::update_error_(const std::string &error) {
  if (this->first_error_.empty()) {
    this->first_error_ = error;
  }
  if (this->error_log_.allow(App.get_loop_component_start_time())) {
    ESP_LOGE(TAG, "Port %s error: %s", this->port_name_.c_str(), error.c_str());
  }
}

}  // namespace esphome::uart
#endif  // USE_HOST
