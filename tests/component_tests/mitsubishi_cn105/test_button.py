"""Configuration and code generation for installer queries."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.mitsubishi_cn105.button import FINAL_VALIDATE_SCHEMA
from esphome.config import load_config
import esphome.config_validation as cv
from esphome.core import CORE, ID
import esphome.final_validate as fv


def test_installer_query(
    component_fixture_path: Callable[[str], Path],
    generate_main: Callable[[str | Path], str],
) -> None:
    source = generate_main(component_fixture_path("installer_query.yaml"))
    assert CORE.config["button"][0]["query_params"]["entity_category"] == "diagnostic"
    assert "->query_installer_settings();" in source
    assert any(
        define.name == "USE_MITSUBISHI_CN105_INSTALLER_NUMBER"
        for define in CORE.defines
    )
    assert "Installer Settings Query" in source


def test_query_without_numbers_is_rejected(
    component_fixture_path: Callable[[str], Path],
) -> None:
    CORE.config_path = component_fixture_path("installer_query_only.yaml")
    errors = load_config({}).errors
    assert any(
        "Mitsubishi CN105 installer numbers to be configured" in str(error)
        for error in errors
    )


def test_query_rejects_numbers_on_another_hub() -> None:
    token = fv.full_config.set(
        {
            "number": [
                {"platform": "mitsubishi_cn105", "mitsubishi_cn105_id": ID("other")}
            ]
        }
    )
    try:
        with pytest.raises(
            cv.Invalid, match="Mitsubishi CN105 installer numbers to be configured"
        ):
            FINAL_VALIDATE_SCHEMA({"mitsubishi_cn105_id": ID("hp")})
    finally:
        fv.full_config.reset(token)
