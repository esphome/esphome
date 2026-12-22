"""Unit tests for esphome.__main__ module."""

from __future__ import annotations

from collections.abc import Callable, Generator
from contextlib import nullcontext
from dataclasses import dataclass
import json
import logging
import os
from pathlib import Path
import re
import sys
import time
from types import SimpleNamespace
from typing import Any, Self
from unittest.mock import AsyncMock, MagicMock, Mock, PropertyMock, patch

import pytest
from pytest import CaptureFixture
import serial
from zeroconf import ServiceStateChange

from esphome import __main__ as main, platform_hooks, yaml_util
from esphome.__main__ import (
    Purpose,
    _get_configured_xtal_freq,
    _make_crystal_freq_callback,
    _read_ota_key,
    _redact_substitutions,
    _resolve_network_devices,
    _should_subscribe_states,
    _split_network_devices,
    _unresolved_default_error,
    _validate_bootloader_binary,
    _validate_partition_table_binary,
    _wrap_to_code,
    check_permissions,
    choose_upload_log_host,
    command_analyze_memory,
    command_bundle,
    command_clean_all,
    command_config,
    command_config_hash,
    command_dashboard,
    command_idedata,
    command_run,
    command_update_all,
    command_upload,
    command_wizard,
    compile_program,
    detect_external_components,
    get_port_type,
    has_ip_address,
    has_mqtt,
    has_mqtt_ip_lookup,
    has_mqtt_logging,
    has_name_add_mac_suffix,
    has_non_ip_address,
    has_ota,
    has_platform_network_ota,
    has_resolvable_address,
    has_web_server_logging,
    has_web_server_ota,
    mqtt_get_ip,
    parse_args,
    run_esphome,
    run_miniterm,
    show_logs,
    upload_program,
    upload_using_esptool,
    upload_using_picotool,
    upload_using_platformio,
    write_cpp,
)
from esphome.address_cache import AddressCache
from esphome.bundle import BUNDLE_EXTENSION, BundleFile, BundleResult
from esphome.components import esp32, esp8266, mqtt
from esphome.components.esp32 import (
    KEY_ESP32,
    KEY_VARIANT,
    VARIANT_ESP32,
    get_esp32_variant,
)
from esphome.config import Config, mark_sensitive_user_values, read_config
from esphome.const import (
    CONF_API,
    CONF_AUTH,
    CONF_BAUD_RATE,
    CONF_BROKER,
    CONF_DISABLED,
    CONF_DISCOVER_IP,
    CONF_ENCRYPTION,
    CONF_ESPHOME,
    CONF_KEY,
    CONF_LEVEL,
    CONF_LOG,
    CONF_LOG_TOPIC,
    CONF_LOGGER,
    CONF_MDNS,
    CONF_MQTT,
    CONF_NAME,
    CONF_NAME_ADD_MAC_SUFFIX,
    CONF_OTA,
    CONF_PASSWORD,
    CONF_PLATFORM,
    CONF_PORT,
    CONF_TOPIC,
    CONF_USE_ADDRESS,
    CONF_USERNAME,
    CONF_WEB_SERVER,
    CONF_WIFI,
    ENV_NOGITIGNORE,
    KEY_CORE,
    KEY_TARGET_FRAMEWORK,
    KEY_TARGET_PLATFORM,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_HOST,
    PLATFORM_NRF52,
    PLATFORM_RP2,
    ErrorFormat,
    Toolchain,
)
from esphome.core import CORE, EsphomeError
from esphome.espota2 import (
    OTA_TYPE_UPDATE_APP,
    OTA_TYPE_UPDATE_APP_DELTA,
    OTA_TYPE_UPDATE_BOOTLOADER,
    OTA_TYPE_UPDATE_PARTITION_TABLE,
    OTADeltaRefused,
)
from esphome.platformio import toolchain
from esphome.types import ConfigType
from esphome.upload_targets import PortType
from esphome.util import BootselResult, FlashImage
from esphome.yaml_util import (
    Sensitive,
    SensitiveFloat,
    SensitiveHexInt,
    SensitiveInt,
    SensitiveStr,
)
from esphome.zeroconf import _await_discovery, discover_mdns_devices


def strip_ansi_codes(text: str) -> str:
    """Remove ANSI escape codes from text.

    This helps make test assertions cleaner by removing color codes and other
    terminal formatting that can make tests brittle.
    """
    # Pattern to match ANSI escape sequences
    ansi_escape = re.compile(r"\x1B(?:[@-Z\\-_]|\[[0-?]*[ -/]*[@-~])")
    return ansi_escape.sub("", text)


@dataclass
class MockSerialPort:
    """Mock serial port for testing.

    Attributes:
        path (str): The device path of the mock serial port (e.g., '/dev/ttyUSB0').
        description (str): A human-readable description of the mock serial port.
    """

    path: str
    description: str


def setup_core(
    config: dict[str, Any] | None = None,
    address: str | None = None,
    platform: str | None = None,
    tmp_path: Path | None = None,
    name: str = "test",
) -> None:
    """
    Helper to set up CORE configuration with optional address.

    Args:
        config (dict[str, Any] | None): The configuration dictionary to set for CORE. If None, an empty dict is used.
        address (str | None): Optional network address to set in the configuration. If provided, it is set under the wifi config.
        platform (str | None): Optional target platform to set in CORE.data.
        tmp_path (Path | None): Optional temp path for setting up build paths.
        name (str): The name of the device (defaults to "test").
    """
    if config is None:
        config = {}

    if address is not None:
        # Set address via wifi config (could also use ethernet)
        config[CONF_WIFI] = {CONF_USE_ADDRESS: address}

    CORE.config = config
    CORE.toolchain = Toolchain.PLATFORMIO

    # Production always populates CORE.data[KEY_CORE] before upload/logs run
    # (the platform validator sets it during read_config, and
    # StorageJSON.apply_to_core sets it on the cache fast path), so mirror
    # that here. Tests that exercise platform-specific behavior pass a
    # platform explicitly; the rest get a platform-agnostic None.
    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: platform}

    if tmp_path is not None:
        CORE.config_path = tmp_path / f"{name}.yaml"
        CORE.name = name
        CORE.build_path = tmp_path / ".esphome" / "build" / name


@pytest.fixture
def mock_no_serial_ports() -> Generator[Mock]:
    """Mock get_serial_ports to return no ports."""
    with patch("esphome.__main__.get_serial_ports", return_value=[]) as mock:
        yield mock


@pytest.fixture
def mock_get_port_type() -> Generator[Mock]:
    """Mock get_port_type for testing."""
    with patch("esphome.__main__.get_port_type") as mock:
        yield mock


@pytest.fixture
def mock_check_permissions() -> Generator[Mock]:
    """Mock check_permissions for testing."""
    with patch("esphome.__main__.check_permissions") as mock:
        yield mock


@pytest.fixture
def mock_run_miniterm() -> Generator[Mock]:
    """Mock run_miniterm for testing."""
    with patch("esphome.__main__.run_miniterm") as mock:
        yield mock


@pytest.fixture
def mock_wait_for_serial_port() -> Generator[Mock]:
    """Mock _wait_for_serial_port for testing."""
    with patch("esphome.__main__._wait_for_serial_port") as mock:
        yield mock


@pytest.fixture
def mock_upload_using_esptool() -> Generator[Mock]:
    """Mock upload_using_esptool for testing."""
    with patch("esphome.__main__.upload_using_esptool") as mock:
        yield mock


@pytest.fixture
def mock_upload_using_platformio() -> Generator[Mock]:
    """Mock upload_using_platformio for testing."""
    with patch("esphome.__main__.upload_using_platformio") as mock:
        yield mock


@pytest.fixture
def mock_upload_using_picotool() -> Generator[Mock]:
    """Mock upload_using_picotool for testing."""
    with patch("esphome.__main__.upload_using_picotool") as mock:
        yield mock


@pytest.fixture
def mock_run_ota() -> Generator[Mock]:
    """Mock espota2.run_ota for testing."""
    with patch("esphome.espota2.run_ota") as mock:
        yield mock


@pytest.fixture
def mock_run_web_server_ota() -> Generator[Mock]:
    """Mock web_server_ota.run_ota for testing."""
    with patch("esphome.web_server_ota.run_ota") as mock:
        yield mock


@pytest.fixture
def mock_is_ip_address() -> Generator[Mock]:
    """Mock is_ip_address for testing."""
    with patch("esphome.__main__.is_ip_address") as mock:
        yield mock


@pytest.fixture
def mock_mqtt_get_ip() -> Generator[Mock]:
    """Mock mqtt_get_ip for testing."""
    with patch("esphome.__main__.mqtt_get_ip") as mock:
        yield mock


@pytest.fixture
def mock_serial_ports() -> Generator[Mock]:
    """Mock get_serial_ports to return test ports."""
    mock_ports = [
        MockSerialPort("/dev/ttyUSB0", "USB Serial"),
        MockSerialPort("/dev/ttyUSB1", "Another USB Serial"),
    ]
    with patch("esphome.__main__.get_serial_ports", return_value=mock_ports) as mock:
        yield mock


@pytest.fixture
def mock_choose_prompt() -> Generator[Mock]:
    """Mock choose_prompt to return default selection."""
    with patch("esphome.__main__.choose_prompt", return_value="/dev/ttyUSB0") as mock:
        yield mock


@pytest.fixture
def mock_no_mqtt_logging() -> Generator[Mock]:
    """Mock has_mqtt_logging to return False."""
    with patch("esphome.__main__.has_mqtt_logging", return_value=False) as mock:
        yield mock


@pytest.fixture
def mock_has_mqtt_logging() -> Generator[Mock]:
    """Mock has_mqtt_logging to return True."""
    with patch("esphome.__main__.has_mqtt_logging", return_value=True) as mock:
        yield mock


@pytest.fixture
def mock_run_external_process() -> Generator[Mock]:
    """Mock run_external_process for testing."""
    with patch("esphome.__main__.run_external_process") as mock:
        mock.return_value = 0  # Default to success
        yield mock


@pytest.fixture
def mock_run_external_command_main() -> Generator[Mock]:
    """Mock run_external_command in __main__ module (different from platformio toolchain)."""
    with patch("esphome.__main__.run_external_command") as mock:
        mock.return_value = 0  # Default to success
        yield mock


@pytest.fixture
def mock_write_cpp() -> Generator[Mock]:
    """Mock write_cpp for testing."""
    with patch("esphome.__main__.write_cpp") as mock:
        mock.return_value = 0  # Default to success
        yield mock


@pytest.fixture
def mock_compile_program() -> Generator[Mock]:
    """Mock compile_program for testing."""
    with patch("esphome.__main__.compile_program") as mock:
        mock.return_value = 0  # Default to success
        yield mock


@pytest.fixture
def mock_get_esphome_components() -> Generator[Mock]:
    """Mock get_esphome_components for testing."""
    with patch("esphome.analyze_memory.helpers.get_esphome_components") as mock:
        mock.return_value = {"logger", "api", "ota"}
        yield mock


@pytest.fixture
def mock_memory_analyzer_cli() -> Generator[Mock]:
    """Mock MemoryAnalyzerCLI for testing."""
    with patch("esphome.analyze_memory.cli.MemoryAnalyzerCLI") as mock_class:
        mock_analyzer = MagicMock()
        mock_analyzer.generate_report.return_value = "Mock Memory Report"
        mock_class.return_value = mock_analyzer
        yield mock_class


@pytest.fixture
def mock_ram_strings_analyzer() -> Generator[Mock]:
    """Mock RamStringsAnalyzer for testing."""
    with patch("esphome.analyze_memory.ram_strings.RamStringsAnalyzer") as mock_class:
        mock_analyzer = MagicMock()
        mock_analyzer.generate_report.return_value = "Mock RAM Strings Report"
        mock_class.return_value = mock_analyzer
        yield mock_class


@pytest.mark.parametrize(
    ("text", "expected"),
    [
        pytest.param(
            "substitutions:\n  ota_password: hunter2\n  wifi_ssid: home\n",
            "substitutions:\n  ota_password: \\033[8mhunter2\\033[28m\n"
            "  wifi_ssid: \\033[8mhome\\033[28m\n",
            id="secret_shaped_substitutions_redacted",
        ),
        pytest.param(
            "substitutions:\n  public_key: abc\n",
            "substitutions:\n  public_key: \\033[8mabc\\033[28m\n",
            id="public_substitution_still_redacted",
        ),
        pytest.param(
            "substitutions:\n  hosts:\n    - password: hunter2\n",
            "substitutions:\n  hosts:\n    - password: \\033[8mhunter2\\033[28m\n",
            id="list_item_substitution_redacted",
        ),
        pytest.param(
            "substitutions:\n  monkey: 1\n  key_value_pair: 2\n",
            "substitutions:\n  monkey: 1\n  key_value_pair: 2\n",
            id="fragment_not_a_whole_name_segment",
        ),
        pytest.param(
            "substitutions:\n  password: !secret wifi_password\n"
            "  key: \\033[8mx\\033[28m\n  psk: !lambda return x;\n",
            "substitutions:\n  password: !secret wifi_password\n"
            "  key: \\033[8mx\\033[28m\n  psk: !lambda return x;\n",
            id="secret_reference_wrapped_value_and_lambda_unchanged",
        ),
        pytest.param(
            "substitutions:\n  name: x\nmqtt:\n  password: hunter2\n",
            "substitutions:\n  name: x\nmqtt:\n  password: hunter2\n",
            id="schema_fields_left_to_cv_sensitive",
        ),
        pytest.param(
            "substitutions:\n  mqtt-password: hunter2\n  wifi.password: pw\n"
            "  net:\n    - api.key: abc\n",
            "substitutions:\n  mqtt-password: \\033[8mhunter2\\033[28m\n"
            "  wifi.password: \\033[8mpw\\033[28m\n"
            "  net:\n    - api.key: \\033[8mabc\\033[28m\n",
            id="punctuated_keys_redacted",
        ),
        pytest.param(
            "substitutions:\n  mqtt-monkey: 1\n  wifi.keyring: 2\n",
            "substitutions:\n  mqtt-monkey: 1\n  wifi.keyring: 2\n",
            id="punctuated_fragment_not_a_whole_name_segment",
        ),
        pytest.param(
            "substitutions:\n  PASSWORD: debug\n  Wifi_Key: k\n",
            "substitutions:\n  PASSWORD: \\033[8mdebug\\033[28m\n"
            "  Wifi_Key: \\033[8mk\\033[28m\n",
            id="uppercase_keys_redacted",
        ),
    ],
)
def test_redact_substitutions(text: str, expected: str) -> None:
    """Only values in the top-level substitutions block are redacted by name;
    schema fields rely on cv.sensitive."""
    assert _redact_substitutions(text) == expected


def test_command_config__redacts_substitutions(
    tmp_path: Path, capfd: CaptureFixture[str]
) -> None:
    """``command_config`` redacts secret-shaped substitutions when
    ``--show-secrets`` is off. Cover the wiring (not just the helper).
    """
    setup_core(tmp_path=tmp_path, config={"esphome": {"name": "test"}})
    args = MockArgs()
    args.show_secrets = False

    result = command_config(args, {"substitutions": {"wifi_password": "hunter2"}})

    assert result == 0
    output = capfd.readouterr().out
    assert "\\033[8mhunter2\\033[28m" in output


def test_command_config__show_secrets_skips_redaction(
    tmp_path: Path, capfd: CaptureFixture[str]
) -> None:
    """With ``--show-secrets`` the helper isn't invoked and the value
    renders raw.
    """
    setup_core(tmp_path=tmp_path, config={"esphome": {"name": "test"}})
    args = MockArgs()
    args.show_secrets = True

    result = command_config(args, {"wifi": {"password": "hunter2"}})

    assert result == 0
    output = capfd.readouterr().out
    assert "hunter2" in output
    assert "\\033[8m" not in output


def test_command_config__no_defaults_dumps_user_snapshot(
    tmp_path: Path, capfd: CaptureFixture[str]
) -> None:
    """``--no-defaults`` dumps ``config.user_config`` instead of the
    validated config, so schema defaults don't leak into the output."""
    setup_core(tmp_path=tmp_path, config={"esphome": {"name": "test"}})
    args = MockArgs()
    args.show_secrets = True
    args.no_defaults = True

    validated = Config()
    validated["esphome"] = {"name": "test", "build_path": "build/test"}
    validated["wifi"] = {"ssid": "MyNet", "reboot_timeout": "15min"}
    validated.user_config = {
        "esphome": {"name": "test"},
        "wifi": {"ssid": "MyNet"},
    }

    result = command_config(args, validated)

    assert result == 0
    output = capfd.readouterr().out
    assert "ssid: MyNet" in output
    # Defaults present on the validated config must not appear.
    assert "reboot_timeout" not in output
    assert "build_path" not in output


_NO_DEFAULTS_YAML = """\
substitutions:
  creds:
    mqtt-password: mqttpass99
esphome:
  name: test
esp32:
  board: esp32dev
wifi:
  ssid: MyNet
  password: wifipass123
  dpp:
    private_key: 00112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDDEEFF
mqtt:
  broker: 10.0.0.2
  password: mqttpass99
api:
  encryption:
    key: "a2tra2tra2tra2tra2tra2tra2tra2tra2tra2tra2s="
"""


def test_command_config__no_defaults_masks_sensitive_values(
    tmp_path: Path, capfd: CaptureFixture[str]
) -> None:
    """The pre-validation snapshot has no cv.sensitive marks, so values the
    real schema marks sensitive are masked in it too, including ones a
    validator moved (wifi's password) or lowercased (dpp private_key)."""
    (tmp_path / "test.yaml").write_text(_NO_DEFAULTS_YAML)
    CORE.config_path = tmp_path / "test.yaml"
    config = read_config({}, snapshot_user_config=True)
    assert config is not None
    capfd.readouterr()
    args = MockArgs()
    args.show_secrets = False
    args.no_defaults = True

    assert command_config(args, config) == 0

    output = capfd.readouterr().out
    for line in (
        "ssid: \\033[8mMyNet\\033[28m",
        "password: \\033[8mwifipass123\\033[28m",
        "private_key: \\033[8m00112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDDEEFF\\033[28m",
        "  password: \\033[8mmqttpass99\\033[28m",
        "mqtt-password: \\033[8mmqttpass99\\033[28m",
        "key: \\033[8ma2tra2tra2tra2tra2tra2tra2tra2tra2tra2tra2s=\\033[28m",
        "broker: 10.0.0.2",
        "board: esp32dev",
    ):
        assert line in output
    # No schema defaults are added.
    assert "reboot_timeout" not in output
    assert "networks" not in output


def _marked(user_config: dict[str, Any], validated: dict[str, Any]) -> list[str]:
    """Return the dotted paths of leaves marked sensitive in ``user_config``."""
    mark_sensitive_user_values(user_config, validated)
    found: list[str] = []

    def walk(conf: Any, path: str) -> None:
        if isinstance(conf, dict):
            for k, v in conf.items():
                walk(v, f"{path}.{k}" if path else k)
        elif isinstance(conf, list):
            for i, v in enumerate(conf):
                walk(v, f"{path}.{i}")
        elif isinstance(conf, Sensitive):
            found.append(path)

    walk(user_config, "")
    return found


@pytest.mark.parametrize(
    ("validated", "user_config", "expected"),
    [
        pytest.param(
            {"fp": {"password": SensitiveInt(0), "channel": 0}, "x": {"min_value": 0}},
            {"fp": {"password": 0, "channel": 0}, "x": {"min_value": 0}},
            ["fp.password"],
            id="sensitive_int_zero_does_not_mask_other_zeros",
        ),
        pytest.param(
            {"ble": {"pin": SensitiveStr("1234")}, "web": {"port": 1234}},
            {"ble": {"pin": 1234}, "web": {"port": 1234}},
            ["ble.pin"],
            id="short_value_matches_only_with_its_key",
        ),
        pytest.param(
            {"a": {"password": SensitiveStr("")}, "b": {"password": ""}},
            {"a": {"password": ""}, "b": {"password": ""}},
            [],
            id="empty_sensitive_value_masks_nothing",
        ),
        pytest.param(
            {"wifi": {"dpp": {"private_key": SensitiveStr("abcdef0123")}}},
            {"wifi": {"dpp": {"private_key": "ABCDEF0123"}}},
            ["wifi.dpp.private_key"],
            id="case_normalized_value_masked",
        ),
        pytest.param(
            {"mqtt": {"password": SensitiveStr("longsecret"), "x": SensitiveStr("pw")}},
            {
                "substitutions": {"mqtt_pw": "longsecret", "short": "pw"},
                "other": {"note": "longsecret"},
            },
            ["substitutions.mqtt_pw"],
            id="long_value_only_match_limited_to_substitutions",
        ),
        pytest.param(
            {"openthread": {"network_key": SensitiveInt(2**100)}},
            {"substitutions": {"nk": 2**100}},
            ["substitutions.nk"],
            id="long_int_substitution_matched_by_value",
        ),
        pytest.param(
            {"fp": {"password": SensitiveInt(0x00123456)}},
            {"substitutions": {"fp_code": "0x00123456", "n": 1193046}},
            ["substitutions.fp_code"],
            id="length_cutoff_applies_to_value_as_written",
        ),
        pytest.param(
            {
                "wifi": {
                    "networks": [
                        {"ssid": SensitiveStr("a"), "password": SensitiveStr("pw1")},
                        {"ssid": SensitiveStr("b"), "password": SensitiveStr("pw2")},
                    ]
                }
            },
            {
                "wifi": {
                    "networks": [
                        {"ssid": "a", "password": "pw1", "priority": 1},
                        {"ssid": "b", "password": "pw2", "hidden": True},
                    ]
                },
                "other": {"password": "pw3"},
            },
            [
                "wifi.networks.0.ssid",
                "wifi.networks.0.password",
                "wifi.networks.1.ssid",
                "wifi.networks.1.password",
            ],
            id="list_of_mappings",
        ),
        pytest.param(
            {"x": {"keys": [SensitiveStr("k1"), SensitiveStr("k2")]}},
            {"x": {"keys": ["k1", "k2"], "names": ["k1"]}},
            ["x.keys.0", "x.keys.1"],
            id="list_of_scalars_under_sensitive_key",
        ),
        pytest.param(
            {"openthread": {"network_key": SensitiveHexInt(0x00112233)}},
            {"openthread": {"network_key": "0x00112233"}},
            ["openthread.network_key"],
            id="quoted_hex_string_matches_int",
        ),
        pytest.param(
            {"fp": {"password": SensitiveInt(5), "new_password": SensitiveInt(0)}},
            {"fp": {"password": "0005", "new_password": 0x00}},
            ["fp.password", "fp.new_password"],
            id="zero_padded_and_hex_literal_ints",
        ),
        pytest.param(
            {"mqtt": {"password": SensitiveStr("1234.5")}, "s": {"password": 1.5}},
            {"mqtt": {"password": 1234.5}, "s": {"password": 1.5}},
            ["mqtt.password"],
            id="float_written_password",
        ),
        pytest.param(
            {"mqtt": {"password": SensitiveStr("debug")}},
            {"substitutions": {"PASSWORD": "debug"}, "mqtt": {"Password": "debug"}},
            ["substitutions.PASSWORD", "mqtt.Password"],
            id="key_matched_case_insensitively",
        ),
        pytest.param(
            {"packet_transport": {"encryption": {"key": SensitiveStr("pw")}}},
            {"packet_transport": {"encryption": "pw"}},
            ["packet_transport.encryption"],
            id="shorthand_under_parent_key",
        ),
    ],
)
def test_mark_sensitive_user_values(
    validated: dict[str, Any], user_config: dict[str, Any], expected: list[str]
) -> None:
    assert _marked(user_config, validated) == expected


def test_mark_sensitive_user_values_keeps_spelling_and_type() -> None:
    user_config = {"mqtt": {"password": 1234.5}, "ot": {"pskc": "0x00FF"}}
    mark_sensitive_user_values(
        user_config,
        {
            "mqtt": {"password": SensitiveStr("1234.5")},
            "ot": {"pskc": SensitiveHexInt(0xFF)},
        },
    )
    password = user_config["mqtt"]["password"]
    assert isinstance(password, SensitiveFloat)
    assert password == 1234.5
    pskc = user_config["ot"]["pskc"]
    assert isinstance(pskc, SensitiveStr)
    assert pskc == "0x00FF"


def test_command_config__no_defaults_show_secrets_skips_marking(
    tmp_path: Path, capfd: CaptureFixture[str]
) -> None:
    setup_core(tmp_path=tmp_path, config={"esphome": {"name": "test"}})
    args = MockArgs()
    args.show_secrets = True
    args.no_defaults = True
    validated = Config()
    validated["mqtt"] = {"password": SensitiveStr("mqttpass")}
    validated.user_config = {"mqtt": {"password": "mqttpass"}}

    with patch("esphome.config.mark_sensitive_user_values") as mock_mark:
        assert command_config(args, validated) == 0

    mock_mark.assert_not_called()
    assert "password: mqttpass" in capfd.readouterr().out


def test_command_config__no_defaults_warns_when_snapshot_missing(
    tmp_path: Path,
    capfd: CaptureFixture[str],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """If the snapshot is unavailable (e.g. a plain dict was passed in),
    ``--no-defaults`` logs a warning and falls back to the input config."""
    setup_core(tmp_path=tmp_path, config={"esphome": {"name": "test"}})
    args = MockArgs()
    args.show_secrets = True
    args.no_defaults = True

    with caplog.at_level(logging.WARNING, logger="esphome.__main__"):
        result = command_config(args, {"wifi": {"ssid": "MyNet"}})

    assert result == 0
    output = capfd.readouterr().out
    assert "ssid: MyNet" in output
    assert any(
        "user-only config snapshot is unavailable" in rec.message
        for rec in caplog.records
    )


def test_command_config__no_defaults_skips_strip_default_ids(
    tmp_path: Path, capfd: CaptureFixture[str]
) -> None:
    """When ``--no-defaults`` is set, ``strip_default_ids`` isn't run --
    the user snapshot is already free of schema-injected IDs."""
    setup_core(tmp_path=tmp_path, config={"esphome": {"name": "test"}})
    args = MockArgs()
    args.show_secrets = True
    args.no_defaults = True

    validated = Config()
    validated["sensor"] = [{"name": "x", "id": "auto_generated"}]
    validated.user_config = {"sensor": [{"name": "x"}]}

    with patch(
        "esphome.config.strip_default_ids", side_effect=AssertionError
    ) as mock_strip:
        result = command_config(args, validated)

    assert result == 0
    mock_strip.assert_not_called()
    output = capfd.readouterr().out
    assert "name: x" in output
    assert "auto_generated" not in output


def test_choose_upload_log_host_with_string_default() -> None:
    """Test with a single string default device."""
    setup_core()
    result = choose_upload_log_host(
        default="192.168.1.100",
        check_default=None,
        purpose=Purpose.UPLOADING,
    )
    assert result == ["192.168.1.100"]


def test_choose_upload_log_host_with_list_default() -> None:
    """Test with a list of default devices."""
    setup_core()
    result = choose_upload_log_host(
        default=["192.168.1.100", "192.168.1.101"],
        check_default=None,
        purpose=Purpose.UPLOADING,
    )
    assert result == ["192.168.1.100", "192.168.1.101"]


def test_choose_upload_log_host_with_multiple_ip_addresses() -> None:
    """Test with multiple IP addresses as defaults."""
    setup_core()
    result = choose_upload_log_host(
        default=["1.2.3.4", "4.5.5.6"],
        check_default=None,
        purpose=Purpose.LOGGING,
    )
    assert result == ["1.2.3.4", "4.5.5.6"]


def test_choose_upload_log_host_with_mixed_hostnames_and_ips() -> None:
    """Test with a mix of hostnames and IP addresses."""
    setup_core()
    result = choose_upload_log_host(
        default=["host.one", "host.one.local", "1.2.3.4"],
        check_default=None,
        purpose=Purpose.UPLOADING,
    )
    assert result == ["host.one", "host.one.local", "1.2.3.4"]


def test_choose_upload_log_host_with_ota_list() -> None:
    """Test with OTA as the only item in the list."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}, address="192.168.1.100"
    )

    result = choose_upload_log_host(
        default=["OTA"],
        check_default=None,
        purpose=Purpose.UPLOADING,
    )
    assert result == ["192.168.1.100"]


@pytest.mark.usefixtures("mock_has_mqtt_logging")
def test_choose_upload_log_host_with_ota_list_mqtt_fallback() -> None:
    """Test with OTA list falling back to MQTT when no address."""
    setup_core(config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}], "mqtt": {}})

    result = choose_upload_log_host(
        default=["OTA"],
        check_default=None,
        purpose=Purpose.UPLOADING,
    )
    assert result == ["MQTTIP"]


@pytest.mark.usefixtures("mock_has_mqtt_logging")
def test_choose_upload_log_host_with_ota_list_mqtt_fallback_logging() -> None:
    """Test with OTA list with API and MQTT when no address."""
    setup_core(config={CONF_API: {}, "mqtt": {}})

    result = choose_upload_log_host(
        default=["OTA"],
        check_default=None,
        purpose=Purpose.LOGGING,
    )
    assert result == ["MQTTIP", "MQTT"]


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_with_serial_device_no_ports(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test SERIAL device when no serial ports are found."""
    setup_core()
    with pytest.raises(
        EsphomeError, match="All specified devices .* could not be resolved"
    ):
        choose_upload_log_host(
            default="SERIAL",
            check_default=None,
            purpose=Purpose.UPLOADING,
        )
    assert "No serial ports found, skipping SERIAL device" in caplog.text


@pytest.mark.usefixtures("mock_serial_ports")
def test_choose_upload_log_host_with_serial_device_with_ports(
    mock_choose_prompt: Mock,
) -> None:
    """Test SERIAL device when serial ports are available."""
    setup_core()
    result = choose_upload_log_host(
        default="SERIAL",
        check_default=None,
        purpose=Purpose.UPLOADING,
    )
    assert result == ["/dev/ttyUSB0"]
    mock_choose_prompt.assert_called_once_with(
        [
            ("/dev/ttyUSB0 (USB Serial)", "/dev/ttyUSB0"),
            ("/dev/ttyUSB1 (Another USB Serial)", "/dev/ttyUSB1"),
        ],
        purpose=Purpose.UPLOADING,
    )


def test_choose_upload_log_host_with_ota_device_with_ota_config() -> None:
    """Test OTA device when OTA is configured."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}, address="192.168.1.100"
    )

    result = choose_upload_log_host(
        default="OTA",
        check_default=None,
        purpose=Purpose.UPLOADING,
    )
    assert result == ["192.168.1.100"]


def test_choose_upload_log_host_ota_mdns_disabled_uses_address_cache() -> None:
    """A .local device with mDNS disabled resolves via the dashboard-supplied cache."""
    setup_core(
        config={
            CONF_API: {},
            CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}],
            CONF_MDNS: {CONF_DISABLED: True},
        },
        address="esp32-a1s.local",
    )
    CORE.address_cache = AddressCache(mdns_cache={"esp32-a1s.local": ["192.168.1.50"]})

    for purpose in (Purpose.LOGGING, Purpose.UPLOADING):
        result = choose_upload_log_host(
            default="OTA", check_default=None, purpose=purpose
        )
        assert result == ["192.168.1.50"]


def test_choose_upload_log_host_with_ota_device_with_api_config() -> None:
    """Test OTA device when API is configured (no upload without OTA in config)."""
    setup_core(config={CONF_API: {}}, address="192.168.1.100")

    with pytest.raises(EsphomeError, match="no 'ota:' platform is configured"):
        choose_upload_log_host(
            default="OTA",
            check_default=None,
            purpose=Purpose.UPLOADING,
        )


def test_choose_upload_log_host_with_ota_device_with_api_config_logging() -> None:
    """Test OTA device when API is configured."""
    setup_core(config={CONF_API: {}}, address="192.168.1.100")

    result = choose_upload_log_host(
        default="OTA",
        check_default=None,
        purpose=Purpose.LOGGING,
    )
    assert result == ["192.168.1.100"]


def test_choose_upload_log_host_logging_web_server_only_ip() -> None:
    """A web_server-only device with a static IP resolves to that IP for logs."""
    setup_core(config={CONF_WEB_SERVER: {}}, address="192.168.1.100")

    result = choose_upload_log_host(
        default="OTA",
        check_default=None,
        purpose=Purpose.LOGGING,
    )
    assert result == ["192.168.1.100"]


def test_choose_upload_log_host_logging_web_server_only_mdns() -> None:
    """A web_server-only device with a .local name resolves to that hostname."""
    setup_core(config={CONF_WEB_SERVER: {}}, address="test.local")

    result = choose_upload_log_host(
        default="OTA",
        check_default=None,
        purpose=Purpose.LOGGING,
    )
    assert result == ["test.local"]


def test_choose_upload_log_host_logging_without_api_reports_missing_api() -> None:
    """A resolvable device with only ota: fails logs with a missing-api message."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}, address="192.168.1.100"
    )

    with pytest.raises(EsphomeError, match="no 'api:' component is configured"):
        choose_upload_log_host(
            default="OTA",
            check_default=None,
            purpose=Purpose.LOGGING,
        )


def test_choose_upload_log_host_logging_no_transport_reports_missing_api() -> None:
    """A resolvable device with neither api: nor MQTT logging fails clearly."""
    setup_core(address="192.168.1.100")

    with pytest.raises(EsphomeError, match="no 'api:' component is configured"):
        choose_upload_log_host(
            default="OTA",
            check_default=None,
            purpose=Purpose.LOGGING,
        )


def test_unresolved_default_error_unresolvable_keeps_dashboard_hint() -> None:
    """A .local host with mDNS disabled and no cache keeps the dashboard hint."""
    setup_core(
        config={CONF_API: {}, CONF_MDNS: {CONF_DISABLED: True}},
        address="esp32-a1s.local",
    )
    CORE.dashboard = True

    msg = _unresolved_default_error(Purpose.LOGGING, ["OTA"])
    assert "could not be resolved" in msg
    assert "set 'use_address'" in msg


def test_unresolved_default_error_logging_suggests_web_server() -> None:
    """The missing-api log message lists web_server among the remediations."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}, address="192.168.1.100"
    )

    msg = _unresolved_default_error(Purpose.LOGGING, ["OTA"])
    assert "no 'api:' component is configured" in msg
    assert "'web_server:'" in msg


def test_unresolved_default_error_upload_with_ota_is_generic() -> None:
    """With ota: present the upload error stays generic, not transport-specific."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}, address="192.168.1.100"
    )
    CORE.dashboard = False

    msg = _unresolved_default_error(Purpose.UPLOADING, ["OTA"])
    assert "could not be resolved" in msg
    assert "try --device <IP>" in msg


@pytest.mark.usefixtures("mock_has_mqtt_logging")
def test_choose_upload_log_host_with_ota_device_fallback_to_mqtt() -> None:
    """Test OTA device fallback to MQTT when no OTA/API config."""
    setup_core(config={"mqtt": {}})

    result = choose_upload_log_host(
        default="OTA",
        check_default=None,
        purpose=Purpose.LOGGING,
    )
    assert result == ["MQTT"]


@pytest.mark.usefixtures("mock_no_mqtt_logging")
def test_choose_upload_log_host_with_ota_device_no_fallback() -> None:
    """Test OTA device with no valid fallback options."""
    setup_core()

    with pytest.raises(
        EsphomeError, match="All specified devices .* could not be resolved"
    ):
        choose_upload_log_host(
            default="OTA",
            check_default=None,
            purpose=Purpose.UPLOADING,
        )


@pytest.mark.usefixtures("mock_choose_prompt")
def test_choose_upload_log_host_multiple_devices() -> None:
    """Test with multiple devices including special identifiers."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}, address="192.168.1.100"
    )

    mock_ports = [MockSerialPort("/dev/ttyUSB0", "USB Serial")]

    with patch("esphome.__main__.get_serial_ports", return_value=mock_ports):
        result = choose_upload_log_host(
            default=["192.168.1.50", "OTA", "SERIAL"],
            check_default=None,
            purpose=Purpose.UPLOADING,
        )
        assert result == ["192.168.1.50", "192.168.1.100", "/dev/ttyUSB0"]


def test_choose_upload_log_host_no_defaults_with_serial_ports(
    mock_choose_prompt: Mock,
) -> None:
    """Test interactive mode with serial ports available."""
    mock_ports = [
        MockSerialPort("/dev/ttyUSB0", "USB Serial"),
    ]

    setup_core()

    with patch("esphome.__main__.get_serial_ports", return_value=mock_ports):
        result = choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )
        assert result == ["/dev/ttyUSB0"]
        mock_choose_prompt.assert_called_once_with(
            [("/dev/ttyUSB0 (USB Serial)", "/dev/ttyUSB0")],
            purpose=Purpose.UPLOADING,
        )


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_no_defaults_with_ota() -> None:
    """Test interactive mode with OTA option."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}, address="192.168.1.100"
    )

    with patch(
        "esphome.__main__.choose_prompt", return_value="192.168.1.100"
    ) as mock_prompt:
        result = choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )
        assert result == ["192.168.1.100"]
        mock_prompt.assert_called_once_with(
            [("Over The Air (192.168.1.100)", "192.168.1.100")],
            purpose=Purpose.UPLOADING,
        )


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_no_defaults_with_api() -> None:
    """Test interactive mode with API option."""
    setup_core(config={CONF_API: {}}, address="192.168.1.100")

    with patch(
        "esphome.__main__.choose_prompt", return_value="192.168.1.100"
    ) as mock_prompt:
        result = choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.LOGGING,
        )
        assert result == ["192.168.1.100"]
        mock_prompt.assert_called_once_with(
            [("Over The Air (192.168.1.100)", "192.168.1.100")],
            purpose=Purpose.LOGGING,
        )


@pytest.mark.usefixtures("mock_no_serial_ports", "mock_has_mqtt_logging")
def test_choose_upload_log_host_no_defaults_with_mqtt() -> None:
    """Test interactive mode with MQTT option."""
    setup_core(config={CONF_MQTT: {CONF_BROKER: "mqtt.local"}})

    with patch("esphome.__main__.choose_prompt", return_value="MQTT") as mock_prompt:
        result = choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.LOGGING,
        )
        assert result == ["MQTT"]
        mock_prompt.assert_called_once_with(
            [("MQTT (mqtt.local)", "MQTT")],
            purpose=Purpose.LOGGING,
        )


@pytest.mark.usefixtures("mock_has_mqtt_logging")
def test_choose_upload_log_host_no_defaults_with_all_options(
    mock_choose_prompt: Mock,
) -> None:
    """Test interactive mode with all options available."""
    setup_core(
        config={
            CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}],
            CONF_API: {},
            CONF_MQTT: {CONF_BROKER: "mqtt.local"},
        },
        address="192.168.1.100",
    )

    mock_ports = [MockSerialPort("/dev/ttyUSB0", "USB Serial")]

    with patch("esphome.__main__.get_serial_ports", return_value=mock_ports):
        result = choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )
        assert result == ["/dev/ttyUSB0"]

        expected_options = [
            ("/dev/ttyUSB0 (USB Serial)", "/dev/ttyUSB0"),
            ("Over The Air (192.168.1.100)", "192.168.1.100"),
            ("Over The Air (MQTT IP lookup)", "MQTTIP"),
        ]
        mock_choose_prompt.assert_called_once_with(
            expected_options, purpose=Purpose.UPLOADING
        )


def test_choose_upload_log_host_no_defaults_with_all_options_logging(
    mock_choose_prompt: Mock,
) -> None:
    """Test interactive mode with all options available."""
    setup_core(
        config={
            CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}],
            CONF_API: {},
            CONF_MQTT: {CONF_BROKER: "mqtt.local"},
        },
        address="192.168.1.100",
    )

    mock_ports = [MockSerialPort("/dev/ttyUSB0", "USB Serial")]

    with patch("esphome.__main__.get_serial_ports", return_value=mock_ports):
        result = choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.LOGGING,
        )
        assert result == ["/dev/ttyUSB0"]

        expected_options = [
            ("/dev/ttyUSB0 (USB Serial)", "/dev/ttyUSB0"),
            ("MQTT (mqtt.local)", "MQTT"),
            ("Over The Air (192.168.1.100)", "192.168.1.100"),
            ("Over The Air (MQTT IP lookup)", "MQTTIP"),
        ]
        mock_choose_prompt.assert_called_once_with(
            expected_options, purpose=Purpose.LOGGING
        )


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_check_default_matches() -> None:
    """Test when check_default matches an available option."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}, address="192.168.1.100"
    )

    result = choose_upload_log_host(
        default=None,
        check_default="192.168.1.100",
        purpose=Purpose.UPLOADING,
    )
    assert result == ["192.168.1.100"]


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_check_default_no_match() -> None:
    """Test when check_default doesn't match any available option."""
    setup_core()

    with patch(
        "esphome.__main__.choose_prompt", return_value="fallback"
    ) as mock_prompt:
        result = choose_upload_log_host(
            default=None,
            check_default="192.168.1.100",
            purpose=Purpose.UPLOADING,
        )
        assert result == ["fallback"]
        mock_prompt.assert_called_once()


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_empty_defaults_list() -> None:
    """Test with an empty list as default."""
    setup_core()
    with patch("esphome.__main__.choose_prompt", return_value="chosen") as mock_prompt:
        result = choose_upload_log_host(
            default=[],
            check_default=None,
            purpose=Purpose.UPLOADING,
        )
        assert result == ["chosen"]
        mock_prompt.assert_called_once()


@pytest.mark.usefixtures("mock_no_serial_ports", "mock_no_mqtt_logging")
def test_choose_upload_log_host_all_devices_unresolved() -> None:
    """Test when all specified devices cannot be resolved."""
    setup_core()

    with pytest.raises(
        EsphomeError,
        match=r"All specified devices \['SERIAL', 'OTA'\] could not be resolved",
    ):
        choose_upload_log_host(
            default=["SERIAL", "OTA"],
            check_default=None,
            purpose=Purpose.UPLOADING,
        )


@pytest.mark.usefixtures("mock_no_serial_ports", "mock_no_mqtt_logging")
def test_choose_upload_log_host_mixed_resolved_unresolved() -> None:
    """Test with a mix of resolved and unresolved devices."""
    setup_core()

    result = choose_upload_log_host(
        default=["192.168.1.50", "SERIAL", "OTA"],
        check_default=None,
        purpose=Purpose.UPLOADING,
    )
    assert result == ["192.168.1.50"]


def test_choose_upload_log_host_ota_both_conditions() -> None:
    """Test OTA device when both OTA and API are configured and enabled."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}], CONF_API: {}},
        address="192.168.1.100",
    )

    result = choose_upload_log_host(
        default="OTA",
        check_default=None,
        purpose=Purpose.UPLOADING,
    )
    assert result == ["192.168.1.100"]


@pytest.mark.usefixtures("mock_serial_ports")
def test_choose_upload_log_host_ota_ip_all_options() -> None:
    """Test OTA device when both static IP, OTA, API and MQTT are configured and enabled but MDNS not."""
    setup_core(
        config={
            CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}],
            CONF_API: {},
            CONF_MQTT: {
                CONF_BROKER: "mqtt.local",
            },
            CONF_MDNS: {
                CONF_DISABLED: True,
            },
        },
        address="192.168.1.100",
    )

    result = choose_upload_log_host(
        default="OTA",
        check_default=None,
        purpose=Purpose.UPLOADING,
    )
    assert result == ["192.168.1.100", "MQTTIP"]


@pytest.mark.usefixtures("mock_serial_ports")
def test_choose_upload_log_host_ota_local_all_options() -> None:
    """Test OTA device when both static IP, OTA, API and MQTT are configured and enabled but MDNS not."""
    setup_core(
        config={
            CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}],
            CONF_API: {},
            CONF_MQTT: {
                CONF_BROKER: "mqtt.local",
            },
            CONF_MDNS: {
                CONF_DISABLED: True,
            },
        },
        address="test.local",
    )

    result = choose_upload_log_host(
        default="OTA",
        check_default=None,
        purpose=Purpose.UPLOADING,
    )
    assert result == ["MQTTIP"]


@pytest.mark.usefixtures("mock_serial_ports")
def test_choose_upload_log_host_ota_ip_all_options_logging() -> None:
    """Test OTA device when both static IP, OTA, API and MQTT are configured and enabled but MDNS not."""
    setup_core(
        config={
            CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}],
            CONF_API: {},
            CONF_MQTT: {
                CONF_BROKER: "mqtt.local",
            },
            CONF_MDNS: {
                CONF_DISABLED: True,
            },
        },
        address="192.168.1.100",
    )

    result = choose_upload_log_host(
        default="OTA",
        check_default=None,
        purpose=Purpose.LOGGING,
    )
    assert result == ["192.168.1.100", "MQTTIP", "MQTT"]


@pytest.mark.usefixtures("mock_serial_ports")
def test_choose_upload_log_host_ota_local_all_options_logging() -> None:
    """Test OTA device when both static IP, OTA, API and MQTT are configured and enabled but MDNS not."""
    setup_core(
        config={
            CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}],
            CONF_API: {},
            CONF_MQTT: {
                CONF_BROKER: "mqtt.local",
            },
            CONF_MDNS: {
                CONF_DISABLED: True,
            },
        },
        address="test.local",
    )

    result = choose_upload_log_host(
        default="OTA",
        check_default=None,
        purpose=Purpose.LOGGING,
    )
    assert result == ["MQTTIP", "MQTT"]


@pytest.mark.usefixtures("mock_no_mqtt_logging")
def test_choose_upload_log_host_no_address_with_ota_config() -> None:
    """Test OTA device when OTA is configured but no address is set."""
    setup_core(config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]})

    with pytest.raises(
        EsphomeError, match="All specified devices .* could not be resolved"
    ):
        choose_upload_log_host(
            default="OTA",
            check_default=None,
            purpose=Purpose.UPLOADING,
        )


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_no_defaults_with_rp2040_bootsel(
    mock_choose_prompt: Mock,
) -> None:
    """Test interactive mode shows RP2040 BOOTSEL option via picotool."""
    setup_core(platform=PLATFORM_RP2)

    with (
        patch(
            "esphome.__main__._find_picotool", return_value=Path("/usr/bin/picotool")
        ),
        patch("esphome.__main__.detect_rp2040_bootsel", return_value=BootselResult(1)),
    ):
        result = choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )
        assert result == ["/dev/ttyUSB0"]  # mock_choose_prompt default
        mock_choose_prompt.assert_called_once_with(
            [("RP2040 BOOTSEL (via picotool)", "BOOTSEL")],
            purpose=Purpose.UPLOADING,
        )


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_rp2040_no_device_shows_bootsel_help() -> None:
    """Test BOOTSEL instructions shown when no RP2040 device found."""
    setup_core(platform=PLATFORM_RP2)

    with (
        patch(
            "esphome.__main__._find_picotool", return_value=Path("/usr/bin/picotool")
        ),
        patch("esphome.__main__.detect_rp2040_bootsel", return_value=BootselResult(0)),
        pytest.raises(EsphomeError, match="BOOTSEL"),
    ):
        choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_rp2040_bootsel_tip_with_ota(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test BOOTSEL tip shown when only OTA options exist for RP2040."""
    setup_core(
        platform=PLATFORM_RP2,
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]},
        address="192.168.1.100",
    )

    with (
        patch(
            "esphome.__main__._find_picotool", return_value=Path("/usr/bin/picotool")
        ),
        patch("esphome.__main__.detect_rp2040_bootsel", return_value=BootselResult(0)),
        patch(
            "esphome.__main__.choose_prompt",
            return_value="192.168.1.100",
        ),
        caplog.at_level(logging.INFO, logger="esphome.__main__"),
    ):
        choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )
        assert "BOOTSEL" in caplog.text


def test_choose_upload_log_host_rp2040_bootsel_tip_with_serial_ports(
    caplog: pytest.LogCaptureFixture,
    mock_choose_prompt: Mock,
) -> None:
    """Test BOOTSEL tip shown when serial ports exist but no BOOTSEL device."""
    setup_core(platform=PLATFORM_RP2)

    mock_ports = [MockSerialPort("/dev/ttyACM0", "RP2040 Serial")]
    with (
        patch("esphome.__main__.get_serial_ports", return_value=mock_ports),
        patch(
            "esphome.__main__._find_picotool",
            return_value=Path("/usr/bin/picotool"),
        ),
        patch("esphome.__main__.detect_rp2040_bootsel", return_value=BootselResult(0)),
        caplog.at_level(logging.INFO, logger="esphome.__main__"),
    ):
        choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )
        assert "BOOTSEL" in caplog.text


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_rp2040_permission_error_no_options(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test permission warning shown when BOOTSEL device found but not accessible."""
    setup_core(platform=PLATFORM_RP2)

    with (
        patch(
            "esphome.__main__._find_picotool", return_value=Path("/usr/bin/picotool")
        ),
        patch(
            "esphome.__main__.detect_rp2040_bootsel",
            return_value=BootselResult(0, permission_error=True),
        ),
        patch("esphome.__main__.sys.platform", "linux"),
        pytest.raises(EsphomeError, match="BOOTSEL"),
        caplog.at_level(logging.WARNING, logger="esphome.__main__"),
    ):
        choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )

    assert "USB permissions" in caplog.text
    assert "udev" in caplog.text


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_rp2040_permission_error_with_ota(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test permission warning shown with OTA fallback available."""
    setup_core(
        platform=PLATFORM_RP2,
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]},
        address="192.168.1.100",
    )

    with (
        patch(
            "esphome.__main__._find_picotool", return_value=Path("/usr/bin/picotool")
        ),
        patch(
            "esphome.__main__.detect_rp2040_bootsel",
            return_value=BootselResult(0, permission_error=True),
        ),
        patch(
            "esphome.__main__.choose_prompt",
            return_value="192.168.1.100",
        ),
        caplog.at_level(logging.WARNING, logger="esphome.__main__"),
    ):
        choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )

    assert "USB permissions" in caplog.text


def test_choose_upload_log_host_no_bootsel_for_non_rp2040(
    mock_no_serial_ports: Mock,
) -> None:
    """Test that BOOTSEL detection is not run for non-RP2040 platforms."""
    setup_core(
        platform=PLATFORM_ESP32,
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]},
        address="192.168.1.100",
    )

    with (
        patch("esphome.__main__._find_picotool") as mock_find_picotool,
        patch(
            "esphome.__main__.choose_prompt",
            return_value="192.168.1.100",
        ),
    ):
        choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )
        mock_find_picotool.assert_not_called()


def test_choose_upload_log_host_rp2040_serial_and_bootsel(
    mock_choose_prompt: Mock,
) -> None:
    """Test both serial ports and BOOTSEL option shown for RP2040."""
    setup_core(platform=PLATFORM_RP2)

    mock_ports = [MockSerialPort("/dev/ttyACM0", "RP2040 Serial")]
    with (
        patch("esphome.__main__.get_serial_ports", return_value=mock_ports),
        patch(
            "esphome.__main__._find_picotool", return_value=Path("/usr/bin/picotool")
        ),
        patch("esphome.__main__.detect_rp2040_bootsel", return_value=BootselResult(1)),
    ):
        choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )
        mock_choose_prompt.assert_called_once_with(
            [
                ("/dev/ttyACM0 (RP2040 Serial)", "/dev/ttyACM0"),
                ("RP2040 BOOTSEL (via picotool)", "BOOTSEL"),
            ],
            purpose=Purpose.UPLOADING,
        )


@dataclass
class MockArgs:
    """Mock args for testing."""

    file: str | None = None
    upload_speed: int = 460800
    username: str | None = None
    password: str | None = None
    client_id: str | None = None
    topic: str | None = None
    configuration: str | None = None
    name: str | None = None
    dashboard: bool = False
    reset: bool = False
    list_only: bool = False
    output: str | None = None
    ota_platform: str | None = None
    partition_table: bool = False
    bootloader: bool = False
    states: bool | None = None
    device: list[str] | None = None
    prompt_ota_key: bool = False
    ota_key: str | None = None
    env_ota_key: str | None = None
    delta_from: str | None = None


# The keyword half of every run_ota call; a test overrides the one it is about
RUN_OTA_DEFAULT_KWARGS = {
    "plaintext_fallback": False,
    "allow_plaintext_upload": False,
    "old_noise_psk": None,
}


def test_upload_program_serial_esp32(
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
    mock_check_permissions: Mock,
) -> None:
    """Test upload_program with serial port for ESP32."""
    setup_core(platform=PLATFORM_ESP32)
    mock_get_port_type.return_value = "SERIAL"
    mock_upload_using_esptool.return_value = 0

    config = {}
    args = MockArgs()
    devices = ["/dev/ttyUSB0"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "/dev/ttyUSB0"
    mock_check_permissions.assert_called_once_with("/dev/ttyUSB0")
    mock_upload_using_esptool.assert_called_once()


def test_upload_program_serial_esp8266_with_file(
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
    mock_check_permissions: Mock,
) -> None:
    """Test upload_program with serial port for ESP8266 with custom file."""
    setup_core(platform=PLATFORM_ESP8266)
    mock_get_port_type.return_value = "SERIAL"
    mock_upload_using_esptool.return_value = 0

    config = {}
    args = MockArgs(file="firmware.bin")
    devices = ["/dev/ttyUSB0"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "/dev/ttyUSB0"
    mock_check_permissions.assert_called_once_with("/dev/ttyUSB0")
    mock_upload_using_esptool.assert_called_once_with(
        config, "/dev/ttyUSB0", "firmware.bin", 460800
    )


def test_upload_using_esptool_path_conversion(
    tmp_path: Path,
    mock_run_external_command_main: Mock,
    mock_get_idedata: Mock,
) -> None:
    """Test upload_using_esptool properly converts Path objects to strings for esptool.

    This test ensures that img.path (Path object) is converted to string before
    passing to esptool, preventing AttributeError.
    """
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")

    # Set up ESP32-specific data required by get_esp32_variant()
    CORE.data[KEY_ESP32] = {KEY_VARIANT: VARIANT_ESP32}

    # Create mock IDEData with Path objects
    mock_idedata = MagicMock(spec=toolchain.IDEData)
    mock_idedata.firmware_bin_path = tmp_path / "firmware.bin"
    mock_idedata.extra_flash_images = [
        FlashImage(path=tmp_path / "bootloader.bin", offset="0x1000"),
        FlashImage(path=tmp_path / "partitions.bin", offset="0x8000"),
    ]

    mock_get_idedata.return_value = mock_idedata

    # Create the actual firmware files so they exist
    (tmp_path / "firmware.bin").touch()
    (tmp_path / "bootloader.bin").touch()
    (tmp_path / "partitions.bin").touch()

    config = {CONF_ESPHOME: {"platformio_options": {}}}

    # Call upload_using_esptool without custom file argument
    result = upload_using_esptool(config, "/dev/ttyUSB0", None, None)

    assert result == 0

    # Verify that run_external_command was called
    assert mock_run_external_command_main.call_count == 1

    # Get the actual call arguments
    call_args = mock_run_external_command_main.call_args[0]

    # The first argument should be esptool.main function,
    # followed by the command arguments
    assert len(call_args) > 1

    # Find the indices of the flash image arguments
    # They should come after "write-flash" and "-z"
    cmd_list = list(call_args[1:])  # Skip the esptool.main function

    # Verify all paths are strings, not Path objects
    # The firmware and flash images should be at specific positions
    write_flash_idx = cmd_list.index("write-flash")

    # After write-flash we have: -z, --flash-size, detect, then offset/path pairs
    # Check firmware at offset 0x10000 (ESP32)
    firmware_offset_idx = write_flash_idx + 4
    assert cmd_list[firmware_offset_idx] == "0x10000"
    firmware_path = cmd_list[firmware_offset_idx + 1]
    assert isinstance(firmware_path, str)
    assert firmware_path.endswith("firmware.bin")

    # Check bootloader
    bootloader_offset_idx = firmware_offset_idx + 2
    assert cmd_list[bootloader_offset_idx] == "0x1000"
    bootloader_path = cmd_list[bootloader_offset_idx + 1]
    assert isinstance(bootloader_path, str)
    assert bootloader_path.endswith("bootloader.bin")

    # Check partitions
    partitions_offset_idx = bootloader_offset_idx + 2
    assert cmd_list[partitions_offset_idx] == "0x8000"
    partitions_path = cmd_list[partitions_offset_idx + 1]
    assert isinstance(partitions_path, str)
    assert partitions_path.endswith("partitions.bin")

    # The chip argument must track get_esp32_variant: upload_using_esptool
    # reads CORE.data directly to avoid the esp32 package import, and the
    # two resolutions must not drift.
    chip = cmd_list[cmd_list.index("--chip") + 1]
    assert chip == get_esp32_variant().lower()


def test_upload_using_esptool_skips_missing_extra_flash_images(
    tmp_path: Path,
    mock_run_external_command_main: Mock,
    mock_get_idedata: Mock,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A non-existent path in extra_flash_images must be filtered out with a
    warning, and must not appear in the esptool command line. Only the valid
    images are flashed. Regression test for
    https://github.com/esphome/esphome/issues/15634.
    """
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")
    CORE.data[KEY_ESP32] = {KEY_VARIANT: VARIANT_ESP32}

    missing_path = tmp_path / "variants" / "tasmota" / "tinyuf2.bin"

    mock_idedata = MagicMock(spec=toolchain.IDEData)
    mock_idedata.firmware_bin_path = tmp_path / "firmware.bin"
    mock_idedata.extra_flash_images = [
        FlashImage(path=tmp_path / "bootloader.bin", offset="0x1000"),
        FlashImage(path=missing_path, offset="0x2d0000"),
    ]
    mock_get_idedata.return_value = mock_idedata

    (tmp_path / "firmware.bin").touch()
    (tmp_path / "bootloader.bin").touch()
    # Intentionally do NOT create missing_path

    config = {CONF_ESPHOME: {"platformio_options": {}}}

    with caplog.at_level(logging.WARNING, logger="esphome.__main__"):
        result = upload_using_esptool(config, "/dev/ttyUSB0", None, None)

    assert result == 0
    assert "Skipping missing flash image" in caplog.text
    assert str(missing_path) in caplog.text

    cmd_list = list(mock_run_external_command_main.call_args[0][1:])
    assert str(missing_path) not in cmd_list
    assert "0x2d0000" not in cmd_list


def test_upload_using_esptool_with_file_path(
    tmp_path: Path,
    mock_run_external_command_main: Mock,
) -> None:
    """Test upload_using_esptool with a custom file that's a Path object."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test")

    # Create a test firmware file
    firmware_file = tmp_path / "custom_firmware.bin"
    firmware_file.touch()

    config = {CONF_ESPHOME: {"platformio_options": {}}}

    # Call with a Path object as the file argument (though usually it's a string)
    result = upload_using_esptool(config, "/dev/ttyUSB0", str(firmware_file), None)

    assert result == 0

    # Verify that run_external_command was called
    mock_run_external_command_main.assert_called_once()

    # Get the actual call arguments
    call_args = mock_run_external_command_main.call_args[0]
    cmd_list = list(call_args[1:])  # Skip the esptool.main function

    # Find the firmware path in the command
    write_flash_idx = cmd_list.index("write-flash")

    # For custom file, it should be at offset 0x0
    firmware_offset_idx = write_flash_idx + 4
    assert cmd_list[firmware_offset_idx] == "0x0"
    firmware_path = cmd_list[firmware_offset_idx + 1]

    # Verify it's a string, not a Path object
    assert isinstance(firmware_path, str)
    assert firmware_path.endswith("custom_firmware.bin")


@pytest.mark.parametrize(
    "platform,device",
    [
        (PLATFORM_RP2, "/dev/ttyACM0"),
        (PLATFORM_BK72XX, "/dev/ttyUSB0"),  # LibreTiny platform
    ],
)
def test_upload_program_serial_platformio_platforms(
    mock_upload_using_platformio: Mock,
    mock_get_port_type: Mock,
    mock_check_permissions: Mock,
    platform: str,
    device: str,
) -> None:
    """Test upload_program with serial port for platformio platforms (RP2040/LibreTiny)."""
    setup_core(platform=platform)
    mock_get_port_type.return_value = "SERIAL"
    mock_upload_using_platformio.return_value = 0

    config = {}
    args = MockArgs()
    devices = [device]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == device
    mock_check_permissions.assert_called_once_with(device)
    mock_upload_using_platformio.assert_called_once_with(config, device)


@patch("esphome.__main__.importlib.import_module")
def test_upload_program_serial_unknown_platform(
    mock_import: Mock,
    mock_get_port_type: Mock,
    mock_check_permissions: Mock,
) -> None:
    """Serial upload on an unsupported platform falls through to exit_code 1."""
    setup_core(platform="custom_platform")
    # Module has no upload_program handler, so the SERIAL branch is reached.
    mock_import.return_value = MagicMock(spec=[])
    mock_get_port_type.return_value = "SERIAL"

    config = {}
    args = MockArgs()
    devices = ["/dev/ttyUSB0"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 1
    assert host is None
    mock_check_permissions.assert_called_once_with("/dev/ttyUSB0")


def test_upload_using_platformio_creates_signed_bin_for_rp2040(
    tmp_path: Path,
) -> None:
    """Test that upload_using_platformio creates firmware.bin.signed for RP2040."""
    setup_core(platform=PLATFORM_RP2)

    build_dir = tmp_path / "build"
    build_dir.mkdir()
    firmware_bin = build_dir / "firmware.bin"
    firmware_bin.write_bytes(b"test firmware content")
    firmware_elf = build_dir / "firmware.elf"
    firmware_elf.write_bytes(b"elf")

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(firmware_elf)

    with (
        patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata),
        patch("esphome.platformio.toolchain.run_platformio_cli_run", return_value=0),
    ):
        result = upload_using_platformio({}, "/dev/ttyACM0")

    assert result == 0
    signed_bin = build_dir / "firmware.bin.signed"
    assert signed_bin.is_file()
    assert signed_bin.read_bytes() == b"test firmware content"


def test_upload_using_platformio_skips_signed_bin_for_non_rp2040(
    tmp_path: Path,
) -> None:
    """Test that upload_using_platformio doesn't create signed bin for non-RP2040."""
    setup_core(platform=PLATFORM_ESP32)

    with patch("esphome.platformio.toolchain.run_platformio_cli_run", return_value=0):
        result = upload_using_platformio({}, "/dev/ttyUSB0")

    assert result == 0


def test_upload_using_platformio_skips_signed_bin_when_already_present(
    tmp_path: Path,
) -> None:
    """The signed-bin copy is idempotent: if ``firmware.bin.signed`` already
    exists on the RP2 build path, the upload step must not overwrite it
    (and must not fail when the unsigned ``firmware.bin`` is absent)."""
    setup_core(platform=PLATFORM_RP2)

    build_dir = tmp_path / "build"
    build_dir.mkdir()
    # Pre-existing signed bin with distinct content — must be preserved.
    signed_bin = build_dir / "firmware.bin.signed"
    signed_bin.write_bytes(b"already signed")
    # No unsigned firmware.bin on disk — the `is_file()` guard must hold.
    firmware_elf = build_dir / "firmware.elf"
    firmware_elf.write_bytes(b"elf")

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(firmware_elf)

    with (
        patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata),
        patch("esphome.platformio.toolchain.run_platformio_cli_run", return_value=0),
    ):
        result = upload_using_platformio({}, "/dev/ttyACM0")

    assert result == 0
    # Pre-existing signed bin is untouched.
    assert signed_bin.read_bytes() == b"already signed"


def test_upload_using_platformio_handles_port_none(tmp_path: Path) -> None:
    """The upload step must work without a serial port (PlatformIO picks the
    target itself); the ``--upload-port`` flag is only appended when a port
    is provided."""
    setup_core(platform=PLATFORM_ESP32)

    with patch(
        "esphome.platformio.toolchain.run_platformio_cli_run", return_value=0
    ) as mock_run:
        result = upload_using_platformio({}, None)

    assert result == 0
    args = mock_run.call_args.args
    assert "--upload-port" not in args


def test_upload_program_serial_upload_failed(
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
    mock_check_permissions: Mock,
) -> None:
    """Test upload_program when serial upload fails."""
    setup_core(platform=PLATFORM_ESP32)
    mock_get_port_type.return_value = "SERIAL"
    mock_upload_using_esptool.return_value = 1  # Failed

    config = {}
    args = MockArgs()
    devices = ["/dev/ttyUSB0"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 1
    assert host is None
    mock_check_permissions.assert_called_once_with("/dev/ttyUSB0")
    mock_upload_using_esptool.assert_called_once()


def test_upload_program_bootsel(
    mock_upload_using_picotool: Mock,
    mock_get_port_type: Mock,
) -> None:
    """Test upload_program with BOOTSEL for RP2040."""
    setup_core(platform=PLATFORM_RP2)
    mock_get_port_type.return_value = "BOOTSEL"
    mock_upload_using_picotool.return_value = 0

    config = {}
    args = MockArgs()
    devices = ["BOOTSEL"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    # BOOTSEL device can't be used for logging, so host should be None
    assert host is None
    mock_upload_using_picotool.assert_called_once_with(config)


def test_upload_program_bootsel_failed(
    mock_upload_using_picotool: Mock,
    mock_get_port_type: Mock,
) -> None:
    """Test upload_program when BOOTSEL upload fails."""
    setup_core(platform=PLATFORM_RP2)
    mock_get_port_type.return_value = "BOOTSEL"
    mock_upload_using_picotool.return_value = 1

    config = {}
    args = MockArgs()
    devices = ["BOOTSEL"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 1
    assert host is None
    mock_upload_using_picotool.assert_called_once_with(config)


def test_upload_using_picotool_success(tmp_path: Path) -> None:
    """Test upload_using_picotool succeeds."""
    setup_core(platform=PLATFORM_RP2, tmp_path=tmp_path)

    build_dir = tmp_path / "build"
    build_dir.mkdir()
    firmware_elf = build_dir / "firmware.elf"
    firmware_elf.write_bytes(b"\x00" * 1024)

    # Create picotool binary
    packages_dir = tmp_path / "packages"
    toolchain_bin = packages_dir / "toolchain-rp2040-earlephilhower" / "bin"
    toolchain_bin.mkdir(parents=True)
    picotool_dir = packages_dir / "tool-picotool-rp2040-earlephilhower"
    picotool_dir.mkdir(parents=True)
    binary_name = "picotool.exe" if sys.platform == "win32" else "picotool"
    picotool = picotool_dir / binary_name
    picotool.touch()

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(firmware_elf)
    mock_idedata.cc_path = str(toolchain_bin / "arm-none-eabi-gcc")

    mock_result = MagicMock()
    mock_result.returncode = 0
    mock_result.stderr = b""

    config = {}
    with (
        patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata),
        patch("subprocess.run", return_value=mock_result),
    ):
        exit_code = upload_using_picotool(config)

    assert exit_code == 0


def test_upload_using_picotool_no_elf(tmp_path: Path) -> None:
    """Test upload_using_picotool when ELF file is missing."""
    setup_core(platform=PLATFORM_RP2, tmp_path=tmp_path)

    build_dir = tmp_path / "build"
    build_dir.mkdir()

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(build_dir / "firmware.elf")
    mock_idedata.cc_path = "/fake/path/gcc"

    config = {}
    with patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata):
        exit_code = upload_using_picotool(config)

    assert exit_code == 1


def test_upload_using_picotool_not_found(tmp_path: Path) -> None:
    """Test upload_using_picotool when picotool binary not found."""
    setup_core(platform=PLATFORM_RP2, tmp_path=tmp_path)

    build_dir = tmp_path / "build"
    build_dir.mkdir()
    firmware_elf = build_dir / "firmware.elf"
    firmware_elf.write_bytes(b"\x00" * 512)

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(firmware_elf)
    mock_idedata.cc_path = "/fake/path/gcc"

    config = {}
    with patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata):
        exit_code = upload_using_picotool(config)

    assert exit_code == 1


def test_upload_using_picotool_permission_error(tmp_path: Path) -> None:
    """Test upload_using_picotool shows helpful message on permission error."""
    setup_core(platform=PLATFORM_RP2, tmp_path=tmp_path)

    build_dir = tmp_path / "build"
    build_dir.mkdir()
    firmware_elf = build_dir / "firmware.elf"
    firmware_elf.write_bytes(b"\x00" * 512)

    packages_dir = tmp_path / "packages"
    toolchain_bin = packages_dir / "toolchain-rp2040-earlephilhower" / "bin"
    toolchain_bin.mkdir(parents=True)
    picotool_dir = packages_dir / "tool-picotool-rp2040-earlephilhower"
    picotool_dir.mkdir(parents=True)
    binary_name = "picotool.exe" if sys.platform == "win32" else "picotool"
    picotool = picotool_dir / binary_name
    picotool.touch()

    mock_idedata = MagicMock()
    mock_idedata.firmware_elf_path = str(firmware_elf)
    mock_idedata.cc_path = str(toolchain_bin / "arm-none-eabi-gcc")

    mock_result = MagicMock()
    mock_result.returncode = 1
    mock_result.stderr = b"LIBUSB_ERROR_ACCESS"

    config = {}
    with (
        patch("esphome.platformio.toolchain.get_idedata", return_value=mock_idedata),
        patch("subprocess.run", return_value=mock_result),
    ):
        exit_code = upload_using_picotool(config)

    assert exit_code == 1


def test_upload_program_ota_success(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program with OTA."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "secret",
            }
        ]
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        "secret",
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


@pytest.mark.parametrize(
    ("config", "uploader", "image_arg"),
    [
        pytest.param(
            {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 8892}]},
            "mock_run_ota",
            3,
            id="native",
        ),
        pytest.param(
            {
                CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}],
                CONF_WEB_SERVER: {CONF_PORT: 80},
            },
            "mock_run_web_server_ota",
            4,
            id="web_server",
        ),
    ],
)
def test_upload_program_ota_sends_the_platform_ota_image(
    config: ConfigType,
    uploader: str,
    image_arg: int,
    mock_get_port_type: Mock,
    tmp_path: Path,
    request: pytest.FixtureRequest,
) -> None:
    """An app update sends the file the platform's ota_image hook picks."""
    setup_core(platform=PLATFORM_BK72XX, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_upload = request.getfixturevalue(uploader)
    mock_upload.return_value = (0, "192.168.1.100")
    image = tmp_path / "firmware.ota.uf2"

    with patch(
        "esphome.components.bk72xx.ota_image", return_value=image
    ) as mock_ota_image:
        exit_code, _ = upload_program(config, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    mock_ota_image.assert_called_once_with(CORE.firmware_bin)
    assert mock_upload.call_args.args[image_arg] == image


def test_upload_program_ota_file_goes_through_the_ota_image_hook(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """--file is the firmware the platform's ota_image hook starts from."""
    setup_core(platform=PLATFORM_BK72XX, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")
    other = tmp_path / "other.uf2"
    image = tmp_path / "firmware.ota.uf2"

    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 8892}]}
    with patch(
        "esphome.components.bk72xx.ota_image", return_value=image
    ) as mock_ota_image:
        upload_program(config, MockArgs(file=str(other)), ["192.168.1.100"])

    mock_ota_image.assert_called_once_with(other)
    assert mock_run_ota.call_args.args[3] == image


def test_upload_program_ota_partition_table_skips_the_ota_image_hook(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Only app updates go through the ota_image hook."""
    setup_core(platform=PLATFORM_BK72XX, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")
    partition_file = tmp_path / "partitions.bin"
    partition_file.write_bytes(_make_partition_table_bytes())

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 8892,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(partition_file), partition_table=True)
    with patch("esphome.components.bk72xx.ota_image") as mock_ota_image:
        upload_program(config, args, ["192.168.1.100"])

    mock_ota_image.assert_not_called()
    assert mock_run_ota.call_args.args[3] == partition_file


def test_upload_program_ota_without_a_hook_sends_the_firmware(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """A platform without an ota_image hook sends its build output."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}]}
    upload_program(config, MockArgs(), ["192.168.1.100"])

    assert mock_run_ota.call_args.args[3].name == "firmware.bin"


@pytest.mark.parametrize(
    "old_key",
    [None, "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA="],
    ids=["key", "old_key"],
)
def test_upload_program_ota_encryption_key(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    old_key: str | None,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The resolved encryption key, and the previous one when set, are passed
    through to run_ota."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    encryption = {CONF_KEY: key}
    if old_key is not None:
        encryption["old_key"] = old_key
    config = {
        CONF_OTA: [
            {CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232, CONF_ENCRYPTION: encryption}
        ]
    }
    with caplog.at_level(logging.WARNING):
        exit_code, host = upload_program(config, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    assert host == "192.168.1.100"
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        key,
        **RUN_OTA_DEFAULT_KWARGS | {"old_noise_psk": old_key},
    )
    # The notice belongs to run, whose image was just built from this config
    assert not any("remove 'old_key'" in r.message for r in caplog.records)


def test_upload_program_bare_encryption_block_never_falls_back(
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """A bare `ota: encryption:` (the api key inherited by final validate, no
    option) fails closed against a device that does not offer encryption."""
    from esphome.components.esphome.ota import ota_esphome_final_validate
    import esphome.final_validate as fv

    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    config = {
        CONF_API: {CONF_ENCRYPTION: {CONF_KEY: key}},
        CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232, CONF_ENCRYPTION: {}}],
    }
    token = fv.full_config.set(config)
    try:
        ota_esphome_final_validate({})
        config = fv.full_config.get()
    finally:
        fv.full_config.reset(token)
    assert config[CONF_OTA][0][CONF_ENCRYPTION] == {CONF_KEY: key}

    with patch("esphome.espota2.run_ota", return_value=(0, "192.168.1.100")) as run_ota:
        upload_program(config, MockArgs(), ["192.168.1.100"])
    assert run_ota.call_args.args[5] == key
    assert run_ota.call_args.kwargs == RUN_OTA_DEFAULT_KWARGS


def test_upload_program_ota_allow_plaintext_upload(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """The uploader side opt in reaches run_ota without the removed fallback."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "pw",
                CONF_ENCRYPTION: {CONF_KEY: key, "allow_plaintext_upload": True},
            }
        ]
    }
    exit_code, _ = upload_program(config, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    assert mock_run_ota.call_args.args[2] == "pw"
    assert mock_run_ota.call_args.args[5] == key
    assert mock_run_ota.call_args.kwargs == RUN_OTA_DEFAULT_KWARGS | {
        "allow_plaintext_upload": True
    }


@pytest.mark.parametrize(
    "ota_conf",
    [
        {
            CONF_ENCRYPTION: {
                CONF_KEY: "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=",
                "old_key": "AgMEBQYHCAkKCwwNDg8QERITFBUWFxgZGhscHR4fICE=",
                "allow_plaintext_upload": True,
            }
        },
        {},
    ],
    ids=["with_encryption_block", "without_encryption_block"],
)
def test_upload_program_ota_prompted_key_is_presented(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    ota_conf: dict[str, Any],
) -> None:
    """A prompted key replaces whatever the config holds for this upload and
    never downgrades, whatever the config allows."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    old_key = "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA="
    config = {
        CONF_API: {
            CONF_ENCRYPTION: {CONF_KEY: "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="}
        },
        CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232, **ota_conf}],
    }
    exit_code, _ = upload_program(config, MockArgs(ota_key=old_key), ["192.168.1.100"])

    assert exit_code == 0
    assert mock_run_ota.call_args.args[5] == old_key
    assert mock_run_ota.call_args.kwargs == RUN_OTA_DEFAULT_KWARGS


def test_upload_program_serial_ignores_prompted_key(
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A serial upload has no handshake to present the key to."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = PortType.SERIAL
    mock_upload_using_esptool.return_value = 0

    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}]}
    with (
        patch("esphome.__main__.check_permissions"),
        caplog.at_level(logging.WARNING),
    ):
        exit_code, _ = upload_program(config, MockArgs(ota_key="key"), ["/dev/ttyUSB0"])

    assert exit_code == 0
    assert any("ignored for /dev/ttyUSB0" in r.message for r in caplog.records)


def test_command_run_prompts_for_ota_key_before_compile() -> None:
    """The prompt comes first so it is not buried in minutes of build output."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}, platform=PLATFORM_ESP32
    )
    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    args = MockArgs(prompt_ota_key=True)
    calls: list[str] = []

    def read(prompt: str) -> str:
        calls.append("prompt")
        return key

    def compile_program(*_: Any) -> int:
        calls.append("compile")
        assert args.ota_key == key
        return 1  # stop before the upload

    with (
        patch("esphome.__main__.read_secret_line", side_effect=read),
        patch("esphome.__main__.write_cpp", return_value=0),
        patch("esphome.__main__.compile_program", side_effect=compile_program),
    ):
        assert command_run(args, CORE.config) == 1
    assert calls == ["prompt", "compile"]


@pytest.mark.parametrize(
    "old_key", [None, "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA="]
)
def test_command_run_says_when_old_key_can_go(
    caplog: pytest.LogCaptureFixture, old_key: str | None
) -> None:
    """Only run has just built the image from this config, so only run can
    say the device will run `key` alone once it boots."""
    encryption = {CONF_KEY: "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="}
    if old_key is not None:
        encryption["old_key"] = old_key
    setup_core(
        config={
            CONF_OTA: [
                {
                    CONF_PLATFORM: CONF_ESPHOME,
                    CONF_PORT: 3232,
                    CONF_ENCRYPTION: encryption,
                }
            ]
        },
        platform=PLATFORM_ESP32,
    )
    args = MockArgs()
    args.device = ["dev.local"]
    args.no_logs = True
    with (
        patch("esphome.__main__.write_cpp", return_value=0),
        patch("esphome.__main__.compile_program", return_value=0),
        patch("esphome.__main__.choose_upload_log_host", return_value=["dev.local"]),
        patch("esphome.__main__.get_serial_ports", return_value=[]),
        patch("esphome.__main__.upload_program", return_value=(0, "dev.local")),
        caplog.at_level(logging.WARNING),
    ):
        assert command_run(args, CORE.config) == 0
    assert any("remove 'old_key'" in r.message for r in caplog.records) is (
        old_key is not None
    )


def test_upload_program_platform_hook_ignores_prompted_key(
    mock_get_port_type: Mock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A platform's own network upload path (nrf52 mcumgr) has no key
    handshake; the key is dropped with a warning, never silently."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}]}
    with (
        patch(
            "esphome.__main__.platform_hooks.get_platform_hook",
            return_value=lambda *_: True,
        ),
        caplog.at_level(logging.WARNING),
    ):
        exit_code, host = upload_program(config, MockArgs(ota_key="key"), ["dev.local"])

    assert (exit_code, host) == (0, "dev.local")
    assert any("ignored for dev.local" in r.message for r in caplog.records)


def test_command_upload_reads_the_ota_key_first() -> None:
    """The upload command takes the key before choosing a device, like run."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}, platform=PLATFORM_ESP32
    )
    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    args = MockArgs(prompt_ota_key=True)
    args.device = None
    with (
        patch("esphome.__main__.read_secret_line", return_value=key),
        patch("esphome.__main__.choose_upload_log_host", return_value=["dev.local"]),
        patch(
            "esphome.__main__.upload_program", return_value=(0, "dev.local")
        ) as upload,
    ):
        assert command_upload(args, CORE.config) == 0
    assert args.ota_key == key
    upload.assert_called_once()


def test_read_ota_key_stores_prompted_key() -> None:
    """The key lands on args and never in argv."""
    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    args = MockArgs(prompt_ota_key=True)
    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}
    with patch("esphome.__main__.read_secret_line", return_value=key) as read:
        _read_ota_key(args, config)
    read.assert_called_once_with("OTA encryption key: ")
    assert args.ota_key == key


def test_read_ota_key_not_requested() -> None:
    args = MockArgs()
    with patch("esphome.__main__.read_secret_line") as read:
        _read_ota_key(args, {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]})
    read.assert_not_called()
    assert args.ota_key is None


def test_read_ota_key_from_environment() -> None:
    """A calling program hands the key over in the environment."""
    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    args = MockArgs(env_ota_key=key)
    with patch("esphome.__main__.read_secret_line") as read:
        _read_ota_key(args, {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]})
    read.assert_not_called()
    assert args.ota_key == key


def test_read_ota_key_empty_environment_value_is_an_error() -> None:
    """An exported empty value is a failed lookup upstream, not "unset"."""
    args = MockArgs(env_ota_key="")
    with pytest.raises(EsphomeError, match="Invalid OTA encryption key"):
        _read_ota_key(args, {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]})


def test_read_ota_key_prompt_wins_over_environment() -> None:
    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    args = MockArgs(
        prompt_ota_key=True, env_ota_key="AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA="
    )
    with patch("esphome.__main__.read_secret_line", return_value=key):
        _read_ota_key(args, {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]})
    assert args.ota_key == key


def test_read_ota_key_without_ota_block_is_left_to_the_upload() -> None:
    """A serial flash config has no OTA; the key is ignored with a warning
    at upload time instead of refusing here."""
    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    args = MockArgs(prompt_ota_key=True)
    with patch("esphome.__main__.read_secret_line", return_value=key):
        _read_ota_key(args, {})
    assert args.ota_key == key


@pytest.mark.parametrize(
    "argv",
    [
        ["esphome", "run", "--prompt-ota-key", "a.yaml", "b.yaml"],
        ["esphome", "upload", "a.yaml", "b.yaml"],
    ],
    ids=["prompt", "environment"],
)
def test_run_esphome_refuses_one_key_for_several_configs(
    monkeypatch: pytest.MonkeyPatch, argv: list[str]
) -> None:
    """Several configs run in child processes that never see the key."""
    from esphome.__main__ import run_esphome

    if "--prompt-ota-key" not in argv:
        monkeypatch.setenv("ESPHOME_OTA_KEY", "x")
    with pytest.raises(EsphomeError, match="take one configuration; 2 were given"):
        run_esphome(argv)


def test_run_esphome_only_warns_for_a_command_with_one_string_config(
    monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture
) -> None:
    """The wizard takes one config as a string; only upload and run count."""
    from esphome.__main__ import run_esphome

    monkeypatch.setenv("ESPHOME_OTA_KEY", "x")
    wizard = Mock(return_value=0)
    with (
        patch.dict("esphome.__main__.PRE_CONFIG_ACTIONS", {"wizard": wizard}),
        caplog.at_level(logging.WARNING),
    ):
        assert run_esphome(["esphome", "wizard", "living-room.yaml"]) == 0
    assert any("does not use it" in r.message for r in caplog.records)


def test_run_esphome_scrubs_the_key_from_the_environment(
    monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture
) -> None:
    """Every command takes the key out before any tool it runs could see it."""
    from esphome.__main__ import run_esphome

    monkeypatch.setenv("ESPHOME_OTA_KEY", "x")
    version = Mock(return_value=0)
    with (
        patch.dict("esphome.__main__.PRE_CONFIG_ACTIONS", {"version": version}),
        caplog.at_level(logging.WARNING),
    ):
        run_esphome(["esphome", "version"])
    assert "ESPHOME_OTA_KEY" not in os.environ
    assert version.call_args.args[0].env_ota_key == "x"
    # A command that never uploads says so rather than dropping it silently
    assert any("does not use it" in r.message for r in caplog.records)


@pytest.mark.parametrize("line", ["", "not-base64"], ids=["empty", "invalid"])
def test_read_ota_key_rejects_bad_input(line: str) -> None:
    args = MockArgs(prompt_ota_key=True)
    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]}
    with (
        patch("esphome.__main__.read_secret_line", return_value=line),
        pytest.raises(EsphomeError, match="Invalid OTA encryption key"),
    ):
        _read_ota_key(args, config)
    assert args.ota_key is None


@pytest.mark.parametrize(
    ("device", "port_type", "ota_platform"),
    [
        ("/dev/ttyUSB0", PortType.SERIAL, None),
        ("/dev/ttyUSB0", PortType.SERIAL, CONF_WEB_SERVER),
        ("SERIAL", PortType.NETWORK, None),
    ],
    ids=["port", "port_with_ota_platform", "selector"],
)
def test_read_ota_key_lets_a_serial_target_through(
    mock_get_port_type: Mock,
    caplog: pytest.LogCaptureFixture,
    device: str,
    port_type: PortType,
    ota_platform: str | None,
) -> None:
    """A serial flash of a web_server only config is not refused, whatever
    --ota-platform says; the key is not asked for and the user is told it is
    ignored. The SERIAL selector only resolves to a port later, so it counts
    by name."""
    mock_get_port_type.return_value = port_type
    args = MockArgs(prompt_ota_key=True, ota_platform=ota_platform)
    args.device = [device]
    with (
        patch("esphome.__main__.read_secret_line") as read,
        caplog.at_level(logging.WARNING),
    ):
        _read_ota_key(args, {CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}]})
    read.assert_not_called()
    assert args.ota_key is None
    assert any(f"ignored for {device}" in r.message for r in caplog.records)


def test_read_ota_key_serial_then_network_still_asks(
    mock_get_port_type: Mock,
) -> None:
    """`--device SERIAL --device OTA` with no port attached ends up on the
    network, so the key is read and a web_server only config is refused."""
    mock_get_port_type.side_effect = lambda d: (
        PortType.SERIAL if d.startswith("/dev") else PortType.NETWORK
    )
    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    args = MockArgs(prompt_ota_key=True)
    args.device = ["/dev/ttyUSB0", "OTA"]
    with patch("esphome.__main__.read_secret_line", return_value=key) as read:
        _read_ota_key(args, {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]})
    read.assert_called_once()
    assert args.ota_key == key
    args = MockArgs(prompt_ota_key=True)
    args.device = ["SERIAL", "OTA"]
    with (
        patch("esphome.__main__.read_secret_line") as read,
        pytest.raises(EsphomeError, match="only apply to the esphome OTA platform"),
    ):
        _read_ota_key(args, {CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}]})
    read.assert_not_called()


def test_read_ota_key_ignored_for_a_host_build(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A host run never uploads, so nothing is asked for."""
    setup_core(platform=PLATFORM_HOST)
    args = MockArgs(prompt_ota_key=True)
    with (
        patch("esphome.__main__.read_secret_line") as read,
        caplog.at_level(logging.WARNING),
    ):
        _read_ota_key(args, {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]})
    read.assert_not_called()
    assert args.ota_key is None
    assert any("host program" in r.message for r in caplog.records)


def test_read_ota_key_reports_a_bad_platform_before_prompting() -> None:
    args = MockArgs(prompt_ota_key=True, ota_platform=CONF_WEB_SERVER)
    with (
        patch("esphome.__main__.read_secret_line") as read,
        pytest.raises(EsphomeError, match="only provides"),
    ):
        _read_ota_key(args, {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]})
    read.assert_not_called()


@pytest.mark.parametrize(
    ("ota_platform", "config"),
    [
        (
            CONF_WEB_SERVER,
            {
                CONF_OTA: [
                    {CONF_PLATFORM: CONF_ESPHOME},
                    {CONF_PLATFORM: CONF_WEB_SERVER},
                ]
            },
        ),
        (None, {CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}]}),
    ],
    ids=["requested", "only_platform"],
)
@pytest.mark.parametrize("devices", [["192.168.1.100"], None], ids=["host", "chooser"])
def test_read_ota_key_refuses_web_server_platform(
    mock_get_port_type: Mock,
    ota_platform: str | None,
    config: dict[str, Any],
    devices: list[str] | None,
) -> None:
    """The HTTP path has no key handshake, so the flag is refused before the
    prompt and before any compile, whether web_server was asked for or is the
    only platform in the config, for a network target or none named yet."""
    mock_get_port_type.return_value = PortType.NETWORK
    args = MockArgs(prompt_ota_key=True, ota_platform=ota_platform)
    args.device = devices
    with (
        patch("esphome.__main__.read_secret_line") as read,
        pytest.raises(EsphomeError, match="only apply to the esphome OTA"),
    ):
        _read_ota_key(args, config)
    read.assert_not_called()


def test_upload_program_ota_api_key_opportunistic(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Without an ota encryption block the api key is tried with a plaintext
    fallback (removed in 2027.3.0)."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    key = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    config = {
        CONF_API: {CONF_ENCRYPTION: {CONF_KEY: key}},
        CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}],
    }
    exit_code, _ = upload_program(config, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        key,
        **RUN_OTA_DEFAULT_KWARGS | {"plaintext_fallback": True},
    )


@pytest.mark.parametrize(
    "api_conf",
    [{}, {CONF_ENCRYPTION: {}}],
    ids=["no_encryption", "runtime_key"],
)
def test_upload_program_ota_no_usable_api_key_stays_plaintext(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    api_conf: dict[str, Any],
) -> None:
    """A missing or runtime provisioned api key gives the uploader nothing
    to try."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_API: api_conf,
        CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}],
    }
    exit_code, _ = upload_program(config, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    assert mock_run_ota.call_args.args[5] is None
    assert mock_run_ota.call_args.kwargs == RUN_OTA_DEFAULT_KWARGS


def test_upload_program_ota_encryption_without_key_fails_closed(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """An encryption block with no resolved key must never upload plaintext."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_ENCRYPTION: {},
            }
        ]
    }
    with pytest.raises(EsphomeError, match="no key was resolved"):
        upload_program(config, MockArgs(), ["192.168.1.100"])
    mock_run_ota.assert_not_called()


def test_upload_program_ota_with_file_arg(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program with OTA and custom file."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ]
    }
    args = MockArgs(file="custom.bin")
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        Path("custom.bin"),
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


_PARTITION_TABLE_LEN = 0xC00


def _make_partition_table_bytes() -> bytes:
    """Build a minimal partition table image accepted by _validate_partition_table_binary."""
    table = bytearray(b"\xff" * _PARTITION_TABLE_LEN)
    # First entry: ESP_PARTITION_MAGIC (0x50AA) little-endian -> bytes 0xAA, 0x50.
    table[0] = 0xAA
    table[1] = 0x50
    # MD5 checksum entry at offset 32: ESP_PARTITION_MAGIC_MD5 (0xEBEB) little-endian.
    table[32] = 0xEB
    table[33] = 0xEB
    return bytes(table)


def test_upload_program_ota_partition_table_with_file_arg(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program with OTA and partition table."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    partition_file = tmp_path / "partitions.bin"
    partition_file.write_bytes(_make_partition_table_bytes())

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(partition_file), partition_table=True)
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        partition_file,
        OTA_TYPE_UPDATE_PARTITION_TABLE,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_upload_program_serial_partition_table(
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
) -> None:
    """Test serial upload with partition table option (unsupported)."""
    setup_core(platform=PLATFORM_ESP32)
    mock_get_port_type.return_value = "SERIAL"
    mock_upload_using_esptool.return_value = 0

    config = {}
    args = MockArgs(partition_table=True)
    devices = ["/dev/ttyUSB0"]

    with pytest.raises(
        EsphomeError,
        match="The option --partition-table can only be used for Over The Air updates",
    ):
        upload_program(config, args, devices)


def test_upload_program_ota_partition_table_mqttip(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """--partition-table is allowed for MQTTIP devices; they resolve to a real IP at OTA time."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "MQTTIP"
    mock_run_ota.return_value = (0, "192.168.1.100")

    partition_file = tmp_path / "partitions.bin"
    partition_file.write_bytes(_make_partition_table_bytes())

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(partition_file), partition_table=True)

    with patch(
        "esphome.__main__._resolve_network_devices", return_value=["192.168.1.100"]
    ):
        exit_code, host = upload_program(config, args, ["MQTTIP"])

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        partition_file,
        OTA_TYPE_UPDATE_PARTITION_TABLE,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_validate_partition_table_binary_accepts_valid(tmp_path: Path) -> None:
    f = tmp_path / "partitions.bin"
    f.write_bytes(_make_partition_table_bytes())
    _validate_partition_table_binary(f)


_PARTITION_FIXTURE_DIR = Path(__file__).parent / "fixtures" / "partition_tables"


@pytest.mark.parametrize(
    "fixture",
    [
        # Stock ESP-IDF gen_esp32part.py output for an ESPHome build.
        "esphome_default.bin",
        # ESP-IDF Hello-world example partition table (vendored from espressif/esp-serial-flasher).
        "esp_idf_hello_world.bin",
        # Partition table shipped with esphome_dashboard's prebuilt firmware.
        "esphome_dashboard_firmware.bin",
    ],
)
def test_validate_partition_table_binary_accepts_real_binaries(fixture: str) -> None:
    """Real-world partition-table binaries from ESP-IDF / ESPHome tooling pass validation."""
    _validate_partition_table_binary(_PARTITION_FIXTURE_DIR / fixture)


def test_validate_partition_table_binary_rejects_wrong_size(tmp_path: Path) -> None:
    f = tmp_path / "partitions.bin"
    f.write_bytes(b"\xaa\x50" + b"\xff" * 100)
    with pytest.raises(EsphomeError, match="wrong size"):
        _validate_partition_table_binary(f)


def test_validate_partition_table_binary_rejects_wrong_magic(tmp_path: Path) -> None:
    data = bytearray(_make_partition_table_bytes())
    data[0] = 0x00
    data[1] = 0x00
    f = tmp_path / "partitions.bin"
    f.write_bytes(bytes(data))
    with pytest.raises(EsphomeError, match="partition magic"):
        _validate_partition_table_binary(f)


def test_validate_partition_table_binary_rejects_missing_md5(tmp_path: Path) -> None:
    data = bytearray(_make_partition_table_bytes())
    data[32] = 0xFF
    data[33] = 0xFF
    f = tmp_path / "partitions.bin"
    f.write_bytes(bytes(data))
    with pytest.raises(EsphomeError, match="missing the MD5 checksum entry"):
        _validate_partition_table_binary(f)


def test_validate_partition_table_binary_missing_file(tmp_path: Path) -> None:
    with pytest.raises(EsphomeError, match="Cannot read partition table file"):
        _validate_partition_table_binary(tmp_path / "does-not-exist.bin")


def test_validate_bootloader_binary_rejects_wrong_magic(tmp_path: Path) -> None:
    data = bytearray(_make_bootloader_bytes())
    data[0] = 0x00
    f = tmp_path / "bootloader.bin"
    f.write_bytes(bytes(data))
    with pytest.raises(EsphomeError, match="magic"):
        _validate_bootloader_binary(f)


def test_validate_bootloader_binary_missing_file(tmp_path: Path) -> None:
    with pytest.raises(EsphomeError, match="Cannot read bootloader file"):
        _validate_bootloader_binary(tmp_path / "does-not-exist.bin")


def test_validate_bootloader_binary_rejects_empty_file(tmp_path: Path) -> None:
    f = tmp_path / "bootloader.bin"
    f.write_bytes(b"")
    with pytest.raises(EsphomeError, match="is empty"):
        _validate_bootloader_binary(f)


def test_upload_program_ota_partition_table_invalid_file(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """--partition-table must fail before calling run_ota when the file is not a partition table."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"

    bad_file = tmp_path / "firmware.bin"
    bad_file.write_bytes(b"\x00" * 4096)

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(bad_file), partition_table=True)
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError, match="wrong size"):
        upload_program(config, args, devices)
    mock_run_ota.assert_not_called()


def test_upload_program_ota_partition_table_without_allow_flag(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """--partition-table must fail fast when allow_partition_access is not enabled in YAML."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ]
    }
    args = MockArgs(file="partitions.bin", partition_table=True)
    devices = ["192.168.1.100"]

    with pytest.raises(
        EsphomeError,
        match=(
            r"The option --partition-table requires 'allow_partition_access: true'.*"
            r"retry --partition-table"
        ),
    ):
        upload_program(config, args, devices)
    mock_run_ota.assert_not_called()


def _make_bootloader_bytes() -> bytes:
    """Build a minimal bootloader image accepted by _validate_bootloader_binary."""
    table = bytearray(b"\xff")
    # Starts with: ESP_IMAGE_HEADER_MAGIC (0xE9)
    table[0] = 0xE9
    return bytes(table)


def test_upload_program_ota_bootloader_with_file_arg(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program with OTA and bootloader."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    bootloader_file = tmp_path / "bootloader.bin"
    bootloader_file.write_bytes(_make_bootloader_bytes())

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(bootloader_file), bootloader=True)
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        bootloader_file,
        OTA_TYPE_UPDATE_BOOTLOADER,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_upload_program_ota_partition_table_and_bootloader_options(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """--partition-table and --bootloader can't be used together."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file="partitions.bin", partition_table=True, bootloader=True)
    devices = ["192.168.1.100"]

    with pytest.raises(
        EsphomeError,
        match="--partition-table and --bootloader",
    ):
        upload_program(config, args, devices)
    mock_run_ota.assert_not_called()


def test_upload_program_ota_bootloader_without_allow_flag(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """--bootloader must fail fast when allow_partition_access is not enabled in YAML."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ]
    }
    args = MockArgs(file="bootloader.bin", bootloader=True)
    devices = ["192.168.1.100"]

    with pytest.raises(
        EsphomeError,
        match=(
            r"The option --bootloader requires 'allow_partition_access: true'.*"
            r"retry --bootloader"
        ),
    ):
        upload_program(config, args, devices)
    mock_run_ota.assert_not_called()


def test_upload_program_ota_bootloader_platform_web_server(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Test bootloader upload with web_server OTA."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_get_port_type.return_value = "NETWORK"

    bootloader_file = tmp_path / "bootloader.bin"
    bootloader_file.write_bytes(_make_bootloader_bytes())

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_WEB_SERVER,
                CONF_WEB_SERVER: {
                    CONF_PORT: 80,
                    CONF_AUTH: {CONF_USERNAME: "admin", CONF_PASSWORD: "pw"},
                },
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(bootloader_file), bootloader=True)
    devices = ["192.168.1.100"]

    with pytest.raises(
        EsphomeError,
        match="the web_server OTA path can only update the firmware image",
    ):
        upload_program(config, args, devices)
    mock_run_ota.assert_not_called()


def test_upload_program_ota_no_config(
    mock_get_port_type: Mock,
) -> None:
    """Test upload_program with OTA but no OTA config."""
    setup_core(platform=PLATFORM_ESP32)
    mock_get_port_type.return_value = "NETWORK"

    config = {}  # No OTA config
    args = MockArgs()
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError, match="Cannot upload Over the Air"):
        upload_program(config, args, devices)


def test_has_web_server_ota_detects_platform() -> None:
    """has_web_server_ota returns True when web_server OTA platform is configured."""
    setup_core(
        config={
            CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}],
        }
    )
    assert has_web_server_ota() is True
    assert has_ota() is True


def test_has_web_server_ota_returns_false_without_config() -> None:
    """has_web_server_ota returns False when only native OTA is configured."""
    setup_core(
        config={
            CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}],
        }
    )
    assert has_web_server_ota() is False
    assert has_ota() is True


def test_has_web_server_logging_default() -> None:
    """has_web_server_logging is True for a default web_server (v2, log on)."""
    setup_core(config={CONF_WEB_SERVER: {}})
    assert has_web_server_logging() is True


def test_has_web_server_logging_without_config() -> None:
    """has_web_server_logging is False when web_server is not configured."""
    setup_core(config={CONF_API: {}})
    assert has_web_server_logging() is False


def test_has_web_server_logging_respects_log_disabled() -> None:
    """has_web_server_logging is False when the web_server log option is off."""
    setup_core(config={CONF_WEB_SERVER: {CONF_LOG: False}})
    assert has_web_server_logging() is False


def test_upload_program_web_server_warns_when_encryption_configured(
    mock_run_web_server_ota: Mock,
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Explicitly picking web_server OTA on an encrypted config warns about
    the plaintext upload path."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_web_server_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_ENCRYPTION: {CONF_KEY: "test_key"},
            },
            {CONF_PLATFORM: CONF_WEB_SERVER},
        ],
        CONF_WEB_SERVER: {
            CONF_PORT: 80,
            CONF_AUTH: {CONF_USERNAME: "admin", CONF_PASSWORD: "pw"},
        },
    }
    args = MockArgs(ota_platform=CONF_WEB_SERVER)
    with caplog.at_level(logging.WARNING):
        exit_code, _ = upload_program(config, args, ["192.168.1.100"])

    assert exit_code == 0
    assert any("plaintext HTTP" in record.message for record in caplog.records)
    mock_run_ota.assert_not_called()


def test_upload_program_web_server_only_auto_dispatches(
    mock_run_web_server_ota: Mock,
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """When only web_server OTA is configured, upload_program picks it automatically."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_web_server_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}],
        CONF_WEB_SERVER: {
            CONF_PORT: 80,
            CONF_AUTH: {CONF_USERNAME: "admin", CONF_PASSWORD: "pw"},
        },
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_web_server_ota.assert_called_once_with(
        ["192.168.1.100"], 80, "admin", "pw", expected_firmware
    )
    mock_run_ota.assert_not_called()


def test_upload_program_web_server_refuses_a_presented_key(
    mock_run_web_server_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """A network target picked in the chooser reaches the HTTP path with the
    key; it is refused rather than silently dropped."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    config = {CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}], CONF_WEB_SERVER: {}}
    args = MockArgs(ota_key="AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=")
    with pytest.raises(EsphomeError, match="only apply to the esphome OTA"):
        upload_program(config, args, ["192.168.1.100"])
    mock_run_web_server_ota.assert_not_called()


def test_upload_program_web_server_no_auth(
    mock_run_web_server_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """web_server OTA works without an auth block (passes None for credentials)."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_web_server_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}],
        CONF_WEB_SERVER: {CONF_PORT: 8080},
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_web_server_ota.assert_called_once_with(
        ["192.168.1.100"], 8080, None, None, expected_firmware
    )


def test_upload_program_both_platforms_default_prefers_native(
    mock_run_ota: Mock,
    mock_run_web_server_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """When both OTA platforms are configured, default selection is native API."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "secret",
            },
            {CONF_PLATFORM: CONF_WEB_SERVER},
        ],
        CONF_WEB_SERVER: {CONF_PORT: 80},
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once()
    mock_run_web_server_ota.assert_not_called()


def test_upload_program_ota_platform_override_to_web_server(
    mock_run_ota: Mock,
    mock_run_web_server_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """--ota-platform web_server forces web_server OTA even when native is configured."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_web_server_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "secret",
            },
            {CONF_PLATFORM: CONF_WEB_SERVER},
        ],
        CONF_WEB_SERVER: {CONF_PORT: 80},
    }
    args = MockArgs(ota_platform=CONF_WEB_SERVER)
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_not_called()
    mock_run_web_server_ota.assert_called_once()


def test_upload_program_ota_platform_unavailable(
    mock_get_port_type: Mock,
) -> None:
    """--ota-platform must reference a platform that is actually configured."""
    setup_core(platform=PLATFORM_ESP32)
    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "secret",
            }
        ],
    }
    args = MockArgs(ota_platform=CONF_WEB_SERVER)
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError, match="--ota-platform web_server"):
        upload_program(config, args, devices)


def test_upload_program_web_server_missing_component(
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """web_server OTA without a web_server component fails with a clear error."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}],
        # No CONF_WEB_SERVER
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError, match="web_server.*not configured"):
        upload_program(config, args, devices)


def test_upload_program_unrelated_ota_platform_ignored(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """OTA list entries that are neither esphome nor web_server are ignored.

    Covers the false branch in _choose_ota_platform's filter loop and the
    no-match branch in _upload_via_native_api's lookup loop.
    """
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {CONF_PLATFORM: "http_request"},  # unrelated platform; ignored
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                CONF_PASSWORD: "secret",
            },
        ],
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_run_ota.assert_called_once()


def test_upload_program_duplicate_platform_dedup_in_error(
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Duplicate same-platform OTA entries don't repeat in --ota-platform errors."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [
            {CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232},
            {CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3233},
        ],
    }
    args = MockArgs(ota_platform=CONF_WEB_SERVER)
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError) as excinfo:
        upload_program(config, args, devices)

    # Error mentions esphome once in the platform list, not "esphome, esphome".
    msg = str(excinfo.value)
    assert "esphome, esphome" not in msg
    assert msg.endswith(": esphome")


def test_upload_program_only_unrelated_ota_platforms(
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Only unrelated OTA platforms configured -> raises like missing OTA."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"

    config = {
        CONF_OTA: [{CONF_PLATFORM: "http_request"}],
    }
    args = MockArgs()
    devices = ["192.168.1.100"]

    with pytest.raises(EsphomeError, match="Cannot upload Over the Air"):
        upload_program(config, args, devices)


def test_upload_program_ota_with_mqtt_resolution(
    mock_mqtt_get_ip: Mock,
    mock_is_ip_address: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program with OTA using MQTT for address resolution."""
    setup_core(address="device.local", platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_is_ip_address.return_value = False
    mock_mqtt_get_ip.return_value = ["192.168.1.100"]
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "mqtt.local",
        },
        CONF_MDNS: {
            CONF_DISABLED: True,
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    devices = ["MQTT"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_upload_program_ota_with_mqtt_empty_broker(
    mock_mqtt_get_ip: Mock,
    mock_is_ip_address: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
    caplog: CaptureFixture,
) -> None:
    """Test upload_program with OTA when MQTT broker is empty (issue #11653)."""
    setup_core(address="192.168.1.50", platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_is_ip_address.return_value = True
    mock_mqtt_get_ip.side_effect = EsphomeError(
        "Cannot discover IP via MQTT as the broker is not configured"
    )
    mock_run_ota.return_value = (0, "192.168.1.50")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "",
        },
        CONF_MDNS: {
            CONF_DISABLED: True,
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    devices = ["MQTTIP", "192.168.1.50"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.50"
    # Verify MQTT was attempted but failed gracefully
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )
    # Verify we fell back to the IP address
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.50"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )
    # Verify warning was logged
    assert "MQTT IP discovery failed" in caplog.text


@patch("esphome.platform_hooks.get_platform_hook")
def test_upload_program_platform_specific_handler(
    mock_get_hook: Mock,
    mock_get_port_type: Mock,
) -> None:
    """Test upload_program with platform-specific upload handler."""
    setup_core(platform=PLATFORM_NRF52)
    mock_get_port_type.return_value = "CUSTOM"

    platform_upload = MagicMock(return_value=True)
    mock_get_hook.return_value = platform_upload

    config = {}
    args = MockArgs()
    devices = ["custom_device"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "custom_device"
    mock_get_hook.assert_called_once_with(PLATFORM_NRF52, "upload_program")
    platform_upload.assert_called_once_with(config, args, "custom_device")


def test_show_logs_serial(
    mock_get_port_type: Mock,
    mock_check_permissions: Mock,
    mock_run_miniterm: Mock,
    mock_wait_for_serial_port: Mock,
) -> None:
    """Test show_logs with serial port."""
    setup_core(config={"logger": {}}, platform=PLATFORM_ESP32)
    mock_get_port_type.return_value = "SERIAL"
    mock_run_miniterm.return_value = 0

    args = MockArgs()
    devices = ["/dev/ttyUSB0"]

    result = show_logs(CORE.config, args, devices)

    assert result == 0
    mock_check_permissions.assert_called_once_with("/dev/ttyUSB0")
    mock_run_miniterm.assert_called_once_with(CORE.config, "/dev/ttyUSB0", args)


def test_show_logs_no_logger() -> None:
    """Test show_logs when logger is not configured."""
    setup_core(config={}, platform=PLATFORM_ESP32)  # No logger config
    args = MockArgs()
    devices = ["/dev/ttyUSB0"]

    with pytest.raises(EsphomeError, match="Logger is not configured"):
        show_logs(CORE.config, args, devices)


@patch("esphome.api_client.run_logs")
def test_show_logs_api(
    mock_run_logs: Mock,
) -> None:
    """Test show_logs with API."""
    setup_core(
        config={
            "logger": {},
            CONF_API: {},
            CONF_MDNS: {CONF_DISABLED: False},
        },
        platform=PLATFORM_ESP32,
    )
    mock_run_logs.return_value = 0

    args = MockArgs()
    devices = ["192.168.1.100", "192.168.1.101"]

    result = show_logs(CORE.config, args, devices)

    assert result == 0
    mock_run_logs.assert_called_once_with(
        CORE.config,
        ["192.168.1.100", "192.168.1.101"],
        subscribe_states=True,
        mqtt_resolver=None,
    )


@patch("esphome.api_client.run_logs")
def test_show_logs_api_no_states(
    mock_run_logs: Mock,
) -> None:
    """Test show_logs with --no-states flag."""
    setup_core(
        config={
            "logger": {},
            CONF_API: {},
            CONF_MDNS: {CONF_DISABLED: False},
        },
        platform=PLATFORM_ESP32,
    )
    mock_run_logs.return_value = 0

    args = MockArgs()
    args.states = False
    devices = ["192.168.1.100"]

    result = show_logs(CORE.config, args, devices)

    assert result == 0
    mock_run_logs.assert_called_once_with(
        CORE.config, ["192.168.1.100"], subscribe_states=False, mqtt_resolver=None
    )


@patch("esphome.api_client.run_logs")
def test_show_logs_api_with_fqdn_mdns_disabled(
    mock_run_logs: Mock,
) -> None:
    """Test show_logs with API using FQDN when mDNS is disabled."""
    setup_core(
        config={
            "logger": {},
            CONF_API: {},
            CONF_MDNS: {CONF_DISABLED: True},
        },
        platform=PLATFORM_ESP32,
    )
    mock_run_logs.return_value = 0

    args = MockArgs()
    devices = ["device.example.com"]

    result = show_logs(CORE.config, args, devices)

    assert result == 0
    # Should use the FQDN directly, not try MQTT lookup
    mock_run_logs.assert_called_once_with(
        CORE.config, ["device.example.com"], subscribe_states=True, mqtt_resolver=None
    )


@patch("esphome.api_client.run_logs")
def test_show_logs_api_with_mqtt_fallback(
    mock_run_logs: Mock,
    mock_mqtt_get_ip: Mock,
) -> None:
    """Test show_logs with API using MQTT for address resolution."""
    setup_core(
        config={
            "logger": {},
            CONF_API: {},
            CONF_MDNS: {CONF_DISABLED: True},
            CONF_MQTT: {CONF_BROKER: "mqtt.local"},
        },
        platform=PLATFORM_ESP32,
    )
    mock_run_logs.return_value = 0
    mock_mqtt_get_ip.return_value = ["192.168.1.200"]

    args = MockArgs(username="user", password="pass", client_id="client")
    devices = ["MQTTIP"]

    result = show_logs(CORE.config, args, devices)

    assert result == 0
    mock_mqtt_get_ip.assert_called_once_with(
        CORE.config, "user", "pass", "client", stop_event=None
    )
    mock_run_logs.assert_called_once_with(
        CORE.config, ["192.168.1.200"], subscribe_states=True, mqtt_resolver=None
    )


@patch("esphome.mqtt.show_logs")
def test_show_logs_api_mqtt_only_resolve_failure_falls_back_to_mqtt_logs(
    mock_mqtt_show_logs: Mock,
    mock_mqtt_get_ip: Mock,
) -> None:
    """With no addresses at all after a failed MQTT lookup, MQTT logging is used."""
    setup_core(
        config={
            "logger": {},
            CONF_API: {},
            CONF_MQTT: {CONF_BROKER: "mqtt.local"},
        },
        platform=PLATFORM_ESP32,
    )
    mock_mqtt_show_logs.return_value = 0
    mock_mqtt_get_ip.side_effect = EsphomeError("Failed to find IP via MQTT")

    args = MockArgs(
        topic="esphome/logs", username="user", password="pass", client_id="client"
    )
    devices = ["MQTT", "MQTTIP"]

    result = show_logs(CORE.config, args, devices)

    assert result == 0
    mock_mqtt_get_ip.assert_called_once_with(
        CORE.config, "user", "pass", "client", stop_event=None
    )
    mock_mqtt_show_logs.assert_called_once_with(
        CORE.config, "esphome/logs", "user", "pass", "client"
    )


@patch("esphome.mqtt.show_logs")
def test_show_logs_mqtt(
    mock_mqtt_show_logs: Mock,
) -> None:
    """Test show_logs with MQTT."""
    setup_core(
        config={
            "logger": {},
            "mqtt": {CONF_BROKER: "mqtt.local"},
        },
        platform=PLATFORM_ESP32,
    )
    mock_mqtt_show_logs.return_value = 0

    args = MockArgs(
        topic="esphome/logs",
        username="user",
        password="pass",
        client_id="client",
    )
    devices = ["MQTT"]

    result = show_logs(CORE.config, args, devices)

    assert result == 0
    mock_mqtt_show_logs.assert_called_once_with(
        CORE.config, "esphome/logs", "user", "pass", "client"
    )


@patch("esphome.mqtt.show_logs")
def test_show_logs_network_with_mqtt_only(
    mock_mqtt_show_logs: Mock,
) -> None:
    """Test show_logs with network port but only MQTT configured."""
    setup_core(
        config={
            "logger": {},
            "mqtt": {CONF_BROKER: "mqtt.local"},
            # No API configured
        },
        platform=PLATFORM_ESP32,
    )
    mock_mqtt_show_logs.return_value = 0

    args = MockArgs(
        topic="esphome/logs",
        username="user",
        password="pass",
        client_id="client",
    )
    devices = ["192.168.1.100"]

    result = show_logs(CORE.config, args, devices)

    assert result == 0
    mock_mqtt_show_logs.assert_called_once_with(
        CORE.config, "esphome/logs", "user", "pass", "client"
    )


@patch("esphome.web_server_logs.run_logs")
def test_show_logs_web_server(
    mock_run_logs: Mock,
) -> None:
    """A web_server-only device streams logs over the HTTP SSE endpoint."""
    setup_core(
        config={
            "logger": {},
            CONF_WEB_SERVER: {CONF_PORT: 80},
            # No API or MQTT configured
        },
        platform=PLATFORM_ESP32,
    )
    mock_run_logs.return_value = 0

    result = show_logs(CORE.config, MockArgs(), ["192.168.1.100"])

    assert result == 0
    mock_run_logs.assert_called_once_with(["192.168.1.100"], 80, None, None)


@patch("esphome.web_server_logs.run_logs")
def test_show_logs_web_server_with_auth_and_port(
    mock_run_logs: Mock,
) -> None:
    """web_server port and basic-auth credentials are forwarded to the streamer."""
    setup_core(
        config={
            "logger": {},
            CONF_WEB_SERVER: {
                CONF_PORT: 8080,
                CONF_AUTH: {CONF_USERNAME: "admin", CONF_PASSWORD: "secret"},
            },
        },
        platform=PLATFORM_ESP32,
    )
    mock_run_logs.return_value = 0

    result = show_logs(CORE.config, MockArgs(), ["192.168.1.100"])

    assert result == 0
    mock_run_logs.assert_called_once_with(["192.168.1.100"], 8080, "admin", "secret")


@patch("esphome.web_server_logs.run_logs")
@patch("esphome.mqtt.show_logs")
def test_show_logs_mqtt_preferred_over_web_server(
    mock_mqtt_show_logs: Mock,
    mock_run_logs: Mock,
) -> None:
    """With both MQTT logging and web_server, MQTT wins (API > MQTT > web_server)."""
    setup_core(
        config={
            "logger": {},
            "mqtt": {CONF_BROKER: "mqtt.local"},
            CONF_WEB_SERVER: {CONF_PORT: 80},
        },
        platform=PLATFORM_ESP32,
    )
    mock_mqtt_show_logs.return_value = 0

    args = MockArgs(
        topic="esphome/logs", username="user", password="pass", client_id="client"
    )
    result = show_logs(CORE.config, args, ["192.168.1.100"])

    assert result == 0
    mock_mqtt_show_logs.assert_called_once()
    mock_run_logs.assert_not_called()


def test_show_logs_no_method_configured() -> None:
    """Test show_logs when no remote logging method is configured."""
    setup_core(
        config={
            "logger": {},
            # No API or MQTT configured
        },
        platform=PLATFORM_ESP32,
    )

    args = MockArgs()
    devices = ["192.168.1.100"]

    with pytest.raises(
        EsphomeError, match="No remote or local logging method configured"
    ):
        show_logs(CORE.config, args, devices)


@patch("esphome.platform_hooks.get_platform_hook")
def test_show_logs_platform_specific_handler(
    mock_get_hook: Mock,
) -> None:
    """Test show_logs with platform-specific logs handler."""
    setup_core(platform=PLATFORM_NRF52, config={"logger": {}})

    platform_show_logs = MagicMock(return_value=True)
    mock_get_hook.return_value = platform_show_logs

    config = {"logger": {}}
    args = MockArgs()
    devices = ["custom_device"]

    result = show_logs(config, args, devices)

    assert result == 0
    mock_get_hook.assert_called_once_with(PLATFORM_NRF52, "show_logs")
    platform_show_logs.assert_called_once_with(config, args, devices)


def test_has_mqtt_logging_no_log_topic() -> None:
    """Test has_mqtt_logging returns True when CONF_LOG_TOPIC is not in mqtt_config."""

    # Setup MQTT config without CONF_LOG_TOPIC (defaults to enabled - this is the missing test case)
    setup_core(config={CONF_MQTT: {CONF_BROKER: "mqtt.local"}})
    assert has_mqtt_logging() is True

    # Setup MQTT config with CONF_LOG_TOPIC set to None (explicitly disabled)
    setup_core(config={CONF_MQTT: {CONF_BROKER: "mqtt.local", CONF_LOG_TOPIC: None}})
    assert has_mqtt_logging() is False

    # Setup MQTT config with CONF_LOG_TOPIC set with topic and level (explicitly enabled)
    setup_core(
        config={
            CONF_MQTT: {
                CONF_BROKER: "mqtt.local",
                CONF_LOG_TOPIC: {CONF_TOPIC: "esphome/logs", CONF_LEVEL: "DEBUG"},
            }
        }
    )
    assert has_mqtt_logging() is True

    # Setup MQTT config with CONF_LOG_TOPIC set but level is NONE (disabled)
    setup_core(
        config={
            CONF_MQTT: {
                CONF_BROKER: "mqtt.local",
                CONF_LOG_TOPIC: {CONF_TOPIC: "esphome/logs", CONF_LEVEL: "NONE"},
            }
        }
    )
    assert has_mqtt_logging() is False

    # Setup without MQTT config at all
    setup_core(config={})
    assert has_mqtt_logging() is False

    # Setup MQTT config with CONF_LOG_TOPIC but no CONF_LEVEL (regression test for #10771)
    # This simulates the default configuration created by validate_config in the MQTT component
    setup_core(
        config={
            CONF_MQTT: {
                CONF_BROKER: "mqtt.local",
                CONF_LOG_TOPIC: {CONF_TOPIC: "esphome/debug"},
            }
        }
    )
    assert has_mqtt_logging() is True


def test_has_mqtt() -> None:
    """Test has_mqtt function."""

    # Test with MQTT configured
    setup_core(config={CONF_MQTT: {CONF_BROKER: "mqtt.local"}})
    assert has_mqtt() is True

    # Test without MQTT configured
    setup_core(config={})
    assert has_mqtt() is False

    # Test with other components but no MQTT
    setup_core(config={CONF_API: {}, CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]})
    assert has_mqtt() is False


def test_has_ota() -> None:
    """Test has_ota function.

    The has_ota function should only return True when OTA is configured
    with platform: esphome, not when only platform: http_request is configured.
    This is because CLI OTA upload only works with the esphome platform.
    """
    # Test with OTA esphome platform configured
    setup_core(config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]})
    assert has_ota() is True

    # Test with OTA http_request platform only (should return False)
    # This is the bug scenario from issue #13783
    setup_core(config={CONF_OTA: [{CONF_PLATFORM: "http_request"}]})
    assert has_ota() is False

    # Test without OTA configured
    setup_core(config={})
    assert has_ota() is False

    # Test with multiple OTA platforms including esphome
    setup_core(
        config={
            CONF_OTA: [{CONF_PLATFORM: "http_request"}, {CONF_PLATFORM: CONF_ESPHOME}]
        }
    )
    assert has_ota() is True

    # Test with empty OTA list
    setup_core(config={CONF_OTA: []})
    assert has_ota() is False


@pytest.mark.parametrize(
    ("ota", "platform", "expected"),
    [
        ({"transport": {"udp": True}}, PLATFORM_NRF52, True),
        ({"transport": {"ble": True}}, PLATFORM_NRF52, False),
        ({}, PLATFORM_NRF52, False),
        ({"transport": {"udp": True}}, PLATFORM_ESP32, False),
        ({"transport": {"udp": True}}, None, False),
    ],
)
def test_has_platform_network_ota(
    ota: dict[str, Any], platform: str | None, expected: bool
) -> None:
    """Only nRF52 zephyr_mcumgr with the UDP transport is a network OTA."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: "zephyr_mcumgr", **ota}]},
        platform=platform,
    )
    assert has_platform_network_ota() is expected
    assert has_ota() is expected


def test_has_platform_network_ota_external_platform(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """An external target platform's has_network_ota hook is probed too."""
    module = SimpleNamespace(has_network_ota=lambda config: True)
    monkeypatch.setattr(platform_hooks, "import_module", lambda name: module)
    setup_core(config={}, platform="my_external_chip")
    assert has_platform_network_ota() is True


def test_get_port_type() -> None:
    """Test get_port_type function."""

    assert get_port_type("/dev/ttyUSB0") == "SERIAL"
    assert get_port_type("/dev/ttyACM0") == "SERIAL"
    assert get_port_type("COM1") == "SERIAL"
    assert get_port_type("COM10") == "SERIAL"

    assert get_port_type("MQTT") == "MQTT"
    assert get_port_type("MQTTIP") == "MQTTIP"

    assert get_port_type("192.168.1.100") == "NETWORK"
    assert get_port_type("esphome-device.local") == "NETWORK"
    assert get_port_type("10.0.0.1") == "NETWORK"

    assert get_port_type("BOOTSEL") == "BOOTSEL"


def test_mqtt_reexports_discover_ip() -> None:
    """The old import path must keep working for external code."""
    assert mqtt.CONF_DISCOVER_IP is CONF_DISCOVER_IP


def test_has_mqtt_ip_lookup() -> None:
    """Test has_mqtt_ip_lookup function."""

    CONF_DISCOVER_IP = "discover_ip"

    setup_core(config={})
    assert has_mqtt_ip_lookup() is False

    setup_core(config={CONF_MQTT: {CONF_BROKER: "mqtt.local"}})
    assert has_mqtt_ip_lookup() is True

    setup_core(config={CONF_MQTT: {CONF_BROKER: "mqtt.local", CONF_DISCOVER_IP: True}})
    assert has_mqtt_ip_lookup() is True

    setup_core(config={CONF_MQTT: {CONF_BROKER: "mqtt.local", CONF_DISCOVER_IP: False}})
    assert has_mqtt_ip_lookup() is False


def test_has_non_ip_address() -> None:
    """Test has_non_ip_address function."""

    setup_core(address=None)
    assert has_non_ip_address() is False

    setup_core(address="192.168.1.100")
    assert has_non_ip_address() is False

    setup_core(address="10.0.0.1")
    assert has_non_ip_address() is False

    setup_core(address="esphome-device.local")
    assert has_non_ip_address() is True

    setup_core(address="my-device")
    assert has_non_ip_address() is True


def test_has_ip_address() -> None:
    """Test has_ip_address function."""

    setup_core(address=None)
    assert has_ip_address() is False

    setup_core(address="192.168.1.100")
    assert has_ip_address() is True

    setup_core(address="10.0.0.1")
    assert has_ip_address() is True

    setup_core(address="esphome-device.local")
    assert has_ip_address() is False

    setup_core(address="my-device")
    assert has_ip_address() is False


def test_mqtt_get_ip() -> None:
    """Test mqtt_get_ip function."""
    config = {CONF_MQTT: {CONF_BROKER: "mqtt.local"}}

    with patch("esphome.mqtt.get_esphome_device_ip") as mock_get_ip:
        mock_get_ip.return_value = ["192.168.1.100", "192.168.1.101"]

        result = mqtt_get_ip(config, "user", "pass", "client-id")

        assert result == ["192.168.1.100", "192.168.1.101"]
        mock_get_ip.assert_called_once_with(
            config, "user", "pass", "client-id", stop_event=None
        )


def test_has_resolvable_address() -> None:
    """Test has_resolvable_address function."""

    # Test with mDNS enabled and .local hostname address
    setup_core(config={}, address="esphome-device.local")
    assert has_resolvable_address() is True

    # Test with mDNS disabled and .local hostname address (still resolvable via DNS)
    setup_core(
        config={CONF_MDNS: {CONF_DISABLED: True}}, address="esphome-device.local"
    )
    assert has_resolvable_address() is False

    # Test with mDNS disabled and regular DNS hostname (resolvable)
    setup_core(config={CONF_MDNS: {CONF_DISABLED: True}}, address="device.example.com")
    assert has_resolvable_address() is True

    # Test with IP address (always resolvable, mDNS doesn't matter)
    setup_core(config={}, address="192.168.1.100")
    assert has_resolvable_address() is True

    # Test with IP address and mDNS disabled (still resolvable)
    setup_core(config={CONF_MDNS: {CONF_DISABLED: True}}, address="192.168.1.100")
    assert has_resolvable_address() is True

    # Test with no address
    setup_core(config={}, address=None)
    assert has_resolvable_address() is False

    # Test with no address and mDNS disabled
    setup_core(config={CONF_MDNS: {CONF_DISABLED: True}}, address=None)
    assert has_resolvable_address() is False

    # mDNS disabled + .local, but the dashboard cached the address -> resolvable
    setup_core(
        config={CONF_MDNS: {CONF_DISABLED: True}}, address="esphome-device.local"
    )
    CORE.address_cache = AddressCache(
        mdns_cache={"esphome-device.local": ["192.168.1.100"]}
    )
    assert has_resolvable_address() is True

    # mDNS disabled + .local, cache present but missing this host -> not resolvable
    setup_core(
        config={CONF_MDNS: {CONF_DISABLED: True}}, address="esphome-device.local"
    )
    CORE.address_cache = AddressCache(mdns_cache={"other-device.local": ["10.0.0.1"]})
    assert has_resolvable_address() is False


def test_has_name_add_mac_suffix() -> None:
    """Test has_name_add_mac_suffix function."""

    # Test with name_add_mac_suffix enabled
    setup_core(config={CONF_ESPHOME: {CONF_NAME_ADD_MAC_SUFFIX: True}})
    assert has_name_add_mac_suffix() is True

    # Test with name_add_mac_suffix disabled
    setup_core(config={CONF_ESPHOME: {CONF_NAME_ADD_MAC_SUFFIX: False}})
    assert has_name_add_mac_suffix() is False

    # Test with name_add_mac_suffix not set (defaults to False)
    setup_core(config={CONF_ESPHOME: {}})
    assert has_name_add_mac_suffix() is False

    # Test with no esphome config
    setup_core(config={})
    assert has_name_add_mac_suffix() is False

    # Test with no config at all
    CORE.config = None
    assert has_name_add_mac_suffix() is False


@pytest.fixture
def mock_mdns_discovery() -> Generator[MagicMock]:
    """Fixture to mock the async mDNS discovery infrastructure.

    Patches ``AsyncEsphomeZeroconf``, ``AsyncServiceBrowser`` and
    ``AddressResolver`` in ``esphome.zeroconf`` and exposes hooks for tests to
    stage browser events and control resolution results. The default
    ``AddressResolver`` stub simulates a cache hit returning no addresses, so
    matched hosts appear in the discovery output with empty address lists
    unless the test overrides ``_resolver_setup``.
    """
    with (
        patch("esphome.zeroconf.AsyncEsphomeZeroconf") as mock_aiozc_class,
        patch("esphome.zeroconf.AsyncServiceBrowser") as mock_browser_class,
        patch("esphome.zeroconf.AddressResolver") as mock_resolver_class,
    ):
        mock_aiozc = MagicMock()
        mock_aiozc.zeroconf = MagicMock()
        mock_aiozc.async_close = AsyncMock(return_value=None)
        mock_aiozc_class.return_value = mock_aiozc

        mock_browser = MagicMock()
        mock_browser.async_cancel = AsyncMock(return_value=None)

        # Default: each host gets a fresh resolver that hits the cache and
        # returns no addresses. Tests can override via ``_resolver_setup``.
        def default_resolver_factory(name: str) -> MagicMock:
            resolver = MagicMock()
            resolver._name = name
            resolver.load_from_cache.return_value = True
            resolver.async_request = AsyncMock(return_value=True)
            resolver.parsed_scoped_addresses.return_value = []
            return resolver

        mock_resolver_class.side_effect = default_resolver_factory

        # Store references for test access
        mock_aiozc._mock_browser_class = mock_browser_class
        mock_aiozc._mock_browser = mock_browser
        mock_aiozc._mock_class = mock_aiozc_class
        mock_aiozc._mock_resolver_class = mock_resolver_class
        yield mock_aiozc


@pytest.mark.parametrize(
    ("discovered_services", "base_name", "expected_hosts"),
    [
        # Matching devices; different-prefix device is filtered out
        (
            [
                ("mydevice-abc123._esphomelib._tcp.local.", ServiceStateChange.Added),
                ("mydevice-def456._esphomelib._tcp.local.", ServiceStateChange.Added),
                (
                    "otherdevice-abcdef._esphomelib._tcp.local.",
                    ServiceStateChange.Added,
                ),
            ],
            "mydevice",
            ["mydevice-abc123.local", "mydevice-def456.local"],
        ),
        # No matches at all
        (
            [
                (
                    "otherdevice-abcdef._esphomelib._tcp.local.",
                    ServiceStateChange.Added,
                ),
            ],
            "mydevice",
            [],
        ),
        # Deduplication (same device Added then Updated)
        (
            [
                ("mydevice-abc123._esphomelib._tcp.local.", ServiceStateChange.Added),
                ("mydevice-abc123._esphomelib._tcp.local.", ServiceStateChange.Updated),
            ],
            "mydevice",
            ["mydevice-abc123.local"],
        ),
        # Suffix must be exactly 6 hex chars: wrong length and non-hex are rejected
        (
            [
                # too short
                ("mydevice-abcd._esphomelib._tcp.local.", ServiceStateChange.Added),
                # too long
                (
                    "mydevice-abcdef1._esphomelib._tcp.local.",
                    ServiceStateChange.Added,
                ),
                # non-hex
                ("mydevice-xyz123._esphomelib._tcp.local.", ServiceStateChange.Added),
                # valid
                ("mydevice-012345._esphomelib._tcp.local.", ServiceStateChange.Added),
            ],
            "mydevice",
            ["mydevice-012345.local"],
        ),
        # Prefix-collision: base "foo" must not match "foo-bar-abc123"
        (
            [
                ("foo-abcdef._esphomelib._tcp.local.", ServiceStateChange.Added),
                ("foo-bar-abcdef._esphomelib._tcp.local.", ServiceStateChange.Added),
            ],
            "foo",
            ["foo-abcdef.local"],
        ),
    ],
    ids=[
        "matching_with_filter",
        "no_matches",
        "deduplication",
        "hex_suffix_filter",
        "prefix_collision",
    ],
)
def test_discover_mdns_devices(
    mock_mdns_discovery: MagicMock,
    discovered_services: list[tuple[str, ServiceStateChange]],
    base_name: str,
    expected_hosts: list[str],
) -> None:
    """Test discover_mdns_devices filtering and deduplication."""
    mock_browser = mock_mdns_discovery._mock_browser

    def capture_callback(
        zc: MagicMock,
        service_type: str,
        handlers: list[Callable[..., None]],
    ) -> MagicMock:
        callback = handlers[0]
        for service_name, state_change in discovered_services:
            callback(
                mock_mdns_discovery.zeroconf, service_type, service_name, state_change
            )
        return mock_browser

    mock_mdns_discovery._mock_browser_class.side_effect = capture_callback

    # Each discovered host gets a resolver that returns a unique IP string
    # derived from its server name so we can assert per-host.
    def resolver_factory(name: str) -> MagicMock:
        resolver = MagicMock()
        resolver._name = name
        resolver.load_from_cache.return_value = True
        resolver.async_request = AsyncMock(return_value=True)
        resolver.parsed_scoped_addresses.return_value = [f"10.0.0.1#{name}"]
        return resolver

    mock_mdns_discovery._mock_resolver_class.side_effect = resolver_factory

    result = discover_mdns_devices(base_name, timeout=0)

    assert sorted(result) == expected_hosts
    # Resolved addresses should be stored for matched hosts. AddressResolver
    # receives the fully-qualified name (``<device>.local.``).
    for host in expected_hosts:
        short = host.partition(".")[0]
        assert result[host] == [f"10.0.0.1#{short}.local."]
    mock_browser.async_cancel.assert_awaited_once()
    mock_mdns_discovery.async_close.assert_awaited_once()


def test_discover_mdns_devices_init_failure(caplog: pytest.LogCaptureFixture) -> None:
    """If AsyncEsphomeZeroconf fails to init, return empty dict and log warning."""
    with (
        patch(
            "esphome.zeroconf.AsyncEsphomeZeroconf",
            side_effect=OSError("no network"),
        ),
        caplog.at_level(logging.WARNING, logger="esphome.zeroconf"),
    ):
        result = discover_mdns_devices("mydevice", timeout=0)

    assert result == {}
    assert "mDNS discovery failed to initialize" in caplog.text


def test_discover_mdns_devices_resolution_failure(
    mock_mdns_discovery: MagicMock,
) -> None:
    """If resolution raises, the host is still listed with an empty address list."""
    mock_browser = mock_mdns_discovery._mock_browser

    def capture_callback(
        zc: MagicMock,
        service_type: str,
        handlers: list[Callable[..., None]],
    ) -> MagicMock:
        handlers[0](
            mock_mdns_discovery.zeroconf,
            service_type,
            "mydevice-abc123._esphomelib._tcp.local.",
            ServiceStateChange.Added,
        )
        return mock_browser

    mock_mdns_discovery._mock_browser_class.side_effect = capture_callback

    # Resolver misses the cache, then async_request raises.
    def failing_resolver_factory(name: str) -> MagicMock:
        resolver = MagicMock()
        resolver.load_from_cache.return_value = False
        resolver.async_request = AsyncMock(side_effect=OSError("boom"))
        resolver.parsed_scoped_addresses.return_value = []
        return resolver

    mock_mdns_discovery._mock_resolver_class.side_effect = failing_resolver_factory

    result = discover_mdns_devices("mydevice", timeout=0)

    assert result == {"mydevice-abc123.local": []}


def test_discover_mdns_devices_ignores_removed_state(
    mock_mdns_discovery: MagicMock,
) -> None:
    """``Removed`` state changes are ignored and do not appear in the result."""
    mock_browser = mock_mdns_discovery._mock_browser

    def capture_callback(
        zc: MagicMock,
        service_type: str,
        handlers: list[Callable[..., None]],
    ) -> MagicMock:
        handlers[0](
            mock_mdns_discovery.zeroconf,
            service_type,
            "mydevice-abc123._esphomelib._tcp.local.",
            ServiceStateChange.Removed,
        )
        return mock_browser

    mock_mdns_discovery._mock_browser_class.side_effect = capture_callback

    result = discover_mdns_devices("mydevice", timeout=0)

    assert result == {}
    # No AddressResolver should have been constructed since no host matched.
    mock_mdns_discovery._mock_resolver_class.assert_not_called()


def test_discover_mdns_devices_empty_resolution(
    mock_mdns_discovery: MagicMock,
) -> None:
    """Host is listed with empty addresses when resolver returns no addresses."""
    mock_browser = mock_mdns_discovery._mock_browser

    def capture_callback(
        zc: MagicMock,
        service_type: str,
        handlers: list[Callable[..., None]],
    ) -> MagicMock:
        handlers[0](
            mock_mdns_discovery.zeroconf,
            service_type,
            "mydevice-abc123._esphomelib._tcp.local.",
            ServiceStateChange.Added,
        )
        return mock_browser

    mock_mdns_discovery._mock_browser_class.side_effect = capture_callback
    # Default fixture resolver is a cache-hit with no addresses — simulates
    # the "browse found it but no A/AAAA records are available" case.

    result = discover_mdns_devices("mydevice", timeout=0)

    assert result == {"mydevice-abc123.local": []}


def test_resolve_network_devices_expands_cached_mdns_hosts(tmp_path: Path) -> None:
    """Hostnames in ``CORE.address_cache`` are expanded to their cached IPs."""
    setup_core(tmp_path=tmp_path)
    CORE.address_cache = AddressCache(
        mdns_cache={
            "device-abc123.local": ["10.0.0.1", "10.0.0.2"],
        }
    )

    result = _resolve_network_devices(
        ["device-abc123.local", "192.168.1.50", "device-abc123.local"],
        CORE.config,
        MockArgs(),
    )

    # Cached hostname is replaced with its IPs (deduplicated across repeats)
    # and the literal IP is preserved after.
    assert result == ["10.0.0.1", "10.0.0.2", "192.168.1.50"]


def test_resolve_network_devices_keeps_uncached_hosts(tmp_path: Path) -> None:
    """Hostnames not in the cache pass through unchanged."""
    setup_core(tmp_path=tmp_path)
    CORE.address_cache = AddressCache()

    result = _resolve_network_devices(
        ["unknown.local", "192.168.1.50"],
        CORE.config,
        MockArgs(),
    )

    assert result == ["unknown.local", "192.168.1.50"]


def test_split_network_devices_direct_only(tmp_path: Path) -> None:
    """Direct addresses pass through deduped, with no MQTT flag."""
    setup_core(tmp_path=tmp_path)

    assert _split_network_devices(["192.168.1.50", "device.local", "192.168.1.50"]) == (
        ["192.168.1.50", "device.local"],
        False,
    )


def test_split_network_devices_mqtt_only(tmp_path: Path) -> None:
    """MQTT magic strings produce no direct addresses, only the flag."""
    setup_core(tmp_path=tmp_path)

    assert _split_network_devices(["MQTTIP", "MQTT"]) == ([], True)


def test_split_network_devices_expands_cached_mdns_hosts(tmp_path: Path) -> None:
    """Hostnames in ``CORE.address_cache`` are expanded like _resolve_network_devices."""
    setup_core(tmp_path=tmp_path)
    CORE.address_cache = AddressCache(
        mdns_cache={
            "device-abc123.local": ["10.0.0.1", "10.0.0.2"],
        }
    )

    assert _split_network_devices(
        ["device-abc123.local", "MQTTIP", "192.168.1.50", "device-abc123.local"]
    ) == (["10.0.0.1", "10.0.0.2", "192.168.1.50"], True)


def test_await_discovery_timeout_returns_empty(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """If the discovery runner never sets its event, return {} and warn."""
    stub = MagicMock()
    stub.event.wait.return_value = False
    stub.exception = None
    stub.result = {"should_not_be_read": ["1.2.3.4"]}

    with caplog.at_level(logging.WARNING, logger="esphome.zeroconf"):
        result = _await_discovery(stub, timeout=0.01)

    assert result == {}
    assert "mDNS discovery timed out after 0.0s" in caplog.text
    stub.event.wait.assert_called_once_with(timeout=pytest.approx(2.01))


def test_await_discovery_propagates_exception_as_empty(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """If the coroutine raised, log and return {} rather than re-raise."""
    stub = MagicMock()
    stub.event.wait.return_value = True
    stub.exception = RuntimeError("boom")
    stub.result = None

    with caplog.at_level(logging.WARNING, logger="esphome.zeroconf"):
        result = _await_discovery(stub, timeout=5.0)

    assert result == {}
    assert "mDNS discovery failed: boom" in caplog.text


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_discovers_mac_suffix_devices(tmp_path: Path) -> None:
    """Interactive mode discovers MAC-suffixed devices and populates the cache."""
    setup_core(
        config={
            CONF_ESPHOME: {CONF_NAME_ADD_MAC_SUFFIX: True},
            CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}],
        },
        address="mydevice.local",
        tmp_path=tmp_path,
        name="mydevice",
    )
    CORE.address_cache = None

    discovered = {
        "mydevice-abc123.local": ["10.0.0.1"],
        "mydevice-def456.local": ["10.0.0.2"],
    }
    with (
        patch(
            "esphome.zeroconf.discover_mdns_devices", return_value=discovered
        ) as mock_discover,
        patch(
            "esphome.__main__.choose_prompt", return_value="mydevice-abc123.local"
        ) as mock_prompt,
    ):
        result = choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )

    assert result == ["mydevice-abc123.local"]
    mock_discover.assert_called_once_with("mydevice")
    mock_prompt.assert_called_once_with(
        [
            ("Over The Air (mydevice-abc123.local)", "mydevice-abc123.local"),
            ("Over The Air (mydevice-def456.local)", "mydevice-def456.local"),
        ],
        purpose=Purpose.UPLOADING,
    )
    # Resolved IPs should be cached so downstream resolution skips a second
    # Zeroconf lookup.
    assert CORE.address_cache is not None
    assert CORE.address_cache.get_mdns_addresses("mydevice-abc123.local") == [
        "10.0.0.1"
    ]
    assert CORE.address_cache.get_mdns_addresses("mydevice-def456.local") == [
        "10.0.0.2"
    ]


@pytest.mark.usefixtures("mock_no_serial_ports")
def test_choose_upload_log_host_mac_suffix_no_devices_found(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """When discovery finds nothing, no OTA option is offered and a warning logs."""
    setup_core(
        config={
            CONF_ESPHOME: {CONF_NAME_ADD_MAC_SUFFIX: True},
            CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}],
        },
        address="mydevice.local",
        tmp_path=tmp_path,
        name="mydevice",
    )

    with (
        patch("esphome.zeroconf.discover_mdns_devices", return_value={}),
        caplog.at_level(logging.WARNING, logger="esphome.__main__"),
        pytest.raises(EsphomeError),
    ):
        choose_upload_log_host(
            default=None,
            check_default=None,
            purpose=Purpose.UPLOADING,
        )

    assert "No devices matching 'mydevice-<mac>.local'" in caplog.text


def test_choose_upload_log_host_default_ota_discovers_mac_suffix(
    tmp_path: Path,
) -> None:
    """``--device OTA`` also runs mDNS discovery when name_add_mac_suffix is on."""
    setup_core(
        config={
            CONF_ESPHOME: {CONF_NAME_ADD_MAC_SUFFIX: True},
            CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}],
        },
        address="mydevice.local",
        tmp_path=tmp_path,
        name="mydevice",
    )
    CORE.address_cache = None

    discovered = {
        "mydevice-abc123.local": ["10.0.0.1"],
        "mydevice-def456.local": ["10.0.0.2"],
    }
    with patch(
        "esphome.zeroconf.discover_mdns_devices", return_value=discovered
    ) as mock_discover:
        result = choose_upload_log_host(
            default="OTA",
            check_default=None,
            purpose=Purpose.UPLOADING,
        )

    # Both discovered hostnames are returned so aioesphomeapi / espota2 can
    # try each in turn with the cached IPs.
    assert result == ["mydevice-abc123.local", "mydevice-def456.local"]
    mock_discover.assert_called_once_with("mydevice")
    assert CORE.address_cache is not None
    assert CORE.address_cache.get_mdns_addresses("mydevice-abc123.local") == [
        "10.0.0.1"
    ]


def test_choose_upload_log_host_default_ota_no_suffix_discovery(
    tmp_path: Path,
) -> None:
    """``--device OTA`` without name_add_mac_suffix uses CORE.address as-is."""
    setup_core(
        config={CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME}]},
        address="192.168.1.100",
        tmp_path=tmp_path,
        name="mydevice",
    )

    with patch("esphome.zeroconf.discover_mdns_devices") as mock_discover:
        result = choose_upload_log_host(
            default="OTA",
            check_default=None,
            purpose=Purpose.UPLOADING,
        )

    assert result == ["192.168.1.100"]
    # Discovery must NOT run when name_add_mac_suffix is disabled.
    mock_discover.assert_not_called()


def test_command_wizard(tmp_path: Path) -> None:
    """Test command_wizard function."""
    config_file = tmp_path / "test.yaml"

    # Mock wizard.wizard to avoid interactive prompts
    with patch("esphome.wizard.wizard") as mock_wizard:
        mock_wizard.return_value = 0

        args = MockArgs(configuration=str(config_file))
        result = command_wizard(args)

        assert result == 0
        mock_wizard.assert_called_once_with(config_file)


def test_command_dashboard_errors_with_device_builder_redirect() -> None:
    """The removed dashboard command points users to ESPHome Device Builder."""
    args = MockArgs()

    with pytest.raises(EsphomeError, match="esphome-device-builder"):
        command_dashboard(args)


@pytest.mark.parametrize(
    "argv",
    [
        ["esphome", "dashboard"],
        ["esphome", "dashboard", "/config"],
        # Legacy flags must be accepted so old invocations reach the redirect
        # instead of failing on argparse "unrecognized arguments".
        ["esphome", "dashboard", "--port", "6052", "/config"],
        ["esphome", "dashboard", "--username", "u", "--password", "p", "--open-ui"],
        [
            "esphome",
            "dashboard",
            "--address",
            "0.0.0.0",
            "--socket",
            "/x",
            "--ha-addon",
        ],
    ],
)
def test_run_esphome_dashboard_redirects_to_device_builder(
    argv: list[str],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """`esphome dashboard` still parses but fails with the redirect message."""
    result = run_esphome(argv)

    assert result == 1
    assert "esphome-device-builder" in caplog.text


def test_write_cpp_writes_gitignore_and_checks_build_tree(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """write_cpp writes the .gitignore and checks the build tree isn't tracked."""
    monkeypatch.delenv(ENV_NOGITIGNORE, raising=False)

    with (
        patch("esphome.writer.update_storage_json") as mock_update_storage,
        patch("esphome.writer.write_gitignore") as mock_write_gitignore,
        patch("esphome.writer.check_build_tree_not_tracked") as mock_check_tracked,
        patch("esphome.__main__.generate_cpp_contents") as mock_generate,
        patch("esphome.__main__.write_cpp_file", return_value=0) as mock_write_file,
    ):
        result = write_cpp({})

    assert result == 0
    mock_update_storage.assert_called_once()
    mock_write_gitignore.assert_called_once()
    mock_check_tracked.assert_called_once()
    mock_generate.assert_called_once_with({})
    mock_write_file.assert_called_once()


def test_write_cpp_skips_gitignore_but_still_checks_build_tree(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """ESPHOME_NOGITIGNORE skips writing .gitignore.

    The (read-only) tracked-file check still runs -- it isn't tied to
    whether ESPHome is allowed to write files.
    """
    monkeypatch.setenv(ENV_NOGITIGNORE, "true")

    with (
        patch("esphome.writer.update_storage_json"),
        patch("esphome.writer.write_gitignore") as mock_write_gitignore,
        patch("esphome.writer.check_build_tree_not_tracked") as mock_check_tracked,
        patch("esphome.__main__.generate_cpp_contents"),
        patch("esphome.__main__.write_cpp_file", return_value=0),
    ):
        write_cpp({})

    mock_write_gitignore.assert_not_called()
    mock_check_tracked.assert_called_once()


def test_command_config_hash(
    tmp_path: Path,
    capfd: CaptureFixture[str],
) -> None:
    """command_config_hash runs codegen then prints CORE.config_hash.

    The printed format must match `0x{config_hash:08x}` used by
    generate_build_info_data_cpp so the value can be compared byte-for-byte
    against the ESPHOME_CONFIG_HASH embedded in firmware.
    """
    setup_core(tmp_path=tmp_path, config={"esphome": {"name": "test"}})
    args = MockArgs()

    # generate_cpp_contents requires real components to be loaded; mock it out
    # so this test isolates the command's output contract. The command must
    # still call it (codegen can mutate config, which affects the hash).
    with patch("esphome.__main__.generate_cpp_contents") as mock_generate:
        result = command_config_hash(args, CORE.config)

    assert result == 0
    mock_generate.assert_called_once_with(CORE.config)

    output = strip_ansi_codes(capfd.readouterr().out).strip()
    assert re.fullmatch(r"0x[0-9a-f]{8}", output)
    assert output == f"0x{CORE.config_hash:08x}"


def test_command_update_all_path_string_conversion(
    tmp_path: Path,
    mock_run_external_process: Mock,
    capfd: CaptureFixture[str],
) -> None:
    """Test that command_update_all properly converts Path objects to strings in output."""
    yaml1 = tmp_path / "device1.yaml"
    yaml1.write_text("""
esphome:
  name: device1

esp32:
  board: nodemcu-32s
""")

    yaml2 = tmp_path / "device2.yaml"
    yaml2.write_text("""
esphome:
  name: device2

esp8266:
  board: nodemcuv2
""")

    setup_core(tmp_path=tmp_path)
    mock_run_external_process.return_value = 0

    assert command_update_all(MockArgs(configuration=[str(tmp_path)])) == 0

    captured = capfd.readouterr()
    clean_output = strip_ansi_codes(captured.out)

    # Check that Path objects were properly converted to strings
    # The output should contain file paths without causing TypeError
    assert "device1.yaml" in clean_output
    assert "device2.yaml" in clean_output
    assert "SUCCESS" in clean_output
    assert "SUMMARY" in clean_output

    # Verify run_external_process was called for each file
    assert mock_run_external_process.call_count == 2


def test_command_update_all_with_failures(
    tmp_path: Path,
    mock_run_external_process: Mock,
    capfd: CaptureFixture[str],
) -> None:
    """Test command_update_all handles mixed success/failure cases properly."""
    yaml1 = tmp_path / "success_device.yaml"
    yaml1.write_text("""
esphome:
  name: success_device

esp32:
  board: nodemcu-32s
""")

    yaml2 = tmp_path / "failed_device.yaml"
    yaml2.write_text("""
esphome:
  name: failed_device

esp8266:
  board: nodemcuv2
""")

    setup_core(tmp_path=tmp_path)

    # Mock mixed results - first succeeds, second fails
    mock_run_external_process.side_effect = [0, 1]

    # Should return 1 (failure) since one device failed
    assert command_update_all(MockArgs(configuration=[str(tmp_path)])) == 1

    captured = capfd.readouterr()
    clean_output = strip_ansi_codes(captured.out)

    # Check that both success and failure are properly displayed
    assert "SUCCESS" in clean_output
    assert "ERROR" in clean_output or "FAILED" in clean_output
    assert "SUMMARY" in clean_output

    # Files are processed in alphabetical order, so we need to check which one succeeded/failed
    # The mock_run_external_process.side_effect = [0, 1] applies to files in alphabetical order
    # So "failed_device.yaml" gets 0 (success) and "success_device.yaml" gets 1 (failure)
    assert "failed_device.yaml: SUCCESS" in clean_output
    assert "success_device.yaml: FAILED" in clean_output


def test_command_update_all_empty_directory(
    tmp_path: Path,
    mock_run_external_process: Mock,
    capfd: CaptureFixture[str],
) -> None:
    """Test command_update_all with an empty directory (no YAML files)."""
    setup_core(tmp_path=tmp_path)

    assert command_update_all(MockArgs(configuration=[str(tmp_path)])) == 0
    mock_run_external_process.assert_not_called()

    captured = capfd.readouterr()
    clean_output = strip_ansi_codes(captured.out)

    assert "SUMMARY" in clean_output


def test_command_update_all_single_file(
    tmp_path: Path,
    mock_run_external_process: Mock,
    capfd: CaptureFixture[str],
) -> None:
    """Test command_update_all with a single YAML file specified."""
    yaml_file = tmp_path / "single_device.yaml"
    yaml_file.write_text("""
esphome:
  name: single_device

esp32:
  board: nodemcu-32s
""")

    setup_core(tmp_path=tmp_path)
    mock_run_external_process.return_value = 0

    assert command_update_all(MockArgs(configuration=[str(yaml_file)])) == 0

    captured = capfd.readouterr()
    clean_output = strip_ansi_codes(captured.out)

    assert "single_device.yaml" in clean_output
    assert "SUCCESS" in clean_output
    mock_run_external_process.assert_called_once()


def test_command_update_all_path_formatting_in_color_calls(
    tmp_path: Path,
    mock_run_external_process: Mock,
    capfd: CaptureFixture[str],
) -> None:
    """Test that Path objects are properly converted when passed to color() function."""
    yaml_file = tmp_path / "test-device_123.yaml"
    yaml_file.write_text("""
esphome:
  name: test-device_123

esp32:
  board: nodemcu-32s
""")

    setup_core(tmp_path=tmp_path)
    mock_run_external_process.return_value = 0

    assert command_update_all(MockArgs(configuration=[str(tmp_path)])) == 0

    captured = capfd.readouterr()
    clean_output = strip_ansi_codes(captured.out)

    assert "test-device_123.yaml" in clean_output
    assert "Processing" in clean_output
    assert "SUCCESS" in clean_output
    assert "SUMMARY" in clean_output

    # Should not have any Python error messages
    assert "TypeError" not in clean_output
    assert "can only concatenate str" not in clean_output


def test_command_clean_all_success(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test command_clean_all when writer.clean_all() succeeds."""
    args = MockArgs(configuration=["/path/to/config1", "/path/to/config2"])

    # Set logger level to capture INFO messages
    with (
        caplog.at_level(logging.INFO),
        patch("esphome.writer.clean_all") as mock_clean_all,
    ):
        result = command_clean_all(args)

        assert result == 0
        mock_clean_all.assert_called_once_with(["/path/to/config1", "/path/to/config2"])

        # Check that success message was logged
        assert "Done!" in caplog.text


def test_command_clean_all_oserror(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test command_clean_all when writer.clean_all() raises OSError."""
    args = MockArgs(configuration=["/path/to/config1"])

    # Create a mock OSError with a specific message
    mock_error = OSError("Permission denied: cannot delete directory")

    # Set logger level to capture ERROR and INFO messages
    with (
        caplog.at_level(logging.INFO),
        patch("esphome.writer.clean_all", side_effect=mock_error) as mock_clean_all,
    ):
        result = command_clean_all(args)

        assert result == 1
        mock_clean_all.assert_called_once_with(["/path/to/config1"])

        # Check that error message was logged
        assert (
            "Error cleaning all files: Permission denied: cannot delete directory"
            in caplog.text
        )
        # Should not have success message
        assert "Done!" not in caplog.text


def test_command_clean_all_oserror_no_message(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test command_clean_all when writer.clean_all() raises OSError without message."""
    args = MockArgs(configuration=["/path/to/config1"])

    # Create a mock OSError without a message
    mock_error = OSError()

    # Set logger level to capture ERROR and INFO messages
    with (
        caplog.at_level(logging.INFO),
        patch("esphome.writer.clean_all", side_effect=mock_error) as mock_clean_all,
    ):
        result = command_clean_all(args)

        assert result == 1
        mock_clean_all.assert_called_once_with(["/path/to/config1"])

        # Check that error message was logged (should show empty string for OSError without message)
        assert "Error cleaning all files:" in caplog.text
        # Should not have success message
        assert "Done!" not in caplog.text


def test_command_clean_all_args_used() -> None:
    """Test that command_clean_all uses args.configuration parameter."""
    # Test with different configuration paths
    args1 = MockArgs(configuration=["/path/to/config1"])
    args2 = MockArgs(configuration=["/path/to/config2", "/path/to/config3"])

    with patch("esphome.writer.clean_all") as mock_clean_all:
        result1 = command_clean_all(args1)
        result2 = command_clean_all(args2)

        assert result1 == 0
        assert result2 == 0
        assert mock_clean_all.call_count == 2

        # Verify the correct configuration paths were passed
        mock_clean_all.assert_any_call(["/path/to/config1"])
        mock_clean_all.assert_any_call(["/path/to/config2", "/path/to/config3"])


def test_upload_program_ota_static_ip_with_mqttip(
    mock_mqtt_get_ip: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program with static IP and MQTTIP (issue #11260).

    This tests the scenario where a device has manual_ip (static IP) configured
    and MQTT is also configured. The devices list contains both the static IP
    and "MQTTIP" magic string. This previously failed because only the first
    device was checked for MQTT resolution.
    """
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_mqtt_get_ip.return_value = ["192.168.2.50"]  # Different subnet
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "mqtt.local",
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    # Simulates choose_upload_log_host returning static IP + MQTTIP
    devices = ["192.168.1.100", "MQTTIP"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"

    # Verify MQTT was resolved
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )

    # Verify espota2.run_ota was called with both IPs
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100", "192.168.2.50"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_upload_program_ota_multiple_mqttip_resolves_once(
    mock_mqtt_get_ip: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """Test that MQTT resolution only happens once even with multiple MQTT magic strings."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    mock_mqtt_get_ip.return_value = ["192.168.2.50", "192.168.2.51"]
    mock_run_ota.return_value = (0, "192.168.2.50")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "mqtt.local",
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    # Multiple MQTT magic strings in the list
    devices = ["MQTTIP", "MQTT", "192.168.1.100"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.2.50"

    # Verify MQTT was only resolved once despite multiple MQTT magic strings
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )

    # Verify espota2.run_ota was called with all unique IPs
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.2.50", "192.168.2.51", "192.168.1.100"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


def test_upload_program_ota_mqttip_deduplication(
    mock_mqtt_get_ip: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """Test that duplicate IPs are filtered when MQTT returns same IP as static IP."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    # MQTT returns the same IP as the static IP
    mock_mqtt_get_ip.return_value = ["192.168.1.100"]
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "mqtt.local",
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    devices = ["192.168.1.100", "MQTTIP"]

    exit_code, host = upload_program(config, args, devices)

    assert exit_code == 0
    assert host == "192.168.1.100"

    # Verify MQTT was resolved
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )

    # Verify espota2.run_ota was called with deduplicated IPs (only one instance of 192.168.1.100)
    # Note: Current implementation doesn't dedupe, so we'll get the IP twice
    # This test documents current behavior - deduplication could be future enhancement
    mock_run_ota.assert_called_once()
    call_args = mock_run_ota.call_args[0]
    # Should contain both the original IP and MQTT-resolved IP (even if duplicate)
    assert "192.168.1.100" in call_args[0]


@patch("esphome.api_client.run_logs")
def test_show_logs_api_static_ip_with_mqttip(
    mock_run_logs: Mock,
    mock_mqtt_get_ip: Mock,
) -> None:
    """Test show_logs with static IP and MQTTIP (issue #11260).

    This tests the scenario where a device has manual_ip (static IP) configured
    and MQTT is also configured. The devices list contains both the static IP
    and "MQTTIP" magic string. The MQTT lookup must not block startup; it is
    handed to run_logs as a deferred resolver instead (issue #18311), while
    still being reachable as a fallback for a stale static IP.
    """
    setup_core(
        config={
            "logger": {},
            CONF_API: {},
            CONF_MQTT: {CONF_BROKER: "mqtt.local"},
        },
        platform=PLATFORM_ESP32,
    )
    mock_run_logs.return_value = 0
    mock_mqtt_get_ip.return_value = ["192.168.2.50"]

    args = MockArgs(username="user", password="pass", client_id="client")
    # Simulates choose_upload_log_host returning static IP + MQTTIP
    devices = ["192.168.1.100", "MQTTIP"]

    result = show_logs(CORE.config, args, devices)

    assert result == 0

    # The broker must not be contacted before run_logs starts
    mock_mqtt_get_ip.assert_not_called()

    # run_logs gets the static IP immediately plus a deferred MQTT resolver
    mock_run_logs.assert_called_once()
    assert mock_run_logs.call_args.args == (CORE.config, ["192.168.1.100"])
    assert mock_run_logs.call_args.kwargs["subscribe_states"] is True
    resolver = mock_run_logs.call_args.kwargs["mqtt_resolver"]

    # Invoking the resolver performs the MQTT lookup (the #11260 fallback)
    assert resolver(None) == ["192.168.2.50"]
    mock_mqtt_get_ip.assert_called_once_with(
        CORE.config, "user", "pass", "client", stop_event=None
    )


@patch("esphome.api_client.run_logs")
def test_show_logs_api_multiple_mqttip_resolves_once(
    mock_run_logs: Mock,
    mock_mqtt_get_ip: Mock,
) -> None:
    """Test that multiple MQTT magic strings collapse into one deferred resolver."""
    setup_core(
        config={
            "logger": {},
            CONF_API: {},
            CONF_MQTT: {CONF_BROKER: "mqtt.local"},
        },
        platform=PLATFORM_ESP32,
    )
    mock_run_logs.return_value = 0
    mock_mqtt_get_ip.return_value = ["192.168.2.50", "192.168.2.51"]

    args = MockArgs(username="user", password="pass", client_id="client")
    # Multiple MQTT magic strings in the list
    devices = ["MQTTIP", "192.168.1.100", "MQTT"]

    result = show_logs(CORE.config, args, devices)

    assert result == 0

    # Note: "MQTT" is a different magic string from "MQTTIP", but both defer
    # to the same single resolver; the broker is not contacted eagerly
    mock_mqtt_get_ip.assert_not_called()
    mock_run_logs.assert_called_once()
    assert mock_run_logs.call_args.args == (CORE.config, ["192.168.1.100"])

    resolver = mock_run_logs.call_args.kwargs["mqtt_resolver"]
    assert resolver(None) == ["192.168.2.50", "192.168.2.51"]
    mock_mqtt_get_ip.assert_called_once_with(
        CORE.config, "user", "pass", "client", stop_event=None
    )


def test_upload_program_ota_mqtt_timeout_fallback(
    mock_mqtt_get_ip: Mock,
    mock_run_ota: Mock,
    tmp_path: Path,
) -> None:
    """Test upload_program falls back to other devices when MQTT times out."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)

    # MQTT times out
    mock_mqtt_get_ip.side_effect = EsphomeError("Failed to find IP via MQTT")
    mock_run_ota.return_value = (0, "192.168.1.100")

    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
            }
        ],
        CONF_MQTT: {
            CONF_BROKER: "mqtt.local",
        },
    }
    args = MockArgs(username="user", password="pass", client_id="client")
    # Static IP first, MQTTIP second
    devices = ["192.168.1.100", "MQTTIP"]

    exit_code, host = upload_program(config, args, devices)

    # Should succeed using the static IP even though MQTT failed
    assert exit_code == 0
    assert host == "192.168.1.100"

    # Verify MQTT was attempted
    mock_mqtt_get_ip.assert_called_once_with(
        config, "user", "pass", "client", stop_event=None
    )

    # Verify espota2.run_ota was called with only the static IP (MQTT failed)
    expected_firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    mock_run_ota.assert_called_once_with(
        ["192.168.1.100"],
        3232,
        None,
        expected_firmware,
        OTA_TYPE_UPDATE_APP,
        None,
        **RUN_OTA_DEFAULT_KWARGS,
    )


@patch("esphome.api_client.run_logs")
def test_show_logs_api_mqtt_timeout_fallback(
    mock_run_logs: Mock,
    mock_mqtt_get_ip: Mock,
) -> None:
    """Test show_logs proceeds with the static IP when MQTT times out."""
    setup_core(
        config={
            "logger": {},
            CONF_API: {},
            CONF_MQTT: {CONF_BROKER: "mqtt.local"},
        },
        platform=PLATFORM_ESP32,
    )
    mock_run_logs.return_value = 0
    # MQTT times out
    mock_mqtt_get_ip.side_effect = EsphomeError("Failed to find IP via MQTT")

    args = MockArgs(username="user", password="pass", client_id="client")
    # Static IP first, MQTTIP second
    devices = ["192.168.1.100", "MQTTIP"]

    result = show_logs(CORE.config, args, devices)

    # Logs start on the static IP without waiting for the broker
    assert result == 0
    mock_run_logs.assert_called_once()
    assert mock_run_logs.call_args.args == (CORE.config, ["192.168.1.100"])

    # The deferred resolver owns the failure policy: it logs a warning and
    # returns no addresses so the session keeps running on the known ones
    resolver = mock_run_logs.call_args.kwargs["mqtt_resolver"]
    assert resolver(None) == []
    mock_mqtt_get_ip.assert_called_once_with(
        CORE.config, "user", "pass", "client", stop_event=None
    )


def test_detect_external_components_no_external(
    mock_get_esphome_components: Mock,
) -> None:
    """Test detect_external_components with no external components."""
    config = {
        CONF_ESPHOME: {CONF_NAME: "test_device"},
        "logger": {},
        "api": {},
    }

    result = detect_external_components(config)

    assert result == set()
    mock_get_esphome_components.assert_called_once()


def test_detect_external_components_with_external(
    mock_get_esphome_components: Mock,
) -> None:
    """Test detect_external_components detects external components."""
    config = {
        CONF_ESPHOME: {CONF_NAME: "test_device"},
        "logger": {},  # Built-in
        "api": {},  # Built-in
        "my_custom_sensor": {},  # External
        "another_custom": {},  # External
        "external_components": [],  # Special key, not a component
        "substitutions": {},  # Special key, not a component
    }

    result = detect_external_components(config)

    assert result == {"my_custom_sensor", "another_custom"}
    mock_get_esphome_components.assert_called_once()


def test_detect_external_components_filters_special_keys(
    mock_get_esphome_components: Mock,
) -> None:
    """Test detect_external_components filters out special config keys."""
    config = {
        CONF_ESPHOME: {CONF_NAME: "test_device"},
        "substitutions": {"key": "value"},
        "packages": {},
        "globals": [],
        "external_components": [],
        "<<": {},  # YAML merge key
    }

    result = detect_external_components(config)

    assert result == set()
    mock_get_esphome_components.assert_called_once()


def test_command_analyze_memory_success(
    tmp_path: Path,
    capfd: CaptureFixture[str],
    mock_write_cpp: Mock,
    mock_compile_program: Mock,
    mock_get_idedata: Mock,
    mock_get_esphome_components: Mock,
    mock_memory_analyzer_cli: Mock,
    mock_ram_strings_analyzer: Mock,
) -> None:
    """Test command_analyze_memory with successful compilation and analysis."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test_device")

    # Create firmware.elf file
    firmware_path = (
        tmp_path / ".esphome" / "build" / "test_device" / ".pioenvs" / "test_device"
    )
    firmware_path.mkdir(parents=True, exist_ok=True)
    firmware_elf = firmware_path / "firmware.elf"
    firmware_elf.write_text("mock elf file")

    # Mock idedata
    mock_idedata_obj = MagicMock(spec=toolchain.IDEData)
    mock_idedata_obj.firmware_elf_path = str(firmware_elf)
    mock_idedata_obj.objdump_path = "/path/to/objdump"
    mock_idedata_obj.readelf_path = "/path/to/readelf"
    mock_get_idedata.return_value = mock_idedata_obj

    config = {
        CONF_ESPHOME: {CONF_NAME: "test_device"},
        "logger": {},
    }

    args = MockArgs()

    result = command_analyze_memory(args, config)

    assert result == 0

    # Verify compilation was done
    mock_write_cpp.assert_called_once_with(config)
    mock_compile_program.assert_called_once_with(args, config)

    # Verify analyzer was created with correct parameters
    mock_memory_analyzer_cli.assert_called_once_with(
        str(firmware_elf),
        "/path/to/objdump",
        "/path/to/readelf",
        set(),  # No external components
        idedata=mock_get_idedata.return_value,
        id_labels={},
    )

    # Verify analysis was run
    mock_analyzer = mock_memory_analyzer_cli.return_value
    mock_analyzer.analyze.assert_called_once()
    mock_analyzer.generate_report.assert_called_once()

    # Verify RAM strings analyzer was created and run
    mock_ram_strings_analyzer.assert_called_once_with(
        str(firmware_elf),
        objdump_path="/path/to/objdump",
        platform="esp32",
    )
    mock_ram_analyzer = mock_ram_strings_analyzer.return_value
    mock_ram_analyzer.analyze.assert_called_once()
    mock_ram_analyzer.generate_report.assert_called_once()

    # Verify reports were printed
    captured = capfd.readouterr()
    assert "Mock Memory Report" in captured.out
    assert "Mock RAM Strings Report" in captured.out


def test_command_analyze_memory_with_external_components(
    tmp_path: Path,
    mock_write_cpp: Mock,
    mock_compile_program: Mock,
    mock_get_idedata: Mock,
    mock_get_esphome_components: Mock,
    mock_memory_analyzer_cli: Mock,
    mock_ram_strings_analyzer: Mock,
) -> None:
    """Test command_analyze_memory detects external components."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test_device")

    # Create firmware.elf file
    firmware_path = (
        tmp_path / ".esphome" / "build" / "test_device" / ".pioenvs" / "test_device"
    )
    firmware_path.mkdir(parents=True, exist_ok=True)
    firmware_elf = firmware_path / "firmware.elf"
    firmware_elf.write_text("mock elf file")

    # Mock idedata
    mock_idedata_obj = MagicMock(spec=toolchain.IDEData)
    mock_idedata_obj.firmware_elf_path = str(firmware_elf)
    mock_idedata_obj.objdump_path = "/path/to/objdump"
    mock_idedata_obj.readelf_path = "/path/to/readelf"
    mock_get_idedata.return_value = mock_idedata_obj

    config = {
        CONF_ESPHOME: {CONF_NAME: "test_device"},
        "logger": {},
        "my_custom_component": {"param": "value"},  # External component
        "external_components": [{"source": "github://user/repo"}],  # Not a component
    }

    args = MockArgs()

    result = command_analyze_memory(args, config)

    assert result == 0

    # Verify analyzer was created with external components detected
    mock_memory_analyzer_cli.assert_called_once_with(
        str(firmware_elf),
        "/path/to/objdump",
        "/path/to/readelf",
        {"my_custom_component"},  # External component detected
        idedata=mock_get_idedata.return_value,
        id_labels={},
    )


def test_command_analyze_memory_write_cpp_fails(
    tmp_path: Path,
    mock_write_cpp: Mock,
) -> None:
    """Test command_analyze_memory when write_cpp fails."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test_device")

    config = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    args = MockArgs()

    mock_write_cpp.return_value = 1  # Failure

    result = command_analyze_memory(args, config)

    assert result == 1
    mock_write_cpp.assert_called_once_with(config)


def test_command_analyze_memory_compile_fails(
    tmp_path: Path,
    mock_write_cpp: Mock,
    mock_compile_program: Mock,
) -> None:
    """Test command_analyze_memory when compilation fails."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test_device")

    config = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    args = MockArgs()

    mock_compile_program.return_value = 1  # Compilation failed

    result = command_analyze_memory(args, config)

    assert result == 1
    mock_write_cpp.assert_called_once_with(config)
    mock_compile_program.assert_called_once_with(args, config)


def test_command_analyze_memory_no_idedata(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    mock_write_cpp: Mock,
    mock_compile_program: Mock,
    mock_get_idedata: Mock,
) -> None:
    """Test command_analyze_memory when idedata cannot be retrieved."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test_device")

    config = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    args = MockArgs()

    mock_get_idedata.return_value = None  # Failed to get idedata

    with caplog.at_level(logging.ERROR):
        result = command_analyze_memory(args, config)

    assert result == 1
    assert "Failed to get IDE data for memory analysis" in caplog.text


@pytest.fixture
def mock_compile_build_info_run_compile() -> Generator[Mock]:
    """Mock toolchain.run_compile for build_info tests."""
    with patch("esphome.platformio.toolchain.run_compile", return_value=0) as mock:
        yield mock


@pytest.fixture
def mock_compile_build_info_get_idedata() -> Generator[Mock]:
    """Mock toolchain.get_idedata for build_info tests."""
    mock_idedata = MagicMock()
    with patch(
        "esphome.platformio.toolchain.get_idedata", return_value=mock_idedata
    ) as mock:
        yield mock


def _setup_build_info_test(
    tmp_path: Path,
    *,
    create_firmware: bool = True,
    create_build_info: bool = True,
    build_info_content: str | None = None,
    firmware_first: bool = False,
) -> tuple[Path, Path]:
    """Set up build directory structure for build_info tests.

    Args:
        tmp_path: Temporary directory path.
        create_firmware: Whether to create firmware.bin file.
        create_build_info: Whether to create build_info.json file.
        build_info_content: Custom content for build_info.json, or None for default.
        firmware_first: If True, create firmware before build_info (makes firmware older).

    Returns:
        Tuple of (build_info_path, firmware_path).
    """
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test_device")

    build_path = tmp_path / ".esphome" / "build" / "test_device"
    pioenvs_path = build_path / ".pioenvs" / "test_device"
    pioenvs_path.mkdir(parents=True, exist_ok=True)

    build_info_path = build_path / "build_info.json"
    firmware_path = pioenvs_path / "firmware.bin"

    default_build_info = json.dumps(
        {
            "config_hash": 0x12345678,
            "build_time": int(time.time()),
            "build_time_str": "Dec 13 2025, 12:00:00",
            "esphome_version": "2025.1.0",
        }
    )

    def create_build_info_file() -> None:
        if create_build_info:
            content = (
                build_info_content
                if build_info_content is not None
                else default_build_info
            )
            build_info_path.write_text(content)

    def create_firmware_file() -> None:
        if create_firmware:
            firmware_path.write_bytes(b"fake firmware")

    if firmware_first:
        create_firmware_file()
        time.sleep(0.01)  # Ensure different timestamps
        create_build_info_file()
    else:
        create_build_info_file()
        time.sleep(0.01)  # Ensure different timestamps
        create_firmware_file()

    return build_info_path, firmware_path


def test_compile_program_quietly_ignores_skip_bootloader_elsewhere(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A full build is always safe; orchestrators cannot see YAML overrides."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test_device")
    CORE.skip_bootloader = True

    config: dict[str, Any] = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    with (
        patch(
            "esphome.components.esp8266.check_rosetta",
            side_effect=EsphomeError("stop here"),
        ),
        pytest.raises(EsphomeError, match="stop here"),
        caplog.at_level("DEBUG"),
    ):
        compile_program(MockArgs(), config)

    assert [
        r.levelno for r in caplog.records if "--skip-bootloader ignored" in r.message
    ] == [logging.DEBUG]
    assert CORE.skip_bootloader is False


def test_compile_program_esp8266_runs_rosetta_check(tmp_path: Path) -> None:
    """Test that compile_program runs the Rosetta preflight for ESP8266 targets."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test_device")

    config: dict[str, Any] = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    args = MockArgs()

    with (
        patch(
            "esphome.components.esp8266.check_rosetta",
            side_effect=EsphomeError("Rosetta 2 is not installed"),
        ) as mock_check,
        pytest.raises(EsphomeError, match="Rosetta 2 is not installed"),
    ):
        compile_program(args, config)

    mock_check.assert_called_once()


def test_compile_program_esp8266_native_skips_rosetta_check(tmp_path: Path) -> None:
    """The native toolchain has an arm64 macOS build, so nothing is probed."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test_device")
    CORE.toolchain = Toolchain.ARDUINO

    config: dict[str, Any] = {CONF_ESPHOME: {CONF_NAME: "test_device"}}

    with (
        patch("esphome.components.esp8266.check_rosetta") as mock_check,
        patch(
            "esphome.components.esp8266.run_compile",
            side_effect=EsphomeError("compile reached"),
        ),
        pytest.raises(EsphomeError, match="compile reached"),
    ):
        compile_program(MockArgs(), config)

    mock_check.assert_not_called()


def test_compile_program_skips_rosetta_check_on_other_platforms(
    tmp_path: Path,
    mock_compile_build_info_run_compile: Mock,
    mock_compile_build_info_get_idedata: Mock,
) -> None:
    """Test that the Rosetta preflight does not run for non-ESP8266 targets."""
    _setup_build_info_test(tmp_path, firmware_first=True)

    config: dict[str, Any] = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    args = MockArgs()

    with patch("esphome.components.esp8266.check_rosetta") as mock_check:
        result = compile_program(args, config)

    assert result == 0
    mock_check.assert_not_called()


def test_compile_program_emits_build_info_when_firmware_rebuilt(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    mock_compile_build_info_run_compile: Mock,
    mock_compile_build_info_get_idedata: Mock,
) -> None:
    """Test that compile_program logs build_info when firmware is rebuilt."""
    _setup_build_info_test(tmp_path, firmware_first=False)

    config: dict[str, Any] = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    args = MockArgs()

    with caplog.at_level(logging.INFO):
        result = compile_program(args, config)

    assert result == 0
    assert "Build Info: config_hash=0x12345678" in caplog.text


def test_compile_program_no_build_info_when_firmware_not_rebuilt(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    mock_compile_build_info_run_compile: Mock,
    mock_compile_build_info_get_idedata: Mock,
) -> None:
    """Test that compile_program doesn't log build_info when firmware wasn't rebuilt."""
    _setup_build_info_test(tmp_path, firmware_first=True)

    config: dict[str, Any] = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    args = MockArgs()

    with caplog.at_level(logging.INFO):
        result = compile_program(args, config)

    assert result == 0
    assert "Build Info:" not in caplog.text


def test_compile_program_no_build_info_when_firmware_missing(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    mock_compile_build_info_run_compile: Mock,
    mock_compile_build_info_get_idedata: Mock,
) -> None:
    """Test that compile_program doesn't log build_info when firmware.bin doesn't exist."""
    _setup_build_info_test(tmp_path, create_firmware=False)

    config: dict[str, Any] = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    args = MockArgs()

    with caplog.at_level(logging.INFO):
        result = compile_program(args, config)

    assert result == 0
    assert "Build Info:" not in caplog.text


def test_compile_program_no_build_info_when_json_missing(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    mock_compile_build_info_run_compile: Mock,
    mock_compile_build_info_get_idedata: Mock,
) -> None:
    """Test that compile_program doesn't log build_info when build_info.json doesn't exist."""
    _setup_build_info_test(tmp_path, create_build_info=False)

    config: dict[str, Any] = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    args = MockArgs()

    with caplog.at_level(logging.INFO):
        result = compile_program(args, config)

    assert result == 0
    assert "Build Info:" not in caplog.text


def test_compile_program_no_build_info_when_json_invalid(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    mock_compile_build_info_run_compile: Mock,
    mock_compile_build_info_get_idedata: Mock,
) -> None:
    """Test that compile_program doesn't log build_info when build_info.json is invalid."""
    _setup_build_info_test(tmp_path, build_info_content="not valid json {{{")

    config: dict[str, Any] = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    args = MockArgs()

    with caplog.at_level(logging.DEBUG):
        result = compile_program(args, config)

    assert result == 0
    assert "Build Info:" not in caplog.text


def test_compile_program_no_build_info_when_json_missing_keys(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    mock_compile_build_info_run_compile: Mock,
    mock_compile_build_info_get_idedata: Mock,
) -> None:
    """Test that compile_program doesn't log build_info when build_info.json is missing required keys."""
    _setup_build_info_test(
        tmp_path, build_info_content=json.dumps({"build_time": 1234567890})
    )

    config: dict[str, Any] = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    args = MockArgs()

    with caplog.at_level(logging.INFO):
        result = compile_program(args, config)

    assert result == 0
    assert "Build Info:" not in caplog.text


# Tests for run_miniterm serial log batching


# Sentinel to signal end of mock serial data (raises SerialException)
MOCK_SERIAL_END = object()


class MockSerial:
    """Mock serial port for testing run_miniterm."""

    def __init__(self, chunks: list[bytes | object]) -> None:
        """Initialize with a list of chunks to return from read().

        Args:
            chunks: List of byte chunks to return sequentially.
                    Use MOCK_SERIAL_END sentinel to signal end of data.
                    Empty bytes b"" simulate timeout (no data available).
        """
        self.chunks = list(chunks)
        self.chunk_index = 0
        self.baudrate = 0
        self.port = ""
        self.dtr = True
        self.rts = True
        self.timeout = 0.1
        self._is_open = False

    def __enter__(self) -> Self:
        self._is_open = True
        return self

    def __exit__(self, *args: object) -> None:
        self._is_open = False

    @property
    def in_waiting(self) -> int:
        """Return number of bytes available."""
        if self.chunk_index < len(self.chunks):
            chunk = self.chunks[self.chunk_index]
            if chunk is MOCK_SERIAL_END:
                return 0
            return len(chunk)  # type: ignore[arg-type]
        return 0

    def read(self, size: int = 1) -> bytes:
        """Read up to size bytes from the current chunk.

        This method respects the size argument and keeps any unconsumed
        bytes in the current chunk so that subsequent calls to in_waiting
        and read see the remaining data.
        """
        if self.chunk_index < len(self.chunks):
            chunk = self.chunks[self.chunk_index]
            if chunk is MOCK_SERIAL_END:
                # Sentinel means we're done - simulate port closed
                raise serial.SerialException("Port closed")
            # Respect the requested size and keep any remaining bytes
            if size <= 0:
                return b""
            data = chunk[:size]  # type: ignore[index]
            remaining = chunk[size:]  # type: ignore[index]
            if remaining:
                # Keep remaining bytes for the next read
                self.chunks[self.chunk_index] = remaining  # type: ignore[assignment]
            else:
                # Entire chunk consumed; advance to the next one
                self.chunk_index += 1
            return data  # type: ignore[return-value]
        raise serial.SerialException("Port closed")


def test_run_miniterm_batches_lines_with_same_timestamp(
    capfd: CaptureFixture[str],
) -> None:
    """Test that lines from the same chunk get the same timestamp."""
    # Simulate receiving multiple log lines in a single chunk
    # This is how data arrives over USB - many lines at once
    chunk = b"[I][app:100]: Line 1\r\n[I][app:100]: Line 2\r\n[I][app:100]: Line 3\r\n"

    mock_serial = MockSerial([chunk, MOCK_SERIAL_END])

    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: PLATFORM_ESP32}
    config = {
        CONF_LOGGER: {
            CONF_BAUD_RATE: 115200,
            "deassert_rts_dtr": False,
        }
    }
    args = MockArgs()

    with (
        patch("serial.Serial", return_value=mock_serial),
        patch.object(esp32, "process_stacktrace") as mock_bt,
    ):
        mock_bt.return_value = False
        result = run_miniterm(config, "/dev/ttyUSB0", args)

    assert result == 0

    captured = capfd.readouterr()
    lines = [line for line in captured.out.strip().split("\n") if line]

    # All 3 lines should have the same timestamp (first 13 chars like "[HH:MM:SS.mmm]")
    assert len(lines) == 3
    timestamps = [line[:13] for line in lines]
    assert timestamps[0] == timestamps[1] == timestamps[2], (
        f"Lines from same chunk should have same timestamp: {timestamps}"
    )


def test_run_miniterm_analyzer_import_failure_keeps_streaming(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A broken platform import must not stop serial log streaming.

    The decoder resolves lazily, so a crash-shaped line has to arrive
    before the import is attempted at all.
    """
    mock_serial = MockSerial([b"PC: 0x40104960\r\n", MOCK_SERIAL_END])

    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: PLATFORM_ESP32}
    config = {
        CONF_LOGGER: {
            CONF_BAUD_RATE: 115200,
            "deassert_rts_dtr": False,
        }
    }
    args = MockArgs()

    with (
        caplog.at_level("INFO", logger="esphome.platform_hooks"),
        patch("serial.Serial", return_value=mock_serial),
        patch(
            "esphome.platform_hooks.get_platform_hook",
            side_effect=ImportError("broken platform package"),
        ),
    ):
        result = run_miniterm(config, "/dev/ttyUSB0", args)

    assert result == 0
    # A broken package is distinguishable from a plain capability gap.
    assert "failed to import: broken platform package" in caplog.text


def test_run_miniterm_no_stacktrace_analyzer(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Platforms without a stacktrace analyzer log an info and stream anyway."""
    mock_serial = MockSerial([b"[I][app:100]: Line 1\r\n", MOCK_SERIAL_END])

    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: PLATFORM_HOST}
    config = {
        CONF_LOGGER: {
            CONF_BAUD_RATE: 115200,
            "deassert_rts_dtr": False,
        }
    }
    args = MockArgs()

    with (
        caplog.at_level("INFO", logger="esphome.platform_hooks"),
        patch("serial.Serial", return_value=mock_serial),
    ):
        result = run_miniterm(config, "/dev/ttyUSB0", args)

    assert result == 0
    assert "Stacktrace analysis is unavailable" in caplog.text


def test_run_miniterm_different_chunks_different_timestamps(
    capfd: CaptureFixture[str],
) -> None:
    """Test that lines from different chunks can have different timestamps."""
    # Two separate chunks - could have different timestamps
    chunk1 = b"[I][app:100]: Chunk 1 Line\r\n"
    chunk2 = b"[I][app:100]: Chunk 2 Line\r\n"

    mock_serial = MockSerial([chunk1, chunk2, MOCK_SERIAL_END])

    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: PLATFORM_ESP32}
    config = {
        CONF_LOGGER: {
            CONF_BAUD_RATE: 115200,
            "deassert_rts_dtr": False,
        }
    }
    args = MockArgs()

    with (
        patch("serial.Serial", return_value=mock_serial),
        patch.object(esp32, "process_stacktrace") as mock_bt,
    ):
        mock_bt.return_value = False
        result = run_miniterm(config, "/dev/ttyUSB0", args)

    assert result == 0

    captured = capfd.readouterr()
    lines = [line for line in captured.out.strip().split("\n") if line]
    assert len(lines) == 2


def test_run_miniterm_handles_split_lines() -> None:
    """Test that partial lines are buffered until complete."""
    # Line split across two chunks
    chunk1 = b"[I][app:100]: Start of "
    chunk2 = b"line\r\n"

    mock_serial = MockSerial([chunk1, chunk2, MOCK_SERIAL_END])

    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: PLATFORM_ESP32}
    config = {
        CONF_LOGGER: {
            CONF_BAUD_RATE: 115200,
            "deassert_rts_dtr": False,
        }
    }
    args = MockArgs()

    with (
        patch("serial.Serial", return_value=mock_serial),
        patch.object(esp32, "process_stacktrace") as mock_bt,
        patch("esphome.__main__.safe_print") as mock_print,
    ):
        mock_bt.return_value = False
        run_miniterm(config, "/dev/ttyUSB0", args)

    # Should have printed exactly one complete line
    assert mock_print.call_count == 1
    printed_line = mock_print.call_args[0][0]
    assert "Start of line" in printed_line


def test_run_miniterm_backtrace_state_maintained() -> None:
    """Test that backtrace_state is properly maintained across lines.

    ESP8266 backtraces span multiple lines between >>>stack>>> and <<<stack<<<.
    The backtrace_state must persist correctly when lines arrive in the same chunk.
    """
    # Simulate ESP8266 multi-line backtrace arriving in a single chunk
    backtrace_chunk = (
        b">>>stack>>>\r\n"
        b"3ffffe90:  40220ef8 b66aa8c0 3fff0a4c 40204c84\r\n"
        b"3ffffea0:  00000005 0000a635 3fff191c 4020413c\r\n"
        b"<<<stack<<<\r\n"
    )

    mock_serial = MockSerial([backtrace_chunk, MOCK_SERIAL_END])

    # An esp8266 dump on an esp8266 session; the platform-scoped gate
    # would rightly never resolve esp32's decoder for these lines.
    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: PLATFORM_ESP8266}
    config = {
        CONF_LOGGER: {
            CONF_BAUD_RATE: 115200,
            "deassert_rts_dtr": False,
        }
    }
    args = MockArgs()

    backtrace_states: list[tuple[str, bool]] = []

    def track_backtrace_state(
        config: dict[str, Any], line: str, backtrace_state: bool
    ) -> bool:
        """Track the backtrace_state progression."""
        backtrace_states.append((line, backtrace_state))
        # Simulate actual behavior
        if ">>>stack>>>" in line:
            return True
        if "<<<stack<<<" in line:
            return False
        return backtrace_state

    with (
        patch("serial.Serial", return_value=mock_serial),
        patch.object(
            esp8266,
            "process_stacktrace",
            side_effect=track_backtrace_state,
        ),
    ):
        run_miniterm(config, "/dev/ttyUSB0", args)

    # Verify the state progression
    assert len(backtrace_states) == 4

    # Line 1: >>>stack>>> - state should be False (before processing)
    assert ">>>stack>>>" in backtrace_states[0][0]
    assert backtrace_states[0][1] is False

    # Line 2: stack data - state should be True (after >>>stack>>>)
    assert "40220ef8" in backtrace_states[1][0]
    assert backtrace_states[1][1] is True

    # Line 3: more stack data - state should be True
    assert "4020413c" in backtrace_states[2][0]
    assert backtrace_states[2][1] is True

    # Line 4: <<<stack<<< - state should be True (before processing end marker)
    assert "<<<stack<<<" in backtrace_states[3][0]
    assert backtrace_states[3][1] is True


def test_run_miniterm_decoder_failure_keeps_streaming(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A decoder exception must not kill serial streaming.

    This is the serial path's gain from sharing LogLineProcessor: before
    the lift a decoder exception propagated out of the read loop.
    """
    chunk = b"PC: 0x4010496e\r\nBT0: 0x4010496e\r\nstill streaming\r\n"
    mock_serial = MockSerial([chunk, MOCK_SERIAL_END])

    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: PLATFORM_ESP32}
    config = {
        CONF_LOGGER: {
            CONF_BAUD_RATE: 115200,
            "deassert_rts_dtr": False,
        }
    }
    args = MockArgs()

    decoder = Mock(side_effect=EsphomeError("no idedata"))
    with (
        patch("serial.Serial", return_value=mock_serial),
        patch.object(esp32, "process_stacktrace", decoder),
    ):
        run_miniterm(config, "/dev/ttyUSB0", args)

    # The failure is contained and latched; streaming continued to EOF.
    assert decoder.call_count == 1
    assert "Crash trace decoding unavailable" in caplog.text


def test_run_miniterm_handles_empty_reads(
    capfd: CaptureFixture[str],
) -> None:
    """Test that empty reads (timeouts) are handled correctly.

    When read() returns empty bytes, the code should continue waiting
    for more data without processing anything.
    """
    # Simulate: empty read (timeout), then data, then empty read, then end
    chunk = b"[I][app:100]: Test line\r\n"

    mock_serial = MockSerial([b"", chunk, b"", MOCK_SERIAL_END])

    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: PLATFORM_ESP32}
    config = {
        CONF_LOGGER: {
            CONF_BAUD_RATE: 115200,
            "deassert_rts_dtr": False,
        }
    }
    args = MockArgs()

    with (
        patch("serial.Serial", return_value=mock_serial),
        patch.object(esp32, "process_stacktrace") as mock_bt,
    ):
        mock_bt.return_value = False
        result = run_miniterm(config, "/dev/ttyUSB0", args)

    assert result == 0

    captured = capfd.readouterr()
    lines = [line for line in captured.out.strip().split("\n") if line]
    # Should have exactly one line despite empty reads
    assert len(lines) == 1
    assert "Test line" in lines[0]


def test_run_miniterm_no_logger_returns_early(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test that run_miniterm returns early if logger is not configured."""
    config: dict[str, Any] = {}  # No logger config
    args = MockArgs()

    with caplog.at_level(logging.INFO):
        result = run_miniterm(config, "/dev/ttyUSB0", args)

    assert result == 1
    assert "Logger is not enabled" in caplog.text


def test_run_miniterm_baud_rate_zero_returns_early(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test that run_miniterm returns early if baud_rate is 0."""
    config = {
        CONF_LOGGER: {
            CONF_BAUD_RATE: 0,
            "deassert_rts_dtr": False,
        }
    }
    args = MockArgs()

    with caplog.at_level(logging.INFO):
        result = run_miniterm(config, "/dev/ttyUSB0", args)

    assert result == 1
    assert "UART logging is disabled" in caplog.text


def test_run_miniterm_buffer_limit_prevents_unbounded_growth() -> None:
    """Test that buffer is limited to prevent unbounded memory growth.

    If a device sends data without newlines, the buffer should be truncated
    to SERIAL_BUFFER_MAX_SIZE to prevent memory exhaustion.
    """
    # Use a small buffer limit for testing
    test_buffer_limit = 100

    # Create data larger than the limit without newlines
    large_data_no_newline = b"X" * 150  # 150 bytes, no newline
    final_line = b"END\r\n"

    mock_serial = MockSerial([large_data_no_newline, final_line, MOCK_SERIAL_END])

    CORE.data[KEY_CORE] = {KEY_TARGET_PLATFORM: PLATFORM_ESP32}
    config = {
        CONF_LOGGER: {
            CONF_BAUD_RATE: 115200,
            "deassert_rts_dtr": False,
        }
    }
    args = MockArgs()

    with (
        patch("serial.Serial", return_value=mock_serial),
        patch.object(esp32, "process_stacktrace") as mock_bt,
        patch("esphome.__main__.safe_print") as mock_print,
        patch("esphome.__main__.SERIAL_BUFFER_MAX_SIZE", test_buffer_limit),
    ):
        mock_bt.return_value = False
        run_miniterm(config, "/dev/ttyUSB0", args)

    # Should have printed exactly one line
    assert mock_print.call_count == 1
    printed_line = mock_print.call_args[0][0]

    # The line should contain "END" and some X's, but not all 150 X's
    # because the buffer was truncated
    assert "END" in printed_line
    assert "X" in printed_line
    # Verify truncation happened - we shouldn't have all 150 X's
    # The buffer logic is:
    # 1. Add 150 X's -> buffer = 150 bytes -> truncate to last 100 = 100 X's
    # 2. Add "END\r\n" (5 bytes) -> buffer = 105 bytes -> truncate to last 100
    #    = 95 X's + "END\r\n"
    # 3. Find newline, extract line = "95 X's + END"
    x_count = printed_line.count("X")
    assert x_count < 150, f"Expected truncation but got {x_count} X's"
    assert x_count == 95, f"Expected 95 X's after truncation but got {x_count}"


def test_run_esphome_multiple_configs_with_secrets(
    tmp_path: Path,
    mock_run_external_process: Mock,
    capfd: CaptureFixture[str],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test run_esphome with multiple configs and secrets file.

    Verifies:
    - Multiple configs use subprocess isolation
    - Secrets files are skipped with warning
    - Secrets files don't appear in summary
    """
    # Create two config files and a secrets file
    yaml_file1 = tmp_path / "device1.yaml"
    yaml_file1.write_text("""
esphome:
  name: device1

esp32:
  board: nodemcu-32s
""")
    yaml_file2 = tmp_path / "device2.yaml"
    yaml_file2.write_text("""
esphome:
  name: device2

esp32:
  board: nodemcu-32s
""")
    secrets_file = tmp_path / "secrets.yaml"
    secrets_file.write_text("wifi_password: secret123\n")

    setup_core(tmp_path=tmp_path)
    mock_run_external_process.return_value = 0

    # run_esphome expects argv[0] to be the program name (gets sliced off by parse_args)
    with caplog.at_level(logging.WARNING):
        result = run_esphome(
            ["esphome", "compile", str(yaml_file1), str(secrets_file), str(yaml_file2)]
        )

    assert result == 0

    # Check secrets file was skipped with warning
    assert "Skipping secrets file" in caplog.text
    assert "secrets.yaml" in caplog.text

    captured = capfd.readouterr()
    clean_output = strip_ansi_codes(captured.out)

    # Both config files should be processed
    assert "device1.yaml" in clean_output
    assert "device2.yaml" in clean_output
    assert "SUMMARY" in clean_output

    # Secrets should not appear in summary
    summary_section = (
        clean_output.split("SUMMARY")[1] if "SUMMARY" in clean_output else ""
    )
    assert "secrets.yaml" not in summary_section


# --- command_bundle tests ---


def test_command_bundle_list_only(
    tmp_path: Path,
    capsys: CaptureFixture[str],
) -> None:
    """Test command_bundle with --list-only prints files and returns 0."""
    mock_files = [
        BundleFile(path="device.yaml", source=tmp_path / "device.yaml"),
        BundleFile(path="secrets.yaml", source=tmp_path / "secrets.yaml"),
        BundleFile(path="common/base.yaml", source=tmp_path / "common" / "base.yaml"),
    ]

    args = MockArgs(list_only=True)
    config: dict[str, Any] = {}

    mock_creator = MagicMock()
    mock_creator.discover_files.return_value = mock_files

    with patch("esphome.bundle.ConfigBundleCreator", return_value=mock_creator):
        result = command_bundle(args, config)

    assert result == 0
    captured = capsys.readouterr()
    # Files should be printed in sorted order
    assert "common/base.yaml" in captured.out
    assert "device.yaml" in captured.out
    assert "secrets.yaml" in captured.out


def test_command_bundle_list_only_empty(
    tmp_path: Path,
    capsys: CaptureFixture[str],
) -> None:
    """Test command_bundle --list-only with no files discovered."""
    args = MockArgs(list_only=True)
    config: dict[str, Any] = {}

    mock_creator = MagicMock()
    mock_creator.discover_files.return_value = []

    with patch("esphome.bundle.ConfigBundleCreator", return_value=mock_creator):
        result = command_bundle(args, config)

    assert result == 0


def test_command_bundle_creates_archive(tmp_path: Path) -> None:
    """Test command_bundle creates archive at default output path."""
    CORE.config_path = tmp_path / "mydevice.yaml"

    mock_result = BundleResult(
        data=b"fake-tar-gz-data",
        manifest={"manifest_version": 1},
        files=[BundleFile(path="mydevice.yaml", source=tmp_path / "mydevice.yaml")],
    )

    args = MockArgs()
    config: dict[str, Any] = {}

    mock_creator = MagicMock()
    mock_creator.create_bundle.return_value = mock_result

    with patch("esphome.bundle.ConfigBundleCreator", return_value=mock_creator):
        result = command_bundle(args, config)

    assert result == 0
    output_path = tmp_path / f"mydevice{BUNDLE_EXTENSION}"
    assert output_path.exists()
    assert output_path.read_bytes() == b"fake-tar-gz-data"


def test_command_bundle_custom_output(tmp_path: Path) -> None:
    """Test command_bundle with -o custom output path."""
    custom_output = tmp_path / "output" / "custom.esphomebundle.tar.gz"
    mock_result = BundleResult(
        data=b"custom-output-data",
        manifest={"manifest_version": 1},
        files=[BundleFile(path="mydevice.yaml", source=tmp_path / "mydevice.yaml")],
    )

    args = MockArgs(output=str(custom_output))
    config: dict[str, Any] = {}

    mock_creator = MagicMock()
    mock_creator.create_bundle.return_value = mock_result

    with patch("esphome.bundle.ConfigBundleCreator", return_value=mock_creator):
        result = command_bundle(args, config)

    assert result == 0
    assert custom_output.exists()
    assert custom_output.read_bytes() == b"custom-output-data"


def test_command_bundle_creates_parent_dirs(tmp_path: Path) -> None:
    """Test command_bundle creates parent directories for output path."""
    nested_output = tmp_path / "deep" / "nested" / "dir" / "out.tar.gz"
    mock_result = BundleResult(
        data=b"data",
        manifest={"manifest_version": 1},
        files=[BundleFile(path="mydevice.yaml", source=tmp_path / "mydevice.yaml")],
    )

    args = MockArgs(output=str(nested_output))
    config: dict[str, Any] = {}

    mock_creator = MagicMock()
    mock_creator.create_bundle.return_value = mock_result

    with patch("esphome.bundle.ConfigBundleCreator", return_value=mock_creator):
        result = command_bundle(args, config)

    assert result == 0
    assert nested_output.exists()


def test_command_bundle_logs_info(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Test command_bundle logs bundle creation info."""
    CORE.config_path = tmp_path / "mydevice.yaml"

    mock_result = BundleResult(
        data=b"x" * 2048,
        manifest={"manifest_version": 1},
        files=[
            BundleFile(path="mydevice.yaml", source=tmp_path / "mydevice.yaml"),
            BundleFile(path="secrets.yaml", source=tmp_path / "secrets.yaml"),
        ],
    )

    args = MockArgs()
    config: dict[str, Any] = {}

    mock_creator = MagicMock()
    mock_creator.create_bundle.return_value = mock_result

    with (
        patch("esphome.bundle.ConfigBundleCreator", return_value=mock_creator),
        caplog.at_level(logging.INFO),
    ):
        result = command_bundle(args, config)

    assert result == 0
    assert "Bundle created" in caplog.text
    assert "2 files" in caplog.text
    assert "2.0 KB" in caplog.text


def test_run_esphome_bundle_detection(tmp_path: Path) -> None:
    """Test run_esphome detects .esphomebundle.tar.gz and extracts it."""
    bundle_path = tmp_path / f"device{BUNDLE_EXTENSION}"
    bundle_path.write_bytes(b"fake-bundle")

    extracted_yaml = tmp_path / "extracted" / "device.yaml"

    with (
        patch(
            "esphome.bundle.prepare_bundle_for_compile",
            return_value=extracted_yaml,
        ) as mock_prepare,
        patch("esphome.config.read_config", return_value=None),
    ):
        result = run_esphome(["esphome", "compile", str(bundle_path)])

    mock_prepare.assert_called_once_with(bundle_path)
    # read_config returns None → exit code 2
    assert result == 2


def test_run_esphome_rotate_key_refuses_a_bundle(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """The edits would land in an extracted copy that the next run replaces."""
    bundle_path = tmp_path / f"device{BUNDLE_EXTENSION}"
    bundle_path.write_bytes(b"fake-bundle")
    with patch("esphome.bundle.prepare_bundle_for_compile") as mock_prepare:
        result = run_esphome(["esphome", "rotate-key", str(bundle_path)])
    mock_prepare.assert_not_called()
    assert result == 1
    assert "run it on the source configuration" in caplog.text


def test_run_esphome_non_bundle_skips_extraction(tmp_path: Path) -> None:
    """Test run_esphome does not extract for regular .yaml files."""
    yaml_file = tmp_path / "device.yaml"
    yaml_file.write_text("esphome:\n  name: test\n")

    with (
        patch("esphome.bundle.prepare_bundle_for_compile") as mock_prepare,
        patch("esphome.config.read_config", return_value=None),
    ):
        result = run_esphome(["esphome", "compile", str(yaml_file)])

    mock_prepare.assert_not_called()
    assert result == 2


@pytest.mark.parametrize(
    ("command", "expected_skip"),
    [
        ("logs", True),
        ("clean", True),
        ("compile", False),
        ("config", False),
        ("run", False),
        ("clean-mqtt", False),
    ],
)
def test_run_esphome_skip_external_update_per_command(
    tmp_path: Path, command: str, expected_skip: bool
) -> None:
    """read_config is invoked with skip_external_update=True only for commands
    that don't need fresh external components (logs, clean)."""
    yaml_file = tmp_path / "device.yaml"
    yaml_file.write_text("esphome:\n  name: test\n")

    with patch("esphome.config.read_config", return_value=None) as mock_read:
        run_esphome(["esphome", command, str(yaml_file)])

    mock_read.assert_called_once()
    assert mock_read.call_args.kwargs["skip_external_update"] is expected_skip


@pytest.mark.parametrize(
    ("argv_extra", "expected"),
    [(["--no-defaults"], True), ([], False)],
)
def test_run_esphome_snapshot_user_config_only_for_no_defaults(
    tmp_path: Path, argv_extra: list[str], expected: bool
) -> None:
    """read_config is invoked with snapshot_user_config=True only when the
    config command is run with --no-defaults; otherwise the expensive deep
    copy is skipped."""
    yaml_file = tmp_path / "device.yaml"
    yaml_file.write_text("esphome:\n  name: test\n")

    with patch("esphome.config.read_config", return_value=None) as mock_read:
        run_esphome(["esphome", "config", str(yaml_file), *argv_extra])

    mock_read.assert_called_once()
    assert mock_read.call_args.kwargs["snapshot_user_config"] is expected


def test_get_configured_xtal_freq_reads_sdkconfig(tmp_path: Path) -> None:
    """Test reading XTAL_FREQ from sdkconfig."""
    CORE.name = "test-device"
    CORE.build_path = tmp_path
    sdkconfig = tmp_path / "sdkconfig.test-device"
    sdkconfig.write_text(
        "CONFIG_SOC_XTAL_SUPPORT_26M=y\nCONFIG_XTAL_FREQ=26\nCONFIG_XTAL_FREQ_26=y\n"
    )
    assert _get_configured_xtal_freq() == 26


def test_get_configured_xtal_freq_default_40(tmp_path: Path) -> None:
    """Test reading default 40MHz XTAL_FREQ from sdkconfig."""
    CORE.name = "test-device"
    CORE.build_path = tmp_path
    sdkconfig = tmp_path / "sdkconfig.test-device"
    sdkconfig.write_text("CONFIG_XTAL_FREQ=40\nCONFIG_XTAL_FREQ_40=y\n")
    assert _get_configured_xtal_freq() == 40


def test_get_configured_xtal_freq_missing_file(tmp_path: Path) -> None:
    """Test that missing sdkconfig returns None."""
    CORE.name = "test-device"
    CORE.build_path = tmp_path
    assert _get_configured_xtal_freq() is None


def test_get_configured_xtal_freq_no_xtal_line(tmp_path: Path) -> None:
    """Test that sdkconfig without XTAL_FREQ returns None."""
    CORE.name = "test-device"
    CORE.build_path = tmp_path
    sdkconfig = tmp_path / "sdkconfig.test-device"
    sdkconfig.write_text("CONFIG_OTHER=123\n")
    assert _get_configured_xtal_freq() is None


def test_crystal_freq_callback_mismatch() -> None:
    """Test callback returns warning on crystal frequency mismatch."""
    callback = _make_crystal_freq_callback(40)
    result = callback("Crystal frequency:  26MHz")
    assert result is not None
    assert "26MHz" in result
    assert "40MHz" in result
    assert "CONFIG_XTAL_FREQ_26" in result


def test_crystal_freq_callback_match() -> None:
    """Test callback returns None when frequencies match."""
    callback = _make_crystal_freq_callback(40)
    result = callback("Crystal frequency:  40MHz")
    assert result is None


def test_crystal_freq_callback_no_crystal_line() -> None:
    """Test callback returns None for unrelated lines."""
    callback = _make_crystal_freq_callback(40)
    assert callback("Chip type: ESP8684H") is None
    assert callback("MAC: a0:b7:65:8b:16:d4") is None
    assert callback("") is None


def test_upload_using_esptool_passes_crystal_callback(
    tmp_path: Path,
    mock_run_external_command_main: Mock,
    mock_get_idedata: Mock,
) -> None:
    """Test that upload_using_esptool passes crystal freq callback for ESP32."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")
    CORE.data[KEY_ESP32] = {KEY_VARIANT: VARIANT_ESP32}

    # Create sdkconfig with XTAL_FREQ
    build_dir = Path(CORE.build_path)
    build_dir.mkdir(parents=True, exist_ok=True)
    sdkconfig = build_dir / "sdkconfig.test"
    sdkconfig.write_text("CONFIG_XTAL_FREQ=40\n")

    mock_idedata = MagicMock(spec=toolchain.IDEData)
    mock_idedata.firmware_bin_path = tmp_path / "firmware.bin"
    mock_idedata.extra_flash_images = []
    mock_get_idedata.return_value = mock_idedata
    (tmp_path / "firmware.bin").touch()

    config = {CONF_ESPHOME: {"platformio_options": {}}}
    upload_using_esptool(config, "/dev/ttyUSB0", None, None)

    # Verify line_callbacks was passed with the crystal callback
    call_kwargs = mock_run_external_command_main.call_args[1]
    assert "line_callbacks" in call_kwargs
    assert len(call_kwargs["line_callbacks"]) == 1


def test_upload_using_esptool_subprocess_passes_crystal_callback(
    mock_run_external_process: Mock,
    mock_get_idedata: Mock,
    tmp_path: Path,
) -> None:
    """Test that crystal freq callback is passed via run_external_process."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")
    CORE.data[KEY_ESP32] = {KEY_VARIANT: VARIANT_ESP32}

    # Create sdkconfig with XTAL_FREQ
    build_dir = Path(CORE.build_path)
    build_dir.mkdir(parents=True, exist_ok=True)
    sdkconfig = build_dir / "sdkconfig.test"
    sdkconfig.write_text("CONFIG_XTAL_FREQ=40\n")

    mock_idedata = MagicMock(spec=toolchain.IDEData)
    mock_idedata.firmware_bin_path = tmp_path / "firmware.bin"
    mock_idedata.extra_flash_images = []
    mock_get_idedata.return_value = mock_idedata
    (tmp_path / "firmware.bin").touch()

    config = {CONF_ESPHOME: {"platformio_options": {}}}
    with patch.dict(os.environ, {"ESPHOME_USE_SUBPROCESS": "1"}):
        upload_using_esptool(config, "/dev/ttyUSB0", None, None)

    call_kwargs = mock_run_external_process.call_args[1]
    assert "line_callbacks" in call_kwargs
    assert len(call_kwargs["line_callbacks"]) == 1


def test_parse_args_run_no_states() -> None:
    """Test that --no-states is parsed for the run command."""
    args = parse_args(["esphome", "run", "--no-states", "device.yaml"])
    assert args.states is False


def test_parse_args_run_states() -> None:
    """Test that --states is parsed for the run command."""
    args = parse_args(["esphome", "run", "--states", "device.yaml"])
    assert args.states is True


@pytest.mark.parametrize("command", ["upload", "run"])
def test_parse_args_prompt_ota_key(command: str) -> None:
    """The flag takes no value: the key is never accepted on the command line."""
    args = parse_args(["esphome", command, "--prompt-ota-key", "device.yaml"])
    assert args.prompt_ota_key is True
    args = parse_args(["esphome", command, "device.yaml"])
    assert args.prompt_ota_key is False
    with pytest.raises(SystemExit):
        parse_args(["esphome", command, "--prompt-ota-key=abc", "device.yaml"])


def test_parse_args_run_states_default() -> None:
    """Test that states defaults to None (unset) for the run command."""
    args = parse_args(["esphome", "run", "device.yaml"])
    assert args.states is None


def test_parse_args_logs_no_states() -> None:
    """Test that --no-states is parsed for the logs command."""
    args = parse_args(["esphome", "logs", "--no-states", "device.yaml"])
    assert args.states is False


def test_parse_args_logs_states() -> None:
    """Test that --states is parsed for the logs command."""
    args = parse_args(["esphome", "logs", "--states", "device.yaml"])
    assert args.states is True


@pytest.mark.parametrize(
    ("argv", "env_value", "expected"),
    [
        ([], None, ErrorFormat.YAML),
        (["--error-format", "line"], None, ErrorFormat.LINE),
        ([], "line", ErrorFormat.LINE),
        (["--error-format", "yaml"], "line", ErrorFormat.YAML),
        (["--error-format", "LINE"], None, ErrorFormat.LINE),
        ([], "Line", ErrorFormat.LINE),
        # The command line wins, so a bad environment value is not an error
        (["--error-format", "line"], "bogus", ErrorFormat.LINE),
    ],
)
def test_parse_args_error_format(
    monkeypatch: pytest.MonkeyPatch,
    argv: list[str],
    env_value: str | None,
    expected: ErrorFormat,
) -> None:
    """--error-format overrides ESPHOME_ERROR_FORMAT, which overrides the default."""
    if env_value is None:
        monkeypatch.delenv("ESPHOME_ERROR_FORMAT", raising=False)
    else:
        monkeypatch.setenv("ESPHOME_ERROR_FORMAT", env_value)

    args = parse_args(["esphome", *argv, "config", "device.yaml"])
    assert args.error_format is expected


@pytest.mark.parametrize(
    ("argv", "env_value", "expected_name"),
    [
        ([], "bogus", "ESPHOME_ERROR_FORMAT"),
        (["--error-format", "bogus"], None, "--error-format"),
    ],
)
def test_parse_args_error_format_invalid(
    monkeypatch: pytest.MonkeyPatch,
    capsys: pytest.CaptureFixture[str],
    argv: list[str],
    env_value: str | None,
    expected_name: str,
) -> None:
    """A bad value is reported against the setting that supplied it."""
    if env_value is None:
        monkeypatch.delenv("ESPHOME_ERROR_FORMAT", raising=False)
    else:
        monkeypatch.setenv("ESPHOME_ERROR_FORMAT", env_value)

    with pytest.raises(SystemExit):
        parse_args(["esphome", *argv, "config", "device.yaml"])
    err = capsys.readouterr().err
    assert expected_name in err
    assert "invalid choice: 'bogus' (choose from yaml, line)" in err


@pytest.mark.parametrize("command", ["logs", "run"])
@pytest.mark.parametrize(
    ("env_value", "expected"),
    [(None, False), ("false", False), ("0", False), ("true", True), ("1", True)],
)
def test_parse_args_serial_logging_reset_env(
    monkeypatch: pytest.MonkeyPatch,
    command: str,
    env_value: str | None,
    expected: bool,
) -> None:
    """The serial reset environment default must be a boolean for both commands."""
    if env_value is None:
        monkeypatch.delenv("ESPHOME_SERIAL_LOGGING_RESET", raising=False)
    else:
        monkeypatch.setenv("ESPHOME_SERIAL_LOGGING_RESET", env_value)

    args = parse_args(["esphome", command, "device.yaml"])
    assert args.reset is expected
    if not expected:
        args = parse_args(["esphome", command, "--reset", "device.yaml"])
        assert args.reset is True


def test_parse_args_argcomplete_only_runs_when_completing() -> None:
    """Only import and invoke argcomplete when _ARGCOMPLETE is set.

    The shell-completion machinery sets _ARGCOMPLETE when it invokes the
    CLI; a normal invocation must skip the import entirely so every
    esphome subprocess (e.g. parallel dashboard uploads) avoids paying
    for it.
    """
    fake_argcomplete = MagicMock()
    with (
        patch.dict(os.environ, {"_ARGCOMPLETE": "1"}),
        patch.dict(sys.modules, {"argcomplete": fake_argcomplete}),
    ):
        parse_args(["esphome", "version"])
    fake_argcomplete.autocomplete.assert_called_once()


def test_should_subscribe_states_default() -> None:
    """Test that states are shown by default when nothing is set."""
    args = parse_args(["esphome", "logs", "device.yaml"])
    with patch.dict(os.environ, {}, clear=False):
        os.environ.pop("ESPHOME_LOG_STATES", None)
        assert _should_subscribe_states(args) is True


def test_should_subscribe_states_env_suppresses() -> None:
    """Test that ESPHOME_LOG_STATES=false suppresses states by default."""
    args = parse_args(["esphome", "logs", "device.yaml"])
    with patch.dict(os.environ, {"ESPHOME_LOG_STATES": "false"}):
        assert _should_subscribe_states(args) is False


def test_should_subscribe_states_env_enables() -> None:
    """Test that ESPHOME_LOG_STATES=true enables states by default."""
    args = parse_args(["esphome", "logs", "device.yaml"])
    with patch.dict(os.environ, {"ESPHOME_LOG_STATES": "true"}):
        assert _should_subscribe_states(args) is True


def test_should_subscribe_states_flag_overrides_env() -> None:
    """Test that --states overrides ESPHOME_LOG_STATES=false."""
    args = parse_args(["esphome", "logs", "--states", "device.yaml"])
    with patch.dict(os.environ, {"ESPHOME_LOG_STATES": "false"}):
        assert _should_subscribe_states(args) is True


def test_should_subscribe_states_no_flag_overrides_env() -> None:
    """Test that --no-states overrides ESPHOME_LOG_STATES=true."""
    args = parse_args(["esphome", "logs", "--no-states", "device.yaml"])
    with patch.dict(os.environ, {"ESPHOME_LOG_STATES": "true"}):
        assert _should_subscribe_states(args) is False


@patch("esphome.api_client.run_logs")
def test_command_run_passes_no_states_to_show_logs(
    mock_run_logs: Mock,
) -> None:
    """Test that command_run propagates --no-states through to run_logs."""
    setup_core(
        config={
            "logger": {},
            CONF_API: {},
            CONF_MDNS: {CONF_DISABLED: False},
        },
        platform=PLATFORM_ESP32,
    )
    mock_run_logs.return_value = 0

    args = MockArgs()
    args.states = False
    args.no_logs = False
    args.device = None

    with (
        patch("esphome.__main__.write_cpp", return_value=0),
        patch("esphome.__main__.compile_program", return_value=0),
        patch(
            "esphome.__main__.choose_upload_log_host",
            return_value=["192.168.1.100"],
        ),
        patch("esphome.__main__.upload_program", return_value=(0, "192.168.1.100")),
        patch("esphome.__main__.get_serial_ports", return_value=[]),
    ):
        result = command_run(args, CORE.config)

    assert result == 0
    mock_run_logs.assert_called_once_with(
        CORE.config, ["192.168.1.100"], subscribe_states=False, mqtt_resolver=None
    )


@patch("esphome.api_client.run_logs")
def test_command_run_defaults_subscribe_states_true(
    mock_run_logs: Mock,
) -> None:
    """Test that command_run subscribes states by default (no --no-states)."""
    setup_core(
        config={
            "logger": {},
            CONF_API: {},
            CONF_MDNS: {CONF_DISABLED: False},
        },
        platform=PLATFORM_ESP32,
    )
    mock_run_logs.return_value = 0

    args = MockArgs()
    args.no_logs = False
    args.device = None

    with (
        patch("esphome.__main__.write_cpp", return_value=0),
        patch("esphome.__main__.compile_program", return_value=0),
        patch(
            "esphome.__main__.choose_upload_log_host",
            return_value=["192.168.1.100"],
        ),
        patch("esphome.__main__.upload_program", return_value=(0, "192.168.1.100")),
        patch("esphome.__main__.get_serial_ports", return_value=[]),
        patch.dict(os.environ, {}, clear=False),
    ):
        # Ensure the default behavior is not affected by an ambient
        # ESPHOME_LOG_STATES set in the test runner's environment.
        os.environ.pop("ESPHOME_LOG_STATES", None)
        result = command_run(args, CORE.config)

    assert result == 0
    mock_run_logs.assert_called_once_with(
        CORE.config, ["192.168.1.100"], subscribe_states=True, mqtt_resolver=None
    )


def test_command_run_rp2040_bootsel_redetects_serial_port() -> None:
    """After a BOOTSEL upload (no device) on RP2040, command_run waits for and
    picks up the newly enumerated serial port before showing logs."""
    setup_core(
        config={"logger": {}, CONF_API: {}, CONF_MDNS: {CONF_DISABLED: False}},
        platform=PLATFORM_RP2,
    )

    args = MockArgs()
    args.no_logs = False
    args.device = None

    new_port = MockSerialPort("/dev/ttyACM0", "RP2040 Serial")

    with (
        patch("esphome.__main__.write_cpp", return_value=0),
        patch("esphome.__main__.compile_program", return_value=0),
        patch(
            "esphome.__main__.choose_upload_log_host",
            side_effect=[[], ["/dev/ttyACM0"]],
        ) as mock_choose,
        patch("esphome.__main__.upload_program", return_value=(0, None)),
        patch(
            "esphome.__main__.get_serial_ports",
            side_effect=[[], [new_port]],
        ),
        patch("esphome.__main__._wait_for_serial_port") as mock_wait,
        patch("esphome.__main__.show_logs", return_value=0) as mock_show_logs,
    ):
        result = command_run(args, CORE.config)

    assert result == 0
    mock_wait.assert_called_once_with(known_ports=set())
    # The re-detected serial port is used as the preferred logging device.
    assert mock_choose.call_args_list[-1].kwargs["default"] == "/dev/ttyACM0"
    mock_show_logs.assert_called_once_with(CORE.config, args, ["/dev/ttyACM0"])


def test_command_idedata_esp_idf_prints_json(capsys: CaptureFixture) -> None:
    """Under the native ESP-IDF toolchain, idedata is emitted as JSON."""
    setup_core(platform=PLATFORM_ESP32)
    CORE.toolchain = Toolchain.ESP_IDF
    data = {"cxx_path": "g++", "prog_path": "/build/firmware.elf"}

    with patch("esphome.espidf.toolchain.get_idedata", return_value=data) as mock_get:
        result = command_idedata(MagicMock(), CORE.config)

    assert result == 0
    mock_get.assert_called_once_with()
    assert json.loads(capsys.readouterr().out) == data


def test_command_idedata_esp_idf_no_build_errors() -> None:
    """Under ESP-IDF, a missing build (no idedata) returns an error, not a crash."""
    setup_core(platform=PLATFORM_ESP32)
    CORE.toolchain = Toolchain.ESP_IDF

    with patch("esphome.espidf.toolchain.get_idedata", return_value=None):
        result = command_idedata(MagicMock(), CORE.config)

    assert result == 1


@pytest.mark.skipif(
    os.name != "posix", reason="serial permission checks are posix-only"
)
def test_check_permissions_missing_port() -> None:
    """A nonexistent serial port raises the does-not-exist guidance."""
    with (
        patch("os.access", return_value=False),
        pytest.raises(EsphomeError, match="serial port does not exist"),
    ):
        check_permissions("/dev/ttyUSB99")


@pytest.mark.skipif(
    os.name != "posix", reason="serial permission checks are posix-only"
)
def test_check_permissions_unreadable_port() -> None:
    """An existing but unreadable serial port raises the dialout guidance."""
    with (
        patch("os.access", side_effect=lambda _path, mode: mode == os.F_OK),
        pytest.raises(EsphomeError, match="read or write permission"),
    ):
        check_permissions("/dev/ttyUSB99")


@pytest.mark.parametrize(
    ("is_macos", "machine", "warned", "warns"),
    [
        pytest.param(True, "x86_64", False, True, id="intel_mac"),
        pytest.param(True, "x86_64", True, False, id="intel_mac_child"),
        pytest.param(True, "arm64", False, False, id="apple_silicon"),
        pytest.param(False, "x86_64", False, False, id="linux_x86_64"),
    ],
)
def test_warn_if_intel_macos(
    is_macos: bool,
    machine: str,
    warned: bool,
    warns: bool,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Only Intel Python on macOS gets the warning, and only once per invocation."""
    monkeypatch.setattr(main, "IS_MACOS", is_macos)
    monkeypatch.setattr(main.platform, "machine", lambda: machine)
    if warned:
        monkeypatch.setenv(main._INTEL_MACOS_WARNED_ENV, "1")
    else:
        monkeypatch.delenv(main._INTEL_MACOS_WARNED_ENV, raising=False)

    with caplog.at_level(logging.WARNING):
        main._warn_if_intel_macos()

    assert (main._INTEL_MACOS_REMOVAL in caplog.text) is warns


def test_run_multiple_configs_marks_children_warned(tmp_path: Path) -> None:
    """Multi-config children get the env marker so they skip the Intel warning."""
    with patch.object(main, "run_external_process", return_value=0) as mock_run:
        main.run_multiple_configs([tmp_path / "a.yaml"], lambda f: ["esphome", str(f)])

    assert mock_run.call_args.kwargs["env"][main._INTEL_MACOS_WARNED_ENV] == "1"


def _make_checkout(root: Path) -> Path:
    """Create a directory that looks like an esphome checkout."""
    (root / "esphome").mkdir(parents=True)
    (root / "esphome" / "__main__.py").write_text("", encoding="utf-8")
    return root


def test_warn_source_tree_mismatch_warns_for_other_tree(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Standing in a checkout other than the one being run warns."""
    standing_in = _make_checkout(tmp_path / "worktree")
    running = _make_checkout(tmp_path / "main")
    monkeypatch.chdir(standing_in)
    monkeypatch.setattr(main, "__file__", str(running / "esphome" / "__main__.py"))

    with caplog.at_level(logging.WARNING):
        main._warn_if_source_tree_mismatch()

    assert "worktree" in caplog.text
    assert "main" in caplog.text


def test_warn_source_tree_mismatch_silent_in_same_tree(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Standing in the tree that is running is the normal case and is silent."""
    tree = _make_checkout(tmp_path / "main")
    monkeypatch.chdir(tree)
    monkeypatch.setattr(main, "__file__", str(tree / "esphome" / "__main__.py"))

    with caplog.at_level(logging.WARNING):
        main._warn_if_source_tree_mismatch()

    assert not caplog.text


def test_warn_source_tree_mismatch_silent_outside_checkout(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """An ordinary install run from a config directory never warns."""
    running = _make_checkout(tmp_path / "main")
    config_dir = tmp_path / "configs"
    config_dir.mkdir()
    monkeypatch.chdir(config_dir)
    monkeypatch.setattr(main, "__file__", str(running / "esphome" / "__main__.py"))

    with caplog.at_level(logging.WARNING):
        main._warn_if_source_tree_mismatch()

    assert not caplog.text


def test_warn_source_tree_mismatch_silent_in_subdirectory(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A subdirectory of the running tree resolves to that tree, so no warning."""
    tree = _make_checkout(tmp_path / "main")
    subdir = tree / "esphome" / "components"
    subdir.mkdir(parents=True)
    monkeypatch.chdir(subdir)
    monkeypatch.setattr(main, "__file__", str(tree / "esphome" / "__main__.py"))

    with caplog.at_level(logging.WARNING):
        main._warn_if_source_tree_mismatch()

    assert not caplog.text


def test_warn_source_tree_mismatch_warns_when_stat_fails_on_other_tree(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The samefile() fallback must still warn when the trees really differ."""
    standing_in = _make_checkout(tmp_path / "worktree")
    running = _make_checkout(tmp_path / "main")
    monkeypatch.chdir(standing_in)
    monkeypatch.setattr(main, "__file__", str(running / "esphome" / "__main__.py"))

    def raise_oserror(self: Path, other: Path) -> bool:
        raise OSError("stat failed")

    monkeypatch.setattr(Path, "samefile", raise_oserror)

    with caplog.at_level(logging.WARNING):
        main._warn_if_source_tree_mismatch()

    assert "worktree" in caplog.text


def test_warn_source_tree_mismatch_silent_when_cwd_is_gone(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A deleted working directory must not turn the diagnostic into a traceback."""
    running = _make_checkout(tmp_path / "main")
    monkeypatch.setattr(main, "__file__", str(running / "esphome" / "__main__.py"))

    def raise_filenotfound() -> Path:
        raise FileNotFoundError("cwd is gone")

    monkeypatch.setattr(Path, "cwd", staticmethod(raise_filenotfound))

    with caplog.at_level(logging.WARNING):
        main._warn_if_source_tree_mismatch()

    assert not caplog.text


def test_warn_source_tree_mismatch_falls_back_when_stat_fails(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """If samefile() cannot stat, fall back to comparing the paths."""
    tree = _make_checkout(tmp_path / "main")
    monkeypatch.chdir(tree)
    monkeypatch.setattr(main, "__file__", str(tree / "esphome" / "__main__.py"))

    def raise_oserror(self: Path, other: Path) -> bool:
        raise OSError("stat failed")

    monkeypatch.setattr(Path, "samefile", raise_oserror)

    with caplog.at_level(logging.WARNING):
        main._warn_if_source_tree_mismatch()

    # Same tree, so the path comparison still finds them equal and stays silent
    assert not caplog.text


def test_upload_using_esptool_arduino_toolchain(
    tmp_path: Path,
    mock_run_external_command_main: Mock,
) -> None:
    """The native ESP8266 Arduino toolchain flashes its factory image at
    0x0, resolved from the toolchain-keyed backend table (deliberately not
    the platform hook: that import would break the upload fast path)."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test")
    CORE.toolchain = Toolchain.ARDUINO
    from esphome.arduino8266 import toolchain as native

    factory = native.get_factory_firmware_path()
    factory.parent.mkdir(parents=True, exist_ok=True)
    factory.touch()

    config = {CONF_ESPHOME: {"platformio_options": {}}}
    result = upload_using_esptool(config, "/dev/ttyUSB0", None, None)

    assert result == 0
    cmd_list = list(mock_run_external_command_main.call_args[0][1:])
    firmware_offset_idx = cmd_list.index("write-flash") + 4
    assert cmd_list[firmware_offset_idx] == "0x0"
    assert cmd_list[firmware_offset_idx + 1] == str(factory)


def test_upload_using_esptool_skip_bootloader_tree_names_the_flag(
    tmp_path: Path,
) -> None:
    """A serial flash needs the factory image the skip flag did not build."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")
    CORE.data[KEY_ESP32] = {KEY_VARIANT: "ESP32"}
    CORE.toolchain = Toolchain.ESP_IDF
    build = CORE.relative_build_path("build")
    build.mkdir(parents=True)
    from esphome.espidf import toolchain as espidf_toolchain

    (build / "CMakeCache.txt").write_text(
        f"{espidf_toolchain.SKIP_BOOTLOADER_DEFINE}:UNINITIALIZED=1\n"
    )
    config = {CONF_ESPHOME: {"platformio_options": {}}}
    with pytest.raises(EsphomeError, match="compiled with --skip-bootloader"):
        upload_using_esptool(config, "/dev/ttyUSB0", None, None)


def test_command_run_rejects_serial_device_with_skip_bootloader(
    tmp_path: Path,
) -> None:
    """The compile could never be flashed over serial; fail before it runs."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")
    CORE.skip_bootloader = True
    CORE.toolchain = Toolchain.ESP_IDF
    args = MockArgs(device=["/dev/ttyUSB0"])
    with patch("esphome.__main__.write_cpp") as mock_write:
        assert command_run(args, {}) == 1
    mock_write.assert_not_called()


def test_upload_program_ota_bootloader_skip_tree_names_the_flag(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """OTA --bootloader on a skip tree errors before picking the binary."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test")
    CORE.data[KEY_ESP32] = {KEY_VARIANT: "ESP32"}
    CORE.toolchain = Toolchain.ESP_IDF
    build = CORE.relative_build_path("build")
    build.mkdir(parents=True)
    from esphome.espidf import toolchain as espidf_toolchain

    (build / "CMakeCache.txt").write_text(
        f"{espidf_toolchain.SKIP_BOOTLOADER_DEFINE}:UNINITIALIZED=1\n"
    )
    mock_get_port_type.return_value = "NETWORK"
    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(bootloader=True)
    with pytest.raises(EsphomeError, match="compiled with --skip-bootloader"):
        upload_program(config, args, ["192.168.1.100"])
    mock_run_ota.assert_not_called()


@pytest.mark.parametrize(
    ("toolchain", "pio_project_written"),
    [
        # The native toolchains generate their project at compile time, so
        # write_cpp_file must not write a platformio.ini; the default
        # toolchain writes the PlatformIO project files.
        (Toolchain.ARDUINO, False),
        (Toolchain.SDK_NRF, False),
        (None, True),
    ],
)
def test_write_cpp_file_project_generation_follows_toolchain(
    tmp_path: Path, toolchain: Toolchain | None, pio_project_written: bool
) -> None:
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test")
    CORE.toolchain = toolchain

    with (
        patch("esphome.writer.write_cpp") as mock_write_cpp,
        patch("esphome.build_gen.platformio.write_project") as mock_pio_project,
        patch.object(
            type(CORE), "cpp_main_section", new_callable=PropertyMock
        ) as mock_section,
    ):
        mock_section.return_value = ""
        assert main.write_cpp_file() == 0

    mock_write_cpp.assert_called_once()
    assert mock_pio_project.called is pio_project_written


def test_command_idedata_arduino_prints_json(
    tmp_path: Path, capsys: CaptureFixture
) -> None:
    """Under the native ESP8266 Arduino toolchain, idedata is emitted as JSON."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path)
    CORE.toolchain = Toolchain.ARDUINO
    data = {"cxx_path": "g++", "prog_path": "/build/firmware.elf"}

    with patch(
        "esphome.arduino8266.toolchain.get_idedata", return_value=data
    ) as mock_get:
        result = command_idedata(MagicMock(), CORE.config)

    assert result == 0
    mock_get.assert_called_once_with()
    assert json.loads(capsys.readouterr().out) == data


def test_command_idedata_arduino_no_build_errors(tmp_path: Path) -> None:
    """A missing native build (no idedata) returns an error, not a crash."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path)
    CORE.toolchain = Toolchain.ARDUINO

    with patch("esphome.arduino8266.toolchain.get_idedata", return_value=None):
        result = command_idedata(MagicMock(), CORE.config)

    assert result == 1


@pytest.mark.parametrize(
    ("platform", "toolchain", "module"),
    [
        (PLATFORM_ESP8266, Toolchain.ARDUINO, "esphome.arduino8266.toolchain"),
        (PLATFORM_ESP32, Toolchain.ESP_IDF, "esphome.espidf.toolchain"),
        (PLATFORM_NRF52, Toolchain.SDK_NRF, "esphome.components.nrf52.toolchain"),
    ],
)
def test_command_analyze_memory_native_toolchains(
    tmp_path: Path,
    mock_write_cpp: Mock,
    mock_compile_program: Mock,
    mock_get_esphome_components: Mock,
    mock_memory_analyzer_cli: Mock,
    mock_ram_strings_analyzer: Mock,
    platform: str,
    toolchain: Toolchain,
    module: str,
) -> None:
    """analyze-memory uses the native toolchain's binutils instead of
    falling into the PlatformIO branch."""
    setup_core(platform=platform, tmp_path=tmp_path, name="test_device")
    CORE.toolchain = toolchain

    config = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    # The tools must exist: a missing binutils now fails by name instead of
    # silently falling back to host tools
    objdump = tmp_path / "objdump"
    readelf = tmp_path / "readelf"
    objdump.write_text("")
    readelf.write_text("")
    # The ELF must exist too: the analyzer swallows tool failures, so a
    # missing image would report zeroes with exit 0
    firmware_elf = tmp_path / "firmware.elf"
    firmware_elf.write_text("")
    with (
        patch(f"{module}.get_objdump_path", return_value=objdump),
        patch(f"{module}.get_readelf_path", return_value=readelf),
        patch(f"{module}.get_elf_path", return_value=firmware_elf),
    ):
        result = command_analyze_memory(MockArgs(), config)

    assert result == 0
    mock_memory_analyzer_cli.assert_called_once_with(
        str(firmware_elf),
        str(objdump),
        str(readelf),
        set(),
        idedata=None,
        id_labels={},
    )


def test_command_analyze_memory_native_missing_elf_fails(
    tmp_path: Path,
    mock_write_cpp: Mock,
    mock_compile_program: Mock,
    mock_get_esphome_components: Mock,
    mock_memory_analyzer_cli: Mock,
    mock_ram_strings_analyzer: Mock,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A missing firmware.elf fails by name instead of an exit-0 zeroed
    report."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test_device")
    CORE.toolchain = Toolchain.ARDUINO

    config = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    objdump = tmp_path / "objdump"
    readelf = tmp_path / "readelf"
    objdump.write_text("")
    readelf.write_text("")
    module = "esphome.arduino8266.toolchain"
    with (
        patch(f"{module}.get_objdump_path", return_value=objdump),
        patch(f"{module}.get_readelf_path", return_value=readelf),
        patch(f"{module}.get_elf_path", return_value=tmp_path / "missing.elf"),
    ):
        result = command_analyze_memory(MockArgs(), config)

    assert result == 1
    assert "compile the configuration first" in caplog.text
    mock_memory_analyzer_cli.assert_not_called()


def test_command_analyze_memory_missing_binutils_fails_by_name(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """A truncated toolchain install fails naming the missing tool instead
    of silently analyzing with host binutils."""
    setup_core(platform="esp8266", tmp_path=tmp_path, name="test_device")
    CORE.toolchain = Toolchain.ARDUINO
    config = {CONF_ESPHOME: {CONF_NAME: "test_device"}}
    module = "esphome.arduino8266.toolchain"
    with (
        patch(f"{module}.get_objdump_path", return_value=tmp_path / "missing-objdump"),
        patch(f"{module}.get_readelf_path", return_value=tmp_path / "readelf"),
        patch("esphome.__main__.write_cpp", return_value=0),
        patch("esphome.__main__.compile_program", return_value=0),
    ):
        assert command_analyze_memory(MockArgs(), config) == 1
    assert "missing-objdump" in caplog.text
    assert "toolchain install may be incomplete" in caplog.text


def test_command_idedata_incompatible_toolchain(tmp_path: Path) -> None:
    """A non-native, non-platformio toolchain errors out cleanly."""
    setup_core(platform=PLATFORM_NRF52, tmp_path=tmp_path)
    CORE.toolchain = Toolchain.SDK_NRF

    # Every toolchain has a backend today; drop sdk-nrf's to stand in for one
    # that does not
    with patch("esphome.__main__.native_backend", return_value=None):
        assert command_idedata(MagicMock(), CORE.config) == 1


def test_command_idedata_sdk_nrf_prints_json(
    tmp_path: Path, capsys: CaptureFixture
) -> None:
    """Under the sdk-nrf toolchain, idedata comes from the nrf52 backend."""
    setup_core(platform=PLATFORM_NRF52, tmp_path=tmp_path)
    CORE.toolchain = Toolchain.SDK_NRF
    data = {"cxx_path": "arm-zephyr-eabi-g++", "prog_path": "/build/zephyr.elf"}

    with patch("esphome.components.nrf52.toolchain.get_idedata", return_value=data):
        assert command_idedata(MagicMock(), CORE.config) == 0

    assert json.loads(capsys.readouterr().out) == data


@pytest.mark.parametrize(
    "error",
    [
        FileNotFoundError("no such compiler"),
        RuntimeError("Could not query builtin include dirs"),
        ValueError("no C++ translation unit found"),
        KeyError("command"),
        None,  # replaced with EsphomeError inside
    ],
)
def test_compile_program_espidf_idedata_failure_does_not_fail_build(
    error: Exception,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A post-compile idedata error is a warning: the firmware already built."""
    if error is None:
        error = EsphomeError("compile database is unusable")
    CORE.toolchain = Toolchain.ESP_IDF
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: "esp32",
        KEY_TARGET_FRAMEWORK: "esp-idf",
    }
    with (
        patch("esphome.espidf.toolchain.run_compile", return_value=0),
        patch("esphome.espidf.toolchain.create_factory_bin"),
        patch("esphome.espidf.toolchain.create_ota_bin"),
        patch("esphome.espidf.toolchain.check_elf"),
        patch("esphome.espidf.toolchain.get_idedata", side_effect=error),
        patch("esphome.__main__._check_and_emit_build_info"),
    ):
        assert compile_program(MagicMock(), {}) == 0
    assert "Could not generate idedata" in caplog.text


def test_compile_program_espidf_idedata_success_is_silent(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The healthy path: idedata generated, nothing to warn about."""
    CORE.toolchain = Toolchain.ESP_IDF
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: "esp32",
        KEY_TARGET_FRAMEWORK: "esp-idf",
    }
    with (
        patch("esphome.espidf.toolchain.run_compile", return_value=0),
        patch("esphome.espidf.toolchain.create_factory_bin"),
        patch("esphome.espidf.toolchain.create_ota_bin"),
        patch("esphome.espidf.toolchain.check_elf"),
        patch("esphome.espidf.toolchain.get_idedata", return_value={"cc_path": "x"}),
        patch("esphome.__main__._check_and_emit_build_info"),
    ):
        assert compile_program(MagicMock(), {}) == 0
    assert "idedata" not in caplog.text


def test_compile_program_espidf_failed_factory_bin_fails_the_build() -> None:
    """A compile whose factory image could not be produced must not exit 0."""
    CORE.toolchain = Toolchain.ESP_IDF
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: "esp32",
        KEY_TARGET_FRAMEWORK: "esp-idf",
    }
    with (
        patch("esphome.espidf.toolchain.run_compile", return_value=0),
        patch("esphome.espidf.toolchain.create_factory_bin", return_value=False),
        patch("esphome.espidf.toolchain.create_ota_bin") as mock_ota,
        patch("esphome.__main__._check_and_emit_build_info"),
    ):
        assert compile_program(MagicMock(), {}) == 1
    mock_ota.assert_not_called()


def test_compile_program_espidf_idedata_none_warns(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A silent None from the post-compile idedata refresh is made visible."""
    CORE.toolchain = Toolchain.ESP_IDF
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: "esp32",
        KEY_TARGET_FRAMEWORK: "esp-idf",
    }
    with (
        patch("esphome.espidf.toolchain.run_compile", return_value=0),
        patch("esphome.espidf.toolchain.create_factory_bin"),
        patch("esphome.espidf.toolchain.create_ota_bin"),
        patch("esphome.espidf.toolchain.check_elf"),
        patch("esphome.espidf.toolchain.get_idedata", return_value=None),
        patch("esphome.__main__._check_and_emit_build_info"),
    ):
        assert compile_program(MagicMock(), {}) == 0
    assert "No idedata was generated" in caplog.text


def test_native_toolchain_table_serves_every_native_toolchain() -> None:
    """Every member of NATIVE_TOOLCHAINS has a backend entry; a gap would
    surface as a targeted EsphomeError on the one affected config, and this
    pin keeps the table from drifting when a toolchain is added."""
    from esphome.build_helpers.native import NATIVE_TOOLCHAIN_MODULES
    from esphome.const import NATIVE_TOOLCHAINS

    assert {tc for _, tc in NATIVE_TOOLCHAIN_MODULES} == set(NATIVE_TOOLCHAINS)


def test_native_toolchain_module_missing_backend_raises(tmp_path: Path) -> None:
    """A native toolchain missing from the backend table is a bug and must
    fail, not silently degrade to the PlatformIO path."""
    from esphome.build_helpers import native

    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test_device")
    CORE.toolchain = Toolchain.ARDUINO
    with (
        patch.dict(native.NATIVE_TOOLCHAIN_MODULES, clear=True),
        pytest.raises(EsphomeError, match="no native build backend"),
    ):
        native.native_backend()


def test_command_analyze_memory_unsupported_toolchain(
    tmp_path: Path,
    mock_write_cpp: Mock,
    mock_compile_program: Mock,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A hook-less non-PlatformIO toolchain is refused by name, never routed
    into the PlatformIO branch."""
    setup_core(platform=PLATFORM_NRF52, tmp_path=tmp_path, name="test_device")
    CORE.toolchain = Toolchain.SDK_NRF
    mock_write_cpp.return_value = 0
    mock_compile_program.return_value = 0

    # Every toolchain has analysis hooks today; drop sdk-nrf's to stand in for
    # one that does not
    with patch("esphome.__main__.native_backend", return_value=None):
        result = command_analyze_memory(MockArgs(), {CONF_ESPHOME: {CONF_NAME: "t"}})

    assert result == 1
    assert "analyze-memory is not supported" in caplog.text


def test_cli_toolchain_skips_the_validated_config_cache(tmp_path: Path) -> None:
    """An explicit --toolchain must run the per-platform validators, so the
    upload/logs fast path becomes a cache miss."""
    conf = tmp_path / "device.yaml"
    conf.write_text("esphome:\n  name: t\n")
    argv = ["esphome", "--toolchain", "arduino", "logs", str(conf)]
    with (
        patch("esphome.compiled_config.load_compiled_config") as mock_cache,
        patch("esphome.config.read_config", return_value=None) as mock_read,
    ):
        assert run_esphome(argv) == 2
    mock_cache.assert_not_called()
    mock_read.assert_called_once()


def test_upload_using_esptool_native_missing_firmware_raises(
    tmp_path: Path,
) -> None:
    """A stale or absent firmware.bin fails by name instead of flashing air."""
    setup_core(platform=PLATFORM_ESP8266, tmp_path=tmp_path, name="test")
    CORE.toolchain = Toolchain.ARDUINO
    with pytest.raises(EsphomeError, match="compile the configuration first"):
        upload_using_esptool(
            {CONF_ESPHOME: {"platformio_options": {}}}, "/dev/ttyUSB0", None, None
        )


def test_compile_program_unclaimed_native_toolchain_raises(
    tmp_path: Path,
) -> None:
    """A resolved native toolchain no platform backend claims must fail,
    never fall through to the PlatformIO project path."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path, name="test_device")
    CORE.toolchain = Toolchain.ARDUINO  # esp32 has no arduino-native backend
    with pytest.raises(EsphomeError, match="no platform backend claimed"):
        compile_program(MockArgs(), {})


def test_cli_toolchain_still_refreshes_the_validated_config_cache(
    tmp_path: Path,
) -> None:
    """An explicit --toolchain gates only the cache read; with a matching
    sidecar the freshly validated config is still saved."""
    conf = tmp_path / "device.yaml"
    conf.write_text("esphome:\n  name: t\n")
    argv = ["esphome", "--toolchain", "platformio", "logs", str(conf)]
    with (
        patch("esphome.compiled_config.load_compiled_config") as mock_load,
        patch("esphome.config.read_config", return_value={CONF_ESPHOME: {}}),
        patch("esphome.compiled_config.save_compiled_config_and_sidecar") as mock_save,
        patch.dict(
            "esphome.__main__.POST_CONFIG_ACTIONS", {"logs": Mock(return_value=0)}
        ),
    ):
        assert run_esphome(argv) == 0
    mock_load.assert_not_called()
    mock_save.assert_called_once()


@pytest.mark.asyncio
async def test_wrap_to_code_comment_is_insertion_order_independent() -> None:
    """The config comment dumps with sorted keys: voluptuous fills schema
    defaults in set-iteration order, so an unsorted dump would churn
    main.cpp and relink the firmware on every run."""
    comments: list[str] = []

    async def to_code(conf: ConfigType) -> None:
        """Accept any config; only the wrapper's comment output matters."""

    comp = SimpleNamespace(to_code=to_code, config_schema=object())
    wrapped = _wrap_to_code("demo", comp, yaml_util)
    with patch("esphome.codegen.add", side_effect=lambda st: comments.append(str(st))):
        # Nested on purpose: the real churn lives in nested action configs,
        # so sorting must apply at every mapping level
        await wrapped({"beta": 1, "alpha": {"z": 1, "a": 2}})
        first = "\n".join(comments)
        comments.clear()
        await wrapped({"alpha": {"a": 2, "z": 1}, "beta": 1})
    second = "\n".join(comments)
    assert first == second
    assert second.index("alpha") < second.index("beta")
    assert second.index("a: 2") < second.index("z: 1")


def test_command_compile_host_logs_program_path(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """command_compile on host logs the compiled program path."""
    setup_core(platform=PLATFORM_HOST, tmp_path=tmp_path, name="dev")
    with (
        patch.object(main, "write_cpp", return_value=0),
        patch.object(main, "compile_program", return_value=0),
        caplog.at_level(logging.INFO),
    ):
        assert main.command_compile(SimpleNamespace(only_generate=False), {}) == 0
    assert f"Successfully compiled program to path '{CORE.firmware_bin}'" in caplog.text


def test_command_run_host_executes_program(
    tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    """command_run on host logs and executes the compiled program directly."""
    setup_core(platform=PLATFORM_HOST, tmp_path=tmp_path, name="dev")
    with (
        patch.object(main, "write_cpp", return_value=0),
        patch.object(main, "compile_program", return_value=0),
        patch.object(main, "run_external_process", return_value=0) as mock_run,
        caplog.at_level(logging.INFO),
    ):
        assert main.command_run(SimpleNamespace(), {}) == 0
    program = str(CORE.firmware_bin)
    mock_run.assert_called_with(program)
    assert f"Running program from path '{program}'" in caplog.text


def test_write_cpp_file_project_generation_follows_host_toolchain() -> None:
    """Only PlatformIO gets a platformio.ini; ESP-IDF writes its CMake project
    here, and the other native builds generate theirs at compile time."""
    setup_core(platform=PLATFORM_HOST)
    with (
        patch("esphome.writer.write_cpp"),
        patch("esphome.build_gen.platformio.write_project") as mock_pio,
        patch("esphome.build_gen.espidf.write_project") as mock_idf,
    ):
        CORE.toolchain = Toolchain.HOST
        assert main.write_cpp_file() == 0
        mock_pio.assert_not_called()
        mock_idf.assert_not_called()
        CORE.toolchain = Toolchain.PLATFORMIO
        assert main.write_cpp_file() == 0
        mock_pio.assert_called_once()
        CORE.toolchain = Toolchain.ESP_IDF
        assert main.write_cpp_file() == 0
        mock_idf.assert_called_once()


def test_compile_program_host_uses_the_platform_hook() -> None:
    """The host component's run_compile claims the build."""
    setup_core(platform=PLATFORM_HOST)
    CORE.toolchain = Toolchain.HOST
    with (
        patch("esphome.components.host.run_compile", return_value=True) as hook,
        patch("esphome.__main__._check_and_emit_build_info") as build_info,
    ):
        assert compile_program(MagicMock(), {}) == 0
    hook.assert_called_once()
    build_info.assert_called_once()


def test_compile_program_native_toolchain_needs_a_backend() -> None:
    """A native toolchain no hook claims must not fall through to PlatformIO."""
    setup_core(platform=PLATFORM_HOST)
    CORE.toolchain = Toolchain.HOST
    with (
        patch("esphome.platformio.toolchain.run_compile") as mock_pio,
        # A platform package without a run_compile hook
        patch.dict(sys.modules, {"esphome.components.host": SimpleNamespace()}),
        pytest.raises(EsphomeError, match="no platform backend claimed the build"),
    ):
        compile_program(MagicMock(), {})
    mock_pio.assert_not_called()


def test_native_backend_resolves_host() -> None:
    from esphome.build_helpers.native import native_backend
    from esphome.host import toolchain as host_toolchain

    setup_core(platform=PLATFORM_HOST)
    CORE.toolchain = Toolchain.PLATFORMIO
    assert native_backend() is None
    CORE.toolchain = Toolchain.HOST
    assert native_backend() is host_toolchain
    # A native toolchain without a backend for the platform must not degrade
    CORE.toolchain = Toolchain.ARDUINO
    with pytest.raises(
        EsphomeError, match="has no native build backend module for platform host"
    ):
        native_backend()


def test_command_idedata_host_prints_json(capsys: CaptureFixture) -> None:
    setup_core(platform=PLATFORM_HOST)
    CORE.toolchain = Toolchain.HOST
    data = {"cxx_path": "g++", "prog_path": "/build/program"}
    with patch("esphome.host.toolchain.get_idedata", return_value=data) as mock_get:
        assert command_idedata(MagicMock(), CORE.config) == 0
    mock_get.assert_called_once_with()
    assert json.loads(capsys.readouterr().out) == data


def _native_host_tools(tmp_path: Path) -> tuple[Path, Path, Path]:
    objdump, readelf, elf = (tmp_path / n for n in ("objdump", "readelf", "program"))
    for tool in (objdump, readelf, elf):
        tool.write_text("")
    return objdump, readelf, elf


def test_command_analyze_memory_native_toolchain(
    tmp_path: Path,
    capfd: CaptureFixture[str],
    mock_write_cpp: Mock,
    mock_compile_program: Mock,
    mock_get_esphome_components: Mock,
    mock_memory_analyzer_cli: Mock,
    mock_ram_strings_analyzer: Mock,
) -> None:
    """A native backend supplies its own binutils and ELF, with no idedata."""
    setup_core(platform=PLATFORM_HOST, tmp_path=tmp_path, name="dev")
    CORE.toolchain = Toolchain.HOST
    objdump, readelf, elf = _native_host_tools(tmp_path)
    config = {CONF_ESPHOME: {CONF_NAME: "dev"}}
    with (
        patch("esphome.host.toolchain.get_objdump_path", return_value=objdump),
        patch("esphome.host.toolchain.get_readelf_path", return_value=readelf),
        patch("esphome.host.toolchain.get_elf_path", return_value=elf),
        patch("esphome.host.toolchain.check_analysis_supported"),
    ):
        assert command_analyze_memory(MockArgs(), config) == 0
    mock_memory_analyzer_cli.assert_called_once_with(
        str(elf), str(objdump), str(readelf), set(), idedata=None, id_labels={}
    )
    mock_ram_strings_analyzer.assert_called_once_with(
        str(elf), objdump_path=str(objdump), platform="host"
    )
    assert "Mock Memory Report" in capfd.readouterr().out


def test_command_analyze_memory_native_missing_tool_fails(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    mock_write_cpp: Mock,
    mock_compile_program: Mock,
) -> None:
    setup_core(platform=PLATFORM_HOST, tmp_path=tmp_path, name="dev")
    CORE.toolchain = Toolchain.HOST
    objdump, readelf, elf = _native_host_tools(tmp_path)
    readelf.unlink()
    with (
        patch("esphome.host.toolchain.get_objdump_path", return_value=objdump),
        patch("esphome.host.toolchain.get_readelf_path", return_value=readelf),
        patch("esphome.host.toolchain.get_elf_path", return_value=elf),
        patch("esphome.host.toolchain.check_analysis_supported"),
        caplog.at_level(logging.ERROR),
    ):
        assert command_analyze_memory(MockArgs(), {}) == 1
    assert f"{readelf} is missing; the toolchain install may be incomplete" in (
        caplog.text
    )


def test_command_analyze_memory_host_missing_elf_fails(
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
    mock_write_cpp: Mock,
    mock_compile_program: Mock,
) -> None:
    setup_core(platform=PLATFORM_HOST, tmp_path=tmp_path, name="dev")
    CORE.toolchain = Toolchain.HOST
    objdump, readelf, elf = _native_host_tools(tmp_path)
    elf.unlink()
    with (
        patch("esphome.host.toolchain.get_objdump_path", return_value=objdump),
        patch("esphome.host.toolchain.get_readelf_path", return_value=readelf),
        patch("esphome.host.toolchain.get_elf_path", return_value=elf),
        patch("esphome.host.toolchain.check_analysis_supported"),
        caplog.at_level(logging.ERROR),
    ):
        assert command_analyze_memory(MockArgs(), {}) == 1
    assert f"{elf} is missing; compile the configuration first" in caplog.text


def test_command_analyze_memory_host_refuses_before_compiling(
    tmp_path: Path,
    mock_write_cpp: Mock,
    mock_compile_program: Mock,
) -> None:
    """A machine whose host program is not ELF fails before the compile."""
    setup_core(platform=PLATFORM_HOST, tmp_path=tmp_path, name="dev")
    CORE.toolchain = Toolchain.HOST
    with (
        patch("esphome.host.toolchain.sys.platform", "darwin"),
        pytest.raises(EsphomeError, match="analyze-memory reads ELF files"),
    ):
        command_analyze_memory(MockArgs(), {})
    mock_write_cpp.assert_not_called()
    mock_compile_program.assert_not_called()


def test_command_rename_is_dispatched_to_the_cli_module() -> None:
    """__main__ keeps a thin wrapper and imports the command when it runs."""
    args = MockArgs(name="newname")
    with patch("esphome.cli.rename.command_rename", return_value=7) as run:
        assert main.command_rename(args, {}) == 7
    run.assert_called_once_with(args, {})


def test_command_rotate_key_is_dispatched_to_the_cli_module() -> None:
    args = MockArgs()
    with patch("esphome.cli.rotate_key.command_rotate_key", return_value=7) as run:
        assert main.command_rotate_key(args, {}) == 7
    run.assert_called_once_with(args, {})


def test_parse_args_rotate_key() -> None:
    args = parse_args(
        [
            "esphome",
            "rotate-key",
            "--device",
            "dev.local",
            "--prompt-new-key",
            "-y",
            "--username",
            "mqtt-user",
            "device.yaml",
        ]
    )
    assert args.command == "rotate-key"
    assert args.device == ["dev.local"]
    assert args.prompt_new_key is True
    assert args.yes is True
    # MQTT device resolution reads these like upload does
    assert args.username == "mqtt-user"


VALID_OTA_KEY = "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA="
# Headers of real ESP32-S3 and ESP8266 app images
ESP32_IMAGE = bytes.fromhex("e905022f645f3740ee00000009000000")
ESP8266_IMAGE = bytes.fromhex("e902034080f4104000f01040600d0000")


def _upload_argv(image: Path, *extra: str) -> list[str]:
    return ["esphome", "upload", "--file", str(image), "--device", "1.2.3.4", *extra]


@pytest.fixture
def esp32_image(tmp_path: Path) -> Path:
    """An ESP32 app image to upload without a configuration."""
    image = tmp_path / "firmware.bin"
    image.write_bytes(ESP32_IMAGE)
    return image


@pytest.mark.parametrize(
    ("content", "platform", "port"),
    [(ESP32_IMAGE, "esp32", 3232), (ESP8266_IMAGE, "esp8266", 8266)],
    ids=["esp32", "esp8266"],
)
def test_upload_without_config_sends_the_file_to_the_image_port(
    tmp_path: Path,
    mock_run_ota: Mock,
    caplog: pytest.LogCaptureFixture,
    content: bytes,
    platform: str,
    port: int,
) -> None:
    """--file and --device are enough; nothing reads a YAML file, and the
    image header names the platform, and so its default OTA port."""
    from esphome import espota2
    from esphome.__main__ import run_esphome

    image = tmp_path / "firmware.bin"
    image.write_bytes(content)
    mock_run_ota.return_value = (0, "1.2.3.4")
    with (
        patch("esphome.config.read_config") as read_config,
        caplog.at_level(logging.INFO),
    ):
        assert run_esphome(_upload_argv(image)) == 0
    read_config.assert_not_called()
    mock_run_ota.assert_called_once_with(
        ["1.2.3.4"], port, None, image, espota2.OTA_TYPE_UPDATE_APP, None
    )
    assert f"Using the {platform} OTA port {port} for firmware.bin" in caplog.text


def test_upload_without_config_takes_port_password_and_key(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, mock_run_ota: Mock
) -> None:
    """The settings a config would hold come from the command line."""
    from esphome.__main__ import run_esphome

    monkeypatch.setenv("ESPHOME_OTA_KEY", VALID_OTA_KEY)
    image = tmp_path / "firmware.bin"
    image.write_bytes(bytes(16))
    mock_run_ota.return_value = (0, "dev.local")
    assert (
        run_esphome(
            [
                "esphome",
                "upload",
                "--file",
                str(image),
                "--device",
                "dev.local",
                "--device",
                "1.2.3.4",
                "--ota-port",
                "6053",
                "--ota-password",
                "secret",
            ]
        )
        == 0
    )
    devices, port, password, _, _, noise_psk = mock_run_ota.call_args.args
    assert devices == ["dev.local", "1.2.3.4"]
    # An explicit port wins, even for an image whose platform is unknown
    assert port == 6053
    assert password == "secret"
    assert noise_psk == VALID_OTA_KEY


def test_upload_without_config_takes_the_password_from_the_environment(
    esp32_image: Path, monkeypatch: pytest.MonkeyPatch, mock_run_ota: Mock
) -> None:
    """ESPHOME_OTA_PASSWORD keeps the password out of argv; the flag wins."""
    from esphome.__main__ import run_esphome

    monkeypatch.setenv("ESPHOME_OTA_PASSWORD", "from-env")
    mock_run_ota.return_value = (0, "1.2.3.4")
    assert run_esphome(_upload_argv(esp32_image)) == 0
    assert mock_run_ota.call_args.args[2] == "from-env"
    assert "ESPHOME_OTA_PASSWORD" not in os.environ

    monkeypatch.setenv("ESPHOME_OTA_PASSWORD", "from-env")
    assert run_esphome(_upload_argv(esp32_image, "--ota-password", "flag")) == 0
    assert mock_run_ota.call_args.args[2] == "flag"


def test_upload_without_config_reports_a_failed_upload(
    esp32_image: Path, mock_run_ota: Mock, caplog: pytest.LogCaptureFixture
) -> None:
    """A failure names the port, in case the device uses another one."""
    from esphome.__main__ import run_esphome

    mock_run_ota.return_value = (1, None)
    with caplog.at_level(logging.WARNING):
        assert run_esphome(_upload_argv(esp32_image)) == 1
    assert "port 3232" in caplog.text
    assert "--ota-port" in caplog.text


def test_upload_without_config_reports_a_failed_upload_to_a_given_port(
    esp32_image: Path, mock_run_ota: Mock, caplog: pytest.LogCaptureFixture
) -> None:
    """A port given with --ota-port gets no hint to set it."""
    from esphome.__main__ import run_esphome

    mock_run_ota.return_value = (1, None)
    with caplog.at_level(logging.WARNING):
        assert run_esphome(_upload_argv(esp32_image, "--ota-port", "6053")) == 1
    assert "Failed to upload to ['1.2.3.4'] port 6053" in caplog.text
    assert "--ota-port" not in caplog.text


@pytest.mark.parametrize(
    ("flag", "content", "ota_type"),
    [
        (
            "--partition-table",
            _make_partition_table_bytes(),
            "OTA_TYPE_UPDATE_PARTITION_TABLE",
        ),
        ("--bootloader", ESP32_IMAGE, "OTA_TYPE_UPDATE_BOOTLOADER"),
    ],
    ids=["partition-table", "bootloader"],
)
def test_upload_without_config_sends_a_partition_table_or_bootloader(
    tmp_path: Path, mock_run_ota: Mock, flag: str, content: bytes, ota_type: str
) -> None:
    """Both are ESP32 images, so they too pick the ESP32 OTA port."""
    from esphome import espota2
    from esphome.__main__ import run_esphome

    image = tmp_path / "image.bin"
    image.write_bytes(content)
    mock_run_ota.return_value = (0, "1.2.3.4")
    assert run_esphome(_upload_argv(image, flag)) == 0
    mock_run_ota.assert_called_once_with(
        ["1.2.3.4"], 3232, None, image, getattr(espota2, ota_type), None
    )


@pytest.mark.parametrize(
    ("argv", "error"),
    [
        (["--device", "1.2.3.4"], "Give a YAML configuration, or --file"),
        (["--file", "fw.bin"], "Give a YAML configuration, or --file"),
        (["--file", "fw.bin", "--device", "OTA"], "OTA needs the device's YAML"),
        (["--file", "fw.bin", "--device", "SERIAL"], "SERIAL needs"),
        (["--file", "fw.bin", "--device", "/dev/ttyUSB0"], "/dev/ttyUSB0 needs"),
        (["--file", "fw.bin", "--device", "MQTT"], "MQTT needs"),
        (["--file", "fw.bin", "--device", "BOOTSEL"], "BOOTSEL needs"),
        (
            ["--file", "fw.bin", "--device", "1.2.3.4", "--ota-platform", "web_server"],
            "only the esphome OTA platform",
        ),
        (
            ["--file", "missing.bin", "--device", "1.2.3.4"],
            "Cannot read firmware file 'missing.bin'",
        ),
        (
            ["--file", "missing.bin", "--device", "1.2.3.4", "--partition-table"],
            "Cannot read firmware file 'missing.bin'",
        ),
        (
            [
                "--file",
                "fw.bin",
                "--device",
                "1.2.3.4",
                "--partition-table",
                "--bootloader",
            ],
            "can't be used together",
        ),
    ],
    ids=[
        "no-file",
        "no-device",
        "ota",
        "serial",
        "serial-port",
        "mqtt",
        "bootsel",
        "web-server",
        "file-missing",
        "partition-table-missing",
        "partition-table-and-bootloader",
    ],
)
def test_upload_without_config_refuses(
    argv: list[str],
    error: str,
    mock_run_ota: Mock,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """What only a config can answer is refused before any connection."""
    from esphome.__main__ import run_esphome

    with caplog.at_level(logging.ERROR):
        assert run_esphome(["esphome", "upload", *argv]) == 1
    mock_run_ota.assert_not_called()
    assert error in caplog.text


def test_upload_without_config_needs_a_port_for_an_unknown_image(
    tmp_path: Path, mock_run_ota: Mock, caplog: pytest.LogCaptureFixture
) -> None:
    """No port is guessed for an image whose platform the header does not name."""
    from esphome.__main__ import run_esphome

    image = tmp_path / "firmware.bin"
    image.write_bytes(bytes(512))
    with caplog.at_level(logging.ERROR):
        assert run_esphome(_upload_argv(image)) == 1
    mock_run_ota.assert_not_called()
    assert "Cannot tell which platform" in caplog.text
    assert "--ota-port" in caplog.text


def _factory_image() -> bytes:
    """An S3-style factory image: bootloader at 0, partition table at 0x8000, app at 0x10000."""
    image = bytearray(ESP32_IMAGE.ljust(0x8000, b"\xff"))
    image += _make_partition_table_bytes()
    image = image.ljust(0x10000, b"\xff")
    return bytes(image + ESP32_IMAGE)


@pytest.mark.parametrize("extra", [[], ["--bootloader"]])
def test_upload_without_config_refuses_a_factory_image(
    extra: list[str],
    tmp_path: Path,
    mock_run_ota: Mock,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A factory image is refused before connecting instead of being sent as an app."""
    from esphome.__main__ import run_esphome

    image = tmp_path / "firmware.factory.bin"
    image.write_bytes(_factory_image())
    with caplog.at_level(logging.ERROR):
        assert run_esphome(_upload_argv(image, *extra)) == 1
    mock_run_ota.assert_not_called()
    assert "factory image" in caplog.text
    assert "firmware.ota.bin" in caplog.text


def test_upload_without_config_refuses_a_partition_table_as_app(
    tmp_path: Path, mock_run_ota: Mock, caplog: pytest.LogCaptureFixture
) -> None:
    """A partition table without --partition-table is refused before connecting."""
    from esphome.__main__ import run_esphome

    image = tmp_path / "partitions.bin"
    image.write_bytes(_make_partition_table_bytes())
    with caplog.at_level(logging.ERROR):
        assert run_esphome(_upload_argv(image)) == 1
    mock_run_ota.assert_not_called()
    assert "add --partition-table" in caplog.text


@pytest.mark.parametrize("port", ["0", "65536", "-1", "abc"])
def test_upload_refuses_an_invalid_ota_port(
    port: str, mock_run_ota: Mock, capsys: pytest.CaptureFixture[str]
) -> None:
    """An explicit port is used as given or refused, never replaced."""
    from esphome.__main__ import run_esphome

    with pytest.raises(SystemExit):
        run_esphome(_upload_argv(Path("fw.bin"), f"--ota-port={port}"))
    mock_run_ota.assert_not_called()
    assert "is not a port from 1 to 65535" in capsys.readouterr().err


def test_upload_without_config_refuses_a_bad_key(
    esp32_image: Path,
    monkeypatch: pytest.MonkeyPatch,
    mock_run_ota: Mock,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """A malformed key fails locally, never as a plaintext upload."""
    from esphome.__main__ import run_esphome

    monkeypatch.setenv("ESPHOME_OTA_KEY", "not-a-key")
    with caplog.at_level(logging.ERROR):
        assert run_esphome(_upload_argv(esp32_image)) == 1
    mock_run_ota.assert_not_called()
    assert "Invalid OTA encryption key" in caplog.text


@pytest.mark.parametrize(
    "flag",
    [["--ota-port", "8266"], ["--ota-password", "x"]],
    ids=["port", "password"],
)
def test_upload_with_config_refuses_the_config_free_settings(
    flag: list[str], caplog: pytest.LogCaptureFixture
) -> None:
    """With a config its own OTA settings apply; these are not ignored."""
    from esphome.__main__ import run_esphome

    with (
        patch("esphome.config.read_config") as read_config,
        caplog.at_level(logging.ERROR),
    ):
        assert run_esphome(["esphome", "upload", "device.yaml", *flag]) == 1
    read_config.assert_not_called()
    assert "only apply to an upload without a configuration" in caplog.text


def test_upload_with_config_goes_on_to_read_it() -> None:
    """Without the config-free settings, an upload with a config is unchanged."""
    from esphome.__main__ import run_esphome

    with (
        patch("esphome.compiled_config.load_compiled_config", return_value=None),
        patch("esphome.config.read_config", return_value=None) as read_config,
    ):
        assert run_esphome(["esphome", "upload", "device.yaml"]) == 2
    read_config.assert_called_once()


def test_upload_with_config_ignores_the_password_environment(
    monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture
) -> None:
    """ESPHOME_OTA_PASSWORD is removed and reported, as for other commands,
    and the config's own OTA settings apply."""
    from esphome.__main__ import run_esphome

    monkeypatch.setenv("ESPHOME_OTA_PASSWORD", "x")
    with (
        patch("esphome.compiled_config.load_compiled_config", return_value=None),
        patch("esphome.config.read_config", return_value=None) as read_config,
        caplog.at_level(logging.WARNING),
    ):
        assert run_esphome(["esphome", "upload", "device.yaml"]) == 2
    read_config.assert_called_once()
    assert "ESPHOME_OTA_PASSWORD" not in os.environ
    assert (
        "ESPHOME_OTA_PASSWORD is set but an upload with a configuration does "
        "not use it" in caplog.text
    )


def test_run_esphome_warns_for_a_password_another_command_ignores(
    monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture
) -> None:
    """ESPHOME_OTA_PASSWORD is removed and reported for every other command."""
    from esphome.__main__ import run_esphome

    monkeypatch.setenv("ESPHOME_OTA_PASSWORD", "x")
    with (
        patch.dict("esphome.__main__.PRE_CONFIG_ACTIONS", {"version": Mock()}),
        caplog.at_level(logging.WARNING),
    ):
        run_esphome(["esphome", "version"])
    assert "ESPHOME_OTA_PASSWORD" not in os.environ
    assert "ESPHOME_OTA_PASSWORD is set but the version command" in caplog.text


def _stored_yaml_blob(files: dict[str, bytes]) -> bytes:
    from esphome.components.store_yaml import _pack_envelope
    from esphome.helpers import zstd_module

    return zstd_module().compress(_pack_envelope(list(files.items())))


def test_recover_yaml_writes_the_stored_files(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture
) -> None:
    """The key comes from the environment and nothing reads a YAML file;
    every redacted secrets file is named."""
    from esphome.__main__ import run_esphome
    from esphome.components.store_yaml import SECRETS_SKELETON_HEADER

    monkeypatch.setenv("ESPHOME_API_KEY", VALID_OTA_KEY)
    out = tmp_path / "out"
    skeleton = SECRETS_SKELETON_HEADER.encode() + b"wifi_password: ''\n"
    blob = _stored_yaml_blob(
        {
            "dev.yaml": b"esphome:\n",
            "secrets.yaml": skeleton,
            "../common/secrets.yaml": skeleton,
            "store_yaml_uncaptured.yaml": b"x",
        }
    )
    with (
        patch("esphome.config.read_config") as read_config,
        patch(
            "esphome.api_client.async_recover_yaml", new=AsyncMock(return_value=blob)
        ) as recover,
    ):
        assert (
            run_esphome(
                ["esphome", "recover-yaml", "--device", "1.2.3.4", "--output", str(out)]
            )
            == 0
        )
    read_config.assert_not_called()
    recover.assert_awaited_once_with(["1.2.3.4"], 6053, VALID_OTA_KEY)
    assert "ESPHOME_API_KEY" not in os.environ
    assert (out / "dev" / "dev.yaml").read_bytes() == b"esphome:\n"
    printed = capsys.readouterr().out
    assert "Recovered 4 files" in printed
    root = out.resolve()
    for secrets in (root / "dev" / "secrets.yaml", root / "common" / "secrets.yaml"):
        assert f"Fill in the values in {secrets} before you install it." in printed
    assert "store_yaml_uncaptured.yaml lists files that were not stored" in printed


def test_recover_yaml_empty_key_connects_without_encryption(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture
) -> None:
    """A verbatim secrets.yaml (include_secrets: true) needs no filling in."""
    from esphome.__main__ import run_esphome

    monkeypatch.delenv("ESPHOME_API_KEY", raising=False)
    blob = _stored_yaml_blob({"dev.yaml": b"", "secrets.yaml": b"wifi_password: x\n"})
    with (
        patch("esphome.__main__.read_secret_line", return_value=""),
        patch(
            "esphome.api_client.async_recover_yaml", new=AsyncMock(return_value=blob)
        ) as recover,
    ):
        argv = [
            "esphome",
            "recover-yaml",
            "--device",
            "dev.local",
            "--api-port",
            "6054",
        ]
        assert run_esphome([*argv, "--output", str(tmp_path / "out")]) == 0
    recover.assert_awaited_once_with(["dev.local"], 6054, None)
    assert "Fill in" not in capsys.readouterr().out


def test_recover_yaml_rejects_a_serial_device(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture
) -> None:
    from esphome.__main__ import run_esphome

    monkeypatch.setenv("ESPHOME_API_KEY", "")
    with patch("esphome.api_client.async_recover_yaml") as recover:
        argv = ["esphome", "recover-yaml", "--device", "/dev/ttyUSB0"]
        assert run_esphome([*argv, "--output", str(tmp_path / "out")]) == 1
    recover.assert_not_called()
    assert "must be an IP address or a hostname" in caplog.text


@pytest.mark.parametrize("output", ["", "dev.yaml"])
def test_recover_yaml_refuses_a_folder_in_use(
    tmp_path: Path, caplog: pytest.LogCaptureFixture, output: str
) -> None:
    """A folder with files, or a file, is refused before connecting."""
    from esphome.__main__ import run_esphome

    (tmp_path / "dev.yaml").write_text("x")
    with patch("esphome.api_client.async_recover_yaml") as recover:
        argv = ["esphome", "recover-yaml", "--device", "1.2.3.4"]
        assert run_esphome([*argv, "--output", str(tmp_path / output)]) == 1
    recover.assert_not_called()
    assert "is not an empty folder" in caplog.text


def test_run_esphome_warns_for_an_api_key_another_command_ignores(
    monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture
) -> None:
    """ESPHOME_API_KEY is removed and reported for every other command."""
    from esphome.__main__ import run_esphome

    monkeypatch.setenv("ESPHOME_API_KEY", "x")
    with (
        patch.dict("esphome.__main__.PRE_CONFIG_ACTIONS", {"version": Mock()}),
        caplog.at_level(logging.WARNING),
    ):
        run_esphome(["esphome", "version"])
    assert "ESPHOME_API_KEY" not in os.environ
    assert "ESPHOME_API_KEY is set but the version command" in caplog.text


DELTA_CONFIG = {
    CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232, "allow_delta": True}]
}


def _esp32_firmware(tmp_path: Path) -> Path:
    firmware = (
        tmp_path / ".esphome" / "build" / "test" / ".pioenvs" / "test" / "firmware.bin"
    )
    firmware.parent.mkdir(parents=True, exist_ok=True)
    firmware.write_bytes(b"new image")
    return firmware


@pytest.mark.parametrize("fails", [False, True], ids=["success", "failure"])
def test_upload_program_delta_sends_a_patch_and_removes_it(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    fails: bool,
) -> None:
    """--delta-from sends the patch as type 0x03 and deletes the temporary patch, also when the upload fails."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    firmware = _esp32_firmware(tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    sent: dict[str, Any] = {}

    def _run_ota(*args: Any, **kwargs: Any) -> tuple[int, str]:
        sent["path"] = args[3]
        sent["bytes"] = args[3].read_bytes()
        if fails:
            raise EsphomeError("upload failed")
        return 0, "192.168.1.100"

    mock_run_ota.side_effect = _run_ota
    base = tmp_path / "base.bin"
    with (
        patch("esphome.delta_patch.make_patch", return_value=b"PATCH") as make,
        pytest.raises(EsphomeError, match="upload failed") if fails else nullcontext(),
    ):
        upload_program(DELTA_CONFIG, MockArgs(delta_from=str(base)), ["192.168.1.100"])

    make.assert_called_once_with(base, firmware)
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_APP_DELTA
    assert sent["bytes"] == b"PATCH"
    assert not sent["path"].exists()


def test_upload_program_delta_needs_allow_delta(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    _esp32_firmware(tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}]}

    with pytest.raises(EsphomeError, match="allow_delta: true"):
        upload_program(config, MockArgs(delta_from="base.bin"), ["192.168.1.100"])
    mock_run_ota.assert_not_called()


def test_upload_program_without_allow_delta_skips_all_delta_work(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Without allow_delta the upload is the plain one: no patch modules imported and no base kept."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    firmware = _esp32_firmware(tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")
    config = {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 3232}]}
    delta_modules = (
        "esphome.delta_upload",
        "esphome.delta_patch",
        "bsdiff4",
        "bsdiff4.core",
        "heatshrink2",
    )

    with patch.dict(sys.modules):
        for name in delta_modules:
            sys.modules.pop(name, None)
        exit_code, _ = upload_program(config, MockArgs(), ["192.168.1.100"])
        imported = [name for name in delta_modules if name in sys.modules]

    assert exit_code == 0
    assert imported == []
    assert mock_run_ota.call_args.args[3] == firmware
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_APP
    assert not _saved_base(tmp_path).exists()


@pytest.mark.parametrize(
    ("platform", "port_type", "config"),
    [
        pytest.param(PLATFORM_ESP32, "SERIAL", {}, id="serial"),
        pytest.param(
            PLATFORM_ESP32,
            "NETWORK",
            {
                CONF_OTA: [{CONF_PLATFORM: CONF_WEB_SERVER}],
                CONF_WEB_SERVER: {CONF_PORT: 80},
            },
            id="web_server",
        ),
        pytest.param(
            PLATFORM_BK72XX,
            "NETWORK",
            {CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_PORT: 8892}]},
            id="not_esp32",
        ),
    ],
)
def test_upload_program_delta_refused_on_routes_without_it(
    mock_run_ota: Mock,
    mock_run_web_server_ota: Mock,
    mock_upload_using_esptool: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    platform: str,
    port_type: str,
    config: ConfigType,
) -> None:
    """Routes that cannot send a patch refuse --delta-from instead of sending the full image."""
    setup_core(platform=platform, tmp_path=tmp_path)
    mock_get_port_type.return_value = port_type

    with pytest.raises(EsphomeError, match="--delta-from works only"):
        upload_program(config, MockArgs(delta_from="base.bin"), ["192.168.1.100"])
    mock_run_ota.assert_not_called()
    mock_run_web_server_ota.assert_not_called()
    mock_upload_using_esptool.assert_not_called()


def _saved_base(tmp_path: Path) -> Path:
    """The default delta_base: beside the storage JSON, outside the build folder."""
    return tmp_path / ".esphome" / "storage" / "test.yaml.last-installed.ota.bin"


def _write_saved_base(tmp_path: Path, data: bytes) -> None:
    base = _saved_base(tmp_path)
    base.parent.mkdir(parents=True, exist_ok=True)
    base.write_bytes(data)


def test_upload_program_delta_base_saved_after_a_full_upload(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """With allow_delta and no saved base, the full image goes and becomes the next base."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    firmware = _esp32_firmware(tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    with patch("esphome.delta_patch.make_patch") as make:
        exit_code, _ = upload_program(DELTA_CONFIG, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    make.assert_not_called()
    assert mock_run_ota.call_args.args[3] == firmware
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_APP
    assert _saved_base(tmp_path).read_bytes() == b"new image"
    # A clean build deletes the build folder; the base must not live there.
    assert CORE.build_path not in _saved_base(tmp_path).parents


@pytest.mark.parametrize(
    ("result", "saved"),
    [((0, "192.168.1.100"), b"new image"), ((1, None), b"old image")],
    ids=["success", "failure"],
)
def test_upload_program_delta_base_used_automatically(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    result: tuple[int, str | None],
    saved: bytes,
) -> None:
    """A saved base turns the next upload into a patch; only a finished upload replaces the base."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    firmware = _esp32_firmware(tmp_path)
    _write_saved_base(tmp_path, b"old image")
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = result

    with patch("esphome.delta_patch.make_patch", return_value=b"PATCH") as make:
        exit_code, _ = upload_program(DELTA_CONFIG, MockArgs(), ["192.168.1.100"])

    assert exit_code == result[0]
    make.assert_called_once_with(_saved_base(tmp_path), firmware)
    assert mock_run_ota.call_count == 1
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_APP_DELTA
    assert _saved_base(tmp_path).read_bytes() == saved


def test_upload_program_delta_refused_falls_back_to_the_full_image(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """A device that refuses the patch made from the saved base gets the full image in the same run."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    firmware = _esp32_firmware(tmp_path)
    _write_saved_base(tmp_path, b"old image")
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.side_effect = [
        OTADeltaRefused("made for another firmware"),
        (0, "192.168.1.100"),
    ]

    with patch("esphome.delta_patch.make_patch", return_value=b"PATCH"):
        exit_code, _ = upload_program(DELTA_CONFIG, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    types = [c.args[4] for c in mock_run_ota.call_args_list]
    assert types == [OTA_TYPE_UPDATE_APP_DELTA, OTA_TYPE_UPDATE_APP]
    assert mock_run_ota.call_args.args[3] == firmware
    assert _saved_base(tmp_path).read_bytes() == b"new image"


@pytest.mark.parametrize(
    "error",
    [EsphomeError("bad base"), ImportError("no bsdiff4"), MemoryError(), OSError()],
    ids=["bad_base", "import", "memory", "os"],
)
def test_upload_program_delta_unusable_base_falls_back(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    error: Exception,
) -> None:
    """A saved base no patch can be made from means a full upload, not an error."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    _esp32_firmware(tmp_path)
    _write_saved_base(tmp_path, b"not an image")
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    with patch("esphome.delta_patch.make_patch", side_effect=error):
        exit_code, _ = upload_program(DELTA_CONFIG, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    assert mock_run_ota.call_count == 1
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_APP


def test_upload_program_delta_from_refused_does_not_fall_back(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """A patch asked for with --delta-from fails instead of quietly sending the full image."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    _esp32_firmware(tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.side_effect = OTADeltaRefused("made for another firmware")

    with patch("esphome.delta_patch.make_patch", return_value=b"PATCH"):
        exit_code, _ = upload_program(
            DELTA_CONFIG, MockArgs(delta_from="base.bin"), ["192.168.1.100"]
        )

    assert exit_code == 1
    assert mock_run_ota.call_count == 1
    assert not _saved_base(tmp_path).exists()


@pytest.mark.parametrize(
    ("result", "saved"),
    [((0, "192.168.1.100"), b"new image"), ((1, None), b"old image")],
)
def test_upload_program_web_server_upload_keeps_the_delta_base(
    mock_run_web_server_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    result: tuple[int, str | None],
    saved: bytes,
) -> None:
    """A web_server upload that succeeds becomes the base of the next native patch."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    _esp32_firmware(tmp_path)
    _write_saved_base(tmp_path, b"old image")
    mock_get_port_type.return_value = "NETWORK"
    mock_run_web_server_ota.return_value = result
    config = {
        CONF_OTA: [*DELTA_CONFIG[CONF_OTA], {CONF_PLATFORM: CONF_WEB_SERVER}],
        CONF_WEB_SERVER: {CONF_PORT: 80},
    }

    exit_code, _ = upload_program(
        config, MockArgs(ota_platform=CONF_WEB_SERVER), ["192.168.1.100"]
    )

    assert exit_code == result[0]
    assert _saved_base(tmp_path).read_bytes() == saved


def test_upload_program_delta_base_option_sets_the_path(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """delta_base is relative to the configuration folder."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    _esp32_firmware(tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")
    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_delta": True,
                "delta_base": "ota/kitchen.ota.bin",
            }
        ]
    }

    upload_program(config, MockArgs(), ["192.168.1.100"])

    saved = CORE.relative_config_path("ota/kitchen.ota.bin")
    assert saved.read_bytes() == b"new image"
    assert not _saved_base(tmp_path).exists()


def test_upload_program_delta_from_bad_base_fails(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """A --delta-from base no patch can be made from is an error, not a quiet full upload."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    _esp32_firmware(tmp_path)
    mock_get_port_type.return_value = "NETWORK"

    with (
        patch("esphome.delta_patch.make_patch", side_effect=EsphomeError("bad base")),
        pytest.raises(EsphomeError, match="bad base"),
    ):
        upload_program(DELTA_CONFIG, MockArgs(delta_from="base.bin"), ["192.168.1.100"])
    mock_run_ota.assert_not_called()


def test_upload_program_allow_delta_partition_table_is_sent_as_is(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """With allow_delta on, a partition table upload is unchanged and does not become the delta base."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")
    partition_file = tmp_path / "partitions.bin"
    partition_file.write_bytes(_make_partition_table_bytes())
    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_delta": True,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(partition_file), partition_table=True)

    assert upload_program(config, args, ["192.168.1.100"])[0] == 0
    assert mock_run_ota.call_args.args[3] == partition_file
    assert mock_run_ota.call_args.args[4] == OTA_TYPE_UPDATE_PARTITION_TABLE
    assert not _saved_base(tmp_path).exists()


def test_upload_program_delta_from_is_for_app_updates(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    partition_file = tmp_path / "partitions.bin"
    partition_file.write_bytes(_make_partition_table_bytes())
    config = {
        CONF_OTA: [
            {
                CONF_PLATFORM: CONF_ESPHOME,
                CONF_PORT: 3232,
                "allow_delta": True,
                "allow_partition_access": True,
            }
        ]
    }
    args = MockArgs(file=str(partition_file), partition_table=True, delta_from="b")

    with pytest.raises(EsphomeError, match="for app updates only"):
        upload_program(config, args, ["192.168.1.100"])
    mock_run_ota.assert_not_called()


def test_upload_without_config_refuses_delta_from(
    mock_run_ota: Mock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Without the YAML there is no allow_delta to check, so --delta-from is refused."""
    from esphome.__main__ import run_esphome

    image = tmp_path / "firmware.bin"
    image.write_bytes(ESP32_IMAGE)
    with caplog.at_level(logging.ERROR):
        assert run_esphome([*_upload_argv(image), "--delta-from", "base.bin"]) == 1
    mock_run_ota.assert_not_called()
    assert "--delta-from needs the device's YAML configuration" in caplog.text


def test_upload_program_delta_base_is_the_uploaded_file(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
) -> None:
    """Uploading the saved base itself with --file succeeds and leaves it in place."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    _esp32_firmware(tmp_path)
    _write_saved_base(tmp_path, b"saved image")
    base = _saved_base(tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    with patch("esphome.delta_patch.make_patch", return_value=b"PATCH"):
        exit_code, _ = upload_program(
            DELTA_CONFIG, MockArgs(file=str(base)), ["192.168.1.100"]
        )

    assert exit_code == 0
    assert base.read_bytes() == b"saved image"


def test_upload_program_delta_base_write_failure_is_a_warning(
    mock_run_ota: Mock,
    mock_get_port_type: Mock,
    tmp_path: Path,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The device already runs the new image, so a failed save only warns."""
    setup_core(platform=PLATFORM_ESP32, tmp_path=tmp_path)
    _esp32_firmware(tmp_path)
    mock_get_port_type.return_value = "NETWORK"
    mock_run_ota.return_value = (0, "192.168.1.100")

    with (
        patch("shutil.copyfile", side_effect=OSError(28, "No space left on device")),
        caplog.at_level(logging.WARNING),
    ):
        exit_code, _ = upload_program(DELTA_CONFIG, MockArgs(), ["192.168.1.100"])

    assert exit_code == 0
    assert "Could not keep" in caplog.text
