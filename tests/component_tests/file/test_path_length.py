"""Tests for the build-time check of new paths against max_path_length."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.file import _validate_paths
import esphome.config_validation as cv
from esphome.core import EsphomeError


def test_paths_that_fit_pass(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main = generate_main(component_config_path("paths_fit.yaml"))
    assert 'rename("/c.txt", true)' in main
    assert 'rename("/a-much-longer-name.txt", false)' in main


@pytest.mark.parametrize(
    ("config_file", "action"),
    [
        ("set_path_too_long.yaml", "file.set_path"),
        ("rename_too_long.yaml", "file.rename"),
    ],
)
def test_path_too_long_raises(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config_file: str,
    action: str,
) -> None:
    with pytest.raises(
        EsphomeError,
        match=f"{action}: the path '/too-long.txt' is longer than max_path_length of 'short_path' \\(8 bytes\\)",
    ):
        generate_main(component_config_path(config_file))


@pytest.mark.parametrize(("length", "valid"), [(253, True), (254, False)])
def test_log_file_needs_room_for_the_old_log(length: int, valid: bool) -> None:
    config = {"path": "/esphome.log", "max_path_length": length, "logger": {}}
    if valid:
        assert _validate_paths(config) is config
    else:
        with pytest.raises(cv.Invalid, match="needs max_path_length of at most 253"):
            _validate_paths(config)
