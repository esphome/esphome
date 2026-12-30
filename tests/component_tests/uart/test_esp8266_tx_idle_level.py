"""Tests that an ESP8266 UART TX pin starts at its idle level at boot."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

BASE = """
esphome:
  name: test
esp8266:
  board: d1_mini
logger:
  baud_rate: 0
"""

UART = """
uart:
  baud_rate: 9600
  tx_pin:
    number: {number}
    inverted: {inverted}
    allow_other_uses: {shared}
"""

OUTPUT = """
output:
  - platform: gpio
    id: other_output
    pin:
      number: {number}
      inverted: {inverted}
      allow_other_uses: {shared}
"""


def _initial_level(main_cpp: str, number: int) -> int:
    levels = re.search(
        r"ESPHOME_ESP8266_GPIO_INITIAL_LEVEL\[16\] PROGMEM = \{([^}]+)\}", main_cpp
    )
    assert levels is not None
    return int(levels[1].split(",")[number])


@pytest.mark.parametrize(
    "number",
    [
        pytest.param(5, id="software serial"),
        pytest.param(2, id="hardware serial"),
    ],
)
@pytest.mark.parametrize(("inverted", "level"), [(False, 1), (True, 0)])
def test_tx_pin_starts_idle(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    number: int,
    inverted: bool,
    level: int,
) -> None:
    """The line idles high, so the pin starts high, or low when it is inverted."""
    config = tmp_path / "config.yaml"
    config.write_text(
        BASE + UART.format(number=number, inverted=inverted, shared=False)
    )

    assert _initial_level(generate_main(config), number) == level


def test_gpio16_tx_pin_is_left_out_of_the_table(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    """GPIO16 has no entry in the 16-pin table, so a TX pin on it changes nothing there."""
    config = tmp_path / "config.yaml"
    config.write_text(BASE + UART.format(number=16, inverted=False, shared=False))
    main_cpp = generate_main(config)

    assert [_initial_level(main_cpp, number) for number in range(16)] == [255] * 16


@pytest.mark.parametrize(
    "order", [(UART, OUTPUT), (OUTPUT, UART)], ids=["uart first", "output first"]
)
@pytest.mark.parametrize(("inverted", "level"), [(False, 1), (True, 0)])
def test_tx_idle_level_wins_on_a_shared_pin(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    order: tuple[str, str],
    inverted: bool,
    level: int,
) -> None:
    """Another output on the TX pin does not put the line in a break, in either order."""
    config = tmp_path / "config.yaml"
    # With the same inversion, the output's off is the UART's break level
    config.write_text(
        BASE + "".join(order).format(number=5, inverted=inverted, shared=True)
    )

    assert _initial_level(generate_main(config), 5) == level


@pytest.mark.parametrize(("inverted", "level"), [(False, 0), (True, 1)])
def test_other_outputs_still_start_off(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    inverted: bool,
    level: int,
) -> None:
    """Only the TX pin changes; a plain output keeps starting off."""
    config = tmp_path / "config.yaml"
    config.write_text(
        BASE
        + UART.format(number=5, inverted=False, shared=False)
        + OUTPUT.format(number=4, inverted=inverted, shared=False)
    )

    assert _initial_level(generate_main(config), 4) == level
