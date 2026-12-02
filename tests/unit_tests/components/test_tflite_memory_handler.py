"""Tests for the tflite_memory_handler configuration checks."""

from unittest.mock import patch

import pytest

from esphome.components import tflite_memory_handler
from esphome.components.tflite_memory_handler import CONF_ARENA_LOCATION
import esphome.config_validation as cv
from esphome.const import CONF_DISABLED
import esphome.final_validate as fv


def _validate(arena_location: str, psram_config: dict | None) -> None:
    full_config = {"tflite_memory_handler": {CONF_ARENA_LOCATION: arena_location}}
    if psram_config is not None:
        full_config["psram"] = psram_config
    token = fv.full_config.set(full_config)
    try:
        tflite_memory_handler.FINAL_VALIDATE_SCHEMA(
            {CONF_ARENA_LOCATION: arena_location}
        )
    finally:
        fv.full_config.reset(token)


@pytest.mark.parametrize("arena_location", ["auto", "internal"])
def test_other_arena_locations_need_no_psram(arena_location: str) -> None:
    _validate(arena_location, None)


@pytest.mark.parametrize("psram_config", [None, {CONF_DISABLED: True}])
def test_psram_arena_without_enabled_psram_is_rejected(
    psram_config: dict | None,
) -> None:
    with pytest.raises(cv.Invalid, match="requires an enabled psram: component"):
        _validate("psram", psram_config)


def test_psram_arena_with_the_component_is_accepted() -> None:
    _validate("psram", {CONF_DISABLED: False})


@pytest.mark.parametrize(
    ("guaranteed", "warned"), [(False, True), (True, False)], ids=["maybe", "sure"]
)
def test_psram_arena_warns_unless_psram_is_guaranteed(
    caplog: pytest.LogCaptureFixture, guaranteed: bool, warned: bool
) -> None:
    """ignore_not_found keeps a board without PSRAM failing only at boot."""
    with (
        patch.object(
            tflite_memory_handler.psram, "is_guaranteed", return_value=guaranteed
        ),
        caplog.at_level("WARNING", logger=tflite_memory_handler.__name__),
    ):
        tflite_memory_handler.warn_unguaranteed_psram({CONF_ARENA_LOCATION: "psram"})

    assert (
        any("ignore_not_found" in record.getMessage() for record in caplog.records)
        is warned
    )
