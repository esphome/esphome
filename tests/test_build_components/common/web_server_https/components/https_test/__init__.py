"""Test-only component that serves HTTPS through the web_server_idf developer API."""

import esphome.codegen as cg
from esphome.components import web_server_idf
from esphome.components.web_server_base import CONF_WEB_SERVER_BASE_ID, WebServerBase
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

AUTO_LOAD = ["web_server_base"]

https_test_ns = cg.esphome_ns.namespace("https_test")
HttpsTest = https_test_ns.class_("HttpsTest", cg.Component)

CONF_ALLOW_WITH_HTTPS = "allow_with_https"


def _allow_with_https(config: ConfigType) -> ConfigType:
    for consumer in config[CONF_ALLOW_WITH_HTTPS]:
        web_server_idf.allow_with_https(consumer)
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(HttpsTest),
            cv.GenerateID(CONF_WEB_SERVER_BASE_ID): cv.use_id(WebServerBase),
            # Plain-HTTP consumers to accept alongside HTTPS (allow_with_https())
            cv.Optional(CONF_ALLOW_WITH_HTTPS, default=[]): cv.ensure_list(cv.string),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    web_server_idf.consume_ssl_sockets,
    _allow_with_https,
)


async def to_code(config: ConfigType) -> None:
    base = await cg.get_variable(config[CONF_WEB_SERVER_BASE_ID])
    var = cg.new_Pvariable(config[CONF_ID], base)
    await cg.register_component(var, config)
