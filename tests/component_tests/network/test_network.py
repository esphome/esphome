"""Tests for network component."""

from collections.abc import Callable
from pathlib import Path

import pytest
from voluptuous import Invalid

from esphome.components.esp32.const import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.components.network import (
    CONF_ENABLE_IPV4,
    INTERFACE_ETHERNET,
    INTERFACE_WIFI_AP,
    INTERFACE_WIFI_STA,
    _final_validate,
    _get_data,
    configured_interfaces,
    ipv4_enabled,
    request_ipv4_off,
    require_ipv4,
    require_ipv6,
)
from esphome.components.zephyr import zephyr_data
from esphome.components.zephyr.const import KEY_PRJ_CONF
from esphome.config import load_config
from esphome.const import CONF_ENABLE_IPV6, KEY_FRAMEWORK_VERSION, PlatformFramework
from esphome.core import CORE, Version
from esphome.types import ConfigType
from tests.component_tests.network import define_value
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("config", "expected"),
    [
        ({}, set()),
        ({"wifi": {"networks": []}}, {INTERFACE_WIFI_STA}),
        ({"wifi": {"ap": {}}}, {INTERFACE_WIFI_STA, INTERFACE_WIFI_AP}),
        ({"ethernet": {}}, {INTERFACE_ETHERNET}),
        (
            {"wifi": {"ap": {}}, "ethernet": {}},
            {INTERFACE_WIFI_STA, INTERFACE_WIFI_AP, INTERFACE_ETHERNET},
        ),
    ],
)
def test_configured_interfaces(config: ConfigType, expected: set[str]) -> None:
    """configured_interfaces() lists each interface the config brings up."""
    CORE.config = config
    assert configured_interfaces() == expected


def test_require_ipv4_records_name_and_passes_config_through() -> None:
    """require_ipv4() returns the config unchanged and records the caller once."""
    config = {"foo": "bar"}
    validator = require_ipv4("foo")
    assert validator(config) is config
    validator({})
    assert _get_data().require_ipv4 == {"foo"}


def test_require_ipv6_and_request_ipv4_off_record_state() -> None:
    """require_ipv6() and request_ipv4_off() record their callers."""
    require_ipv6("bar")({})
    request_ipv4_off("bar")({})
    data = _get_data()
    assert data.require_ipv6 == {"bar"}
    assert data.request_ipv4_off == {"bar"}


@pytest.mark.parametrize(
    ("config_file", "ipv4", "ipv6"),
    [
        ("ipv6_only_ipv4_explicit_disable.yaml", "false", "true"),
        ("ipv6_only.yaml", "true", "true"),
        ("ipv4_required_with_ipv6.yaml", "true", "true"),
        ("wifi_only.yaml", "true", "false"),
        ("openthread_no_explicit_network.yaml", "false", "true"),
        ("openthread_ipv4_explicitly_on.yaml", "true", "true"),
        ("ipv6_off_nothing_required.yaml", "true", "false"),
        ("ipv4_and_ipv6_both_required.yaml", "true", "true"),
        ("openthread_with_wake_on_lan.yaml", "true", "true"),
        ("openthread_border_router_wifi.yaml", "true", "true"),
        ("openthread_with_ethernet.yaml", "true", "true"),
        ("esp32_arduino_ipv6_no_ipv4_requirement.yaml", "true", "true"),
        ("host_ipv6_no_ipv4_requirement.yaml", "true", "true"),
        ("nrf52_network_no_openthread.yaml", "false", "true"),
        ("wifi_ipv6_only.yaml", "false", "true"),
        ("ethernet_ipv6_only.yaml", "false", "true"),
        ("udp_ipv6_only.yaml", "false", "true"),
    ],
)
def test_ip_family_defines(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    ipv4: str,
    ipv6: str,
) -> None:
    """Each config resolves USE_NETWORK_IPV4 and USE_NETWORK_IPV6 as expected."""
    generate_main(component_config_path(config_file))
    assert define_value("USE_NETWORK_IPV4") == ipv4
    assert ipv4_enabled() is (ipv4 == "true")
    assert define_value("USE_NETWORK_IPV6") == ipv6


def test_ipv4_enabled_without_network() -> None:
    """IPv4 counts as enabled when the network component is not loaded."""
    CORE.config = {}
    assert ipv4_enabled() is True


@pytest.mark.parametrize(
    "config_file",
    [
        "wifi_manual_ip_ipv4_disabled_rejected.yaml",
        "wifi_ap_ipv4_disabled_rejected.yaml",
        "wifi_lease_cache_ipv4_disabled_rejected.yaml",
        "ethernet_manual_ip_ipv4_disabled_rejected.yaml",
        "wake_on_lan_ipv4_disabled_rejected.yaml",
        "udp_ipv4_disabled_rejected.yaml",
        "udp_default_addresses_ipv4_disabled_rejected.yaml",
        "udp_ipv6_only_ipv4_listen_rejected.yaml",
        "udp_ipv4_mapped_ipv4_disabled_rejected.yaml",
        "tcp_uart_ipv4_disabled_rejected.yaml",
        "uart_tcp_ipv4_disabled_rejected.yaml",
        "esp8266_ipv4_disabled_rejected.yaml",
        "esp32_arduino_ipv4_disabled_rejected.yaml",
        "captive_portal_ipv4_disabled_rejected.yaml",
        "esp32_hosted_wifi_ipv4_disabled_rejected.yaml",
        "esp32_hosted_espnow_ipv4_disabled_rejected.yaml",
    ],
)
def test_require_ipv4_registration_rejects_explicit_disable(
    component_config_path: Callable[[str], Path],
    config_file: str,
) -> None:
    """A component that requires IPv4 rejects an explicit 'enable_ipv4: false'."""
    CORE.config_path = component_config_path(config_file)
    res = load_config({})
    assert any("explicitly disables it" in str(err) for err in res.errors)


@pytest.mark.parametrize(
    ("config_file", "component"),
    [
        ("tcp_uart_ipv4_disabled_rejected.yaml", "tcp_uart"),
        ("uart_tcp_ipv4_disabled_rejected.yaml", "uart_tcp"),
        ("wifi_manual_ip_ipv4_disabled_rejected.yaml", "wifi: manual_ip"),
        ("wifi_ap_ipv4_disabled_rejected.yaml", "wifi: ap"),
        ("wifi_lease_cache_ipv4_disabled_rejected.yaml", "wifi: lease_cache"),
        ("ethernet_manual_ip_ipv4_disabled_rejected.yaml", "ethernet: manual_ip"),
        ("captive_portal_ipv4_disabled_rejected.yaml", "captive_portal"),
        (
            "esp32_hosted_wifi_ipv4_disabled_rejected.yaml",
            "wifi through esp32_hosted",
        ),
        (
            "esp32_hosted_espnow_ipv4_disabled_rejected.yaml",
            "espnow through esp32_hosted",
        ),
    ],
)
def test_ipv4_error_names_the_requirer(
    component_config_path: Callable[[str], Path],
    config_file: str,
    component: str,
) -> None:
    """The IPv4 error names the component or option that needs it."""
    CORE.config_path = component_config_path(config_file)
    res = load_config({})
    assert any(f"IPv4 is required by {component}" in str(err) for err in res.errors)


def test_final_validate_rejects_explicit_ipv6_disable_when_required() -> None:
    """An explicit 'enable_ipv6: false' conflicting with require_ipv6() is rejected."""
    require_ipv6("test")({})
    with pytest.raises(Invalid, match="explicitly disables it"):
        _final_validate({CONF_ENABLE_IPV6: False})


def test_final_validate_accepts_explicit_ipv6_disable_when_not_required() -> None:
    """An explicit 'enable_ipv6: false' is accepted when nothing requires IPv6."""
    _final_validate({CONF_ENABLE_IPV6: False})


def test_final_validate_resolves_ipv6_default_when_required(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """require_ipv6() turns an absent 'enable_ipv6' on."""
    set_core_config(
        PlatformFramework.HOST_NATIVE,
        core_data={KEY_FRAMEWORK_VERSION: Version(0, 0, 0)},
    )
    require_ipv6("test")({})
    config: dict[str, bool] = {}
    _final_validate(config)
    assert config[CONF_ENABLE_IPV6] is True


def test_final_validate_rejects_explicit_ipv4_disable_when_required() -> None:
    """An explicit 'enable_ipv4: false' conflicting with require_ipv4() is rejected."""
    require_ipv4("test")({})
    with pytest.raises(Invalid, match="explicitly disables it"):
        _final_validate({CONF_ENABLE_IPV4: False})


def test_final_validate_accepts_explicit_ipv4_disable_when_not_required() -> None:
    """An explicit 'enable_ipv4: false' is accepted when IPv6 is on."""
    _final_validate({CONF_ENABLE_IPV4: False, CONF_ENABLE_IPV6: True})


def test_final_validate_accepts_ipv4_default_when_required() -> None:
    """An explicit 'enable_ipv4: true' never conflicts with require_ipv4()."""
    require_ipv4("test")({})
    _final_validate({CONF_ENABLE_IPV4: True})


@pytest.mark.parametrize(
    "config",
    [{CONF_ENABLE_IPV4: False}, {CONF_ENABLE_IPV4: False, CONF_ENABLE_IPV6: False}],
)
def test_final_validate_rejects_both_address_families_disabled(
    config: dict[str, bool],
) -> None:
    """Disabling IPv4 with IPv6 off leaves no IP stack and is rejected."""
    with pytest.raises(Invalid, match="leaves no IP stack"):
        _final_validate(config)


@pytest.mark.parametrize(
    "config_file",
    [
        "esp8266_no_network.yaml",
        "rp2_no_network.yaml",
        "bk72xx_no_network.yaml",
        "esp32_idf_no_network.yaml",
        "esp32_arduino_no_network.yaml",
        "nrf52_no_network.yaml",
    ],
)
def test_no_ip_defines_without_network_component(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
) -> None:
    """Platform IP requests emit no IP family defines when network is not loaded."""
    generate_main(component_config_path(config_file))
    assert define_value("USE_NETWORK_IPV4") is None
    assert define_value("USE_NETWORK_IPV6") is None


@pytest.mark.parametrize(
    ("config_file", "min_count", "ipv6_dns"),
    [
        ("wifi_ipv6_only.yaml", "1", True),
        ("ethernet_ipv6_only.yaml", "1", True),
        ("wifi_ipv6_only_min_2.yaml", "2", True),
        ("ipv6_only.yaml", "0", False),
        ("openthread_no_explicit_network.yaml", "1", False),
    ],
)
def test_ipv6_minimum_and_dns_options(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    min_count: str,
    ipv6_dns: bool,
) -> None:
    """Without IPv4 a link needs an IPv6 address; IPv6 DNS options are only for IPv6-only Wi-Fi and Ethernet."""
    generate_main(component_config_path(config_file))
    assert define_value("USE_NETWORK_MIN_IPV6_ADDR_COUNT") == min_count
    options = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert ("CONFIG_LWIP_IPV6_DHCP6" in options) is ipv6_dns
    assert ("CONFIG_LWIP_IPV6_RDNSS_MAX_DNS_SERVERS" in options) is ipv6_dns


@pytest.mark.parametrize(
    ("config_file", "tcp"),
    [
        ("nrf52_network_no_openthread.yaml", True),
        ("nrf52_network_no_tcp_user.yaml", False),
        ("nrf52_network_async_tcp.yaml", True),
    ],
)
def test_nrf52_tcp_only_with_a_tcp_user(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    tcp: bool,
) -> None:
    """Zephyr's TCP stack is built only when a component registered a TCP socket."""
    generate_main(component_config_path(config_file))
    prj_conf = zephyr_data()[KEY_PRJ_CONF][""]
    assert prj_conf["CONFIG_NET_TCP"][0] is tcp
    assert ("CONFIG_NET_TCP_MAX_SEND_WINDOW_SIZE" in prj_conf) is tcp
    assert ("CONFIG_NET_BUF_TX_COUNT" in prj_conf) is tcp
