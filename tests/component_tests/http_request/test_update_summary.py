"""Update defines: release notes kept for MQTT and on_update_available, client checks with api."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE


@pytest.mark.parametrize(
    ("config", "kept"),
    [
        ("update_base.yaml", False),
        ("update_mqtt.yaml", True),
        ("update_automation.yaml", True),
    ],
)
def test_summary_define(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    kept: bool,
) -> None:
    generate_main(component_config_path(config))
    names = {define.name for define in CORE.defines}
    assert ("USE_UPDATE_SUMMARY" in names) is kept


@pytest.mark.parametrize(
    ("config", "client_check"),
    [
        ("update_base.yaml", False),
        ("update_api.yaml", True),
    ],
)
def test_client_check_define(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    client_check: bool,
) -> None:
    """An API client checks the manifest for the device only when api is configured."""
    generate_main(component_config_path(config))
    names = {define.name for define in CORE.defines}
    assert ("USE_UPDATE_CLIENT_CHECK" in names) is client_check
