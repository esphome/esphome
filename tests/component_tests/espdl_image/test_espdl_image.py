"""Tests for the code espdl_image generates."""

from collections.abc import Callable
from pathlib import Path


def test_pipeline_is_configured_and_attached(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("espdl_image.yaml"))

    assert "->set_swap_red_blue(true)" in main_cpp
    assert "->set_normalization(0.0f, 255.0f)" in main_cpp
    assert "->set_frame_geometry(32, 24)" in main_cpp
    assert "->set_input_pipeline(" in main_cpp
