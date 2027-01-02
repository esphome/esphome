"""Tests for the Zigbee OTA platform."""

from __future__ import annotations

import logging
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
import esphome.config_validation as cv
from esphome.const import CONF_ADVANCED, CONF_FRAMEWORK, CONF_VALUE
from esphome.core import CORE
import esphome.final_validate as fv
from esphome.types import ConfigType


def test_default_manufacturer_code_matches_node_descriptor() -> None:
    """The OTA default is the code that the node descriptor reports."""
    header = (Path(zigbee.__file__).parent / "zigbee_esp32.h").read_text()
    match = re.search(r"manufacturer_code_\{(0x[0-9A-Fa-f]+)\}", header)

    assert match is not None
    assert int(match.group(1), 16) == DEFAULT_MANUFACTURER_CODE


def _run_final_validate(
    zigbee_config: dict[str, int],
    image_type: int = 0x0101,
    advanced: ConfigType | None = None,
) -> int:
    """Run the final validation and return the cluster's manufacturer code."""
    attribute: dict[str, int] = {}
    data = {KEY_ZIGBEE: {ota.KEY_ZIGBEE_OTA_MANUFACTURER_ATTR: attribute}}
    config = {
        ota.CONF_IMAGE_TYPE: image_type,
        ota.CONF_FILE_VERSION: 1,
        ota.CONF_COMPRESS: True,
    }
    token = fv.full_config.set(
        {
            KEY_ZIGBEE: zigbee_config,
            "esp32": {CONF_FRAMEWORK: {CONF_ADVANCED: advanced or {}}},
        }
    )
    try:
        with patch.object(CORE, "data", data), patch.object(CORE, "name", "test"):
            ota._final_validate(config)
    finally:
        fv.full_config.reset(token)
    return attribute[CONF_VALUE]


@pytest.mark.parametrize(
    ("zigbee_config", "image_type", "expected"),
    [
        ({}, 0x0101, DEFAULT_MANUFACTURER_CODE),
        ({}, 0x0FFF, DEFAULT_MANUFACTURER_CODE),
        ({CONF_MANUFACTURER_CODE: 0x1234}, 0x0101, 0x1234),
        ({CONF_MANUFACTURER_CODE: 0x1234}, 0xFFBF, 0x1234),
        ({CONF_MANUFACTURER_CODE: 0}, 0x1000, 0),
    ],
)
def test_ota_manufacturer_code(
    zigbee_config: dict[str, int], image_type: int, expected: int
) -> None:
    """The OTA cluster uses the manufacturer code of the zigbee component."""
    assert _run_final_validate(zigbee_config, image_type) == expected


def test_image_type_limited_with_default_manufacturer_code() -> None:
    """The shared default code only leaves the lower image types."""
    with pytest.raises(cv.Invalid, match="at most 0x0FFF") as exc_info:
        _run_final_validate({}, 0x1000)

    assert exc_info.value.path == [ota.CONF_IMAGE_TYPE]


@pytest.mark.parametrize(
    ("advanced", "expected"),
    [
        ({}, "without signed OTA verification"),
        ({"signed_ota_verification": {}}, "--image-type 257 --file-version 1"),
        ({"signed_ota_verification": {"signing_key": "key.pem"}}, None),
    ],
)
def test_signing_warning(
    advanced: ConfigType, expected: str | None, caplog: pytest.LogCaptureFixture
) -> None:
    """Validation warns unless the build signs the image itself."""
    with caplog.at_level(logging.WARNING):
        _run_final_validate({}, advanced=advanced)

    if expected is None:
        assert not caplog.records
    else:
        assert expected in caplog.text
