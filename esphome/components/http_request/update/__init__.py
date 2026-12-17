import esphome.codegen as cg
from esphome.components import api, ota, update
from esphome.components.esphome.ota import unprotected_ota_configured
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import CONF_SOURCE
from esphome.core import CORE
from esphome.types import ConfigType

from .. import (
    CONF_HTTP_REQUEST_ID,
    HttpRequestComponent,
    custom_ca_configured,
    http_request_ns,
)
from ..ota import OtaHttpRequestComponent

AUTO_LOAD = ["json"]
CODEOWNERS = ["@jesserockz"]
DEPENDENCIES = ["ota.http_request"]

HttpRequestUpdate = http_request_ns.class_(
    "HttpRequestUpdate", update.UpdateEntity, cg.PollingComponent
)

CONF_OTA_ID = "ota_id"

CONFIG_SCHEMA = (
    update.update_schema(HttpRequestUpdate)
    .extend(
        {
            cv.GenerateID(CONF_OTA_ID): cv.use_id(OtaHttpRequestComponent),
            cv.GenerateID(CONF_HTTP_REQUEST_ID): cv.use_id(HttpRequestComponent),
            cv.Required(CONF_SOURCE): cv.url,
        }
    )
    .extend(cv.polling_component_schema("6h"))
)


async def to_code(config: ConfigType) -> None:
    var = await update.new_update(config)
    await cg.add_variable(var.set_ota_parent, config[CONF_OTA_ID])
    await cg.add_variable(var.set_request_parent, config[CONF_HTTP_REQUEST_ID])

    cg.add(var.set_source_url_static(config[CONF_SOURCE]))

    ota.request_ota_global_state_listener()
    # An API client that asks for it reads the manifest instead of the device, unless the device trusts only its own
    # CA, which the client's download would not enforce. A checker can hold back an update, so it must be a client
    # that could install firmware anyway: on an encrypted connection, or on plaintext while an open OTA already
    # accepts any firmware. Without either no client can be one, and the feature is left out.
    if "api" in CORE.loaded_integrations and not custom_ca_configured():
        if unprotected_ota_configured():
            cg.add_define("USE_UPDATE_CLIENT_CHECK")
            cg.add_define("USE_UPDATE_CLIENT_CHECK_PLAINTEXT")
        elif api.encryption_configured():
            cg.add_define("USE_UPDATE_CLIENT_CHECK")

    await cg.register_component(var, config)


# The client check code is fully #ifdef'd on USE_UPDATE_CLIENT_CHECK, set only when a client may check
FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {"http_request_update_client_check.cpp": "USE_UPDATE_CLIENT_CHECK"}
)
