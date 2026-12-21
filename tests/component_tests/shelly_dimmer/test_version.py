"""Tests for the shelly_dimmer firmware version validation."""

import pytest

from esphome import config_validation as cv
from esphome.components.shelly_dimmer.light import validate_version


def test_accepts_a_firmware_version() -> None:
    assert validate_version("51.7") == "51.7"


def test_accepts_an_unquoted_version_as_a_string() -> None:
    # cv.string coerces the YAML float 51.7 before parsing, so an unquoted
    # version works instead of crashing with a re.fullmatch TypeError.
    assert validate_version(51.7) == "51.7"


@pytest.mark.parametrize(
    "value",
    [
        True,
        None,
        ["51.7"],
    ],
)
def test_rejects_non_string_firmware_versions(value: object) -> None:
    with pytest.raises(cv.Invalid):
        validate_version(value)
