"""Tests for the configuration checks of the emontx update platform."""

from pathlib import Path

import pytest

from esphome import config, yaml_util
from esphome.core import CORE

SHA256 = "638645862096fecf6817738cbb0c694559fcc2506a833845a7a1921c267c7206"

HARDWARE_UART = """
uart:
  - id: uart_bus
    rx_pin: GPIO16
{tx_pin}    baud_rate: 115200
    rx_buffer_size: 2048
{debug}
emontx:
  uart_id: uart_bus
"""

USB_UART = """
usb_host:

usb_uart:
  - id: usb_bus
    type: cp210x
    channels:
      - id: usb_channel
        baud_rate: 115200

emontx:
  uart_id: usb_channel
"""

CONFIG = """
esphome:
  name: test

esp32:
  board: {board}
  framework:
    type: esp-idf

wifi:
  ssid: MySSID
  password: password1

ota:
  - platform: esphome

http_request:
{http_request}
{uart}
update:
  - platform: emontx
    id: firmware
    name: emonTx firmware

button:
  - platform: template
    name: Flash pinned firmware
    on_press:
      - emontx.flash_firmware:
          id: firmware
          url: https://github.com/openenergymonitor/emon32-fw/releases/download/v1.2.0/emon32-v1.2.0-062c777.bin
          sha256: {sha256}
"""


def _validate(
    tmp_path: Path,
    *,
    board: str = "esp32dev",
    uart: str | None = None,
    tx_pin: bool = True,
    debug: bool = False,
    http_request: str = "  buffer_size_tx: 2048",
    sha256: str = SHA256,
) -> list[str]:
    if uart is None:
        uart = HARDWARE_UART.format(
            tx_pin="    tx_pin: GPIO17\n" if tx_pin else "",
            debug="    debug:\n" if debug else "",
        )
    path = tmp_path / "emontx_update.yaml"
    path.write_text(
        CONFIG.format(board=board, http_request=http_request, uart=uart, sha256=sha256),
        encoding="utf-8",
    )
    CORE.config_path = path
    result = config.validate_config(yaml_util.load_yaml(path), {})
    return [str(error) for error in result.errors]


def test_accepted_configuration(tmp_path: Path) -> None:
    assert _validate(tmp_path) == []


@pytest.mark.parametrize(
    ("options", "expected"),
    [
        pytest.param(
            {"board": "esp32-s3-devkitc-1", "uart": USB_UART},
            "requires the emonTx on a hardware UART",
            id="usb-uart",
        ),
        pytest.param(
            {"tx_pin": False},
            "requires 'tx_pin' on the UART of the emonTx",
            id="no-tx-pin",
        ),
        pytest.param(
            {"debug": True},
            "cannot be used with 'debug' on the UART of the emonTx",
            id="uart-debug",
        ),
        pytest.param(
            {"http_request": "  buffer_size_tx: 1024"},
            "buffer_size_tx",
            id="small-tx-buffer",
        ),
        pytest.param(
            {"http_request": "  buffer_size_tx: 2048\n  follow_redirects: false"},
            "follow_redirects enabled",
            id="no-redirects",
        ),
        pytest.param(
            {"http_request": "  buffer_size_tx: 2048\n  redirect_limit: 1"},
            "redirect_limit",
            id="low-redirect-limit",
        ),
        pytest.param(
            {"sha256": SHA256[:-1]},
            "SHA256 must be 64 hexadecimal characters",
            id="short-sha256",
        ),
        pytest.param(
            {"sha256": SHA256[:-1] + "g"},
            "SHA256 must be 64 hexadecimal characters",
            id="non-hex-sha256",
        ),
    ],
)
def test_refused_configuration(
    tmp_path: Path, options: dict[str, object], expected: str
) -> None:
    errors = _validate(tmp_path, **options)
    assert any(expected in error for error in errors), errors
