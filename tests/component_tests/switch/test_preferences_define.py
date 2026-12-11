"""Tests for when the switch preference is compiled in (USE_SWITCH_PREFERENCES)."""

import pytest

from esphome.components import switch
from esphome.const import (
    CONF_INITIAL_STATE,
    CONF_RESTORE_MODE,
    CONF_RESTORE_STATE,
    CONF_STATE,
)
from esphome.core import CORE
from esphome.types import ConfigType

DEFINE = "USE_SWITCH_PREFERENCES"


@pytest.mark.parametrize(
    ("config", "expected"),
    [
        # restore_mode by name, as the switch schema gives it
        ({CONF_RESTORE_MODE: "RESTORE_DEFAULT_OFF"}, True),
        ({CONF_RESTORE_MODE: "RESTORE_DEFAULT_ON"}, True),
        ({CONF_RESTORE_MODE: "RESTORE_INVERTED_DEFAULT_OFF"}, True),
        ({CONF_RESTORE_MODE: "RESTORE_INVERTED_DEFAULT_ON"}, True),
        ({CONF_RESTORE_MODE: "ALWAYS_OFF"}, False),
        ({CONF_RESTORE_MODE: "ALWAYS_ON"}, False),
        ({CONF_RESTORE_MODE: "DISABLED"}, False),
        # restore_mode as the C++ enum, as gree passes switch.RESTORE_MODES[mode]
        ({CONF_RESTORE_MODE: switch.RESTORE_MODES["RESTORE_DEFAULT_ON"]}, True),
        ({CONF_RESTORE_MODE: switch.RESTORE_MODES["ALWAYS_OFF"]}, False),
        # restore_state, with and without initial_state
        ({CONF_RESTORE_STATE: {CONF_STATE: "KEEP"}}, True),
        ({CONF_RESTORE_STATE: {CONF_STATE: "INVERT"}, CONF_INITIAL_STATE: True}, True),
        ({CONF_RESTORE_STATE: {CONF_STATE: "INITIAL"}}, False),
        (
            {CONF_RESTORE_STATE: {CONF_STATE: "INITIAL"}, CONF_INITIAL_STATE: True},
            False,
        ),
    ],
    ids=[
        "restore_default_off",
        "restore_default_on",
        "restore_inverted_default_off",
        "restore_inverted_default_on",
        "always_off",
        "always_on",
        "disabled",
        "enum_restore_default_on",
        "enum_always_off",
        "state_keep",
        "state_invert_initial_on",
        "state_initial",
        "state_initial_initial_on",
    ],
)
def test_preference_compiled_in_only_for_persistent_modes(
    config: ConfigType, expected: bool
) -> None:
    switch._resolve_restore_mode(config)

    assert (DEFINE in {define.name for define in CORE.defines}) is expected
