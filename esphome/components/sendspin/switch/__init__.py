import logging

import esphome.codegen as cg
from esphome.components import switch
from esphome.components.api import wizard
from esphome.components.const import CONF_ENABLED
from esphome.components.switch import DOMAIN as SWITCH_DOMAIN
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_INITIAL_STATE,
    CONF_RESTORE_MODE,
    CONF_RESTORE_STATE,
    CONF_SOURCE,
    CONF_TYPE,
    ENTITY_CATEGORY_CONFIG,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import (
    CONF_SENDSPIN_ID,
    CONF_STATIC_PAIRING_CODE,
    CONF_UNPAIRED_ACCESS,
    DOMAIN,
    SendspinHub,
    _get_data,
    _has_pairing_method,
    default_unpaired_access,
    request_switch,
    sendspin_ns,
)

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@kahrendt"]
DEPENDENCIES = ["sendspin"]

SendspinUnpairedAccessSwitch = sendspin_ns.class_(
    "SendspinUnpairedAccessSwitch", switch.Switch, cg.Component
)


def _switch_schema(class_: cg.MockObjClass) -> cv.Schema:
    return switch.switch_schema(
        class_,
        block_inverted=True,
        default_restore_mode="RESTORE_DEFAULT_ON",
        entity_category=ENTITY_CATEGORY_CONFIG,
    ).extend({cv.GenerateID(CONF_SENDSPIN_ID): cv.use_id(SendspinHub)})


def _note_default_restore(config: ConfigType) -> ConfigType:
    """Record whether the switch leaves its restore option to the hub's default.

    switch_schema() fills in a restore mode, so this runs on the config as written.
    """
    _get_data().unpaired_access_switch_uses_default = not any(
        key in config
        for key in (CONF_RESTORE_MODE, CONF_RESTORE_STATE, CONF_INITIAL_STATE)
    )
    return config


def _request_switch(config: ConfigType) -> ConfigType:
    """Tell the hub to wait for this switch before the client's first start.

    Also give the switch the wizard role sendspin.<type>, which Home Assistant knows it by.
    """
    request_switch(config[CONF_TYPE])
    wizard.register_entity_role(config[CONF_ID], f"{DOMAIN}.{config[CONF_TYPE]}")
    return config


CONFIG_SCHEMA = cv.All(
    cv.typed_schema(
        {
            CONF_ENABLED: _switch_schema(switch.ApplySwitch),
            CONF_UNPAIRED_ACCESS: cv.All(
                _note_default_restore,
                _switch_schema(SendspinUnpairedAccessSwitch).extend(
                    cv.COMPONENT_SCHEMA
                ),
            ),
        },
        key=CONF_TYPE,
    ),
    cv.only_on_esp32,
    _request_switch,
)


# Two switches of one type would each drive the same hub setting.
_validate_unique_type = fv.unique_platform_key(
    domain=SWITCH_DOMAIN,
    platform=DOMAIN,
    keys=(CONF_TYPE,),
    message="Only one sendspin '{type}' switch is allowed",
)


def _final_validate(config: ConfigType) -> None:
    _validate_unique_type(config)
    if config[CONF_TYPE] != CONF_UNPAIRED_ACCESS:
        return
    hub_config = fv.full_config.get().get(DOMAIN, {})
    if CONF_UNPAIRED_ACCESS in hub_config:
        raise cv.Invalid(
            f"'{DOMAIN}: {CONF_UNPAIRED_ACCESS}' cannot be set together with an "
            f"{CONF_UNPAIRED_ACCESS} switch; set the switch's restore_mode instead"
        )
    starts_off = _get_data().unpaired_access_switch_uses_default and (
        not default_unpaired_access(hub_config)
    )
    if starts_off:
        # With a source, unpaired access starts off. Set here, not in to_code, so the
        # validated config shows it and compiling that output keeps it.
        config[CONF_RESTORE_MODE] = switch.validate_restore_mode("RESTORE_DEFAULT_OFF")
    if not _has_pairing_method(hub_config):
        _LOGGER.warning(
            "The %s switch has no pairing code (%s or a dynamic pairing code), so while "
            "it is off a new server can only pair through the native API when it uses an "
            "encryption key%s",
            CONF_UNPAIRED_ACCESS,
            CONF_STATIC_PAIRING_CODE,
            (
                f". With no saved state it starts off because the hub has a "
                f"'{CONF_SOURCE}'; set 'restore_mode: RESTORE_DEFAULT_ON' to start it on instead"
            )
            if starts_off
            else "",
        )


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config: ConfigType) -> None:
    if config[CONF_TYPE] == CONF_ENABLED:
        # The hub restores this switch in its setup() and logs it.
        hub = await cg.get_variable(config[CONF_SENDSPIN_ID])
        switches = switch.sub_switches(config, parent=hub)
        await switches.create(
            config, hub.set_enabled_switch, apply="set_enabled(state)", publish="after"
        )
        cg.add_define("USE_SENDSPIN_ENABLED_SWITCH", True)
        return
    var = await switch.new_switch(config)
    await cg.register_component(var, config)
    await cg.register_parented(var, config[CONF_SENDSPIN_ID])
    cg.add_define("USE_SENDSPIN_SWITCH", True)
