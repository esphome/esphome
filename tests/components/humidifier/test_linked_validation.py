"""Run with the project's ESPHome environment and PYTHONPATH=repositories/esphome."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

BASE = """esphome:\n  name: linked-validation\nhost:\nlogger:\nswitch:\n  - platform: template\n    id: pwr\n    optimistic: true\nbinary_sensor:\n  - platform: template\n    id: act\n    lambda: return false;\nnumber:\n  - platform: template\n    id: tar\n    min_value: 30\n    max_value: 80\n    step: 5\n    optimistic: true\nselect:\n  - platform: template\n    id: sel\n    options: [Silent, Turbo]\n    optimistic: true\nhumidifier:\n  - platform: template\n    name: Test\n    power: pwr\n"""


class LinkedValidationTest(unittest.TestCase):
    def config(self, extra, base=BASE):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "config.yaml"
            path.write_text(base + extra)
            return subprocess.run(
                [sys.executable, "-m", "esphome", "config", str(path)],
                check=False,
                capture_output=True,
                text=True,
                env=os.environ.copy(),
            )

    def test_active_requires_power(self):
        result = self.config("    active: act\n", BASE.replace("    power: pwr\n", ""))
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("linked entities require power", result.stdout + result.stderr)

    def test_active_link_accepted(self):
        result = self.config("    target_humidity: tar\n    active: act\n")
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn("active: act", result.stdout)

    def test_requires_target(self):
        result = self.config("")
        self.assertNotEqual(result.returncode, 0, result.stdout)

    def test_modes_require_select(self):
        result = self.config("    target_humidity: tar\n    modes: [Silent]\n")
        self.assertNotEqual(result.returncode, 0, result.stdout)

    def test_explicit_mismatched_range_rejected(self):
        result = self.config("    target_humidity: tar\n    min_humidity: 10\n")
        self.assertNotEqual(result.returncode, 0, result.stdout)

    def test_explicit_mismatched_modes_rejected(self):
        result = self.config(
            "    target_humidity: tar\n    mode: sel\n    modes: [Silent]\n"
        )
        self.assertNotEqual(result.returncode, 0, result.stdout)

    def test_explicit_empty_modes_rejected(self):
        result = self.config("    target_humidity: tar\n    mode: sel\n    modes: []\n")
        self.assertNotEqual(result.returncode, 0, result.stdout)

    def test_explicit_matching_step_only_accepted(self):
        result = self.config("    target_humidity: tar\n    humidity_step: 5\n")
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn("humidity_step: 5", result.stdout)

    def test_explicit_matching_step_with_divisible_range_accepted(self):
        base = BASE.replace("max_value: 80", "max_value: 81").replace(
            "step: 5", "step: 3"
        )
        result = self.config("    target_humidity: tar\n    humidity_step: 3\n", base)
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn("humidity_step: 3", result.stdout)

    def test_derived_range_and_modes(self):
        result = self.config("    target_humidity: tar\n    mode: sel\n")
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn("min_humidity: 30", result.stdout)
        self.assertIn("max_humidity: 80", result.stdout)
        self.assertIn("humidity_step: 5", result.stdout)


if __name__ == "__main__":
    unittest.main()
