"""Tests for the mipi_csi enable_on_boot option."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path

import pytest


@pytest.mark.parametrize(
    ("fixture", "disabled"),
    [
        pytest.param("enable_on_boot.yaml", True, id="off_at_boot"),
        pytest.param("rotation.yaml", False, id="default"),
    ],
)
def test_generated_code(
    generate_main: Callable[[str | Path], str],
    component_fixture_path: Callable[[str], Path],
    fixture: str,
    disabled: bool,
) -> None:
    """The camera starts at boot unless the option turns that off."""
    main_cpp = generate_main(component_fixture_path(fixture))
    assert ("->set_enable_on_boot(false);" in main_cpp) is disabled
