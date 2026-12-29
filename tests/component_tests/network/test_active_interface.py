"""mDNS follows the interface holding the default route through an
active interface callback, only where NetworkComponent tracks that interface
(ESP32 with more than one interface) and the network TXT record exists."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome import codegen as cg
from esphome.components import network
from esphome.const import CONF_ID
from esphome.core import CORE, ID

DYNAMIC_TXT_DEFINE = "USE_MDNS_DYNAMIC_NETWORK_TXT"
LISTENER_DEFINES = {
    "USE_MDNS_ACTIVE_INTERFACE_LISTENER",
    "NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT",
}


def _defines() -> set[str]:
    return {define.name for define in CORE.defines}


def test_mdns_registers_on_esp32_with_wifi_ethernet_and_api(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("priority_ethernet_first_api.yaml"))

    assert "follow_active_interface(" in main_cpp
    assert _defines() >= LISTENER_DEFINES | {DYNAMIC_TXT_DEFINE}


@pytest.mark.parametrize(
    ("fixture", "dynamic_txt"),
    [
        # No api means no _esphomelib service, so no network TXT record
        pytest.param("priority_ethernet_first.yaml", False, id="esp32_without_api"),
        # No route arbitration on RP2; mDNS keeps its periodic check there
        pytest.param("priority_rp2040_api.yaml", True, id="rp2040"),
    ],
)
def test_mdns_does_not_register(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    fixture: str,
    dynamic_txt: bool,
) -> None:
    main_cpp = generate_main(component_config_path(fixture))

    assert "follow_active_interface(" not in main_cpp
    assert not LISTENER_DEFINES & _defines()
    assert (DYNAMIC_TXT_DEFINE in _defines()) is dynamic_txt


@pytest.mark.parametrize("tracked", [True, False])
def test_deprecated_register_active_interface_listener_still_registers(
    monkeypatch: pytest.MonkeyPatch, tracked: bool
) -> None:
    network_id = ID("net", type=network.NetworkComponent)
    CORE.config = {network.DOMAIN: {CONF_ID: network_id}}
    CORE.register_variable(network_id, cg.MockObj("net"))
    monkeypatch.setattr(network, "has_active_interface", lambda: tracked)
    results: list[bool] = []

    async def register() -> None:
        results.append(
            await network.register_active_interface_listener(cg.MockObj("a"))
        )

    CORE.add_job(register)
    CORE.flush_tasks()
    assert results == [tracked]
    assert ("net.add_active_interface_listener(a)" in CORE.cpp_main_section) is tracked
    assert ("NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT" in _defines()) is tracked
