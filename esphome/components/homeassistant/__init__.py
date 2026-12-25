from collections.abc import Callable, Iterable
from dataclasses import dataclass

from esphome.automation import parent_ref
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ATTRIBUTE, CONF_ENTITY_ID, CONF_ID, CONF_INTERNAL
from esphome.core import CORE, core_data_accessor, coroutine_with_priority
from esphome.coroutine import CoroPriority
from esphome.cpp_generator import Expression, MockObj
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@OttoWinter", "@esphome/core"]
DOMAIN = "homeassistant"
homeassistant_ns = cg.esphome_ns.namespace("homeassistant")

# Declared in api_server.h; the API server calls them from its setup() and dump_config()
_api_ns = cg.esphome_ns.namespace("api")
IMPORT_SUBSCRIBE = cg.HubFunction(
    "homeassistant_subscribe",
    cg.void,
    [],
    define="USE_API_HOMEASSISTANT_IMPORTS",
    direct=_api_ns.subscribe_homeassistant_imports,
)
IMPORT_DUMP = cg.HubFunction(
    "homeassistant_dump",
    cg.void,
    [],
    define="USE_API_HOMEASSISTANT_IMPORTS",
    direct=_api_ns.dump_homeassistant_imports,
)


def validate_entity_domain(
    platform: str, supported_domains: Iterable[str]
) -> Callable[[ConfigType], ConfigType]:
    def validator(config: ConfigType) -> ConfigType:
        # A wizard input supplies the entity ID later; the wizard checks its domains
        if (entity_id := config.get(CONF_ENTITY_ID)) is None:
            return config
        if entity_id.split(".", 1)[0] not in supported_domains:
            raise cv.Invalid(
                f"Entity ID {entity_id} is not supported by the {platform} platform."
            )
        return config

    return validator


HOME_ASSISTANT_IMPORT_CONTROL_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_ENTITY_ID): cv.entity_id,
        cv.Optional(CONF_INTERNAL, default=True): cv.boolean,
    }
)

HOME_ASSISTANT_IMPORT_SCHEMA = HOME_ASSISTANT_IMPORT_CONTROL_SCHEMA.extend(
    {
        cv.Optional(CONF_ATTRIBUTE): cv.string,
    }
)


def final_validate_entity_id(config: ConfigType) -> None:
    """Without an entity_id, the entity must be a wizard input, as Home Assistant then supplies it."""
    if CONF_ENTITY_ID in config:
        return
    from esphome.components.api import wizard

    if config[CONF_ID].id not in wizard.wizard_input_ids(
        fv.full_config.get()[wizard.API_DOMAIN]
    ):
        raise cv.Invalid(
            f"{CONF_ENTITY_ID} is required unless this entity is a wizard input"
        )


@dataclass
class HomeAssistantData:
    state_subscription_count: int = 0


_get_data = core_data_accessor(DOMAIN, HomeAssistantData)


@coroutine_with_priority(CoroPriority.FINAL)
async def _emit_state_subscription_count_define() -> None:
    """Emit the HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT define with the total count."""
    count = _get_data().state_subscription_count
    if count > 0:
        cg.add_define("HOMEASSISTANT_STATE_SUBSCRIPTION_COUNT", count)


def home_assistant_entity_id(config: ConfigType) -> Expression:
    """The entity ID as a C string: a literal, or the API's buffer for a wizard input."""
    from esphome.components.api import wizard

    if (buffer := wizard.wizard_input_buffer(config[CONF_ID])) is not None:
        return buffer
    return cg.safe_exp(config[CONF_ENTITY_ID])


def setup_home_assistant_entity(
    var: MockObj,
    config: ConfigType,
    state_subscription_count: int = 1,
    services: bool = False,
) -> None:
    """Set up an imported entity; services for one that sends actions."""
    if services:
        cg.add_define("USE_API_HOMEASSISTANT_SERVICES")
    cg.add(var.set_entity_id(home_assistant_entity_id(config)))
    cg.add_optional(var.set_attribute, config.get(CONF_ATTRIBUTE))
    cg.add_define("USE_API_HOMEASSISTANT_STATES")
    if state_subscription_count > 0:
        data = _get_data()
        if data.state_subscription_count == 0:
            CORE.add_job(_emit_state_subscription_count_define)
        data.state_subscription_count += state_subscription_count


async def register_home_assistant_import(var: MockObj) -> None:
    """Attach an imported entity to the API server, which subscribes it and prints its dump."""
    from esphome.components.api import DOMAIN as API_DOMAIN

    api = await cg.get_variable(CORE.config[API_DOMAIN][CONF_ID])
    IMPORT_SUBSCRIBE.add(api, parent_ref(var).subscribe())
    IMPORT_DUMP.add(api, parent_ref(var).dump_config())
