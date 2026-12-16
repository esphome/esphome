"""Code generation tests for the unpaired access default.

Unpaired access is on by default, except with a source: an unpaired server could then
start the source stream. The unpaired access switch follows the same default.
"""

from __future__ import annotations

from collections.abc import Callable
import logging
from pathlib import Path

import pytest

GenerateMain = Callable[[str | Path], str]
ConfigPath = Callable[[str], Path]


@pytest.mark.parametrize(
    ("config", "enabled"),
    [
        ("device_info_default.yaml", "true"),
        ("source_defaults.yaml", "false"),
        ("source_unpaired_access_on.yaml", "true"),
    ],
)
def test_hub_default(
    generate_main: GenerateMain,
    component_config_path: ConfigPath,
    config: str,
    enabled: str,
) -> None:
    main_cpp = generate_main(component_config_path(config))

    assert f"->set_unpaired_access_enabled({enabled});" in main_cpp


@pytest.mark.parametrize(
    ("config", "restore_mode"),
    [
        ("switch_unpaired_access.yaml", "SWITCH_RESTORE_DEFAULT_ON"),
        ("source_switch_unpaired_access.yaml", "SWITCH_RESTORE_DEFAULT_OFF"),
        ("source_switch_unpaired_access_restore.yaml", "SWITCH_RESTORE_DEFAULT_ON"),
        ("source_switch_unpaired_access_initial.yaml", "SWITCH_RESTORE_DEFAULT_ON"),
        (
            "source_switch_unpaired_access_restore_state.yaml",
            "SWITCH_RESTORE_INVERTED_DEFAULT_OFF",
        ),
    ],
)
def test_switch_default(
    generate_main: GenerateMain,
    component_config_path: ConfigPath,
    config: str,
    restore_mode: str,
) -> None:
    """An explicit restore option wins; otherwise the switch takes the hub's default."""
    main_cpp = generate_main(component_config_path(config))

    assert "->set_unpaired_access_enabled(" not in main_cpp
    assert f"sendspin_unpaired->set_restore_mode(switch_::{restore_mode});" in main_cpp


SOURCE_WARNING = "can only pair through the native API"


def test_source_default_without_pairing_code_warns(
    generate_main: GenerateMain,
    component_config_path: ConfigPath,
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The warning says how to keep the old behaviour."""
    with caplog.at_level(logging.WARNING):
        generate_main(component_config_path("source_defaults.yaml"))

    assert SOURCE_WARNING in caplog.text
    assert "'unpaired_access: true'" in caplog.text


@pytest.mark.parametrize(
    "config",
    [
        # A pairing code lets new servers pair
        "source_pairing_code.yaml",
        # The switch warns on its own
        "source_switch_unpaired_access.yaml",
        # Unpaired access is on
        "source_unpaired_access_on.yaml",
    ],
)
def test_source_default_warning_skipped(
    generate_main: GenerateMain,
    component_config_path: ConfigPath,
    caplog: pytest.LogCaptureFixture,
    config: str,
) -> None:
    with caplog.at_level(logging.WARNING):
        generate_main(component_config_path(config))

    assert SOURCE_WARNING not in caplog.text
