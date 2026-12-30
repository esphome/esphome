"""Compile the light JSON schema without MQTT or a web server, which the host cannot run."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.types import ConfigType

DOMAIN = "light_json_test"
AUTO_LOAD = ["json"]

CONFIG_SCHEMA = cv.Schema({})


async def to_code(config: ConfigType) -> None:
    # light_json_schema.cpp is only compiled with MQTT or a web server
    cg.add_define("USE_WEBSERVER")
    # api_connection.cpp reports the port whenever USE_WEBSERVER is set
    cg.add_define("USE_WEBSERVER_PORT", 80)
