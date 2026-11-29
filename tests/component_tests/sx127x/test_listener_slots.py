"""Tests for the codegen-sized SX126x and SX127x listener lists."""

from collections.abc import Callable
from pathlib import Path

import pytest

from ..helpers import get_define_value

RADIO_PINS = {
    "sx126x": [
        "cs_pin: {cs}",
        "rst_pin: {rst}",
        "busy_pin: {busy}",
        "dio1_pin: {irq}",
        "hw_version: sx1262",
        "frequency: 433920000",
        "modulation: LORA",
        "bandwidth: 125_0kHz",
        "rf_switch: true",
    ],
    "sx127x": [
        "cs_pin: {cs}",
        "rst_pin: {rst}",
        "dio0_pin: {irq}",
        "frequency: 433920000",
        "modulation: LORA",
        "preamble_size: 8",
    ],
}
RADIO_GPIOS = [
    {"cs": 12, "rst": 13, "busy": 25, "irq": 26},
    {"cs": 14, "rst": 15, "busy": 32, "irq": 33},
]


def _write_config(path: Path, radio: str, radios: int, consumers: list[str]) -> Path:
    """Write a config with `radios` radios; each consumer is "transport:<n>" or "link:<n>"."""
    lines = [
        "esphome:",
        "  name: test",
        "esp32:",
        "  board: esp32dev",
        "spi:",
        "  clk_pin: 18",
        "  mosi_pin: 23",
        "  miso_pin: 19",
        f"{radio}:",
    ]
    for index in range(radios):
        lines.append(f"  - id: radio{index}")
        lines += [
            "    " + line.format(**RADIO_GPIOS[index]) for line in RADIO_PINS[radio]
        ]
    transports = [c for c in consumers if c.startswith("transport:")]
    links = [c for c in consumers if c.startswith("link:")]
    if transports:
        lines.append("packet_transport:")
        for consumer in transports:
            lines += [
                f"  - platform: {radio}",
                f"    {radio}_id: radio{consumer.split(':')[1]}",
            ]
    if links:
        lines.append("packet_interface:")
        for index, consumer in enumerate(links):
            lines += [
                f"  - platform: {radio}",
                f"    {radio}_id: radio{consumer.split(':')[1]}",
                "    addressing:",
                f"      address: {index + 1}",
                "      destination: 0x0010",
            ]
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return path


@pytest.mark.parametrize("radio", ["sx126x", "sx127x"])
@pytest.mark.parametrize(
    ("radios", "consumers", "expected"),
    [
        pytest.param(1, ["transport:0", "link:0"], "2", id="two_on_one_radio"),
        pytest.param(2, ["transport:0", "transport:1"], "1", id="one_per_radio"),
        pytest.param(1, [], None, id="no_consumers"),
    ],
)
def test_listener_count_is_the_busiest_radio(
    radio: str,
    radios: int,
    consumers: list[str],
    expected: str | None,
    tmp_path: Path,
    generate_main: Callable[[str | Path], str],
) -> None:
    """The count is the most listeners any one radio has; none leaves it out."""
    generate_main(_write_config(tmp_path / "test.yaml", radio, radios, consumers))
    assert get_define_value(f"{radio.upper()}_LISTENER_COUNT") == expected
