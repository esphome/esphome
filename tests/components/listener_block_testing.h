#pragma once

#include <cstddef>

#include "esphome/core/helpers.h"

namespace esphome::listener_testing {

/// A constant listener block calling `fns` in order, laid out as generated setup() emits it. Declare it
/// before the entity it is installed on, so it outlives the entity's manager as a block in flash does.
template<typename... Ts, typename... Fns>
ConstantCallbackBlock<void(Ts...), sizeof...(Fns)> listener_block(Fns... fns) {
  return {
      nullptr,
      {CallbackBlockHeader::FLASH | static_cast<uint32_t>(sizeof...(Fns))},
      {{&callback_function_thunk<Ts...>, reinterpret_cast<void *>(static_cast<callback_function_t<Ts...>>(fns))}...}};
}

/// Point `manager` at `block`, as generated setup() does.
template<typename Sig, size_t N>
void install_listener_block(LazyCallbackManager<Sig> &manager, ConstantCallbackBlock<Sig, N> &block) {
  block.manager = &manager;
  callback_blocks_install(&block, 1);
}

}  // namespace esphome::listener_testing
