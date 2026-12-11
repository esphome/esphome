"""Tests for the text forms of the file.write action."""

import io
from pathlib import Path
from typing import Any

import pytest

from esphome import yaml_util
from esphome.components.file import FILE_WRITE_SCHEMA
import esphome.config_validation as cv
from esphome.core import ID


def _validate(text: str) -> dict[str, Any]:
    """Validate a file.write config whose text: is given as YAML, so values carry their source position."""
    config = yaml_util.parse_yaml(Path("test.yaml"), io.StringIO(f"text: {text}\n"))
    return FILE_WRITE_SCHEMA(config)


@pytest.mark.parametrize(
    ("text", "expected_keys"),
    [
        ('{format: "%d", args: ["1"]}', {"format", "args"}),
        ("{format: plain}", {"format", "args"}),
        ('{time_format: "%H:%M"}', {"time_format", "time"}),
        ('{time_format: "%H:%M", time: sntp_time}', {"time_format", "time"}),
    ],
)
def test_text_forms_are_accepted(text: str, expected_keys: set[str]) -> None:
    config = _validate(text)
    assert set(config["text"]) == expected_keys
    if (time_id := config["text"].get("time")) is not None:
        assert isinstance(time_id, ID)


@pytest.mark.parametrize(
    ("text", "message"),
    [
        ('{format: "%d", time_format: "%H"}', "Cannot specify more than one of"),
        ('{args: ["1"]}', "Must contain exactly one of"),
        ('{format: "%d", time: sntp_time}', "'time' goes with 'time_format'"),
        ('{time_format: "%H", args: ["1"]}', "'args' goes with 'format'"),
        ('{format: "%d %d", args: ["1"]}', "Found 2 printf-patterns"),
    ],
)
def test_text_form_errors(text: str, message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        _validate(text)
