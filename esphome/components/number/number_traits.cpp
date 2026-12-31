#include "esphome/core/log.h"
#include "number_traits.h"

namespace esphome::number {

ESPHOME_LOG_TAG(TAG, "number");

void NumberTraits::set_range(const NumberRange *range) {
  if (this->owns_range_) {
    *this->writable_range_() = progmem_load(range);
    return;
  }
  this->range_ = range;
}

NumberRange *NumberTraits::writable_range_() {
  if (!this->owns_range_) {
    auto *copy = new NumberRange(progmem_load(this->range_));  // NOLINT(cppcoreguidelines-owning-memory)
    this->range_ = copy;
    this->owns_range_ = true;
  }
  // owns_range_ means range_ points at RAM
  return const_cast<NumberRange *>(this->range_);  // NOLINT(cppcoreguidelines-pro-type-const-cast)
}

}  // namespace esphome::number
