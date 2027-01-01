"""An empty substitute search must be rejected before it can hang the device."""

import pytest

from esphome.components.text_sensor import validate_filters
import esphome.config_validation as cv


def test_substitute_rejects_empty_from() -> None:
    with pytest.raises(cv.Invalid, match="cannot be empty"):
        validate_filters([{"substitute": [{"from": "", "to": "x"}]}])


def test_substitute_rejects_arrow_with_empty_from() -> None:
    with pytest.raises(cv.Invalid, match="cannot be empty"):
        validate_filters([{"substitute": ["->x"]}])


def test_substitute_allows_an_empty_replacement() -> None:
    validated = validate_filters([{"substitute": [{"from": "a", "to": ""}]}])
    pair = validated[0]["substitute"][0]
    assert pair["from"] == "a"
    assert pair["to"] == ""


def test_map_still_allows_an_empty_from() -> None:
    validated = validate_filters([{"map": ["->offline"]}])
    pair = validated[0]["map"][0]
    assert pair["from"] == ""
    assert pair["to"] == "offline"
