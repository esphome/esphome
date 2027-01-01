import esphome.codegen as cg
from esphome.components import text
from esphome.const import ENTITY_CATEGORY_CONFIG
from esphome.types import ConfigType

from . import CONF_BECA_BHT002_ID, SCHEDULE_DAYS, schedule_schema

# "HH:MM TT.T" for six periods, with room for the separators a user may type
MAX_SCHEDULE_TEXT_LENGTH = 100
# Six "HH:MM temperature" pairs; Home Assistant refuses anything else before it reaches the device.
# Must stay valid for both Python's re and JavaScript's RegExp. Spaces only, as the parser accepts no tabs.
_PERIOD = r"\d{1,2}:\d{2}(?: +| *= *)\d{1,2}(?:\.\d)?"
SCHEDULE_TEXT_PATTERN = rf"^ *(?:{_PERIOD}(?: *[,;] *| +)){{5}}{_PERIOD} *$"

_SCHEDULE_TEXT_SCHEMA = text.text_schema(
    text.ApplyText,
    entity_category=ENTITY_CATEGORY_CONFIG,
    icon="mdi:calendar-clock",
    mode="TEXT",
)

CONFIG_SCHEMA = schedule_schema(_SCHEDULE_TEXT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_BECA_BHT002_TEXT")
    hub = await cg.get_variable(config[CONF_BECA_BHT002_ID])
    texts = text.sub_texts(config, parent=hub)
    for key, day in SCHEDULE_DAYS.items():
        await texts(
            key,
            lambda entity, day=day: hub.set_schedule_text(day, entity),
            apply=f"set_schedule_day_text({day}, value)",
            max_length=MAX_SCHEDULE_TEXT_LENGTH,
            pattern=SCHEDULE_TEXT_PATTERN,
        )
