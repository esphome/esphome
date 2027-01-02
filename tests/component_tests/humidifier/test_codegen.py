"""Code generation tests for the humidifier entity."""

from collections.abc import Callable
from pathlib import Path


def test_humidity_range_only_set_when_not_default(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("humidifier_ranges.yaml"))

    assert "custom_range->traits.set_humidity_range(30, 70, 5);" in main_cpp
    assert "default_range->traits.set_humidity_range" not in main_cpp
