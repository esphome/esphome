"""Tests for uart.validate_tx_break(), the final validation of a component that holds TX low."""

from pathlib import Path

import pytest

from esphome import config, config_validation as cv, final_validate as fv, yaml_util
from esphome.components.uart import esp8266_logger_shares_port, validate_tx_break
from esphome.config import Config
from esphome.const import CONF_BAUD_RATE, CONF_NUMBER, CONF_RX_PIN, CONF_TX_PIN
from esphome.core import CORE

BK72XX_CONFIG = """
esphome:
  name: uart-tx-break
bk72xx:
  board: generic-bk7231n-qfn32-tuya
uart:
  id: uart_bus
  tx_pin: TX1
  rx_pin: RX1
  baud_rate: 9600
"""

RP2040_CONFIG = """
esphome:
  name: uart-tx-break
rp2040:
  board: rpipicow
uart:
  id: uart_bus
  tx_pin: GPIO0
  rx_pin: GPIO1
  baud_rate: 9600
"""

NRF52_CONFIG = """
esphome:
  name: uart-tx-break
nrf52:
  board: adafruit_feather_nrf52840
uart:
  id: uart_bus
  tx_pin: P1.08
  rx_pin: P1.09
  baud_rate: 9600
"""

RTL8710B_CONFIG = """
esphome:
  name: uart-tx-break
rtl87xx:
  board: generic-rtl8710bn-2mb-788k
uart:
  id: uart_bus
  tx_pin: PA23
  rx_pin: PA18
  baud_rate: 9600
"""

ESP8266_CONFIG = """
esphome:
  name: uart-tx-break
esp8266:
  board: d1_mini
uart:
  id: uart_bus
  tx_pin: GPIO1
  rx_pin: GPIO3
  baud_rate: 9600
"""


def tx_break_errors(yaml: str, tmp_path: Path) -> list[str]:
    """Validates the config, then runs validate_tx_break() on its UART bus."""
    path = tmp_path / "uart.yaml"
    path.write_text(yaml, encoding="utf-8")
    CORE.config_path = path
    result = config.validate_config(yaml_util.load_yaml(path), {})
    assert not result.errors, result.errors
    token = fv.full_config.set(result)
    try:
        validate_tx_break(result["uart"][0], ["uart"], "the test")
    except cv.Invalid as err:
        return [str(err)]
    finally:
        fv.full_config.reset(token)
    return []


@pytest.mark.parametrize("yaml", [BK72XX_CONFIG, RP2040_CONFIG, RTL8710B_CONFIG])
def test_accepts_a_hardware_uart_with_a_tx_pin(yaml: str, tmp_path: Path) -> None:
    assert tx_break_errors(yaml, tmp_path) == []


def test_rejects_a_uart_without_tx_break(tmp_path: Path) -> None:
    errors = tx_break_errors(NRF52_CONFIG, tmp_path)
    assert any("can hold tx_pin low" in err for err in errors), errors


def test_requires_a_tx_pin(tmp_path: Path) -> None:
    yaml = BK72XX_CONFIG.replace("  tx_pin: TX1\n", "")
    assert "tx_pin" not in yaml
    errors = tx_break_errors(yaml, tmp_path)
    assert any("requires a UART bus with a tx_pin" in err for err in errors), errors


def test_rejects_an_inverted_tx_pin(tmp_path: Path) -> None:
    yaml = BK72XX_CONFIG.replace(
        "  tx_pin: TX1\n", "  tx_pin:\n    number: TX1\n    inverted: true\n"
    )
    assert "    inverted: true" in yaml
    errors = tx_break_errors(yaml, tmp_path)
    assert any("that is not inverted" in err for err in errors), errors


@pytest.mark.parametrize(
    ("pin", "flag"),
    [("tx_pin", "open_drain"), ("rx_pin", "pullup"), ("rx_pin", "pulldown")],
)
def test_rejects_software_serial_pin_flags(pin: str, flag: str, tmp_path: Path) -> None:
    number = {"tx_pin": "PA23", "rx_pin": "PA18"}[pin]
    mode = "output" if pin == "tx_pin" else "input"
    yaml = RTL8710B_CONFIG.replace(
        f"  {pin}: {number}\n",
        f"  {pin}:\n    number: {number}\n    mode:\n      {mode}: true\n      {flag}: true\n",
    )
    assert f"      {flag}: true" in yaml
    errors = tx_break_errors(yaml, tmp_path)
    assert any("requires a hardware UART" in err and pin in err for err in errors), (
        errors
    )


def test_rejects_software_serial_pins(tmp_path: Path) -> None:
    # no hardware UART of the board has this pair: the bus runs on SoftwareSerial
    yaml = RTL8710B_CONFIG.replace("PA23", "PA05").replace("PA18", "PA12")
    errors = tx_break_errors(yaml, tmp_path)
    assert any("the board has none on these pins" in err for err in errors), errors


def test_keeps_pin_flags_without_software_serial(tmp_path: Path) -> None:
    # BK72xx has no SoftwareSerial: the flags are ignored and the bus stays a hardware UART
    yaml = BK72XX_CONFIG.replace(
        "  rx_pin: RX1\n",
        "  rx_pin:\n    number: RX1\n    mode:\n      input: true\n      pullup: true\n",
    )
    assert "      pullup: true" in yaml
    assert tx_break_errors(yaml, tmp_path) == []


def test_rejects_the_port_of_the_logger(tmp_path: Path) -> None:
    # TX1/RX1 is UART1: the break is refused on the port the logger writes to
    yaml = BK72XX_CONFIG + "logger:\n  hardware_uart: UART1\n"
    errors = tx_break_errors(yaml, tmp_path)
    assert any("that the logger does not write to" in err for err in errors), errors


def test_rejects_the_default_port_of_the_logger(tmp_path: Path) -> None:
    # the default port of a BK72xx board with UART2 is UART2
    yaml = BK72XX_CONFIG.replace("TX1", "TX2").replace("RX1", "RX2") + "logger:\n"
    errors = tx_break_errors(yaml, tmp_path)
    assert any("that the logger does not write to" in err for err in errors), errors


@pytest.mark.parametrize(
    "logger",
    ["logger:\n", "logger:\n  hardware_uart: UART1\n  baud_rate: 0\n"],
)
def test_accepts_a_logger_on_another_port_or_off(logger: str, tmp_path: Path) -> None:
    assert tx_break_errors(BK72XX_CONFIG + logger, tmp_path) == []


def test_warns_for_a_board_without_pin_data(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture
) -> None:
    monkeypatch.setattr("esphome.components.libretiny.get_hardware_uarts", list)
    assert tx_break_errors(RTL8710B_CONFIG, tmp_path) == []
    assert "has no pin data to check the pins of uart_bus" in caplog.text
    assert "the logger does not write to" not in caplog.text


def test_warns_for_a_logger_on_a_board_without_pin_data(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture
) -> None:
    monkeypatch.setattr("esphome.components.libretiny.get_hardware_uarts", list)
    assert tx_break_errors(BK72XX_CONFIG + "logger:\n", tmp_path) == []
    assert "of uart_bus on board" in caplog.text
    assert "cannot be determined" in caplog.text


def _with_framework(yaml: str, framework: str) -> str:
    board = "  board: generic-bk7231n-qfn32-tuya\n"
    assert board in yaml
    return yaml.replace(board, board + "  framework:\n" + framework)


def test_rejects_the_default_port_set_by_an_option(tmp_path: Path) -> None:
    # codegen lets the LT_UART_DEFAULT_PORT option go over uart_port
    framework = "    uart_port: 2\n    options:\n      LT_UART_DEFAULT_PORT: 1\n"
    yaml = _with_framework(BK72XX_CONFIG, framework) + "logger:\n"
    errors = tx_break_errors(yaml, tmp_path)
    assert any("that the logger does not write to" in err for err in errors), errors


def test_rejects_the_default_port_set_by_a_hex_option(tmp_path: Path) -> None:
    framework = '    options:\n      LT_UART_DEFAULT_PORT: "0x1"\n'
    yaml = _with_framework(BK72XX_CONFIG, framework) + "logger:\n"
    errors = tx_break_errors(yaml, tmp_path)
    assert any("that the logger does not write to" in err for err in errors), errors


def test_warns_for_a_default_port_option_that_is_an_expression(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    framework = "    options:\n      LT_UART_DEFAULT_PORT: SOME_PORT\n"
    yaml = _with_framework(BK72XX_CONFIG, framework) + "logger:\n"
    assert tx_break_errors(yaml, tmp_path) == []
    assert "cannot be determined" in caplog.text


def test_rejects_the_default_port_behind_a_port_the_board_lacks(
    tmp_path: Path,
) -> None:
    # the board has UART0 and UART2: a logger on UART1 writes to the default port, UART2 on PA30/PA29
    yaml = RTL8710B_CONFIG.replace("PA23", "PA30").replace("PA18", "PA29")
    yaml += "logger:\n  hardware_uart: UART1\n"
    errors = tx_break_errors(yaml, tmp_path)
    assert any("that the logger does not write to" in err for err in errors), errors


@pytest.mark.parametrize(
    ("pins", "logger"),
    [
        (("GPIO1", "GPIO3"), "logger:\n"),
        (("GPIO15", "GPIO13"), "logger:\n  hardware_uart: UART0_SWAP\n"),
    ],
)
def test_rejects_the_uart_of_the_logger_on_esp8266(
    pins: tuple[str, str], logger: str, tmp_path: Path
) -> None:
    yaml = (
        ESP8266_CONFIG.replace("GPIO1\n", pins[0] + "\n").replace(
            "GPIO3\n", pins[1] + "\n"
        )
        + logger
    )
    errors = tx_break_errors(yaml, tmp_path)
    assert any("that the logger does not write to" in err for err in errors), errors


@pytest.mark.parametrize(
    "logger", ["", "logger:\n  baud_rate: 0\n", "logger:\n  hardware_uart: UART1\n"]
)
def test_accepts_a_logger_off_the_uart_on_esp8266(logger: str, tmp_path: Path) -> None:
    assert tx_break_errors(ESP8266_CONFIG + logger, tmp_path) == []


@pytest.mark.parametrize(
    ("tx", "rx", "hardware_uart", "shared"),
    [
        (1, 3, "UART0", True),
        (1, None, "UART0", True),
        (15, 13, "UART0", False),
        (15, 13, "UART0_SWAP", True),
        (1, 3, "UART0_SWAP", False),
        (2, None, "UART1", True),
        (2, None, "UART0", False),
        (4, 5, "UART0", False),
    ],
)
def test_esp8266_logger_port_follows_the_port_choice_of_setup(
    tx: int, rx: int | None, hardware_uart: str, shared: bool
) -> None:
    full = Config()
    full["logger"] = {CONF_BAUD_RATE: 115200, "hardware_uart": hardware_uart}
    token = fv.full_config.set(full)
    try:
        bus = {CONF_TX_PIN: {CONF_NUMBER: tx}}
        if rx is not None:
            bus[CONF_RX_PIN] = {CONF_NUMBER: rx}
        assert esp8266_logger_shares_port(bus) is shared
    finally:
        fv.full_config.reset(token)
