"""Configuration tests for raw installer numbers."""

from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest

from esphome.components.mitsubishi_cn105.number import CONFIG_SCHEMA
from esphome.config import load_config
import esphome.config_validation as cv
from esphome.core import CORE


def test_all_installer_codes(component_fixture_path: Callable[[str], Path]) -> None:
    CORE.config_path = component_fixture_path("installer_all.yaml")
    config = load_config({})
    assert not config.errors
    entries = config["number"][0]["installer_settings"]
    assert [entry["code"] for entry in entries] == list(range(101, 164))
    assert entries[24]["name"] == "Installer Function 125"
    assert all(entry["mode"] == "BOX" for entry in entries)
    assert config["number"][0]["recover_on_write"] is False


def test_duplicate_installer_codes(
    component_fixture_path: Callable[[str], Path],
) -> None:
    CORE.config_path = component_fixture_path("installer_duplicate.yaml")
    errors = load_config({}).errors
    assert any(
        "Installer function codes must be unique" in str(error) for error in errors
    )


@pytest.mark.parametrize(
    "settings",
    [
        [],
        [{"code": 100, "name": "Low"}],
        [{"code": 164, "name": "High"}],
        [{"code": 125.5, "name": "Fractional"}],
        "unknown",
    ],
)
def test_invalid_installer_settings(settings: Any) -> None:
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA({"installer_settings": settings})


@pytest.mark.parametrize("code", [101, 125, 163])
def test_selected_installer_setting(code: int) -> None:
    config = CONFIG_SCHEMA(
        {
            "installer_settings": [
                {"code": code, "name": "Installer Setting", "disabled_by_default": True}
            ]
        }
    )
    entry = config["installer_settings"][0]
    assert entry["code"] == code
    assert entry["entity_category"] == "config"
    assert entry["disabled_by_default"]
    assert entry["mode"] == "BOX"


def test_all_installer_codegen(
    component_fixture_path: Callable[[str], Path],
    generate_main: Callable[[str | Path], str],
) -> None:
    source = generate_main(component_fixture_path("installer_all.yaml"))
    assert any(
        define.name == "USE_MITSUBISHI_CN105_INSTALLER_NUMBER"
        for define in CORE.defines
    )
    assert source.count("->publish_installer_setting();") == 63
    assert "->set_installer_publisher(" in source
    assert "InstallerNumber(ac, 125, false)" in source


def test_recover_on_write_codegen(
    component_fixture_path: Callable[[str], Path],
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
) -> None:
    fixture = component_fixture_path("installer_all.yaml").read_text()
    config = tmp_path / "installer_recovery.yaml"
    config.write_text(
        fixture.replace(
            "installer_settings: all",
            "installer_settings: all\n    recover_on_write: true",
        )
    )
    source = generate_main(config)
    assert "InstallerNumber(ac, 125, true)" in source
