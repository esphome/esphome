"""Tests for the safe_mode component."""

from collections.abc import Callable
import re

from esphome.core import CORE
from tests.component_tests.helpers import (
    registered_before_safe_mode,
    registered_components,
)

SHUTDOWN_DEFINE = "USE_SAFE_MODE_BOOT_IS_GOOD_ON_SHUTDOWN"


def _has_define(name: str) -> bool:
    return any(define.name == name for define in CORE.defines)


def test_boot_is_good_on_shutdown_default(
    generate_main: Callable[[str], str],
) -> None:
    """By default, an orderly shutdown confirms the app image."""
    main_cpp = generate_main(
        "tests/component_tests/safe_mode/test_safe_mode_default.yaml"
    )

    assert "safe_mode::SafeModeComponent" in main_cpp
    assert _has_define(SHUTDOWN_DEFINE)


def test_boot_is_good_on_shutdown_disabled(
    generate_main: Callable[[str], str],
) -> None:
    """With boot_is_good_on_shutdown: false, the define is not added."""
    main_cpp = generate_main(
        "tests/component_tests/safe_mode/test_safe_mode_no_shutdown_confirm.yaml"
    )

    assert "safe_mode::SafeModeComponent" in main_cpp
    assert not _has_define(SHUTDOWN_DEFINE)


def test_safe_mode_disabled(generate_main: Callable[[str], str]) -> None:
    """With safe_mode disabled, no component and no define are generated."""
    main_cpp = generate_main(
        "tests/component_tests/safe_mode/test_safe_mode_disabled.yaml"
    )

    assert "safe_mode::SafeModeComponent" not in main_cpp
    assert not _has_define(SHUTDOWN_DEFINE)


def test_components_registered_before_safe_mode_check(
    generate_main: Callable[[str], str],
) -> None:
    """Safe mode runs App.setup() early, so only the components constructed before
    its check may be registered then; the rest are registered at the end of setup()."""
    main_cpp = generate_main(
        "tests/component_tests/safe_mode/test_safe_mode_late_components.yaml"
    )
    early = registered_before_safe_mode(main_cpp)
    everything = registered_components(main_cpp)
    assert "safe_mode_safemodecomponent_id" in early
    assert "interval_intervalcallback_id" in everything
    assert "interval_intervalcallback_id" not in early
    # The rest are registered once, after the safe mode check
    after_check = main_cpp[main_cpp.index("should_enter_safe_mode(") :]
    assert re.findall(r"App\.register_components_\((\d+)\);", after_check) == [
        str(len(everything))
    ]
