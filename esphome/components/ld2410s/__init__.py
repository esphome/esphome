from esphome import automation
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components import uart
import esphome.config_validation as cv
from esphome.const import CONF_STATE
from esphome.core import ID
from esphome.cpp_generator import MockObj, TemplateArguments
from esphome.types import ConfigType, TemplateArgsType

AUTO_LOAD = ["ld24xx"]
CODEOWNERS = ["@NovakIrs"]
DEPENDENCIES = ["uart"]
DOMAIN = "ld2410s"
MULTI_CONF = True

CONF_LD2410S_ID = "ld2410s_id"
CONF_DETECTION_STATE = "detection_state"
STANDARD_OUTPUT_DEFINE = "USE_LD2410S_STANDARD_OUTPUT"

ld2410s_ns = cg.esphome_ns.namespace(DOMAIN)
LD2410SComponent = ld2410s_ns.class_("LD2410SComponent", cg.Component, uart.UARTDevice)
Parameter = ld2410s_ns.enum("Parameter", is_class=True)
Threshold = ld2410s_ns.enum("Threshold", is_class=True)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(LD2410SComponent),
        }
    )
    .extend(uart.UART_DEVICE_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    DOMAIN,
    require_tx=True,
    require_rx=True,
    baud_rate=115200,
    parity="NONE",
    stop_bits=1,
)


async def to_code(config: ConfigType) -> None:
    # A scan started from the vendor's tool must not be disturbed even without calibration entities
    cg.add_define("USE_LD2410S_CALIBRATION")
    await uart.new_uart_component(config)


# Test only: the state lock holds the detection in one state, so the thresholds of that state can be checked
_LOCK_STATE_SCHEMA = cv.maybe_simple_value(
    {
        cv.GenerateID(): cv.use_id(LD2410SComponent),
        cv.Required(CONF_STATE): cv.templatable(cv.int_range(min=0, max=3)),
    },
    key=CONF_STATE,
)
_UNLOCK_STATE_SCHEMA = maybe_simple_id({cv.GenerateID(): cv.use_id(LD2410SComponent)})
_lock_state_builder = automation.apply_action_builder(
    "ld2410s.lock_state",
    _LOCK_STATE_SCHEMA,
    automation.ApplyField(CONF_STATE, "lock_state", cg.uint8),
)
_unlock_state_builder = automation.apply_action_builder(
    "ld2410s.unlock_state",
    _UNLOCK_STATE_SCHEMA,
    automation.ApplyCall("unlock_state()"),
)


def _state_lock_defines() -> None:
    cg.add_define(
        "USE_LD2410S_PARAMETERS"
    )  # the firmware check and the parameter write
    cg.add_define("USE_LD2410S_STATE_LOCK")


@automation.register_action(
    "ld2410s.lock_state", automation.ApplyAction, _LOCK_STATE_SCHEMA, synchronous=True
)
async def lock_state_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    _state_lock_defines()
    return await _lock_state_builder(config, action_id, template_arg, args)


@automation.register_action(
    "ld2410s.unlock_state",
    automation.ApplyAction,
    _UNLOCK_STATE_SCHEMA,
    synchronous=True,
)
async def unlock_state_to_code(
    config: ConfigType,
    action_id: ID,
    template_arg: TemplateArguments,
    args: TemplateArgsType,
) -> MockObj:
    _state_lock_defines()
    return await _unlock_state_builder(config, action_id, template_arg, args)
