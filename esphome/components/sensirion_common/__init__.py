from typing import Any

import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv

CODEOWNERS = ["@martgras"]
DOMAIN = "sensirion_common"

sensirion_common_ns = cg.esphome_ns.namespace("sensirion_common")

SensirionI2CDevice = sensirion_common_ns.class_("SensirionI2CDevice", i2c.I2CDevice)


def auto_cleaning_interval(value: Any) -> int:
    """Validate an auto cleaning interval and return it in whole seconds.

    `never` (or 0s) gives 0, which disables auto cleaning.
    """
    if isinstance(value, str) and value.lower() == "never":
        return 0
    # Normalized first, so whole seconds written in ms or us are accepted
    seconds, rest = divmod(
        cv.positive_time_period(value).total_nanoseconds, 1_000_000_000
    )
    if rest:
        raise cv.Invalid("Maximum precision is seconds")
    return seconds
