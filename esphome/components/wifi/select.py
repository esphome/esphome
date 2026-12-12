import esphome.codegen as cg
from esphome.components import esp32, select
import esphome.config_validation as cv
from esphome.const import CONF_AP, ENTITY_CATEGORY_CONFIG
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import (
    CONF_AP_MODE,
    CONF_BAND_MODE,
    DOMAIN,
    WIFI_5GHZ_VARIANTS,
    WIFI_AP_MODE_FALLBACK,
    WiFiComponent,
    wifi_stays_ap_only,
)

DEPENDENCIES = ["wifi"]
CONF_WIFI_ID = "wifi_id"

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_WIFI_ID): cv.use_id(WiFiComponent),
            cv.Required(CONF_BAND_MODE): select.select_schema(
                select.ApplySelect, entity_category=ENTITY_CATEGORY_CONFIG
            ),
        }
    ),
    esp32.only_on_variant(supported=WIFI_5GHZ_VARIANTS),
)


def _validate_band_mode(config: ConfigType) -> ConfigType:
    wifi = fv.get_declaring_config(config[CONF_WIFI_ID])
    if wifi.get(CONF_BAND_MODE, "AUTO") != "AUTO":
        raise cv.Invalid("The band mode select requires wifi.band_mode: AUTO")
    if (ap := wifi.get(CONF_AP)) and ap[CONF_AP_MODE] != WIFI_AP_MODE_FALLBACK:
        raise cv.Invalid(
            "The band mode select requires ap_mode: FALLBACK when using an access point"
        )
    if wifi_stays_ap_only(wifi, fv.full_config.get()):
        raise cv.Invalid(
            "The band mode select requires a station network or WiFi provisioning"
        )
    return config


FINAL_VALIDATE_SCHEMA = cv.All(
    fv.unique_platform_key(
        domain="select",
        platform=DOMAIN,
        message="Only one WiFi band mode select is allowed",
    ),
    _validate_band_mode,
)


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_WIFI_BAND_MODE_SELECT")
    selects = select.sub_selects(config, parent=config[CONF_WIFI_ID])
    await selects(
        CONF_BAND_MODE,
        options=["Auto", "2.4 GHz", "5 GHz"],
        apply="request_band_mode(index)",
    )
