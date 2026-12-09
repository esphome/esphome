"""The update entity keeps the release summary only for MQTT and on_update_available."""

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
    assert ("USE_HTTP_REQUEST_UPDATE_SUMMARY" in names) is kept
