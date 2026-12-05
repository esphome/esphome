"""Explicit queries of Mitsubishi CN105 installer settings."""

import esphome.codegen as cg
from esphome.components import button
from esphome.components.const import CONF_QUERY_PARAMS
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.types import ConfigType

from . import CONF_MITSUBISHI_CN105_ID, DOMAIN, MITSUBISHI_CN105_DEVICE_SCHEMA
from .number import DUMP_PUBLISHER

DEPENDENCIES = [DOMAIN]

CONFIG_SCHEMA = MITSUBISHI_CN105_DEVICE_SCHEMA.extend(
    {
        cv.Required(CONF_QUERY_PARAMS): button.query_button_schema(button.ApplyButton),
    }
)


def _validate_installer_numbers(config: ConfigType) -> ConfigType:
    if not fv.platform_entries(
        domain="number",
        platform=DOMAIN,
        match={CONF_MITSUBISHI_CN105_ID: config[CONF_MITSUBISHI_CN105_ID]},
    ):
        raise cv.Invalid(
            "query_params requires Mitsubishi CN105 installer numbers to be configured",
            path=[CONF_MITSUBISHI_CN105_ID],
        )
    return config


FINAL_VALIDATE_SCHEMA = _validate_installer_numbers


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_MITSUBISHI_CN105_ID])
    buttons = button.sub_buttons(config, parent=hub)
    var = await buttons(CONF_QUERY_PARAMS, None, apply="query_installer_settings()")
    DUMP_PUBLISHER.add(
        hub,
        button.button_ns.log_button(
            DUMP_PUBLISHER.param("tag"),
            "",
            cg.RawExpression('LOG_STR_LITERAL("Installer Settings Query")'),
            var,
        ),
    )
