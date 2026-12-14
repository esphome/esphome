"""Update defines: release notes kept for MQTT and on_update_available, client checks with api."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE


@pytest.mark.parametrize(
    ("config", "summary", "client_check"),
    [
        ("update_base.yaml", False, False),
        ("update_api.yaml", False, True),
        ("update_mqtt.yaml", True, False),
        ("update_automation.yaml", True, False),
    ],
)
def test_update_defines(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    summary: bool,
    client_check: bool,
) -> None:
    generate_main(component_config_path(config))
    names = {define.name for define in CORE.defines}
    assert ("USE_UPDATE_SUMMARY" in names) is summary
    assert ("USE_UPDATE_CLIENT_CHECK" in names) is client_check
