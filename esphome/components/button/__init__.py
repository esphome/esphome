from esphome import automation
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import (
    CONF_DEVICE_CLASS,
    CONF_ENTITY_CATEGORY,
    CONF_ICON,
    CONF_ID,
    CONF_MQTT_ID,
    CONF_ON_PRESS,
    DEVICE_CLASS_EMPTY,
    DEVICE_CLASS_IDENTIFY,
    DEVICE_CLASS_RESTART,
    DEVICE_CLASS_UPDATE,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_DATABASE,
    ICON_RESTART,
    ICON_RESTART_ALERT,
)
from esphome.core import CORE, ID, CoroPriority, coroutine_with_priority, entity_helpers
from esphome.core.entity_helpers import (
    ApplyEntity,
    SubEntities,
    entity_duplicate_validator,
    mqtt_component_class,
    queue_entity_register,
    setup_device_class,
    setup_entity,
)
from esphome.cpp_generator import Expression, MockObj, MockObjClass
from esphome.types import ConfigType, SafeExpType

CODEOWNERS = ["@esphome/core"]
DOMAIN = "button"
IS_PLATFORM_COMPONENT = True

DEVICE_CLASSES = [
    DEVICE_CLASS_EMPTY,
    DEVICE_CLASS_IDENTIFY,
    DEVICE_CLASS_RESTART,
    DEVICE_CLASS_UPDATE,
]

button_ns = cg.esphome_ns.namespace("button")
Button = button_ns.class_("Button", cg.EntityBase)
ButtonPtr = Button.operator("ptr")
ApplyButton = button_ns.class_("ApplyButton", Button)

validate_device_class = cv.one_of(*DEVICE_CLASSES, lower=True, space="_")


_BUTTON_SCHEMA = (
    cv.ENTITY_BASE_SCHEMA.extend(entity_helpers.WEBSERVER_SORTING_SCHEMA)
    .extend(cv.MQTT_COMMAND_COMPONENT_SCHEMA)
    .extend(
        {
            cv.OnlyWith(CONF_MQTT_ID, "mqtt"): cv.declare_id(
                mqtt_component_class("MQTTButtonComponent")
            ),
            cv.Optional(
                CONF_DEVICE_CLASS, visibility=cv.Visibility.ADVANCED
            ): validate_device_class,
            cv.Optional(CONF_ON_PRESS): automation.validate_automation({}),
        }
    )
)


_BUTTON_SCHEMA.add_extra(entity_duplicate_validator("button"))


def button_schema(
    class_: MockObjClass,
    *,
    icon: str = cv.UNDEFINED,
    entity_category: str = cv.UNDEFINED,
    device_class: str = cv.UNDEFINED,
) -> cv.Schema:
    schema = {cv.GenerateID(): cv.declare_id(class_)}

    for key, default, validator in [
        (CONF_ICON, icon, cv.icon),
        (CONF_ENTITY_CATEGORY, entity_category, cv.entity_category),
        (CONF_DEVICE_CLASS, device_class, validate_device_class),
    ]:
        if default is not cv.UNDEFINED:
            schema[cv.Optional(key, default=default)] = validator

    return _BUTTON_SCHEMA.extend(schema)


def factory_reset_button_schema(class_: MockObjClass) -> cv.Schema:
    """Schema for a button that resets the connected module to factory settings.

    For a sensor or radio module's own reset, not the ESPHome node.
    """
    return button_schema(
        class_,
        device_class=DEVICE_CLASS_RESTART,
        entity_category=ENTITY_CATEGORY_CONFIG,
        icon=ICON_RESTART_ALERT,
    )


def restart_button_schema(class_: MockObjClass) -> cv.Schema:
    """Schema for a button that restarts the connected module.

    For a sensor or radio module's own restart, not the ESPHome node; the core
    restart button uses the config category instead of diagnostic.
    """
    return button_schema(
        class_,
        device_class=DEVICE_CLASS_RESTART,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        icon=ICON_RESTART,
    )


def query_button_schema(class_: MockObjClass) -> cv.Schema:
    """Schema for a button that reads the settings back from the connected module."""
    return button_schema(
        class_, entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon=ICON_DATABASE
    )


PRESS_LISTENERS = cg.EntityListeners(Button, "press_callback_", [])


def register_press_listener(
    button: MockObj,
    call: Expression | None = None,
    *,
    method: tuple[MockObj, MockObjClass, str] | None = None,
    stage: int = PRESS_LISTENERS.MAIN,
    setup_priority: float = PRESS_LISTENERS.DATA_PRIORITY,
) -> None:
    """Run ``call`` (built with ``parent_ref``), or ``method=(obj, Class, "name")``, on each press of
    ``button``, from its listener block in flash: after ``press_action()``, before ``add_on_press_callback()``
    listeners. Needs no RAM. ``stage`` and ``setup_priority`` are those of ``cg.EntityListeners``."""
    if (call is None) == (method is None):
        raise ValueError("register_press_listener() takes one of call and method")
    if method is None:
        PRESS_LISTENERS.add(button, call, stage=stage, setup_priority=setup_priority)
    else:
        PRESS_LISTENERS.add_method(
            button, *method, stage=stage, setup_priority=setup_priority
        )


_CALLBACK_AUTOMATIONS = (
    automation.CallbackAutomation(CONF_ON_PRESS, listeners=PRESS_LISTENERS),
)


@setup_entity("button")
async def setup_button_core_(var: MockObj, config: ConfigType) -> None:
    await automation.build_callback_automations(var, config, _CALLBACK_AUTOMATIONS)

    setup_device_class(config)

    await entity_helpers.setup_entity_integrations(var, config)


async def register_button(var: MockObj, config: ConfigType) -> None:
    if not CORE.has_id(config[CONF_ID]):
        var = cg.Pvariable(config[CONF_ID], var)
    queue_entity_register("button", config)
    CORE.register_platform_component("button", var)
    await setup_button_core_(var, config)


async def new_button(config: ConfigType, *args: SafeExpType) -> MockObj:
    var = cg.new_Pvariable(config[CONF_ID], *args)
    await register_button(var, config)
    return var


APPLY_ENTITY = ApplyEntity(ApplyButton, ((ButtonPtr, "entity"),))


def sub_buttons(
    config: ConfigType, *, parent: MockObj | ID | None = None
) -> SubEntities:
    """Return a SubEntities bound to new_button; ``apply`` statements can use ``entity``."""
    return SubEntities(new_button, config, parent, APPLY_ENTITY)


BUTTON_PRESS_SCHEMA = maybe_simple_id(
    {
        cv.Required(CONF_ID): cv.use_id(Button),
    }
)


automation.register_apply_action(
    "button.press", BUTTON_PRESS_SCHEMA, automation.ApplyCall("press()")
)


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config: ConfigType) -> None:
    cg.add_global(button_ns.using)
