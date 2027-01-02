"""Tests for the Zigbee OTA platform."""

from __future__ import annotations

from pathlib import Path
import re
from unittest.mock import patch

import pytest

from esphome.components import zigbee
from esphome.components.zigbee import ota
from esphome.components.zigbee.const import (
    CONF_MANUFACTURER_CODE,
    DEFAULT_MANUFACTURER_CODE,
    KEY_ZIGBEE,
)
from esphome.const import CONF_VALUE
from esphome.core import CORE
import esphome.final_validate as fv


def test_default_manufacturer_code_matches_node_descriptor() -> None:
    """The OTA default is the code that the node descriptor reports."""
    header = (Path(zigbee.__file__).parent / "zigbee_esp32.h").read_text()
    match = re.search(r"manufacturer_code_\{(0x[0-9A-Fa-f]+)\}", header)

    assert match is not None
    assert int(match.group(1), 16) == DEFAULT_MANUFACTURER_CODE


@pytest.mark.parametrize(
    ("zigbee_config", "expected"),
    [
        ({}, DEFAULT_MANUFACTURER_CODE),
        ({CONF_MANUFACTURER_CODE: 0x1234}, 0x1234),
        ({CONF_MANUFACTURER_CODE: 0}, 0),
    ],
)
def test_ota_manufacturer_code(zigbee_config: dict[str, int], expected: int) -> None:
    """The OTA cluster uses the manufacturer code of the zigbee component."""
    attribute: dict[str, int] = {}
    data = {KEY_ZIGBEE: {ota.KEY_ZIGBEE_OTA_MANUFACTURER_ATTR: attribute}}
    token = fv.full_config.set({KEY_ZIGBEE: zigbee_config})
    try:
        with patch.object(CORE, "data", data):
            ota._final_validate({})
    finally:
        fv.full_config.reset(token)

    assert attribute[CONF_VALUE] == expected
