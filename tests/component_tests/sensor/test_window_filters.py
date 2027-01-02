"""Codegen of the sensor filters that work on a window of values."""

from collections.abc import Callable
from pathlib import Path


def test_batch_class_when_every_window_is_sent_once(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """window_size equal to send_every keeps no values; any other window does."""
    main_cpp = generate_main(component_config_path("window_filters.yaml"))

    for expected in (
        # Defaults
        "sensor::StreamingMinFilter(5, 1);",
        "sensor::StreamingMaxFilter(5, 1);",
        "sensor::StreamingMovingAverageFilter(15, 1);",
        "sensor::MedianFilter(5, 5, 1);",
        "sensor::QuantileFilter(5, 5, 1, 0.9f);",
        # window_size 6, send_every 3, send_first_at 2
        "sensor::MinFilter(6, 3, 2);",
        "sensor::MaxFilter(6, 3, 2);",
        "sensor::SlidingWindowMovingAverageFilter(6, 3, 2);",
    ):
        assert main_cpp.count(expected) == 1, expected
