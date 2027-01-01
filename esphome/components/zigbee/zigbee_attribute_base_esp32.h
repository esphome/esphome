#pragma once

#include <cmath>
#include <limits>
#include <type_traits>

#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "zigbee_entity_base_esp32.h"

#ifdef USE_ESP32
#ifdef USE_ZIGBEE

#include "esp_zigbee.h"
#include "zigbee_esp32.h"

namespace esphome::zigbee {

class ZigbeeAttributeBase : public ZigbeeEntityBase, public ZigbeeAttributeInterface {
 public:
  ZigbeeAttributeBase(ZigbeeComponent *parent, uint8_t endpoint_id, uint16_t cluster_id, uint8_t role, uint16_t attr_id,
                      uint8_t attr_type, uint8_t max_size = 254)
      : ZigbeeEntityBase(parent, endpoint_id),
        cluster_id_(cluster_id),
        attr_id_(attr_id),
        role_(role),
        attr_type_(attr_type),
        max_size_(max_size) {}

  template<typename T> void add_attr(uint8_t attr_access, T value);
  /// Add the attribute with the value kept in caller-owned storage.
  template<typename T, typename U> void add_attr(uint8_t attr_access, T value, U *storage);
  template<typename T> void set_attr(const T &value);
  uint8_t attr_type() { return attr_type_; }

 protected:
  void set_attr_internal() override;
  void report_internal(bool has_lock) override;
  void *value_p_{nullptr};
  uint16_t cluster_id_;
  uint16_t attr_id_;
  uint8_t role_;
  uint8_t attr_type_;
  uint8_t max_size_;
  template<typename T> T scale_value_(float value, float scale);
  template<typename T> T invalid_value_();
};

template<typename T> void ZigbeeAttributeBase::add_attr(uint8_t attr_access, T value) {
  // Attribute type does never change and add_attr is only called once during startup, so this is safe.
  // For strings and arrays we need to allocate a buffer of the maximum size.
  if (this->attr_type_ == EZB_ZCL_ATTR_TYPE_STRING) {
    if constexpr ((std::is_same<T, std::string>::value) || (std::is_convertible<T, const char *>::value)) {
      this->add_attr(attr_access, std::move(value), new uint8_t[this->max_size_ + 1]);
    } else {
      // not a valid type for a string attribute
      this->mark_failed(LOG_STR("String type attribute needs to be added with a string or const char * value"));
      return;
    }
  } else {
    this->add_attr(attr_access, std::move(value), new T);
  }
}

template<typename T, typename U> void ZigbeeAttributeBase::add_attr(uint8_t attr_access, T value, U *storage) {
  this->value_p_ = storage;
  if (this->zb_->add_attr(this, this->endpoint_id_, this->cluster_id_, this->role_, this->attr_id_, this->attr_type_,
                          attr_access, std::move(value)) != EZB_ERR_NONE) {
    this->mark_failed(LOG_STR("Could not add attribute"));
  }
}

template<typename T> void ZigbeeAttributeBase::set_attr(const T &value) {
  if constexpr ((std::is_same<T, std::string>::value) || (std::is_convertible<T, const char *>::value)) {
    if (this->attr_type_ != EZB_ZCL_ATTR_TYPE_STRING) {
      // not a valid type for a non-string attribute
      this->status_set_error(LOG_STR("Set non-string type attribute needs to be called with a numeric value"));
      return;
    }
    if constexpr (std::is_same<T, std::string>::value) {
      get_zcl_string(value.c_str(), this->max_size_, static_cast<uint8_t *>(this->value_p_));
    } else {
      get_zcl_string(value, this->max_size_, static_cast<uint8_t *>(this->value_p_));
    }
  } else {
    if (this->attr_type_ == EZB_ZCL_ATTR_TYPE_STRING) {
      // not a valid type for a string attribute
      this->status_set_error(
          LOG_STR("Set string type attribute needs to be called with a string or const char * value"));
      return;
    }
    *static_cast<T *>(this->value_p_) = value;
  }
  this->set_attr_requested_ = true;
  this->enable_loop();
}

template<typename T> T ZigbeeAttributeBase::scale_value_(float value, float scale) {
  static_assert(sizeof(T) <= 2 || std::is_floating_point_v<T>);
  if constexpr (std::is_integral<T>::value) {
    const float scaled = scale * value;
    if (std::isnan(value) || scaled < static_cast<float>(std::numeric_limits<T>::lowest()) ||
        scaled > static_cast<float>(std::numeric_limits<T>::max())) {
      return this->invalid_value_<T>();  // 0x8000 / 0xFFFF / 0 for bitmaps
    }
    return static_cast<T>(lroundf(scaled));
  }
  return static_cast<T>(scale * value);
}

template<typename T> T ZigbeeAttributeBase::invalid_value_() {
  if constexpr (std::is_integral_v<T>) {
    if constexpr (std::is_signed_v<T>) {
      // For signed integer types, NaN is represented by the minimum value
      return static_cast<T>(std::numeric_limits<T>::min());
    }

    if (this->attr_type_ >= EZB_ZCL_ATTR_TYPE_UINT8 && this->attr_type_ <= EZB_ZCL_ATTR_TYPE_ENUM16) {
      // For unsigned integer types and enum, NaN is represented by the maximum value
      return static_cast<T>(std::numeric_limits<T>::max());
    }

    // For other integer types, return 0 as a fallback
    return static_cast<T>(0);
  }

  return std::numeric_limits<T>::quiet_NaN();  // For floating-point types, return NaN
}

}  // namespace esphome::zigbee

#endif
#endif
