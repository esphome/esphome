import esphome.codegen as cg
from esphome.components import esp32, select
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import (
    CONF_BAND_MODE,
    DOMAIN,
    WIFI_5GHZ_VARIANTS,
    WIFI_BAND_MODES,
    WiFiComponent,
    coprocessor_lacks_5ghz,
    wifi_stays_ap_only,
)

DEPENDENCIES = ["wifi"]
CONF_WIFI_ID = "wifi_id"
# Option labels for the wifi.band_mode values, in option order; Auto first because the select starts there
BAND_MODE_OPTIONS = {"AUTO": "Auto", "2.4GHZ": "2.4 GHz", "5GHZ": "5 GHz"}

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
    if coprocessor_lacks_5ghz(wifi, fv.full_config.get()):
        raise cv.Invalid(
            "The band mode select with use_coprocessor needs an ESP32-C5 co-processor"
        )
    # The band is applied when the station starts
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
    modes = ", ".join(str(WIFI_BAND_MODES[mode]) for mode in BAND_MODE_OPTIONS)
    await selects(
        CONF_BAND_MODE,
        options=list(BAND_MODE_OPTIONS.values()),
        apply=f"set_band_mode(std::array{{{modes}}}[index])",
        publish="before",
    )
