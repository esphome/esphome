"""Tests for the wizard.py file."""

import importlib.util
from pathlib import Path
from typing import Any
from unittest.mock import MagicMock, patch

import pytest
from pytest import MonkeyPatch

from esphome.components.bk72xx.boards import BK72XX_BOARD_PINS
from esphome.components.esp32.boards import ESP32_BOARD_PINS
from esphome.components.esp8266.boards import ESP8266_BOARD_PINS
from esphome.components.ln882x.boards import LN882X_BOARD_PINS
from esphome.components.rp2.boards import RP2_BOARD_PINS
from esphome.components.rtl87xx.boards import RTL87XX_BOARD_PINS
from esphome.core import CORE
import esphome.wizard as wz


@pytest.fixture
def default_config() -> dict[str, Any]:
    return {
        "type": "basic",
        "name": "test-name",
        "platform": "ESP8266",
        "board": "esp01_1m",
        "ssid": "test_ssid",
        "psk": "test_psk",
    }


@pytest.fixture
def wizard_answers() -> list[str]:
    return [
        "test-node",  # Name of the node
        "ESP8266",  # platform
        "nodemcuv2",  # board
        "SSID",  # ssid
        "psk",  # wifi password
    ]


def test_sanitize_quotes_replaces_with_escaped_char():
    """
    The sanitize_quotes function should replace double quotes with their escaped equivalents
    """
    # Given
    input_str = '"key": "value"'

    # When
    output_str = wz.sanitize_double_quotes(input_str)

    # Then
    assert output_str == '\\"key\\": \\"value\\"'


def test_config_file_fallback_ap_includes_descriptive_name(
    default_config: dict[str, Any],
):
    """
    The fallback AP should include the node and a descriptive name
    """
    # Given
    default_config["name"] = "test_node"

    # When
    config = wz.wizard_file(**default_config)

    # Then
    assert 'ssid: "Test Node Fallback Hotspot"' in config


def test_config_file_fallback_ap_name_less_than_32_chars(
    default_config: dict[str, Any],
):
    """
    The fallback AP name must be less than 32 chars.
    Since it is composed of the node name and "Fallback Hotspot" this can be too long and needs truncating
    """
    # Given
    default_config["name"] = "a_very_long_name_for_this_node"

    # When
    config = wz.wizard_file(**default_config)

    # Then
    assert 'ssid: "A Very Long Name For This Node"' in config


def test_config_file_should_include_ota(default_config: dict[str, Any]):
    """
    The Over-The-Air update should be enabled by default
    """
    # Given

    # When
    config = wz.wizard_file(**default_config)

    # Then
    assert "ota:" in config


def test_config_file_should_use_encryption_when_api_key_set(
    default_config: dict[str, Any],
):
    """
    With an API encryption key and no OTA password the OTA block reuses the key
    """
    # Given
    default_config["api_encryption_key"] = (
        "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
    )

    # When
    config = wz.wizard_file(**default_config)

    # Then
    assert "ota:\n  - platform: esphome\n    encryption:" in config
    assert "password" not in config.split("ota:")[1].split("wifi:")[0]


def test_config_file_should_include_ota_when_password_set(
    default_config: dict[str, Any],
):
    """
    The Over-The-Air update should be enabled when an OTA password is set
    """
    # Given
    default_config["ota_password"] = "foo"

    # When
    config = wz.wizard_file(**default_config)

    # Then
    assert "ota:" in config
    assert 'password: "foo"' in config


def test_config_file_prefers_api_key_over_ota_password(
    default_config: dict[str, Any],
) -> None:
    """With an api key the OTA block inherits it instead of the deprecated password."""
    default_config["ota_password"] = "foo"
    default_config["api_encryption_key"] = (
        "bOFFzzvfpg5DB94DuBGLXD/hMnhpDKgP9UQyBulwWVU="
    )

    config = wz.wizard_file(**default_config)

    ota_block = config.split("ota:")[1].split("wifi:")[0]
    assert "encryption:" in ota_block
    assert "password" not in ota_block


def test_config_file_should_include_api_encryption_key(
    default_config: dict[str, Any],
):
    """
    The API encryption key should be included when set
    """
    # Given
    default_config["api_encryption_key"] = "test_encryption_key_base64=="

    # When
    config = wz.wizard_file(**default_config)

    # Then
    assert "api:" in config
    assert "encryption:" in config
    assert 'key: "test_encryption_key_base64=="' in config


def test_wizard_write_sets_platform(
    default_config: dict[str, Any], tmp_path: Path, monkeypatch: MonkeyPatch
):
    """
    If the platform is not explicitly set, use "ESP8266" if the board is one of the ESP8266 boards
    """
    # Given
    del default_config["platform"]
    monkeypatch.setattr(wz, "write_file", MagicMock())
    monkeypatch.setattr(CORE, "config_path", tmp_path.parent)

    # When
    wz.wizard_write(tmp_path, **default_config)

    # Then
    generated_config = wz.write_file.call_args.args[1]
    assert "esp8266:" in generated_config


def test_wizard_empty_config(tmp_path: Path, monkeypatch: MonkeyPatch):
    """
    The wizard should be able to create an empty configuration
    """
    # Given
    empty_config = {
        "type": "empty",
        "name": "test-empty",
    }
    monkeypatch.setattr(wz, "write_file", MagicMock())
    monkeypatch.setattr(CORE, "config_path", tmp_path.parent)

    # When
    wz.wizard_write(tmp_path, **empty_config)

    # Then
    generated_config = wz.write_file.call_args.args[1]
    assert generated_config == ""


def test_wizard_upload_config(tmp_path: Path, monkeypatch: MonkeyPatch):
    """
    The wizard should be able to import an base64 encoded configuration
    """
    # Given
    empty_config = {
        "type": "upload",
        "name": "test-upload",
        "file_text": "# imported file 📁\n\n",
    }
    monkeypatch.setattr(wz, "write_file", MagicMock())
    monkeypatch.setattr(CORE, "config_path", tmp_path.parent)

    # When
    wz.wizard_write(tmp_path, **empty_config)

    # Then
    generated_config = wz.write_file.call_args.args[1]
    assert generated_config == "# imported file 📁\n\n"


def test_wizard_write_defaults_platform_from_board_esp8266(
    default_config: dict[str, Any], tmp_path: Path, monkeypatch: MonkeyPatch
):
    """
    If the platform is not explicitly set, use "ESP8266" if the board is one of the ESP8266 boards
    """
    # Given
    del default_config["platform"]
    default_config["board"] = [*ESP8266_BOARD_PINS][0]

    monkeypatch.setattr(wz, "write_file", MagicMock())
    monkeypatch.setattr(CORE, "config_path", tmp_path.parent)

    # When
    wz.wizard_write(tmp_path, **default_config)

    # Then
    generated_config = wz.write_file.call_args.args[1]
    assert "esp8266:" in generated_config


def test_wizard_write_defaults_platform_from_board_esp32(
    default_config: dict[str, Any], tmp_path: Path, monkeypatch: MonkeyPatch
):
    """
    If the platform is not explicitly set, use "ESP32" if the board is one of the ESP32 boards
    """
    # Given
    del default_config["platform"]
    default_config["board"] = [*ESP32_BOARD_PINS][0]

    monkeypatch.setattr(wz, "write_file", MagicMock())
    monkeypatch.setattr(CORE, "config_path", tmp_path.parent)

    # When
    wz.wizard_write(tmp_path, **default_config)

    # Then
    generated_config = wz.write_file.call_args.args[1]
    assert "esp32:" in generated_config


def test_wizard_write_defaults_platform_from_board_bk72xx(
    default_config: dict[str, Any], tmp_path: Path, monkeypatch: MonkeyPatch
):
    """
    If the platform is not explicitly set, use "BK72XX" if the board is one of BK72XX boards
    """
    # Given
    del default_config["platform"]
    default_config["board"] = [*BK72XX_BOARD_PINS][0]

    monkeypatch.setattr(wz, "write_file", MagicMock())
    monkeypatch.setattr(CORE, "config_path", tmp_path.parent)

    # When
    wz.wizard_write(tmp_path, **default_config)

    # Then
    generated_config = wz.write_file.call_args.args[1]
    assert "bk72xx:" in generated_config


def test_wizard_write_defaults_platform_from_board_ln882x(
    default_config: dict[str, Any], tmp_path: Path, monkeypatch: MonkeyPatch
):
    """
    If the platform is not explicitly set, use "LN882X" if the board is one of LN882X boards
    """
    # Given
    del default_config["platform"]
    default_config["board"] = [*LN882X_BOARD_PINS][0]

    monkeypatch.setattr(wz, "write_file", MagicMock())
    monkeypatch.setattr(CORE, "config_path", tmp_path.parent)

    # When
    wz.wizard_write(tmp_path, **default_config)

    # Then
    generated_config = wz.write_file.call_args.args[1]
    assert "ln882x:" in generated_config


def test_wizard_write_defaults_platform_from_board_rtl87xx(
    default_config: dict[str, Any], tmp_path: Path, monkeypatch: MonkeyPatch
):
    """
    If the platform is not explicitly set, use "RTL87XX" if the board is one of RTL87XX boards
    """
    # Given
    del default_config["platform"]
    default_config["board"] = [*RTL87XX_BOARD_PINS][0]

    monkeypatch.setattr(wz, "write_file", MagicMock())
    monkeypatch.setattr(CORE, "config_path", tmp_path.parent)

    # When
    wz.wizard_write(tmp_path, **default_config)

    # Then
    generated_config = wz.write_file.call_args.args[1]
    assert "rtl87xx:" in generated_config


def test_wizard_write_defaults_platform_from_board_rp2(
    default_config: dict[str, Any], tmp_path: Path, monkeypatch: MonkeyPatch
):
    """
    If the platform is not explicitly set, use "RP2" when the board is in
    the RP2 boards list. The generated config must use the canonical
    ``rp2:`` top-level key (not the deprecated ``rp2040:`` alias).
    """
    # Given
    del default_config["platform"]
    default_config["board"] = [*RP2_BOARD_PINS][0]

    monkeypatch.setattr(wz, "write_file", MagicMock())
    monkeypatch.setattr(CORE, "config_path", tmp_path.parent)

    # When
    wz.wizard_write(tmp_path, **default_config)

    # Then
    generated_config = wz.write_file.call_args.args[1]
    assert "rp2:" in generated_config
    # Guard against regressing to the legacy alias key.
    assert "rp2040:" not in generated_config


def test_safe_print_step_prints_step_number_and_description(monkeypatch: MonkeyPatch):
    """
    The safe_print_step function prints the step number and the passed description
    """
    # Given
    monkeypatch.setattr(wz, "safe_print", MagicMock())
    monkeypatch.setattr(wz, "sleep", lambda time: 0)

    step_num = 22
    step_desc = "foobartest"

    # When
    wz.safe_print_step(step_num, step_desc)

    # Then
    # Collect arguments to all safe_print() calls (substituting "" for any empty ones)
    all_args = [
        call.args[0] if len(call.args) else "" for call in wz.safe_print.call_args_list
    ]

    assert any(step_desc == arg for arg in all_args)
    assert any(f"STEP {step_num}" in arg for arg in all_args)


def test_default_input_uses_default_if_no_input_supplied(monkeypatch: MonkeyPatch):
    """
    The default_input() function should return the supplied default value if the user doesn't enter anything
    """

    # Given
    monkeypatch.setattr("builtins.input", lambda _=None: "")
    default_string = "foobar"

    # When
    retval = wz.default_input("", default_string)

    # Then
    assert retval == default_string


def test_default_input_uses_user_supplied_value(monkeypatch: MonkeyPatch):
    """
    The default_input() function should return the value that the user enters
    """

    # Given
    user_input = "A value"
    monkeypatch.setattr("builtins.input", lambda _=None: user_input)
    default_string = "foobar"

    # When
    retval = wz.default_input("", default_string)

    # Then
    assert retval == user_input


def test_strip_accents_removes_diacritics():
    """
    The strip_accents() function should remove diacritics (umlauts)
    """

    # Given
    input_str = "Kühne"
    expected_str = "Kuhne"

    # When
    output_str = wz.strip_accents(input_str)

    # Then
    assert output_str == expected_str


def test_wizard_rejects_path_with_invalid_extension():
    """
    The wizard should reject config files that are not yaml
    """

    # Given
    config_file = Path("test.json")

    # When
    retval = wz.wizard(config_file)

    # Then
    assert retval == 1


def test_wizard_rejects_existing_files(tmp_path):
    """
    The wizard should reject any configuration file that already exists
    """

    # Given
    config_file = tmp_path / "test.yaml"
    config_file.write_text("")

    # When
    retval = wz.wizard(config_file)

    # Then
    assert retval == 2


def test_wizard_accepts_default_answers_esp8266(
    tmp_path: Path, monkeypatch: MonkeyPatch, wizard_answers: list[str]
):
    """
    The wizard should accept the given default answers for esp8266
    """

    # Given
    config_file = tmp_path / "test.yaml"
    input_mock = MagicMock(side_effect=wizard_answers)
    monkeypatch.setattr("builtins.input", input_mock)
    monkeypatch.setattr(wz, "safe_print", lambda t=None, end=None: 0)
    monkeypatch.setattr(wz, "sleep", lambda _: 0)
    monkeypatch.setattr(wz, "wizard_write", MagicMock())

    # When
    retval = wz.wizard(config_file)

    # Then
    assert retval == 0


def test_wizard_accepts_default_answers_esp32(
    tmp_path: Path, monkeypatch: MonkeyPatch, wizard_answers: list[str]
):
    """
    The wizard should accept the given default answers for esp32
    """

    # Given
    wizard_answers[1] = "ESP32"
    wizard_answers[2] = "nodemcu-32s"
    config_file = tmp_path / "test.yaml"
    input_mock = MagicMock(side_effect=wizard_answers)
    monkeypatch.setattr("builtins.input", input_mock)
    monkeypatch.setattr(wz, "safe_print", lambda t=None, end=None: 0)
    monkeypatch.setattr(wz, "sleep", lambda _: 0)
    monkeypatch.setattr(wz, "wizard_write", MagicMock())

    # When
    retval = wz.wizard(config_file)

    # Then
    assert retval == 0


def test_wizard_accepts_default_answers_bk72xx(
    tmp_path: Path, monkeypatch: MonkeyPatch, wizard_answers: list[str]
):
    """
    The wizard should accept the given default answers for bk72xx. The
    libretiny branch also exercises the False side of the
    ``elif platform == "RP2":`` checks in the platform / board-link
    elif chain (without this, those branches show as partial coverage
    because only the rpipico interactive test reaches them with platform
    == "RP2").
    """
    # Given
    wizard_answers[1] = "BK72XX"
    wizard_answers[2] = next(iter(BK72XX_BOARD_PINS))
    config_file = tmp_path / "test.yaml"
    input_mock = MagicMock(side_effect=wizard_answers)
    monkeypatch.setattr("builtins.input", input_mock)
    monkeypatch.setattr(wz, "safe_print", lambda t=None, end=None: 0)
    monkeypatch.setattr(wz, "sleep", lambda _: 0)
    monkeypatch.setattr(wz, "wizard_write", MagicMock())

    # When
    retval = wz.wizard(config_file)

    # Then
    assert retval == 0


def test_wizard_offers_better_node_name(
    tmp_path: Path, monkeypatch: MonkeyPatch, wizard_answers: list[str]
):
    """
    When the node name does not conform, a better alternative is offered
    * Removes special chars
    * Replaces spaces with hyphens
    * Replaces underscores with hyphens
    * Converts all uppercase letters to lowercase
    """

    # Given
    wizard_answers[0] = "Küche_Unten #2"
    expected_name = "kuche-unten-2"
    monkeypatch.setattr(
        wz, "default_input", MagicMock(side_effect=lambda _, default: default)
    )

    config_file = tmp_path / "test.yaml"
    input_mock = MagicMock(side_effect=wizard_answers)
    monkeypatch.setattr("builtins.input", input_mock)
    monkeypatch.setattr(wz, "safe_print", lambda t=None, end=None: 0)
    monkeypatch.setattr(wz, "sleep", lambda _: 0)
    monkeypatch.setattr(wz, "wizard_write", MagicMock())

    # When
    retval = wz.wizard(config_file)

    # Then
    assert retval == 0
    assert wz.default_input.call_args.args[1] == expected_name


def test_wizard_requires_correct_platform(
    tmp_path: Path, monkeypatch: MonkeyPatch, wizard_answers: list[str]
):
    """
    When the platform is not either esp32 or esp8266, the wizard should reject it
    """

    # Given
    wizard_answers.insert(1, "foobar")  # add invalid entry for platform

    config_file = tmp_path / "test.yaml"
    input_mock = MagicMock(side_effect=wizard_answers)
    monkeypatch.setattr("builtins.input", input_mock)
    monkeypatch.setattr(wz, "safe_print", lambda t=None, end=None: 0)
    monkeypatch.setattr(wz, "sleep", lambda _: 0)
    monkeypatch.setattr(wz, "wizard_write", MagicMock())

    # When
    retval = wz.wizard(config_file)

    # Then
    assert retval == 0


def test_wizard_requires_correct_board(
    tmp_path: Path, monkeypatch: MonkeyPatch, wizard_answers: list[str]
):
    """
    When the board is not a valid esp8266 board, the wizard should reject it
    """

    # Given
    wizard_answers.insert(2, "foobar")  # add an invalid entry for board

    config_file = tmp_path / "test.yaml"
    input_mock = MagicMock(side_effect=wizard_answers)
    monkeypatch.setattr("builtins.input", input_mock)
    monkeypatch.setattr(wz, "safe_print", lambda t=None, end=None: 0)
    monkeypatch.setattr(wz, "sleep", lambda _: 0)
    monkeypatch.setattr(wz, "wizard_write", MagicMock())

    # When
    retval = wz.wizard(config_file)

    # Then
    assert retval == 0


def test_wizard_requires_valid_ssid(
    tmp_path: Path, monkeypatch: MonkeyPatch, wizard_answers: list[str]
):
    """
    When the board is not a valid esp8266 board, the wizard should reject it
    """

    # Given
    wizard_answers.insert(3, "")  # add an invalid entry for ssid

    config_file = tmp_path / "test.yaml"
    input_mock = MagicMock(side_effect=wizard_answers)
    monkeypatch.setattr("builtins.input", input_mock)
    monkeypatch.setattr(wz, "safe_print", lambda t=None, end=None: 0)
    monkeypatch.setattr(wz, "sleep", lambda _: 0)
    monkeypatch.setattr(wz, "wizard_write", MagicMock())

    # When
    retval = wz.wizard(config_file)

    # Then
    assert retval == 0


def test_wizard_write_protects_existing_config(
    tmp_path: Path, default_config: dict[str, Any], monkeypatch: MonkeyPatch
):
    """
    The wizard_write function should not overwrite existing config files and return False
    """
    # Given
    config_file = tmp_path / "test.yaml"
    original_content = "# Original config content\n"
    config_file.write_text(original_content)

    monkeypatch.setattr(CORE, "config_path", tmp_path.parent)

    # When
    result = wz.wizard_write(config_file, **default_config)

    # Then
    assert result is False  # Should return False when file exists
    assert config_file.read_text() == original_content


def test_wizard_uses_the_api_key_for_ota(
    tmp_path: Path, monkeypatch: MonkeyPatch, wizard_answers: list[str]
):
    """
    The wizard generates an api key and does not ask for an OTA password;
    the key secures OTA updates
    """

    # Given
    config_file = tmp_path / "test.yaml"
    input_mock = MagicMock(side_effect=wizard_answers)
    monkeypatch.setattr("builtins.input", input_mock)
    monkeypatch.setattr(wz, "safe_print", lambda t=None, end=None: 0)
    monkeypatch.setattr(wz, "sleep", lambda _: 0)
    wizard_write_mock = MagicMock(return_value=True)
    monkeypatch.setattr(wz, "wizard_write", wizard_write_mock)

    # When
    retval = wz.wizard(config_file)

    # Then
    assert retval == 0
    call_kwargs = wizard_write_mock.call_args.kwargs
    assert "api_encryption_key" in call_kwargs
    assert "ota_password" not in call_kwargs
    assert input_mock.call_count == len(wizard_answers)


def test_wizard_accepts_rpipico_board(tmp_path: Path, monkeypatch: MonkeyPatch):
    """
    The wizard should handle rpipico board which doesn't support WiFi.
    This tests the branch where api_encryption_key is None.
    """

    # Given
    wizard_answers_rp2040 = [
        "test-node",  # Name of the node
        "RP2",  # platform (canonical name; ``RP2040`` was the legacy alias)
        "rpipico",  # board (no WiFi support)
    ]
    config_file = tmp_path / "test.yaml"
    input_mock = MagicMock(side_effect=wizard_answers_rp2040)
    monkeypatch.setattr("builtins.input", input_mock)
    monkeypatch.setattr(wz, "safe_print", lambda t=None, end=None: 0)
    monkeypatch.setattr(wz, "sleep", lambda _: 0)
    wizard_write_mock = MagicMock(return_value=True)
    monkeypatch.setattr(wz, "wizard_write", wizard_write_mock)

    # When
    retval = wz.wizard(config_file)

    # Then
    assert retval == 0
    call_kwargs = wizard_write_mock.call_args.kwargs
    # rpipico doesn't support WiFi, so no api_encryption_key or ota_password
    assert "api_encryption_key" not in call_kwargs
    assert "ota_password" not in call_kwargs


def test_fallback_psk_uses_secrets_choice(
    default_config: dict[str, Any],
) -> None:
    """Test that fallback PSK is generated using secrets.choice."""
    with patch("esphome.wizard.secrets.choice", return_value="X") as mock_choice:
        config = wz.wizard_file(**default_config)

    assert 'password: "XXXXXXXXXXXX"' in config
    assert mock_choice.call_count == 12


def test_wizard_file_rpipico_has_no_wifi_or_api() -> None:
    """The rpipico has no WiFi, so the config stops after the logger."""
    config = wz.wizard_file(name="pico", platform="RP2", board="rpipico")

    assert "logger:" in config
    assert "api:" not in config
    assert "wifi:" not in config


def test_wizard_file_secret_ssid_is_not_quoted(
    default_config: dict[str, Any],
) -> None:
    default_config["ssid"] = "!secret wifi_ssid"
    default_config["psk"] = "!secret wifi_password"

    config = wz.wizard_file(**default_config)

    assert "  ssid: !secret wifi_ssid\n" in config
    assert "  password: !secret wifi_password\n" in config


def test_wizard_file_without_ssid_comments_out_credentials(
    default_config: dict[str, Any],
) -> None:
    del default_config["ssid"]
    del default_config["psk"]

    config = wz.wizard_file(**default_config)

    assert '  # ssid: "My SSID"' in config
    assert '  # password: "mypassword"' in config


def test_wizard_write_rejects_unknown_board(
    tmp_path: Path, default_config: dict[str, Any], monkeypatch: MonkeyPatch
) -> None:
    del default_config["platform"]
    default_config["board"] = "not_a_real_board"
    monkeypatch.setattr(CORE, "config_path", tmp_path.parent)

    result = wz.wizard_write(tmp_path / "test.yaml", **default_config)

    assert result is False
    assert not (tmp_path / "test.yaml").exists()


def test_wizard_returns_error_when_write_fails(
    tmp_path: Path, monkeypatch: MonkeyPatch, wizard_answers: list[str]
) -> None:
    monkeypatch.setattr("builtins.input", MagicMock(side_effect=wizard_answers))
    monkeypatch.setattr(wz, "safe_print", lambda t=None, end=None: 0)
    monkeypatch.setattr(wz, "sleep", lambda _: 0)
    monkeypatch.setattr(wz, "wizard_write", MagicMock(return_value=False))

    assert wz.wizard(tmp_path / "test.yaml") == 1


def test_quickwizard_env_replaces_sleep_with_noop(monkeypatch: MonkeyPatch) -> None:
    """With ESPHOME_QUICKWIZARD set the module defines a no-op sleep."""
    monkeypatch.setenv("ESPHOME_QUICKWIZARD", "1")
    # Load a private copy so the real module is left untouched
    spec = importlib.util.spec_from_file_location("_quick_wizard", wz.__file__)
    assert spec is not None
    assert spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)

    assert module.sleep(10) is None
    assert module.sleep.__module__ == "_quick_wizard"
