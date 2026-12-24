"""Tests for the shelly_dimmer firmware version validation."""

import pytest

from esphome import config_validation as cv
from esphome.components.shelly_dimmer.light import validate_version


def test_accepts_a_firmware_version() -> None:
    assert validate_version("51.7") == "51.7"


@pytest.mark.parametrize(
    "value",
    [
        # An unquoted YAML float must not be silently coerced into the
        # version text, so 51.7 is rejected like any other non-string.
        51.7,
        True,
        None,
        ["51.7"],
    ],
)
def test_rejects_non_string_firmware_versions(value: object) -> None:
    with pytest.raises(cv.Invalid):
        validate_version(value)
