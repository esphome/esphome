"""Config-validation tests for the wifi component."""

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
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("variant", "wifi", "error"),
    [
        ("esp32c5", {"ssid": "test", "band_mode": "AUTO"}, None),
        ("esp32c5", {"ap": {}, "dpp": {}}, None),
        ("esp32c5", {"ap": {}}, "requires a station network or WiFi provisioning"),
        (
            "esp32c5",
            {"ssid": "test", "band_mode": "5GHZ"},
            "requires wifi.band_mode: AUTO",
        ),
        ("esp32c6", {"ssid": "test"}, "only available on ESP32C5"),
    ],
)
def test_band_mode_select(variant: str, wifi: ConfigType, error: str | None) -> None:
    """The select requires a dual-band chip and wifi.band_mode: AUTO."""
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


@pytest.mark.parametrize(
    ("coprocessor", "error"),
    [
        ("ESP32C5", None),
        ("ESP32C6", "use_coprocessor needs an ESP32-C5 co-processor"),
    ],
)
def test_band_mode_select_coprocessor(coprocessor: str, error: str | None) -> None:
    """With use_coprocessor the co-processor has to be the dual-band chip."""
    result = config.validate_config(
        {
            "esphome": {"name": "wifi-test"},
            "esp32": {"variant": "esp32c5", "framework": {"type": "esp-idf"}},
            "esp32_hosted": {
                "type": "spi",
                "variant": coprocessor,
                "clk_pin": "GPIO8",
                "miso_pin": "GPIO9",
                "mosi_pin": "GPIO10",
                "cs_pin": "GPIO7",
                "handshake_pin": "GPIO1",
                "data_ready_pin": "GPIO0",
                "reset_pin": "GPIO25",
            },
            "wifi": {"ssid": "test", "use_coprocessor": True},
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


@pytest.mark.parametrize(
    ("wifi", "dpp_channels", "ap_channel", "error"),
    [
        ({"ssid": "test", "dpp": {}}, [6], None, None),
        ({"ssid": "test", "dpp": {"channels": [1, 6, 11]}}, [1, 6, 11], None, None),
        ({"ap": {}, "dpp": {}}, [6], 6, None),
        ({"ap": {"channel": 3}, "dpp": {}}, [3], 3, None),
        ({"ap": {}, "dpp": {"channels": [11]}}, [11], 11, None),
        ({"ap": {"channel": 11}, "dpp": {"channels": [11]}}, [11], 11, None),
        (
            {"ap": {}, "dpp": {"channels": [1, 6]}},
            None,
            None,
            "can only listen on the access point's channel",
        ),
        (
            {"ap": {"channel": 1}, "dpp": {"channels": [6]}},
            None,
            None,
            "can only listen on the access point's channel",
        ),
    ],
)
def test_dpp_listens_on_the_ap_channel(
    wifi: ConfigType,
    dpp_channels: list[int] | None,
    ap_channel: int | None,
    error: str | None,
) -> None:
    """Next to an access point, DPP listens on the access point's channel only."""
    result = config.validate_config(
        {"esphome": {"name": "wifi-test"}, "esp32": {"variant": "esp32"}, "wifi": wifi},
        {},
    )
    if error is not None:
        assert any(error in str(err) for err in result.errors)
        return
    assert not result.errors
    validated = result["wifi"]
    assert validated["dpp"]["channels"] == dpp_channels
    if ap_channel is None:
        assert "ap" not in validated
    else:
        assert validated["ap"]["channel"] == ap_channel


@pytest.mark.parametrize(
    ("band_mode", "error"),
    [
        ("5GHZ", "DPP cannot run next to an access point in 5 GHz only mode"),
        ("2.4GHZ", None),
        ("AUTO", None),
    ],
)
def test_dpp_next_to_a_5ghz_access_point(band_mode: str, error: str | None) -> None:
    """In 5 GHz only mode the access point leaves the 2.4 GHz channels DPP listens on."""
    result = config.validate_config(
        {
            "esphome": {"name": "wifi-test"},
            "esp32": {"variant": "esp32c5"},
            "wifi": {"band_mode": band_mode, "ap": {}, "dpp": {}},
        },
        {},
    )
    if error is None:
        assert not result.errors
    else:
        assert any(error in str(err) for err in result.errors)
