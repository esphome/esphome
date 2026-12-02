"""Tensor arena memory management for TFLite Micro models.

Loaded as a dependency of tflite_micro_runtime; provides PSRAM-aware tensor
arena allocation (MemoryManager) and arena size probing. Only the heap the
arena is taken from is configurable::

    tflite_memory_handler:
      arena_location: auto  # or internal / psram
"""

import logging

import esphome.codegen as cg
from esphome.components import esp32, psram
import esphome.config_validation as cv
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@nliaudat"]
DEPENDENCIES = ["esp32", "tflite_op_processor"]
DOMAIN = "tflite_memory_handler"

CONF_ARENA_LOCATION = "arena_location"

# Where the tensor arena is allocated. "auto" uses PSRAM when the board has it and
# internal RAM otherwise, never crossing over: an arena that falls back to the
# small internal heap exhausts it and crashes somewhere unrelated later.
ARENA_LOCATIONS = {
    "auto": None,
    "internal": "USE_TFLITE_ARENA_INTERNAL",
    "psram": "USE_TFLITE_ARENA_PSRAM",
}

# Library-only component otherwise: the empty mapping keeps the component loadable
# on its own (and by the component tests), while tflite_micro_runtime is the
# user-facing entry point.
CONFIG_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_ARENA_LOCATION, default="auto"): cv.one_of(
            *ARENA_LOCATIONS, lower=True
        ),
    }
)


def validate_psram_arena(config: ConfigType) -> ConfigType:
    """Reject a PSRAM-only arena when no ``psram:`` component provides the memory.

    ``arena_location: psram`` allocates with ``ALLOC_EXTERNAL`` only, so without
    the component every allocation fails at boot with a message about PSRAM
    fragmentation. Catching it here points at the real cause instead.
    """
    if config[CONF_ARENA_LOCATION] == "psram" and not psram.is_enabled():
        raise cv.Invalid(
            "arena_location: psram requires an enabled psram: component; without "
            "one the arena allocation fails at boot. Add psram: or use "
            "arena_location: auto"
        )
    return config


def warn_unguaranteed_psram(config: ConfigType) -> None:
    """Warn when a PSRAM-only arena runs on a board that may boot without PSRAM."""
    if config[CONF_ARENA_LOCATION] == "psram" and not psram.is_guaranteed():
        _LOGGER.warning(
            "arena_location: psram is set but psram: keeps its default "
            "ignore_not_found: true, so a board without PSRAM only reports the "
            "failed arena allocation at boot"
        )


FINAL_VALIDATE_SCHEMA = validate_psram_arena


async def to_code(config: ConfigType) -> None:
    # Emit the build flags this component's sources need, so it also works when
    # it is loaded directly instead of through tflite_micro_runtime.
    cg.add_define("USE_TFLITE_MICRO_HELPER")
    warn_unguaranteed_psram(config)
    if (define := ARENA_LOCATIONS[config[CONF_ARENA_LOCATION]]) is not None:
        cg.add_define(define)
    esp32.add_idf_component(name="espressif/esp-tflite-micro", ref="1.4.1")
    # esp-nn decides how much memory each kernel needs, so a probed arena size
    # must not depend on which version another component pinned.
    esp32.add_idf_component(name="espressif/esp-nn", ref="1.5.0")
