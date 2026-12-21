"""A provider opts into runtime storage without changing ordinary Ethernet builds."""

from collections.abc import Callable
from pathlib import Path

import pytest

import esphome.codegen as cg
from esphome.components import ethernet
from esphome.components.ethernet import register_ip_config_provider
from esphome.const import CONF_ID
from esphome.core import CORE, ID, EsphomeError


@pytest.mark.parametrize(
    "config_file", ["ip_config_provider.yaml", "ip_config_provider_rp2.yaml"]
)
def test_register_provider(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
) -> None:
    """Registration enables the guarded API, never a compiled manual-IP table."""
    main_cpp = generate_main(component_config_path(config_file))
    assert (
        "test_ethernet->set_ip_config_provider(test_provider->get_ip_config_callback());"
        in main_cpp
    )
    assert "ETHERNET_MANUAL_IP" not in main_cpp
    defines = {define.name for define in CORE.defines}
    assert "USE_ETHERNET_IP_CONFIG_PROVIDER" in defines
    assert "USE_ETHERNET_MANUAL_IP" not in defines


def test_safe_mode_can_skip_provider_registration(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The provider registration can be skipped while Ethernet is available."""
    main_cpp = generate_main(component_config_path("ip_config_provider.yaml"))
    safe_mode_return = main_cpp.index("if (test_safe_mode->should_enter_safe_mode(")
    provider_registration = main_cpp.index(
        "test_ethernet->set_ip_config_provider(test_provider->get_ip_config_callback());"
    )
    assert safe_mode_return < provider_registration


@pytest.mark.parametrize("config_file", ["rmii_defaults.yaml", "manual_ip.yaml"])
def test_ordinary_build_has_no_provider(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
) -> None:
    """DHCP and flash-backed static configurations do not request provider storage."""
    main_cpp = generate_main(component_config_path(config_file))
    assert "set_ip_config_provider" not in main_cpp
    assert "USE_ETHERNET_IP_CONFIG_PROVIDER" not in {
        define.name for define in CORE.defines
    }


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("config", "message"),
    [
        ({}, "requires ethernet"),
        ({"ethernet": {"manual_ip": {}}}, "cannot be combined with ethernet.manual_ip"),
        ({"ethernet": {}, "network": {"enable_ipv4": False}}, "requires IPv4"),
    ],
)
async def test_reject_incompatible_configuration(config: dict, message: str) -> None:
    """Reject addressing conflicts even when a consumer omits its own validation."""
    CORE.config = config
    with pytest.raises(EsphomeError, match=message):
        await register_ip_config_provider(cg.MockObj("provider"))


@pytest.mark.asyncio
async def test_reject_multiple_providers() -> None:
    """Two consumers cannot silently replace each other's addressing source."""
    eth_id = ID("eth", is_declaration=True, type=ethernet.EthernetComponent)
    CORE.config = {"ethernet": {CONF_ID: eth_id}, "network": {"enable_ipv4": True}}
    cg.new_Pvariable(eth_id)
    await register_ip_config_provider(cg.MockObj("first"))
    with pytest.raises(EsphomeError, match="Only one"):
        await register_ip_config_provider(cg.MockObj("second"))


def test_reject_providers_waiting_for_ethernet() -> None:
    """Providers waiting for Ethernet cannot both register."""
    eth_id = ID("eth", is_declaration=True, type=ethernet.EthernetComponent)
    CORE.config = {"ethernet": {CONF_ID: eth_id}, "network": {"enable_ipv4": True}}
    first = register_ip_config_provider(cg.MockObj("first"))
    second = register_ip_config_provider(cg.MockObj("second"))
    first.send(None)
    second.send(None)
    cg.new_Pvariable(eth_id)
    with pytest.raises(StopIteration):
        first.send(None)
    with pytest.raises(EsphomeError, match="Only one"):
        second.send(None)
