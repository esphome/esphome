import logging

import esphome.codegen as cg
from esphome.components.esp32 import add_idf_component
from esphome.components.ota import (
    BASE_OTA_SCHEMA,
    DOMAIN as OTA_DOMAIN,
    OTAComponent,
    ota_to_code,
)
from esphome.config_helpers import merge_platform_entries
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.core import CORE, coroutine_with_priority
from esphome.coroutine import CoroPriority
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import DOMAIN

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@esphome/core"]
DEPENDENCIES = ["network", "web_server_base"]

web_server_ns = cg.esphome_ns.namespace("web_server")
WebServerOTAComponent = web_server_ns.class_("WebServerOTAComponent", OTAComponent)


def _web_server_ota_final_validate(config: ConfigType) -> None:
    """Merge multiple web_server OTA instances into one.

    Multiple web_server OTA instances register duplicate HTTP handlers for /update,
    causing undefined behavior. Merge them into a single instance.
    """
    full_conf = fv.full_config.get()

    def check_ids(merged: ConfigType, ota_conf: ConfigType) -> None:
        # Validate that IDs are consistent if manually specified
        if (
            merged[CONF_ID].is_manual
            and ota_conf[CONF_ID].is_manual
            and merged[CONF_ID] != ota_conf[CONF_ID]
        ):
            raise cv.Invalid(
                f"Found multiple web_server OTA configurations but {CONF_ID} is inconsistent"
            )

    result = merge_platform_entries(
        full_conf.get(OTA_DOMAIN, []), DOMAIN, check=check_ids
    )
    if (count := result.counts.get(None, 0)) <= 1:
        return

    _LOGGER.warning(
        "Found and merged %d web_server OTA configurations into one instance",
        count,
    )

    full_conf[OTA_DOMAIN] = result.entries
    fv.full_config.set(full_conf)


CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(WebServerOTAComponent),
        }
    )
    .extend(BASE_OTA_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = _web_server_ota_final_validate


@coroutine_with_priority(CoroPriority.WEB_SERVER_OTA)
async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await ota_to_code(var, config)
    await cg.register_component(var, config)
    cg.add_define("USE_WEBSERVER_OTA")
    # web_server and prometheus create the server in an earlier setup(); without them
    # the handler waits until captive_portal starts it
    if not {"web_server", "prometheus"} & CORE.config.keys():
        cg.add_define("USE_WEBSERVER_BASE_PENDING_HANDLER")
    # no MD5: the ESP8266 backend checks the image by its structure instead
    cg.add_define("USE_OTA_WITHOUT_MD5")
    if CORE.is_esp32:
        add_idf_component(name="zorxx/multipart-parser", ref="1.0.1")
