"""Virtual-light validation, including interactions with existing platforms."""

from pathlib import Path

import pytest

from esphome.config import validate_config
from esphome.core import CORE
from esphome.types import ConfigType


def base_config() -> ConfigType:
    return {
        "esphome": {"name": "angle-test"},
        "esp32": {"variant": "esp32s3", "framework": {"type": "esp-idf"}},
        "i2c": {"sda": 13, "scl": 15},
        "m5stack_8angle": {"id": "angle", "virtual_lights": {}},
        "light": [
            {
                "platform": "m5stack_8angle",
                "type": "virtual",
                "m5stack_8angle_id": "angle",
                "channel": 1,
                "name": "CH1",
            }
        ],
    }


def errors(config: ConfigType) -> str:
    CORE.reset()
    CORE.config_path = Path("angle-test.yaml")
    return str(validate_config(config, {}).errors)


@pytest.mark.parametrize("channel", range(1, 9))
def test_valid_channel(channel: int) -> None:
    config = base_config()
    config["light"][0]["channel"] = channel
    assert errors(config) == "[]"


@pytest.mark.parametrize("channel", [-1, 0, 9, 100])
def test_invalid_channel(channel: int) -> None:
    config = base_config()
    config["light"][0]["channel"] = channel
    assert errors(config) != "[]"


def test_missing_controller() -> None:
    config = base_config()
    del config["m5stack_8angle"]["virtual_lights"]
    assert "Enable virtual_lights" in errors(config)


def test_duplicate_channel() -> None:
    config = base_config()
    config["light"].append(dict(config["light"][0], name="Duplicate"))
    assert "only be assigned" in errors(config)


@pytest.mark.parametrize("domain", ["sensor", "binary_sensor", "light"])
def test_exclusive_device_access(domain: str) -> None:
    config = base_config()
    entry = {
        "platform": "m5stack_8angle",
        "m5stack_8angle_id": "angle",
        "name": "Legacy",
    }
    if domain == "sensor":
        entry["channel"] = 1
    config.setdefault(domain, []).append(entry)
    assert "exclusive access" in errors(config)


def test_same_channel_on_different_devices() -> None:
    config = base_config()
    config["m5stack_8angle"] = [
        config["m5stack_8angle"],
        {"id": "second", "address": 0x44, "virtual_lights": {}},
    ]
    config["light"].append(
        dict(config["light"][0], m5stack_8angle_id="second", name="Second")
    )
    assert errors(config) == "[]"


def test_legacy_rgb_defaults() -> None:
    config = base_config()
    del config["m5stack_8angle"]["virtual_lights"]
    del config["light"][0]["type"]
    del config["light"][0]["channel"]
    assert errors(config) == "[]"


def test_controller_without_lights() -> None:
    config = base_config()
    del config["light"]
    assert "at least one virtual light" in errors(config)
