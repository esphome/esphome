"""STM32C5 chips."""

import logging

import esphome.codegen as cg
from esphome.components.zephyr import (
    zephyr_add_overlay,
    zephyr_add_prj_conf,
    zephyr_setup_preferences,
)
from esphome.components.zephyr.dts_lookup import get_rng_node_label
from esphome.components.zephyr.variants import (
    ZEPHYR_MAINLINE,
    ZephyrVariant,
    resolve_variant,
    set_variant_core_data,
)
from esphome.const import CONF_BOARD, ThreadModel
from esphome.types import ConfigType

from ..const import VARIANT_STM32C5
from . import stm32_family

_LOGGER = logging.getLogger(__name__)

_RNG_COMPAT: str = "st,stm32-rng"

# The largest C5 Nucleo (1M flash, 256K RAM)
_DEFAULT_BOARD = "nucleo_c5a3zg"

VARIANT: ZephyrVariant = ZephyrVariant(
    name=VARIANT_STM32C5,
    family_module=stm32_family,
    manifest=ZEPHYR_MAINLINE,
    toolchain="arm-zephyr-eabi",
)


def config_schema(config: ConfigType) -> ConfigType:
    config = {CONF_BOARD: _DEFAULT_BOARD, **config}
    resolved = resolve_variant(VARIANT, config, "mainline STM32 support")
    set_variant_core_data(resolved, config, bootloader="")
    return config


def to_code(config: ConfigType) -> None:
    cg.add_define("ESPHOME_BOARD", config[CONF_BOARD])
    cg.add_define("ESPHOME_VARIANT", VARIANT.name)
    cg.add_define(ThreadModel.MULTI_ATOMICS)
    zephyr_setup_preferences()
    zephyr_add_prj_conf("REBOOT", True)

    # random_bytes() needs an entropy source: Zephyr's zephyr,entropy choice, else the
    # SoC's RNG, else Zephyr's test generator
    board = config[CONF_BOARD]
    if (rng_label := get_rng_node_label(board, _RNG_COMPAT)) is not None:
        zephyr_add_prj_conf("ENTROPY_GENERATOR", True)
        zephyr_add_overlay(f'&{rng_label} {{ status = "okay"; }};')
    else:
        _LOGGER.warning(
            "Board '%s' has no labelled zephyr,entropy or %s node, so random numbers "
            "come from Zephyr's test generator and are not cryptographically secure",
            board,
            _RNG_COMPAT,
        )
        zephyr_add_prj_conf("TEST_RANDOM_GENERATOR", True)
