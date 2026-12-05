"""WireGuard follows the interface holding the default route through an
ActiveInterfaceListener, only where NetworkComponent tracks that interface
(ESP32 with more than one interface in network: priority:)."""

from collections.abc import Callable
from pathlib import Path

from esphome.core import CORE

LISTENER_DEFINES = {
    "USE_WIREGUARD_ACTIVE_INTERFACE_LISTENER",
    "NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT",
}


def _defines() -> set[str]:
    return {define.name for define in CORE.defines}


def test_wireguard_registers_with_an_interface_priority_list(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("priority_wifi_ethernet.yaml"))

    assert "add_active_interface_listener(" in main_cpp
    assert _defines() >= LISTENER_DEFINES


def test_wireguard_does_not_register_with_a_single_interface(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    # A single interface never moves the default route
    main_cpp = generate_main(component_config_path("allowed_ips.yaml"))

    assert "add_active_interface_listener(" not in main_cpp
    assert not LISTENER_DEFINES & _defines()
