"""set_manual_ip() is compiled in only for configs that ask for it."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.ethernet import request_manual_ip_setter
from esphome.core import CORE, EsphomeError


@pytest.mark.parametrize(
    "config_file", ["manual_ip_setter.yaml", "manual_ip_setter_rp2.yaml"]
)
def test_request_setter(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
) -> None:
    generate_main(component_config_path(config_file))
    defines = {define.name for define in CORE.defines}
    assert "USE_ETHERNET_MANUAL_IP_SETTER" in defines
    assert "USE_ETHERNET_MANUAL_IP" not in defines


@pytest.mark.parametrize("config_file", ["rmii_defaults.yaml", "manual_ip.yaml"])
def test_ordinary_build_has_no_setter(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
) -> None:
    generate_main(component_config_path(config_file))
    assert "USE_ETHERNET_MANUAL_IP_SETTER" not in {
        define.name for define in CORE.defines
    }


@pytest.mark.parametrize(
    ("config", "message"),
    [
        ({}, "requires ethernet"),
        ({"ethernet": {"manual_ip": {}}}, "cannot be combined with ethernet.manual_ip"),
        ({"ethernet": {}, "network": {"enable_ipv4": False}}, "requires IPv4"),
    ],
)
def test_reject_incompatible_configuration(config: dict, message: str) -> None:
    CORE.config = config
    with pytest.raises(EsphomeError, match=message):
        request_manual_ip_setter()
