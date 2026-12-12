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
import esphome.final_validate as fv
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
        )
        # Without wifi in the config, espnow needs a channel
        config = CONFIG_SCHEMA({"channel": 1, **espnow})
        token = fv.full_config.set({} if wifi is None else {"wifi": wifi})
        try:
            return FINAL_VALIDATE_SCHEMA(config)
        finally:
            fv.full_config.reset(token)

    return _validate


def test_long_range_with_wifi_requests_it_from_wifi(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """With wifi, the wifi component is asked to enable LR before it connects."""
    main_cpp = generate_main(component_config_path("long_range_wifi.yaml"))

    assert defined("USE_ESPNOW_LONG_RANGE")
    assert defined("USE_WIFI_LONG_RANGE")
    assert defined("USE_ESPNOW_DATA_RATE")
    assert "set_data_rate(espnow::ESPNowDataRate::LR_500K)" in main_cpp


def test_long_range_without_wifi(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Without wifi, espnow enables LR itself and no rate is set."""
    main_cpp = generate_main(component_config_path("long_range_no_wifi.yaml"))

    assert defined("USE_ESPNOW_LONG_RANGE")
    assert not defined("USE_WIFI_LONG_RANGE")
    assert not defined("USE_ESPNOW_DATA_RATE")
    assert "set_data_rate(" not in main_cpp


@pytest.mark.parametrize("rate", ["lr_500kbps", "lr_250kbps"])
def test_lr_rate_needs_long_range(
    validate: Callable[..., ConfigType], rate: str
) -> None:
    with pytest.raises(cv.Invalid, match="needs 'long_range: true'"):
        validate({"data_rate": rate})


def test_default_rate_without_long_range(
    validate: Callable[..., ConfigType],
) -> None:
    config = validate({"data_rate": "1mbps"})

    assert config["data_rate"] == "1mbps"


@pytest.mark.parametrize(
    "variant", [VARIANT_ESP32C2, VARIANT_ESP32C61, VARIANT_ESP32P4]
)
def test_long_range_rejected_without_lr_radio(
    validate: Callable[..., ConfigType], variant: str
) -> None:
    with pytest.raises(cv.Invalid, match=f"not supported on {variant}"):
        validate({"long_range": True}, variant)


def test_data_rate_rejected_on_esp32p4(
    validate: Callable[..., ConfigType],
) -> None:
    with pytest.raises(cv.Invalid, match="data rate is not supported on ESP32P4"):
        validate({"data_rate": "1mbps"}, VARIANT_ESP32P4)


@pytest.mark.parametrize("wifi", [{}, {"band_mode": "AUTO"}, {"band_mode": "5GHZ"}])
@pytest.mark.parametrize("espnow", [{"long_range": True}, {"data_rate": "1mbps"}])
def test_esp32c5_needs_2ghz_band_mode(
    validate: Callable[..., ConfigType], espnow: ConfigType, wifi: ConfigType
) -> None:
    with pytest.raises(cv.Invalid, match="set 'band_mode: 2.4GHZ'"):
        validate(espnow, VARIANT_ESP32C5, wifi)


@pytest.mark.parametrize("wifi", [None, {"band_mode": "2.4GHZ"}])
def test_esp32c5_accepted_on_2ghz(
    validate: Callable[..., ConfigType], wifi: ConfigType | None
) -> None:
    config = validate(
        {"long_range": True, "data_rate": "lr_500kbps"}, VARIANT_ESP32C5, wifi
    )

    assert config["long_range"] is True


def test_esp32c5_5ghz_without_lr_options(
    validate: Callable[..., ConfigType],
) -> None:
    validate({}, VARIANT_ESP32C5, {"band_mode": "5GHZ"})


def test_long_range_accepted_on_esp32c3(
    validate: Callable[..., ConfigType],
) -> None:
    config = validate({"long_range": True, "data_rate": "lr_250kbps"}, VARIANT_ESP32C3)

    assert config["long_range"] is True
