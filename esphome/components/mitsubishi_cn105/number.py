"""Raw installer function settings for Mitsubishi CN105."""

from typing import Any

import esphome.codegen as cg
from esphome.components import number
import esphome.config_validation as cv
from esphome.const import CONF_CODE, CONF_MODE, CONF_NAME, ENTITY_CATEGORY_CONFIG
import esphome.final_validate as fv
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType

from . import (
    CONF_MITSUBISHI_CN105_ID,
    DOMAIN,
    MITSUBISHI_CN105_DEVICE_SCHEMA,
    mitsubishi_ns,
)

DEPENDENCIES = [DOMAIN]
CONF_INSTALLER_SETTINGS = "installer_settings"
CONF_RECOVER_ON_WRITE = "recover_on_write"
MIN_FUNCTION = 101
MAX_FUNCTION = 163
MIN_SETTING = 1
MAX_SETTING = 3

InstallerNumber = mitsubishi_ns.class_("InstallerNumber", number.Number)
INSTALLER_PUBLISHER = cg.HubFunction(
    "installer", cg.void, [], define="USE_MITSUBISHI_CN105_INSTALLER_NUMBER"
)
DUMP_PUBLISHER = cg.HubFunction("dump", cg.void, [(cg.const_char_ptr, "tag")])

_SETTING_SCHEMA = number.number_schema(
    InstallerNumber, entity_category=ENTITY_CATEGORY_CONFIG
).extend(
    {
        cv.Required(CONF_CODE): cv.int_range(min=MIN_FUNCTION, max=MAX_FUNCTION),
        cv.Optional(CONF_MODE, default="BOX"): cv.enum(number.NUMBER_MODES, upper=True),
    }
)


@schema_extractor("scalar_values")
def _expand_all(value: Any) -> Any:
    if value is SCHEMA_EXTRACT:
        return ("all",)
    if value == "all":
        return [
            {CONF_CODE: code, CONF_NAME: f"Installer Function {code}"}
            for code in range(MIN_FUNCTION, MAX_FUNCTION + 1)
        ]
    return value


def _unique_codes(entries: list[ConfigType]) -> list[ConfigType]:
    codes = [entry[CONF_CODE] for entry in entries]
    if len(codes) != len(set(codes)):
        raise cv.Invalid("Installer function codes must be unique per hub")
    return entries


CONFIG_SCHEMA = MITSUBISHI_CN105_DEVICE_SCHEMA.extend(
    {
        cv.Required(CONF_INSTALLER_SETTINGS): cv.All(
            _expand_all,
            cv.ensure_list(_SETTING_SCHEMA),
            cv.Length(min=1),
            _unique_codes,
        ),
        cv.Optional(CONF_RECOVER_ON_WRITE, default=False): cv.boolean,
    }
)

FINAL_VALIDATE_SCHEMA = fv.unique_platform_key(
    domain="number",
    platform=DOMAIN,
    keys=(CONF_MITSUBISHI_CN105_ID,),
    message="Only one mitsubishi_cn105 number entry is allowed per hub",
)


async def to_code(config: ConfigType) -> None:
    cg.add_define("USE_MITSUBISHI_CN105_INSTALLER_NUMBER")
    hub = await cg.get_variable(config[CONF_MITSUBISHI_CN105_ID])
    for entry in config[CONF_INSTALLER_SETTINGS]:
        var = await number.new_number(
            entry,
            hub,
            entry[CONF_CODE],
            config[CONF_RECOVER_ON_WRITE],
            min_value=MIN_SETTING,
            max_value=MAX_SETTING,
            step=1,
        )
        INSTALLER_PUBLISHER.add(hub, var.publish_installer_setting())
        DUMP_PUBLISHER.add(hub, var.dump_config(DUMP_PUBLISHER.param("tag")))
