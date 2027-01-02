import logging

import esphome.codegen as cg
from esphome.components import time as time_
from esphome.components.esp32 import set_idf_sdkconfig_default
from esphome.components.rp2 import add_lwip_option
from esphome.components.time import DOMAIN as TIME_DOMAIN
from esphome.config_helpers import merge_platform_entries
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_SERVERS,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_LN882X,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
)
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import DOMAIN

_LOGGER = logging.getLogger(__name__)

DEPENDENCIES = ["network"]


sntp_ns = cg.esphome_ns.namespace("sntp")
SNTPComponent = sntp_ns.class_("SNTPComponent", time_.RealTimeClock)

DEFAULT_SERVERS = ["0.pool.ntp.org", "1.pool.ntp.org", "2.pool.ntp.org"]


def _sntp_final_validate(config: ConfigType) -> None:
    """Merge multiple SNTP instances into one, similar to OTA merging behavior."""
    full_conf = fv.full_config.get()

    def check_ids(merged: ConfigType, sntp_conf: ConfigType) -> None:
        # Validate that IDs are consistent if manually specified
        if merged[CONF_ID].is_manual and sntp_conf[CONF_ID].is_manual:
            raise cv.Invalid(
                f"Found multiple SNTP configurations but {CONF_ID} is inconsistent"
            )

    result = merge_platform_entries(
        full_conf.get(TIME_DOMAIN, []), DOMAIN, check=check_ids
    )
    if (count := result.counts.get(None, 0)) <= 1:
        return
    merged = result.merged[None]

    # Deduplicate servers while preserving order
    servers = merged[CONF_SERVERS]
    unique_servers = list(dict.fromkeys(servers))

    # Warn if we're dropping servers due to 3-server limit
    if len(unique_servers) > 3:
        dropped = unique_servers[3:]
        unique_servers = unique_servers[:3]
        _LOGGER.warning(
            "SNTP supports maximum 3 servers. Dropped excess server(s): %s",
            dropped,
        )

    merged[CONF_SERVERS] = unique_servers

    _LOGGER.warning(
        "Found and merged %d SNTP time configurations into one instance",
        count,
    )

    full_conf[TIME_DOMAIN] = result.entries
    fv.full_config.set(full_conf)


CONFIG_SCHEMA = cv.All(
    time_.TIME_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(SNTPComponent),
            cv.Optional(CONF_SERVERS, default=DEFAULT_SERVERS): cv.All(
                cv.ensure_list(cv.Any(cv.domain, cv.hostname)), cv.Length(min=1, max=3)
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(
        [
            PLATFORM_ESP32,
            PLATFORM_ESP8266,
            PLATFORM_RP2,
            PLATFORM_BK72XX,
            PLATFORM_LN882X,
            PLATFORM_RTL87XX,
        ]
    ),
)

FINAL_VALIDATE_SCHEMA = _sntp_final_validate


async def to_code(config: ConfigType) -> None:
    servers = config[CONF_SERVERS]

    # Define server count at compile time
    cg.add_define("SNTP_SERVER_COUNT", len(servers))

    # One string literal argument per server
    var = await cg.new_component(config, *servers)
    await time_.register_time(var, config)

    if (count := len(servers)) > 1:
        if CORE.is_esp32:
            set_idf_sdkconfig_default("CONFIG_LWIP_SNTP_MAX_SERVERS", count)
        elif CORE.is_rp2:
            add_lwip_option("SNTP_MAX_SERVERS", count)
        elif CORE.is_libretiny:
            cg.add_platformio_option(
                "custom_options.lwip", [f"SNTP_MAX_SERVERS={count}"]
            )
        elif CORE.is_esp8266 and servers != DEFAULT_SERVERS:
            # The prebuilt lwIP polls one server; only its IPv6 build polls three
            _LOGGER.warning(
                "SNTP on ESP8266 uses only the first server (all 3 with enable_ipv6), "
                "the rest are ignored"
            )
