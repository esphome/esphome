from typing import Any

from esphome.components import switch
import esphome.config_validation as cv

from .. import const, generate, schema, validate

DEPENDENCIES = [const.OPENTHERM]
COMPONENT_TYPE = const.SWITCH

OpenthermSwitch = generate.opentherm_ns.class_("OpenthermSwitch", switch.Switch)


def get_entity_validation_schema(entity: schema.SwitchSchema) -> cv.Schema:
    return switch.switch_schema(
        OpenthermSwitch, default_restore_mode=entity.default_mode
    )


CONFIG_SCHEMA = validate.create_component_schema(
    schema.SWITCHES, get_entity_validation_schema
)


async def to_code(config: dict[str, Any]) -> None:
    keys = await generate.component_to_code(
        COMPONENT_TYPE,
        schema.SWITCHES,
        OpenthermSwitch,
        generate.create_only_conf(switch.new_switch),
        config,
    )
    generate.define_readers(COMPONENT_TYPE, keys)
