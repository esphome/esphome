#include "usb_devices.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include "esphome/core/log.h"

#include "usb/usb_helpers.h"
#include "hal/usb_dwc_ll.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace esphome::usb_devices {

// The USB controllers usb_host runs on, by index: the first, or the full-speed one when jtag_port moves it to the
// connector. A second entry for a host on both controllers of the ESP32-P4 goes here.
static constexpr uint8_t HOST_CONTROLLERS[] = {
#ifdef USE_USB_HOST_JTAG_PORT
    1,
#else
    0,
#endif
};
// Name of each controller in the text when there is more than one; only the ESP32-P4 has two
static constexpr const char *CONTROLLER_NAMES[] = {"HS", "FS"};

// Registers of a controller; on chips with one controller the macro ignores the index
static usb_dwc_dev_t *controller_hw([[maybe_unused]] uint8_t index) { return USB_DWC_LL_GET_HW(index); }

// The USB DWC HAL unmasks a host channel's interrupt in HAINTMSK when it allocates the channel and masks it again
// when it frees it, so the set bits are the channels in use
static uint8_t host_channels_in_use(usb_dwc_dev_t *hw) {
  const uint32_t all = (1UL << usb_dwc_ll_ghwcfg_get_channel_num(hw)) - 1;
  return static_cast<uint8_t>(__builtin_popcount(hw->haintmsk_reg.val & all));
}

ESPHOME_LOG_TAG(TAG, "usb_devices");

// Home Assistant does not accept states longer than 255 characters
static constexpr size_t LINE_SIZE = 256;
static constexpr size_t CLASSES_SIZE = 128;
// Arrivals are reported for every device, tracked or not, so room for a connect and a disconnect of every device
// the bus can hold (one host channel each, 16 on the ESP32-P4) between two loop() calls
static constexpr int BUS_MAX_DEVICES = 16;
static constexpr int EVENT_QUEUE_SIZE = 2 * BUS_MAX_DEVICES;
// USB device addresses are 1 to 127
static constexpr size_t USB_MAX_ADDRESSES = 127;
static constexpr uint32_t RESCAN_TIMEOUT_ID = 0;
static constexpr uint32_t RESCAN_DELAY_MS = 1000;
// HID interface with the boot subclass: protocol 1 is a keyboard, 2 a mouse
static constexpr uint8_t HID_SUBCLASS_BOOT = 0x01;
static constexpr uint8_t HID_PROTOCOL_KEYBOARD = 0x01;
static constexpr uint8_t HID_PROTOCOL_MOUSE = 0x02;

// Bits of USBDeviceEntry::class_bits, in the order the labels are shown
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

static constexpr const char *CLASS_LABELS[CLASS_BIT_COUNT] = {
    "Keyboard",     "Mouse", "HID",        "Audio", "Serial / CDC",         "Printer",
    "Mass Storage", "Hub",   "Smart Card", "Video", "Bluetooth / Wireless", "Vendor-specific",
};

struct ClassCode {
  uint8_t code;
  uint8_t bit;
};

static constexpr ClassCode CLASS_CODES[] = {
    {USB_CLASS_AUDIO, CLASS_BIT_AUDIO},
    {USB_CLASS_COMM, CLASS_BIT_SERIAL},
    {USB_CLASS_HID, CLASS_BIT_HID},
    {USB_CLASS_PRINTER, CLASS_BIT_PRINTER},
    {USB_CLASS_MASS_STORAGE, CLASS_BIT_MASS_STORAGE},
    {USB_CLASS_HUB, CLASS_BIT_HUB},
    {USB_CLASS_CDC_DATA, CLASS_BIT_SERIAL},
    {USB_CLASS_CSCID, CLASS_BIT_SMART_CARD},
    {USB_CLASS_VIDEO, CLASS_BIT_VIDEO},
    {USB_CLASS_WIRELESS_CONTROLLER, CLASS_BIT_WIRELESS},
    {USB_CLASS_VENDOR_SPEC, CLASS_BIT_VENDOR},
};

bool USBDeviceEntry::is_hub() const { return (this->class_bits & (1u << CLASS_BIT_HUB)) != 0; }

static void add_class(USBDeviceEntry &entry, uint8_t code, uint8_t subclass, uint8_t protocol) {
  if (code == USB_CLASS_HID && subclass == HID_SUBCLASS_BOOT &&
      (protocol == HID_PROTOCOL_KEYBOARD || protocol == HID_PROTOCOL_MOUSE)) {
    entry.class_bits |= 1u << (protocol == HID_PROTOCOL_KEYBOARD ? CLASS_BIT_KEYBOARD : CLASS_BIT_MOUSE);
    return;
  }
  for (const auto &c : CLASS_CODES) {
    if (c.code == code) {
      entry.class_bits |= 1u << c.bit;
      return;
    }
  }
  if (entry.other_class == 0)
    entry.other_class = code;
}

// All interface descriptors, not only the device class: composite devices report class 0 or 0xEF on device
// level and have their functions in the interfaces.
static void read_classes(USBDeviceEntry &entry, const usb_device_desc_t *dev, const usb_config_desc_t *cfg) {
  if (dev->bDeviceClass == USB_CLASS_HUB)
    add_class(entry, USB_CLASS_HUB, 0, 0);
  if (cfg != nullptr) {
    // Walked by hand: the esp-usb helper does not check that a descriptor's bLength fits in the bytes left
    const auto *buf = reinterpret_cast<const uint8_t *>(cfg);
    const size_t total = cfg->wTotalLength;
    for (size_t offset = 0; offset + sizeof(usb_standard_desc_t) <= total;) {
      const auto *desc = reinterpret_cast<const usb_standard_desc_t *>(buf + offset);
      if (desc->bLength < sizeof(usb_standard_desc_t) || desc->bLength > total - offset ||
          (desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE && desc->bLength < sizeof(usb_intf_desc_t))) {
        ESP_LOGW(TAG, "Device at address %u: malformed descriptor at offset %u, interfaces after it ignored",
                 entry.address, static_cast<unsigned>(offset));
        break;
      }
      if (desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
        const auto *intf = reinterpret_cast<const usb_intf_desc_t *>(desc);
        add_class(entry, intf->bInterfaceClass, intf->bInterfaceSubClass, intf->bInterfaceProtocol);
      }
      offset += desc->bLength;
    }
  }
  if (entry.class_bits == 0 && entry.other_class == 0 && dev->bDeviceClass != USB_CLASS_PER_INTERFACE)
    add_class(entry, dev->bDeviceClass, dev->bDeviceSubClass, dev->bDeviceProtocol);
}

// Copies a UTF-16 string descriptor as ASCII. Control characters (some devices pad with NULs) and the no-break
// space become one space, without leading or trailing spaces; other characters become '?'.
static size_t copy_string(char *buf, size_t size, const usb_str_desc_t *desc) {
  size_t pos = 0;
  if (desc == nullptr || desc->bLength <= 2)
    return pos;
  const size_t chars = (desc->bLength - 2) / 2;
  for (size_t i = 0; i < chars && pos + 1 < size; i++) {
    const uint16_t c = desc->wData[i];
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

// The product string, with the manufacturer in front when the product does not contain it
static void read_name(USBDeviceEntry &entry, const usb_device_info_t &info) {
  char product[USB_DEVICES_NAME_SIZE] = "";
  copy_string(product, sizeof(product), info.str_desc_product);
  size_t pos = copy_string(entry.name, sizeof(entry.name), info.str_desc_manufacturer);
  if (pos > 0 && strstr(product, entry.name) != nullptr)
    pos = 0;
  if (pos > 0 && product[0] != '\0' && pos + 1 < sizeof(entry.name))
    entry.name[pos++] = ' ';
  snprintf(entry.name + pos, sizeof(entry.name) - pos, "%s", product);
  if (entry.name[0] == '\0')
    snprintf(entry.name, sizeof(entry.name), "%s", entry.is_hub() ? "USB Hub" : "Unknown device");
}

static const char *speed_label(uint8_t speed) {
  switch (speed) {
    case USB_SPEED_HIGH:
      return "High-Speed";
    case USB_SPEED_FULL:
      return "Full-Speed";
    default:
      return "Low-Speed";
  }
}

// "TP-Link UB500 Adapter - Bluetooth / Wireless - Full-Speed - 2357:0604"
static void format_entry(const USBDeviceEntry &entry, char *line, size_t size) {
  char classes[CLASSES_SIZE];
  size_t pos = 0;
  classes[0] = '\0';
  for (uint8_t bit = 0; bit < CLASS_BIT_COUNT; bit++) {
    if ((entry.class_bits & (1u << bit)) == 0)
      continue;
    int n = snprintf(classes + pos, sizeof(classes) - pos, "%s%s", pos == 0 ? "" : " + ", CLASS_LABELS[bit]);
    pos = std::min(pos + static_cast<size_t>(std::max(n, 0)), sizeof(classes) - 1);
  }
  if (entry.other_class != 0) {
    snprintf(classes + pos, sizeof(classes) - pos, "%sClass 0x%02X", pos == 0 ? "" : " + ", entry.other_class);
  } else if (pos == 0) {
    snprintf(classes, sizeof(classes), "Unknown");
  }
  snprintf(line, size, "%s - %s - %s - %04X:%04X", entry.name, classes, speed_label(entry.speed), entry.vid, entry.pid);
}

void USBDevices::setup() {
  usb_host_client_config_t config{};
  config.is_synchronous = false;
  config.max_num_event_msg = EVENT_QUEUE_SIZE;
  config.async.client_event_callback = &USBDevices::client_event_cb;
  config.async.callback_arg = this;
  // usb_host installs the USB Host library in its setup(), which runs earlier (setup priority BUS)
  if (usb_host_client_register(&config, &this->client_) != ESP_OK) {
    this->stop_poller();
    this->mark_failed(LOG_STR("USB Host client registration failed"));
    return;
  }
  // Devices that were connected before the client existed do not generate events
  this->rescan_();
  // Give every entity a state, also when the bus is empty
  this->publish_();
}

void USBDevices::dump_config() {
  ESP_LOGCONFIG(TAG,
                "USB Devices:\n"
                "  Max devices: %u",
                static_cast<unsigned>(USB_DEVICES_MAX_DEVICES));
  LOG_UPDATE_INTERVAL(this);
  if (this->client_ != nullptr) {
    for (uint8_t index : HOST_CONTROLLERS) {
      ESP_LOGCONFIG(TAG, "  Host channels of controller %u: %u", index,
                    usb_dwc_ll_ghwcfg_get_channel_num(controller_hw(index)));
    }
  }
#ifdef USE_SENSOR
  LOG_SENSOR("  ", "Count", this->count_sensor_);
#endif
#ifdef USE_TEXT_SENSOR
  LOG_TEXT_SENSOR("  ", "Host channels", this->host_channels_text_sensor_);
  for (auto *sensor : this->device_text_sensors_) {
    LOG_TEXT_SENSOR("  ", "Device", sensor);
  }
#endif
}

// Runs inside usb_host_client_handle_events(), so on the main loop; it only queues work
void USBDevices::client_event_cb(const usb_host_client_event_msg_t *msg, void *arg) {
  auto *self = static_cast<USBDevices *>(arg);
  switch (msg->event) {
    case USB_HOST_CLIENT_EVENT_NEW_DEV:
      if (self->pending_new_.size() < USB_DEVICES_MAX_DEVICES) {
        self->pending_new_.push_back(msg->new_dev.address);
      } else {
        self->rescan_pending_ = true;
      }
      break;
    case USB_HOST_CLIENT_EVENT_DEV_GONE:
      // Only reported for the open handles, so it always fits
      self->pending_gone_.push_back(msg->dev_gone.dev_hdl);
      break;
    default:
      break;
  }
}

void USBDevices::loop() {
  usb_host_client_handle_events(this->client_, 0);
  if (this->pending_gone_.empty() && this->pending_new_.empty() && !this->rescan_pending_)
    return;

  // Gone first: a new device can get the address of a device that has just disappeared
  for (auto *handle : this->pending_gone_) {
    const int index = this->find_handle_(handle);
    if (index >= 0)
      this->remove_at_(static_cast<uint8_t>(index));
  }
  this->pending_gone_.clear();
  for (auto address : this->pending_new_) {
    // The library never reports a hub, so a hub entry with this address belongs to a hub that has gone
    const int index = this->find_address_(address);
    if (index >= 0 && this->devices_[index].handle == nullptr)
      this->remove_at_(static_cast<uint8_t>(index));
    this->add_device_(address);
  }
  this->pending_new_.clear();

  this->rescan_pending_ = false;
  if (this->changed_)
    this->publish_();
  // Hubs come and go together with the devices behind them, without events of their own, so rescan too. Not at once:
  // the library still lists a device that has just gone, and opening it would only log errors.
  this->set_timeout(RESCAN_TIMEOUT_ID, RESCAN_DELAY_MS, [this]() { this->update(); });
}

void USBDevices::update() {
  this->rescan_();
  if (this->changed_)
    this->publish_();
#ifdef USE_TEXT_SENSOR
  // Class drivers open and close pipes without a device coming or going
  this->publish_host_channels_();
#endif
}

#ifdef USE_TEXT_SENSOR
void USBDevices::publish_host_channels_() {
  auto *sensor = this->host_channels_text_sensor_;
  if (sensor == nullptr || this->client_ == nullptr)
    return;
  // "15/16" for one controller, "HS 15/16, FS 2/8" for two
  char text[24];
  size_t pos = 0;
  for (uint8_t index : HOST_CONTROLLERS) {
    usb_dwc_dev_t *hw = controller_hw(index);
    const int n = snprintf(text + pos, sizeof(text) - pos, "%s%s%s%u/%u", pos > 0 ? ", " : "",
                           std::size(HOST_CONTROLLERS) > 1 ? CONTROLLER_NAMES[index] : "",
                           std::size(HOST_CONTROLLERS) > 1 ? " " : "", host_channels_in_use(hw),
                           usb_dwc_ll_ghwcfg_get_channel_num(hw));
    pos = std::min(pos + static_cast<size_t>(std::max(n, 0)), sizeof(text) - 1);
  }
  if (!sensor->has_state() || sensor->get_raw_state() != text)
    sensor->publish_state(text);
}
#endif

void USBDevices::rescan_() {
  uint8_t addresses[USB_MAX_ADDRESSES];
  int count = 0;
  esp_err_t err = usb_host_device_addr_list_fill(sizeof(addresses), addresses, &count);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Reading the device list failed (%s)", esp_err_to_name(err));
    return;
  }

  // Forget the devices the library no longer reports
  for (uint8_t i = this->device_count_; i-- > 0;) {
    bool present = false;
    for (int j = 0; j < count && !present; j++)
      present = addresses[j] == this->devices_[i].address;
    if (!present)
      this->remove_at_(i);
  }
  for (int i = 0; i < count; i++)
    this->add_device_(addresses[i]);
}

int USBDevices::find_address_(uint8_t address) const {
  for (uint8_t i = 0; i < this->device_count_; i++) {
    if (this->devices_[i].address == address)
      return i;
  }
  return -1;
}

int USBDevices::find_handle_(usb_device_handle_t handle) const {
  for (uint8_t i = 0; i < this->device_count_; i++) {
    if (this->devices_[i].handle == handle)
      return i;
  }
  return -1;
}

void USBDevices::add_device_(uint8_t address) {
  if (this->find_address_(address) >= 0)
    return;
  if (this->device_count_ == USB_DEVICES_MAX_DEVICES) {
    ESP_LOGW(TAG, "Device at address %u skipped: max_devices is %u", address,
             static_cast<unsigned>(USB_DEVICES_MAX_DEVICES));
    return;
  }

  usb_device_handle_t handle = nullptr;
  esp_err_t err = usb_host_device_open(this->client_, address, &handle);
  if (err != ESP_OK) {
    // Gone again already; a new event or the next rescan picks it up if it is still there
    ESP_LOGW(TAG, "Device at address %u skipped: open failed (%s)", address, esp_err_to_name(err));
    return;
  }

  const usb_device_desc_t *dev = nullptr;
  usb_device_info_t info;
  err = usb_host_get_device_descriptor(handle, &dev);
  if (err == ESP_OK)
    err = usb_host_device_info(handle, &info);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Device at address %u skipped: reading its descriptors failed (%s)", address, esp_err_to_name(err));
    this->close_(handle, address);
    return;
  }
  const usb_config_desc_t *cfg = nullptr;
  err = usb_host_get_active_config_descriptor(handle, &cfg);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Device at address %u: reading its interfaces failed (%s)", address, esp_err_to_name(err));
    cfg = nullptr;
  }

  USBDeviceEntry entry{};
  entry.handle = handle;
  entry.vid = dev->idVendor;
  entry.pid = dev->idProduct;
  entry.address = address;
  entry.speed = static_cast<uint8_t>(info.speed);
  read_classes(entry, dev, cfg);
  read_name(entry, info);
  if (entry.is_hub()) {
    this->close_(handle, address);
    entry.handle = nullptr;
  }

  ESP_LOGD(TAG, "Device at address %u connected: %04X:%04X", address, entry.vid, entry.pid);
  this->insert_sorted_(entry);
}

void USBDevices::close_(usb_device_handle_t handle, uint8_t address) {
  esp_err_t err = usb_host_device_close(this->client_, handle);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Closing the device at address %u failed (%s)", address, esp_err_to_name(err));
  }
}

void USBDevices::insert_sorted_(const USBDeviceEntry &entry) {
  auto before = [&entry](const USBDeviceEntry &other) {
    if (entry.is_hub() != other.is_hub())
      return !entry.is_hub();
    return entry.address < other.address;
  };
  uint8_t pos = this->device_count_;
  while (pos > 0 && before(this->devices_[pos - 1])) {
    this->devices_[pos] = this->devices_[pos - 1];
    pos--;
  }
  this->devices_[pos] = entry;
  this->device_count_++;
  this->changed_ = true;
}

void USBDevices::remove_at_(uint8_t index) {
  ESP_LOGD(TAG, "Device at address %u disconnected", this->devices_[index].address);
  // The library frees a device that has gone only once every client has closed it
  if (this->devices_[index].handle != nullptr)
    this->close_(this->devices_[index].handle, this->devices_[index].address);
  for (uint8_t j = index + 1; j < this->device_count_; j++)
    this->devices_[j - 1] = this->devices_[j];
  this->device_count_--;
  this->changed_ = true;
}

void USBDevices::publish_() {
  this->changed_ = false;
  char line[LINE_SIZE];

  ESP_LOGI(TAG, "%u USB device(s)", this->device_count_);
  for (uint8_t i = 0; i < this->device_count_; i++) {
    format_entry(this->devices_[i], line, sizeof(line));
    ESP_LOGI(TAG, "  %s", line);
  }

#ifdef USE_TEXT_SENSOR
  for (size_t i = 0; i < this->device_text_sensors_.size(); i++) {
    if (i < this->device_count_) {
      format_entry(this->devices_[i], line, sizeof(line));
    } else {
      snprintf(line, sizeof(line), "-");
    }
    auto *sensor = this->device_text_sensors_[i];
    if (!sensor->has_state() || sensor->get_raw_state() != line)
      sensor->publish_state(line);
  }
  if (this->device_count_ > this->device_text_sensors_.size() && !this->device_text_sensors_.empty()) {
    ESP_LOGW(TAG, "%u device(s) connected, but only %u device text sensors configured", this->device_count_,
             static_cast<unsigned>(this->device_text_sensors_.size()));
  }
#endif
#ifdef USE_SENSOR
  PUBLISH_STATE(this->count_sensor_, static_cast<float>(this->device_count_));
#endif
#ifdef USE_TEXT_SENSOR
  this->publish_host_channels_();
#endif
}

}  // namespace esphome::usb_devices

#endif
