"""Tests for the cc1101_framing option of the sx126x component."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.sx126x import CONF_CC1101_FRAMING, validate_config
from esphome.core import CORE


def _config(**options: object) -> dict:
    return {
        "modulation": "FSK",
        "bandwidth": "117_3kHz",
        "preamble_detect": 2,
        "sync_value": [0xE9, 0xCA],
        "crc_enable": False,
        "payload_length": 0,
        "whitening_enable": False,
        CONF_CC1101_FRAMING: True,
        **options,
    }


def test_replaces_length_crc_and_whitening() -> None:
    assert validate_config(_config())[CONF_CC1101_FRAMING] is True


@pytest.mark.parametrize(
    ("options", "match"),
    [
        (
            {
                "modulation": "LORA",
                "bandwidth": "125_0kHz",
                "preamble_size": 8,
                "spreading_factor": 7,
            },
            "FSK",
        ),
        ({"crc_enable": True}, "crc_enable"),
        ({"payload_length": 64}, "payload_length"),
        ({"whitening_enable": True}, "whitening_enable"),
        ({"sync_value": [], "preamble_detect": 0}, "sync_value"),
    ],
)
def test_rejects_settings_that_do_not_fit(options: dict, match: str) -> None:
    with pytest.raises(cv.Invalid, match=match):
        validate_config(_config(**options))


@pytest.mark.parametrize(
    ("config", "framing"),
    [("cc1101_framing.yaml", True), ("packet_tables.yaml", False)],
)
def test_is_only_compiled_in_when_set(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    framing: bool,
) -> None:
    main_cpp = generate_main(component_config_path(config))
    assert ("set_cc1101_framing(true);" in main_cpp) is framing
    defines = {define.name for define in CORE.defines}
    assert ("USE_SX126X_CC1101_FRAMING" in defines) is framing
