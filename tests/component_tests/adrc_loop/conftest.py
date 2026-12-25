"""Reads control_loop configurations with ADRC loops.

Kept per component, as the other component tests do: tests/component_tests/conftest.py holds only fixtures that all
components use.
"""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE

HEADER = """\
esphome:
  name: adrc-loop-config-test
host:
output:
  - {platform: template, id: o1, type: float, write_action: []}
sensor:
  - {platform: template, id: s1, lambda: "return 1.0;", update_interval: never}
  - {platform: template, id: s15, lambda: "return 1.0;", update_interval: 15s}
  - {platform: template, id: s16, lambda: "return 1.0;", update_interval: 16s}
  - {platform: template, id: s_fast, lambda: "return 1.0;", update_interval: 1s}
  - {platform: template, id: s_action}
control_loop:
"""


@pytest.fixture
def read_loop(tmp_path: Path) -> Callable[[list[str]], bool]:
    """Writes a configuration with one loop of these keys and reads it; True if it is valid."""

    def read(loop: list[str]) -> bool:
        text = HEADER + "".join(
            f"{'  - ' if i == 0 else '    '}{line}\n" for i, line in enumerate(loop)
        )
        path = tmp_path / "adrc_loop.yaml"
        path.write_text(text, encoding="utf-8")
        CORE.reset()  # a test may read more than once
        CORE.config_path = path
        return read_config({}) is not None

    return read
