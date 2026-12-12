"""Config-validation tests for the wifi component."""

from pathlib import Path

import pytest
from voluptuous import Invalid

from esphome import config
from esphome.components.wifi import CONFIG_SCHEMA, _validate
from esphome.const import (
    CONF_HIDDEN,
    CONF_NETWORKS,
    CONF_PASSWORD,
    CONF_SSID,
    CONF_USE_ADDRESS,
    PlatformFramework,
)
from esphome.core import CORE
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("variant", "wifi", "error"),
    [
        ("esp32c5", {"ssid": "test", "band_mode": "AUTO"}, None),
        ("esp32c5", {"ssid": "test", "ap": {}}, None),
        ("esp32c5", {"ap": {}, "dpp": {}}, None),
        ("esp32c5", {"ap": {}}, "requires a station network or WiFi provisioning"),
        (
            "esp32c5",
            {
                "ssid": "test",
                "post_connect_roaming": False,
                "ap": {"ap_mode": "ALWAYS_ON"},
            },
            "requires ap_mode: FALLBACK",
        ),
        (
            "esp32c5",
            {"ssid": "test", "ap": {"ap_mode": "WISP", "password": "password1"}},
            "requires ap_mode: FALLBACK",
        ),
        (
            "esp32c5",
            {"ssid": "test", "band_mode": "2.4GHZ"},
            "requires wifi.band_mode: AUTO",
        ),
        (
            "esp32c5",
            {"ssid": "test", "band_mode": "5GHZ"},
            "requires wifi.band_mode: AUTO",
        ),
        ("esp32c6", {"ssid": "test"}, "only available on ESP32C5"),
    ],
)
def test_band_mode_select(
    tmp_path: Path, variant: str, wifi: ConfigType, error: str | None
) -> None:
    """The select requires a dual-band station in auto mode without a persistent AP."""
    CORE.config_path = tmp_path / "wifi.yaml"
    result = config.validate_config(
        {
            "esphome": {"name": "wifi-test"},
            "esp32": {"variant": variant},
            "wifi": wifi,
            "select": [{"platform": "wifi", "band_mode": {"name": "WiFi Band Mode"}}],
        },
        {},
    )
    if error is None:
        assert not result.errors
    else:
        assert any(error in str(err) for err in result.errors)


def test_hidden_folded_into_networks() -> None:
    """The shorthand 'hidden' option is moved into the generated networks entry."""
    config = _validate(
        {
            CONF_SSID: "MyHomeNetwork",
            CONF_PASSWORD: "password1",
            CONF_HIDDEN: True,
            CONF_USE_ADDRESS: "test.local",
        }
    )
    assert CONF_SSID not in config
    assert CONF_PASSWORD not in config
    assert CONF_HIDDEN not in config
    networks = config[CONF_NETWORKS]
    assert len(networks) == 1
    assert networks[0][CONF_SSID] == "MyHomeNetwork"
    assert networks[0][CONF_PASSWORD] == "password1"
    assert networks[0][CONF_HIDDEN] is True


def test_shorthand_without_hidden_has_no_hidden_key() -> None:
    """No 'hidden' key is set on the networks entry unless explicitly configured."""
    config = _validate(
        {
            CONF_SSID: "MyHomeNetwork",
            CONF_PASSWORD: "password1",
            CONF_USE_ADDRESS: "test.local",
        }
    )
    assert CONF_HIDDEN not in config[CONF_NETWORKS][0]


def test_hidden_without_ssid_rejected(set_core_config: SetCoreConfigCallable) -> None:
    """A 'hidden' option without an SSID has nothing to apply to and is rejected."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    with pytest.raises(Invalid, match="'hidden' requires 'ssid'"):
        CONFIG_SCHEMA({CONF_HIDDEN: True})


@pytest.mark.parametrize("key", ["on_ap_start", "on_ap_stop"])
def test_ap_trigger_without_ap_rejected(
    set_core_config: SetCoreConfigCallable, key: str
) -> None:
    """An AP trigger without an AP could never fire and is rejected."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    with pytest.raises(Invalid, match=f"'{key}' requires 'ap'"):
        CONFIG_SCHEMA({CONF_NETWORKS: [{CONF_SSID: "test"}], key: []})
