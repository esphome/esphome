from typing import NamedTuple

import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv
from esphome.const import CONF_ADDRESS, CONF_DEVICE, CONF_I2C_ID, CONF_ID as CONF_ID
from esphome.types import ConfigType

DEPENDENCIES = ["i2c"]
CODEOWNERS = ["@mrangics"]
DOMAIN = "tlc59208f"
MULTI_CONF = True

tlc59208f_ns = cg.esphome_ns.namespace("tlc59208f")
TLC59208FOutput = tlc59208f_ns.class_("TLC59208FOutput", cg.Component, i2c.I2CDevice)


class _Device(NamedTuple):
    channels: int
    address: int
    # MODE1 and MODE2 as written at setup
    mode1: int
    mode2: int
    # 7-bit address of the software reset call, or 0 to skip the reset
    reset_address: int


DEVICES: dict[str, _Device] = {
    # All-call on; outputs change on ACK; a software reset through 0x4B first
    "TLC59208F": _Device(8, 0x20, 0x01, 0x08, 0x4B),
    # All-call off, so the chip does not also answer at 0x70; totem-pole outputs that change on STOP
    "PCA9635": _Device(16, 0x60, 0x00, 0x04, 0),
}


def _validate_hub(config: ConfigType) -> ConfigType:
    config.setdefault(CONF_ADDRESS, DEVICES[config[CONF_DEVICE]].address)
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TLC59208FOutput),
            cv.GenerateID(CONF_I2C_ID): cv.use_id(i2c.I2CBus),
            # The default depends on the device, so _validate_hub fills it in
            cv.Optional(CONF_ADDRESS): cv.i2c_address,
            cv.Optional(CONF_DEVICE, default="TLC59208F"): cv.one_of(
                *DEVICES, upper=True
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _validate_hub,
)


def channel_count(config: ConfigType) -> int:
    """Return the number of channels of the device a hub config declares."""
    return DEVICES[config[CONF_DEVICE]].channels


async def to_code(config: ConfigType) -> None:
    device = DEVICES[config[CONF_DEVICE]]
    await i2c.new_i2c_component(
        config, device.channels, device.mode1, device.mode2, device.reset_address
    )
