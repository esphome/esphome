from collections.abc import Awaitable, Callable
from dataclasses import dataclass

from esphome import automation
import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.const import (
    CONF_COMMAND,
    CONF_DEST,
    CONF_ID,
    CONF_LAMBDA,
    CONF_MODEL,
    CONF_SOURCE,
)
from esphome.types import ConfigType

CODEOWNERS = ["@ssieb"]
DOMAIN = "vbus"

DEPENDENCIES = ["uart"]

MULTI_CONF = True

vbus_ns = cg.esphome_ns.namespace("vbus")
VBus = vbus_ns.class_("VBus", uart.UARTDevice, cg.Component)

CONF_VBUS_ID = "vbus_id"
CONF_ON_DATAGRAM = "on_datagram"

CONF_DELTASOL_BS_PLUS = "deltasol_bs_plus"
CONF_DELTASOL_BS_2009 = "deltasol_bs_2009"
CONF_DELTASOL_BS2 = "deltasol_bs2"
CONF_DELTASOL_C = "deltasol_c"
CONF_DELTASOL_CS2 = "deltasol_cs2"
CONF_DELTASOL_CS4 = "deltasol_cs4"
CONF_DELTASOL_CS_PLUS = "deltasol_cs_plus"


@dataclass(frozen=True)
class Field:
    """Where a built-in model's entity reads its value in the payload."""

    offset: int
    format: cg.Expression | int  # platform specific: a SensorFormat, or a bit mask
    size: int = 1  # bytes the field takes, to work out the payload size the model needs


@dataclass(frozen=True)
class Model:
    name: str  # shown in the log by dump_config
    source: int  # VBus address the controller sends from


MODELS = {
    CONF_DELTASOL_BS_PLUS: Model("Deltasol BS Plus", 0x4221),
    CONF_DELTASOL_BS_2009: Model("Deltasol BS 2009", 0x427B),
    CONF_DELTASOL_BS2: Model("DeltaSol BS/2 (DrainBack)", 0x4278),
    CONF_DELTASOL_C: Model("Deltasol C", 0x4212),
    CONF_DELTASOL_CS2: Model("Deltasol CS2", 0x1121),
    CONF_DELTASOL_CS4: Model("Deltasol CS4", 0x1122),
    CONF_DELTASOL_CS_PLUS: Model("Deltasol CS Plus", 0x2211),
}

_register_listener = cg.slot_list("VBUS_LISTENER_COUNT", "register_listener", DOMAIN)

CONFIG_SCHEMA = uart.UART_DEVICE_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(VBus),
        cv.Optional(CONF_ON_DATAGRAM): automation.validate_automation({}),
    }
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "vbus",
    baud_rate=9600,
    framing=uart.Framing.F_8N1,
)


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)
    if datagram_automations := config.get(CONF_ON_DATAGRAM):
        cg.add_define("USE_VBUS_DATAGRAM")
        for conf in datagram_automations:
            await automation.build_callback_automation(
                var,
                "add_on_datagram_callback",
                [
                    (cg.uint16, "command"),
                    (cg.uint16, "source"),
                    (cg.uint16, "destination"),
                    (cg.uint16, "value_id"),
                    (cg.uint32, "value"),
                ],
                conf,
            )


def listener_schema(listener_class: cg.MockObjClass, entries: dict) -> cv.Schema:
    """Schema of one model of an entity platform: its id, the hub and the entities it offers."""
    return cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(listener_class),
            cv.GenerateID(CONF_VBUS_ID): cv.use_id(VBus),
            **entries,
        }
    )


def custom_schema(
    listener_class: cg.MockObjClass,
    sub_class: cg.MockObjClass,
    list_key: str,
    entity_schema: cv.Schema,
) -> cv.Schema:
    """Schema of the `custom` model: a telegram filter and a list of lambda entities."""
    return listener_schema(
        listener_class,
        {
            cv.Optional(CONF_COMMAND): cv.uint16_t,
            cv.Optional(CONF_SOURCE): cv.uint16_t,
            cv.Optional(CONF_DEST): cv.uint16_t,
            cv.Required(list_key): cv.ensure_list(
                entity_schema.extend(
                    {
                        cv.GenerateID(): cv.declare_id(sub_class),
                        cv.Required(CONF_LAMBDA): cv.lambda_,
                    }
                )
            ),
        },
    )


async def new_listener(config: ConfigType, *args: cg.Expression) -> cg.MockObj:
    """Create a listener, set its telegram filter and register it with its hub."""
    var = cg.new_Pvariable(config[CONF_ID], *args)
    if (model := MODELS.get(config[CONF_MODEL])) is not None:
        cg.add(var.set_command(0x0100))
        cg.add(var.set_source(model.source))
        cg.add(var.set_dest(0x0010))
    else:
        cg.add_optional(var.set_command, config.get(CONF_COMMAND))
        cg.add_optional(var.set_source, config.get(CONF_SOURCE))
        cg.add_optional(var.set_dest, config.get(CONF_DEST))
    hub = await cg.get_variable(config[CONF_VBUS_ID])
    cg.add(_register_listener(hub, var))
    return var


def payload_size(fields: dict[str, Field]) -> int:
    """The payload size needed to read every field of a model."""
    return max(field.offset + field.size for field in fields.values())


async def new_model_listener(
    config: ConfigType,
    fields: dict[str, Field],
    new_entity: Callable[[ConfigType], Awaitable[cg.MockObj]],
) -> None:
    """Create a built-in model listener with one field per configured entity."""
    model = MODELS[config[CONF_MODEL]]
    configured = [key for key in fields if key in config]
    var = await new_listener(
        config,
        cg.RawExpression(f'LOG_STR("{model.name}")'),
        payload_size(fields),
        len(configured),
    )
    for key in configured:
        field = fields[key]
        entity = await new_entity(config[key])
        cg.add(var.add_field(entity, field.offset, field.format))


async def add_custom_entities(
    var: cg.MockObj,
    confs: list[ConfigType],
    new_entity: Callable[[ConfigType], Awaitable[cg.MockObj]],
    return_type: cg.MockObj,
) -> None:
    """Create the lambda entities of a `custom` model listener."""
    entities = []
    for conf in confs:
        entity = await new_entity(conf)
        lambda_ = await cg.process_lambda(
            conf[CONF_LAMBDA],
            [(cg.std_vector.template(cg.uint8).operator("ref").operator("const"), "x")],
            return_type=return_type,
        )
        cg.add(entity.set_message_parser(lambda_))
        entities.append(entity)
    cg.add(var.set_entities(entities))
