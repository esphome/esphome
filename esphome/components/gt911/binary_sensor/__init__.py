from dataclasses import dataclass, field
from operator import attrgetter

import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_INDEX
from esphome.core import CORE, CoroPriority, coroutine_with_priority
from esphome.types import ConfigType

from .. import DOMAIN
from ..touchscreen import GT911Touchscreen

CONF_GT911_ID = "gt911_id"

CONFIG_SCHEMA = binary_sensor.binary_sensor_schema().extend(
    {
        cv.GenerateID(CONF_GT911_ID): cv.use_id(GT911Touchscreen),
        cv.Optional(CONF_INDEX, default=0): cv.int_range(min=0, max=3),
    }
)


_request_button_slot = cg.slot_counter("GT911_BUTTON_COUNT")


@dataclass
class _Button:
    index: int
    hub: cg.MockObj | None = None
    var: cg.MockObj | None = None


@dataclass
class _ButtonData:
    # In config order: each key is listed before its to_code waits on anything
    buttons: list[_Button] = field(default_factory=list)


@coroutine_with_priority(CoroPriority.FINAL)
async def _add_buttons() -> None:
    # Stable sort: each hub's keys publish in index order, config order within one
    for button in sorted(CORE.data[DOMAIN].buttons, key=attrgetter("index")):
        cg.add(button.hub.add_button_binary_sensor(button.var, button.index))


async def to_code(config: ConfigType) -> None:
    if DOMAIN not in CORE.data:
        CORE.data[DOMAIN] = _ButtonData()
        CORE.add_job(_add_buttons)
    # Listed before the awaits, so a key whose setup waits on a later key keeps its config order
    button = _Button(config[CONF_INDEX])
    CORE.data[DOMAIN].buttons.append(button)
    button.hub = await cg.get_variable(config[CONF_GT911_ID])
    button.var = await binary_sensor.new_binary_sensor(config)
    _request_button_slot(str(button.hub))
