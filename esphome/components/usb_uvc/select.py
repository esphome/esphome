"""Filter of a USB webcam against flicker of lamps."""

from esphome.components import select
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType

from . import apply_control, entities_schema, get_controls_hub, one_platform_per_camera

CONF_POWER_LINE_FREQUENCY = "power_line_frequency"
# In the order of the values in the USB Video Class specification
POWER_LINE_FREQUENCIES = ["Off", "50 Hz", "60 Hz", "Automatic"]

CONFIG_SCHEMA = entities_schema(
    select.select_schema,
    select.ApplySelect,
    {CONF_POWER_LINE_FREQUENCY: {"icon": "mdi:sine-wave"}},
)
FINAL_VALIDATE_SCHEMA = one_platform_per_camera(select.DOMAIN)


async def to_code(config: ConfigType) -> None:
    hub = await get_controls_hub(config)
    selects = select.sub_selects(config, parent=hub)
    await selects(
        CONF_POWER_LINE_FREQUENCY,
        options=POWER_LINE_FREQUENCIES,
        apply=apply_control(CONF_POWER_LINE_FREQUENCY, MockObj("index")),
    )
