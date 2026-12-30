"""Whether an API client may read the coprocessor's update manifest for the device."""

from collections.abc import Callable
import hashlib
from pathlib import Path

import pytest

from esphome.core import CORE

BASE = """
esphome:
  name: test
esp32:
  variant: esp32p4
  framework: {type: esp-idf}
esp32_hosted:
  variant: ESP32C6
  reset_pin: GPIO54
  cmd_pin: GPIO19
  clk_pin: GPIO18
  d0_pin: GPIO14
  d1_pin: GPIO15
  d2_pin: GPIO16
  d3_pin: GPIO17
wifi:
  ssid: MySSID
  password: password1
"""
HTTP = """
http_request:
  verify_ssl: true
update:
  - platform: esp32_hosted
    name: Coprocessor
    type: http
    source: https://example.com/esp32c6.json
"""
EMBEDDED = """
update:
  - platform: esp32_hosted
    name: Coprocessor
    type: embedded
    path: {path}
    sha256: {sha256}
"""
API = "api:\n"
ENCRYPTED = """
api:
  encryption:
    key: pfV2y1Ld6CdyoCp9N7VJuBmqhE9I8P5rJxGcRWJsaWc=
"""
OPEN_OTA = """
ota:
  - platform: esphome
"""


@pytest.mark.parametrize(
    ("config", "client_check", "plaintext"),
    [
        pytest.param(HTTP + ENCRYPTED, True, False, id="encrypted"),
        pytest.param(HTTP + API + OPEN_OTA, True, True, id="open-ota"),
        pytest.param(HTTP + API, False, False, id="plaintext"),
        pytest.param(HTTP, False, False, id="no-api"),
        pytest.param(EMBEDDED + ENCRYPTED, False, False, id="embedded"),
    ],
)
def test_client_check_defines(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    config: str,
    client_check: bool,
    plaintext: bool,
) -> None:
    firmware = (
        Path(__file__).parents[2] / "components" / "esp32_hosted" / "test_firmware.bin"
    )
    path = tmp_path / "test.yaml"
    path.write_text(
        BASE
        + config.replace("{path}", firmware.as_posix()).replace(
            "{sha256}", hashlib.sha256(firmware.read_bytes()).hexdigest()
        )
    )
    generate_main(path)
    names = {define.name for define in CORE.defines}
    assert ("USE_UPDATE_CLIENT_CHECK" in names) is client_check
    assert ("USE_UPDATE_CLIENT_CHECK_MAX_VERSION" in names) is client_check
    assert ("USE_UPDATE_CLIENT_CHECK_PLAINTEXT" in names) is plaintext
