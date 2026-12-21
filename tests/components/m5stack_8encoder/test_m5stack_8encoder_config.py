import pytest

from esphome.components.m5stack_8encoder.binary_sensor import (
    CONFIG_SCHEMA as BINARY_SCHEMA,
)
from esphome.components.m5stack_8encoder.sensor import CONFIG_SCHEMA as SENSOR_SCHEMA
import esphome.config_validation as cv
from esphome.core import CORE


@pytest.fixture(autouse=True)
def reset_core() -> None:
    CORE.reset()


@pytest.mark.parametrize(
    "changes",
    [
        {"channel": 0},
        {"channel": 9},
        {"min_value": 100, "max_value": 0},
        {"min_value": 0, "max_value": 0},
        {"initial_value": 101},
        {"initial_value": -1},
        {"max_value": 2147483648},
    ],
)
def test_invalid_encoder(changes: dict) -> None:
    config = {"name": "Encoder", "channel": 1, "min_value": 0, "max_value": 100}
    config.update(changes)
    with pytest.raises(cv.Invalid):
        SENSOR_SCHEMA(config)


@pytest.mark.parametrize("channel", range(1, 9))
def test_valid_encoder(channel: int) -> None:
    result = SENSOR_SCHEMA(
        {
            "name": "Encoder",
            "channel": channel,
            "min_value": 0,
            "max_value": 100,
            "initial_value": 50,
        }
    )
    assert result["channel"] == channel
    assert result["initial_value"] == 50


@pytest.mark.parametrize(
    ("min_value", "max_value", "expected_initial_value"),
    [(1, 100, 1), (-100, -1, -1), (-100, 100, 0)],
)
def test_default_initial_value_is_clamped_to_range(
    min_value: int, max_value: int, expected_initial_value: int
) -> None:
    result = SENSOR_SCHEMA(
        {
            "name": "Encoder",
            "channel": 1,
            "min_value": min_value,
            "max_value": max_value,
        }
    )
    assert result["initial_value"] == expected_initial_value


@pytest.mark.parametrize(
    "config",
    [
        {"type": "button"},
        {"type": "button", "channel": 9},
        {"type": "switch", "channel": 1},
        {"type": "unknown"},
    ],
)
def test_invalid_binary(config: dict) -> None:
    with pytest.raises(cv.Invalid):
        BINARY_SCHEMA({"name": "Input", **config})


@pytest.mark.parametrize(
    "config",
    [
        *[{"type": "button", "channel": channel} for channel in range(1, 9)],
        {"type": "switch"},
    ],
)
def test_valid_binary(config: dict) -> None:
    assert BINARY_SCHEMA({"name": "Input", **config})["type"] == config["type"]


@pytest.mark.parametrize(
    ("domain", "platform_config"),
    [
        ("sensor", {"channel": 5}),
        ("binary_sensor", {"type": "button", "channel": 5}),
        ("binary_sensor", {"type": "switch"}),
    ],
)
@pytest.mark.parametrize("same_hub", [True, False])
def test_duplicate_channels(domain: str, platform_config: dict, same_hub: bool) -> None:
    from esphome.components.m5stack_8encoder import binary_sensor, sensor
    import esphome.final_validate as fv

    validator = (sensor if domain == "sensor" else binary_sensor).FINAL_VALIDATE_SCHEMA
    first = {
        "platform": "m5stack_8encoder",
        "m5stack_8encoder_id": "hub1",
        **platform_config,
    }
    second = {**first, "m5stack_8encoder_id": "hub1" if same_hub else "hub2"}
    token = fv.full_config.set({domain: [first, second]})
    try:
        if same_hub:
            with pytest.raises(cv.Invalid, match="only be configured once"):
                validator(first)
        else:
            assert validator(first) == first
    finally:
        fv.full_config.reset(token)
