"""Tests for the code espdl_runtime generates."""

from collections.abc import Callable
from pathlib import Path


def test_model_is_passed_to_the_constructor(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("espdl_runtime.yaml"))

    assert "alignas(16)" in main_cpp
    assert "espdl_runtime::EspdlRuntime(" in main_cpp
    # Off by default, so neither the flag nor the profiler is built
    assert "->set_debug(" not in main_cpp
    assert "->set_input_pipeline(" not in main_cpp
