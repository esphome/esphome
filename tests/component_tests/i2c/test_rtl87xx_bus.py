"""Validation tests for the RTL8720C hardware I2C bus configuration."""

from pathlib import Path

import pytest

from esphome import config, yaml_util
from esphome.core import CORE

BASE = """\
esphome:
  name: test
rtl87xx:
  board: {board}
i2c:
{i2c}
"""

BUS = """\
  - id: i2c_bus
    scl: {scl}
    sda: {sda}
    frequency: {frequency}
"""


def _validate(tmp_path: Path, board: str, i2c: str, extra: str = "") -> list[str]:
    path = tmp_path / "i2c.yaml"
    path.write_text(BASE.format(board=board, i2c=i2c) + extra, encoding="utf-8")
    CORE.config_path = path
    result = config.validate_config(yaml_util.load_yaml(path), {})
    return [str(err) for err in result.errors]


@pytest.mark.parametrize(
    ("board", "i2c", "error", "extra"),
    [
        pytest.param(
            "bw15",
            BUS.format(scl="PA19", sda="PA20", frequency="100kHz"),
            None,
            "",
            id="valid_pair",
        ),
        pytest.param(
            "bw15",
            BUS.format(scl="PA2", sda="PA4", frequency="100kHz"),
            "Invalid I2C pins on RTL8720C",
            "",
            id="invalid_pair",
        ),
        pytest.param(
            "bw15",
            BUS.format(scl="PA19", sda="PA20", frequency="500Hz"),
            "The frequency must be at least 1000Hz on RTL8720C",
            "",
            id="frequency_too_low",
        ),
        pytest.param(
            "bw15",
            BUS.format(scl="PA19", sda="PA20", frequency="100kHz")
            + """\
  - id: i2c_bus_2
    scl: PA15
    sda: PA16
    frequency: 100kHz
""",
            "The maximum number of I2C interfaces for RTL8720C is 1",
            "",
            id="second_bus",
        ),
        pytest.param(
            "bw15",
            """\
  - id: i2c_bus
    scl: PA19
    sda:
      number: PA20
      allow_other_uses: true
""",
            None,
            """\
output:
  - platform: gpio
    id: other_output
    pin:
      number: PA20
      allow_other_uses: true
""",
            id="shared_pin",
        ),
    ],
)
def test_rtl8720c_bus_config(
    tmp_path: Path, board: str, i2c: str, error: str | None, extra: str
) -> None:
    errors = _validate(tmp_path, board, i2c, extra)
    if error is None:
        assert errors == []
    else:
        assert any(error in err for err in errors), errors


def test_rtl8720c_pin_without_number_is_a_config_error(tmp_path: Path) -> None:
    """A pin dict without a number is reported as a config error, not a KeyError."""
    errors = _validate(
        tmp_path,
        "bw15",
        """\
  - id: i2c_bus
    scl: PA19
    sda:
      allow_other_uses: true
""",
    )
    assert errors
