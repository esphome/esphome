"""Validate complete host YAML, including rejected ranges."""

import os
import subprocess
import sys

import pytest


@pytest.mark.parametrize(
    ("minimum", "maximum", "step", "valid"),
    [
        ("0", "100", "1", True),
        ("30", "70", "2.5", False),
        ("30.5", "70.5", "1", False),
        ("30", "70.5", "1", False),
        ("30", "70", "5", True),
        ("-1", "70", "1", False),
        ("30", "101", "1", False),
        ("70", "30", "1", False),
        ("30", "30", "1", False),
        ("30", "70", "0", False),
        ("30", "70", "-1", False),
        ("30", "70", "41", False),
        ("30", "70", "3", False),
        (".nan", "70", "1", False),
        ("30", "70", ".inf", False),
    ],
)
def test_config_range(tmp_path, minimum, maximum, step, valid):
    config = tmp_path / "test.yaml"
    config.write_text(f"""esphome:
  name: humidifier-validation
host:
humidifier:
  - platform: template
    name: Test
    min_humidity: {minimum}
    max_humidity: {maximum}
    humidity_step: {step}
""")
    result = subprocess.run(
        [
            os.environ.get("ESPHOME_PYTHON", sys.executable),
            "-m",
            "esphome",
            "config",
            str(config),
        ],
        check=False,
        capture_output=True,
        text=True,
    )
    assert (result.returncode == 0) == valid, result.stdout + result.stderr
