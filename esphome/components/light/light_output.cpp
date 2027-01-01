#include "light_output.h"
#include "transformers.h"

namespace esphome::light {

std::unique_ptr<LightTransformer> LightOutput::create_default_transition() {
#ifdef USE_LIGHT_BRIGHTNESS
  return make_unique<DefaultLightTransitionTransformer>();
#else
  return nullptr;
#endif
}

}  // namespace esphome::light
