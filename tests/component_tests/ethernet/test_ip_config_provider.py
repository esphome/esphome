"""A provider opts into runtime storage without changing ordinary Ethernet builds."""

from collections.abc import Callable
from pathlib import Path

import pytest
from voluptuous import Invalid

import esphome.codegen as cg
from esphome.components import ethernet
from esphome.components.ethernet import register_ip_config_provider
from esphome.core import CORE, ID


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
    assert CORE.config["network"]["enable_ipv4"] is True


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


@pytest.mark.asyncio
async def test_reject_provider_without_ethernet() -> None:
    CORE.config = {}
    with pytest.raises(Invalid, match="requires ethernet"):
        await register_ip_config_provider(cg.MockObj("provider"))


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
    ("extra", "message"),
    [
        ({"ethernet": {"manual_ip": {}}}, "cannot be combined with ethernet.manual_ip"),
        ({"network": {"enable_ipv4": False}}, "requires IPv4"),
    ],
)
async def test_reject_incompatible_configuration(extra: dict, message: str) -> None:
    """Reject addressing conflicts even when a consumer omits its own validation."""
    CORE.config = {"ethernet": {}, **extra}
    with pytest.raises(Invalid, match=message):
        await register_ip_config_provider(cg.MockObj("provider"), ID("eth"))


@pytest.mark.asyncio
async def test_reject_multiple_providers() -> None:
    """Two consumers cannot silently replace each other's addressing source."""
    CORE.config = {"ethernet": {}, "network": {"enable_ipv4": True}}
    eth_id = ID("eth", is_declaration=True, type=ethernet.EthernetComponent)
    cg.new_Pvariable(eth_id)
    await register_ip_config_provider(cg.MockObj("first"), eth_id)
    with pytest.raises(Invalid, match="Only one"):
        await register_ip_config_provider(cg.MockObj("second"), eth_id)
