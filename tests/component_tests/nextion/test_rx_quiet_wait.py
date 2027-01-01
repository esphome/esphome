"""Tests for when a Nextion on an ESP8266 waits for a quiet line before it sends."""

from collections.abc import Callable

import pytest

SPACING = "    command_spacing: 5ms\n"


@pytest.mark.parametrize(
    ("logger", "tx_pin", "rx_pin", "spacing", "waits"),
    [
        # Only software serial cannot receive while it sends
        ("", "GPIO4", "GPIO5", SPACING, True),
        ("", "GPIO1", "GPIO3", SPACING, False),
        # Without command_spacing nothing holds a command back
        ("", "GPIO4", "GPIO5", "", False),
        # UART0 is on GPIO15 and GPIO13 only when the logger does not hold it on GPIO1
        ("", "GPIO15", "GPIO13", SPACING, True),
        ("  baud_rate: 0\n", "GPIO15", "GPIO13", SPACING, False),
        ("  hardware_uart: UART0_SWAP\n", "GPIO15", "GPIO13", SPACING, False),
        ("  hardware_uart: UART0_SWAP\n", "GPIO1", "GPIO3", SPACING, True),
    ],
)
def test_waits_for_a_quiet_line_on_software_serial_only(
    generate_defines: Callable[[str], set[str]],
    logger: str,
    tx_pin: str,
    rx_pin: str,
    spacing: str,
    waits: bool,
) -> None:
    defines = generate_defines(
        f"{logger}"
        "uart:\n"
        f"  tx_pin: {tx_pin}\n"
        f"  rx_pin: {rx_pin}\n"
        "  baud_rate: 9600\n"
        "display:\n"
        "  - platform: nextion\n"
        f"{spacing}"
    )
    assert ("USE_NEXTION_RX_QUIET_WAIT" in defines) is waits
