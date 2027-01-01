import esphome.codegen as cg
from esphome.components import openthread, web_server_base
import esphome.config_validation as cv
from esphome.types import ConfigType

AUTO_LOAD = ["web_server_base"]
CODEOWNERS = ["@linkedupbits"]
DEPENDENCIES = ["openthread"]
DOMAIN = "openthread_rest"

openthread_rest_ns = cg.esphome_ns.namespace("openthread_rest")
OpenThreadRest = openthread_rest_ns.class_("OpenThreadRest", cg.Component)


def _register_httpd_clients(config: ConfigType) -> ConfigType:
    # Home Assistant keeps one connection open between its requests
    web_server_base.add_httpd_clients(1, DOMAIN)
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(OpenThreadRest),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    _register_httpd_clients,
)


def _final_validate(config: ConfigType) -> None:
    if not openthread.has_border_router():
        raise cv.Invalid(
            f"'{DOMAIN}' requires 'border_router:' in the 'openthread' configuration."
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    await cg.new_component(config)
