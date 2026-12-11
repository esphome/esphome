import logging

import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_INITIAL_STATE,
    CONF_RESTORE_MODE,
    CONF_RESTORE_STATE,
    ENTITY_CATEGORY_CONFIG,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from .audio_dac import (
    CONF_ALWAYS_ON,
    CONF_EQ_MODE,
    CONF_RAW_BIQUADS,
    CONF_TAS58XX_ID,
    TAS58xx,
    eq_mode_switch_count,
    raw_biquads,
)

_LOGGER = logging.getLogger(__name__)

CONF_ACTIVATE = "activate"


def _state_switch_schema(message: str) -> cv.Schema:
    """A switch that shows the amplifier's state, ON after every boot, so the restore options are rejected."""
    return switch.switch_schema(
        switch.ApplySwitch,
        default_restore_mode="DISABLED",
        entity_category=ENTITY_CATEGORY_CONFIG,
    ).extend(
        cv.indexed_keys(
            (CONF_RESTORE_MODE, CONF_RESTORE_STATE, CONF_INITIAL_STATE),
            cv.invalid(message),
        )
    )


CONFIG_SCHEMA = {
    cv.GenerateID(CONF_ID): cv.declare_id(cg.EntityBase),
    cv.GenerateID(CONF_TAS58XX_ID): cv.use_id(TAS58xx),
    # On activates the amplifier (play), off puts it into deep sleep
    cv.Optional(CONF_ACTIVATE): _state_switch_schema(
        "Not supported: the activate switch shows the amplifier's state, which is ON after every boot"
    ),
    # On runs the EQ; off turns off the EQ entries that are not always on
    cv.Optional(CONF_EQ_MODE): _state_switch_schema(
        "Not supported: the EQ switch is ON after every boot"
    ),
}


def _final_validate(config: ConfigType) -> ConfigType:
    if CONF_EQ_MODE not in config:
        return config
    dac_id = config[CONF_TAS58XX_ID]
    # The amplifier keeps one EQ switch, so a second one would not show the EQ state
    if eq_mode_switch_count(dac_id) > 1:
        raise cv.Invalid(
            f"Only one tas58xx '{CONF_EQ_MODE}' switch is allowed per audio_dac ('{dac_id}')",
            [CONF_EQ_MODE],
        )
    dac = fv.get_declaring_config(dac_id)
    if not (biquads := raw_biquads(dac)):
        raise cv.Invalid(
            f"'{CONF_EQ_MODE}' needs at least one EQ entry on the tas58xx ({CONF_RAW_BIQUADS})",
            [CONF_EQ_MODE],
        )
    if all(entry[CONF_ALWAYS_ON] for entry in biquads):
        _LOGGER.warning(
            "%s: every EQ entry is always_on: true, so %s changes no filter; "
            "turning it on or off will result in audio output muting briefly",
            dac[CONF_ID],
            CONF_EQ_MODE,
        )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_TAS58XX_ID])
    switches = switch.sub_switches(config, parent=hub)
    # The amplifier publishes the state (see TAS58xx::publish_active_()), so the switch does not publish it
    await switches(CONF_ACTIVATE, apply="set_active(state)")
    if CONF_EQ_MODE in config:
        cg.add_define("USE_TAS58XX_EQ_MODE")
        # Published only once the mute write succeeded; otherwise the switch springs back
        await switches(CONF_EQ_MODE, apply="set_eq_mode(state)", publish="on_success")
