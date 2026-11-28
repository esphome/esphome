"""Tests for the type of x that mqtt on_message automations receive."""

from collections.abc import Callable
from pathlib import Path


def test_x_is_a_view_unless_an_action_defers(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("on_message_args.yaml"))

    # A synchronous automation reads the queued message in place
    assert "const std::remove_cvref_t<StringRef> & x" in main_cpp
    # A deferring one keeps its own copy of the payload
    assert "Automation<std::string>" in main_cpp
    assert "payload.str()" in main_cpp
