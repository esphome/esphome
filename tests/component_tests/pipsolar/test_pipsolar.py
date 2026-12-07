"""Tests for the pipsolar PI17-only actions."""

import pytest

from esphome.components.pipsolar import (
    PROTOCOL_PI17,
    PROTOCOL_PI30,
    _final_validate,
    _pi17_action,
)
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PROTOCOL
from esphome.core import ID


def _hub(name: str, protocol: str) -> dict:
    return {CONF_ID: ID(name), CONF_PROTOCOL: protocol}


@pytest.mark.parametrize(
    "action", ["pipsolar.set_bms_info", "pipsolar.set_energy_meter_info"]
)
def test_pi17_action_on_pi30_hub_rejected(action: str) -> None:
    _pi17_action(action)({CONF_ID: ID("pi30")})
    with pytest.raises(cv.Invalid, match=f"'{action}' needs the PI17 protocol"):
        _final_validate([_hub("pi17", PROTOCOL_PI17), _hub("pi30", PROTOCOL_PI30)])


def test_pi17_action_with_omitted_id_rejected() -> None:
    """An omitted id is filled in by the ID pass after the action schema ran."""
    hub_id = ID(None, is_declaration=False)
    _pi17_action("pipsolar.set_energy_meter_info")({CONF_ID: hub_id})
    hub_id.id = "pi30"
    with pytest.raises(cv.Invalid, match="needs the PI17 protocol"):
        _final_validate([_hub("pi30", PROTOCOL_PI30)])


def test_pi17_action_on_pi17_hub_accepted() -> None:
    _pi17_action("pipsolar.set_bms_info")({CONF_ID: ID("pi17")})
    _final_validate([_hub("pi17", PROTOCOL_PI17), _hub("pi30", PROTOCOL_PI30)])
