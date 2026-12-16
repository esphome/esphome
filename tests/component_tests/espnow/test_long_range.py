"""Tests for the ESP-NOW long_range and data_rate options."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import config_validation as cv
from esphome.components.esp32 import (
    KEY_BOARD,
    KEY_VARIANT,
    VARIANT_ESP32,
    VARIANT_ESP32C2,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C61,
    VARIANT_ESP32P4,
)
from esphome.components.espnow import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA
from esphome.const import KEY_FRAMEWORK_VERSION, PlatformFramework
from esphome.core import CORE
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


def defined(name: str) -> bool:
    return any(d.name == name for d in CORE.defines)


@pytest.fixture
def validate(
    set_core_config: SetCoreConfigCallable,
) -> Callable[..., ConfigType]:
    """Run the espnow schema and its final validation on an ESP32 variant."""

    def _validate(
        espnow: ConfigType,
        variant: str = VARIANT_ESP32,
        wifi: ConfigType | None = None,
    ) -> ConfigType:
        set_core_config(
            PlatformFramework.ESP32_IDF,
            core_data={KEY_FRAMEWORK_VERSION: cv.Version(5, 5, 5)},
            platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: variant},
            full_config={} if wifi is None else {"wifi": wifi},
        )
        # Without wifi in the config, espnow needs a channel
        config = CONFIG_SCHEMA({"channel": 1, **espnow})
        FINAL_VALIDATE_SCHEMA(config)
        return config

    return _validate


@pytest.mark.parametrize(
    ("yaml_file", "wifi_long_range", "data_rate_call"),
    [
        # With wifi, the wifi component is asked to enable LR before it connects
        (
            "long_range_wifi.yaml",
            True,
            "set_data_rate(espnow::ESPNowDataRate::ESPNOW_DATA_RATE_LR_500K)",
        ),
        # Without wifi, espnow enables LR itself and no rate is set
        ("long_range_no_wifi.yaml", False, None),
    ],
)
def test_long_range_generate_main(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    yaml_file: str,
    wifi_long_range: bool,
    data_rate_call: str | None,
) -> None:
    main_cpp = generate_main(component_config_path(yaml_file))

    assert defined("USE_ESPNOW_LONG_RANGE")
    assert defined("USE_WIFI_LONG_RANGE") is wifi_long_range
    assert defined("USE_ESPNOW_DATA_RATE") is (data_rate_call is not None)
    if data_rate_call is None:
        assert "set_data_rate(" not in main_cpp
    else:
        assert data_rate_call in main_cpp


@pytest.mark.parametrize(
    ("espnow", "variant", "wifi"),
    [
        ({"data_rate": "1mbps"}, VARIANT_ESP32, None),
        ({"long_range": True, "data_rate": "lr_250kbps"}, VARIANT_ESP32C3, None),
        ({"long_range": True, "data_rate": "lr_500kbps"}, VARIANT_ESP32C5, None),
        (
            {"long_range": True, "data_rate": "lr_500kbps"},
            VARIANT_ESP32C5,
            {"band_mode": "2.4GHZ"},
        ),
        ({}, VARIANT_ESP32C5, {"band_mode": "5GHZ"}),
    ],
)
def test_accepted(
    validate: Callable[..., ConfigType],
    espnow: ConfigType,
    variant: str,
    wifi: ConfigType | None,
) -> None:
    config = validate(espnow, variant, wifi)

    for key, value in espnow.items():
        assert config[key] == value


@pytest.mark.parametrize(
    ("espnow", "variant", "wifi", "match"),
    [
        *(
            ({"data_rate": rate}, VARIANT_ESP32, None, "needs 'long_range: true'")
            for rate in ("lr_500kbps", "lr_250kbps")
        ),
        *(
            ({"long_range": True}, variant, None, "Long Range is only available on")
            for variant in (VARIANT_ESP32C2, VARIANT_ESP32C61, VARIANT_ESP32P4)
        ),
        (
            {"data_rate": "1mbps"},
            VARIANT_ESP32P4,
            None,
            "data rate is not available on ESP32P4",
        ),
        *(
            (espnow, VARIANT_ESP32C5, wifi, "set 'band_mode: 2.4GHZ'")
            for wifi in ({}, {"band_mode": "AUTO"}, {"band_mode": "5GHZ"})
            for espnow in ({"long_range": True}, {"data_rate": "1mbps"})
        ),
    ],
)
def test_rejected(
    validate: Callable[..., ConfigType],
    espnow: ConfigType,
    variant: str,
    wifi: ConfigType | None,
    match: str,
) -> None:
    with pytest.raises(cv.Invalid, match=match):
        validate(espnow, variant, wifi)
