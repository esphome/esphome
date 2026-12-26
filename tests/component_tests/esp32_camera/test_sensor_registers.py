"""Tests for the esp32_camera sensor_registers list and set_sensor_register action."""

from collections.abc import Callable
from pathlib import Path

from esphome.core import CORE

from .test_capture_delay import BASE

REGISTERS = """\
  sensor_registers:
    - address: 0x3820
      value: 0x40
      mask: 0x40
    - address: 0xFF
      value: 0x01
"""
ACTION = """\
  on_boot:
    - esp32_camera.set_sensor_register:
        id: cam
        address: 0x3821
        value: 0x01
"""


def _generate(
    generate_main: Callable[[str | Path], str], tmp_path: Path, yaml: str
) -> tuple[str, set[str]]:
    path = tmp_path / "test.yaml"
    path.write_text(yaml)
    main_cpp = generate_main(path)
    return main_cpp, {d.name for d in CORE.defines}


def test_sensor_registers_table(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    main_cpp, defines = _generate(generate_main, tmp_path, BASE + REGISTERS)

    assert (
        "static const esp32_camera::SensorRegister cam_sensor_registers[] = "
        in main_cpp
    )
    assert "cam->set_sensor_registers(cam_sensor_registers, 2);" in main_cpp
    assert "USE_ESP32_CAMERA_SENSOR_REGISTERS" in defines
    assert "USE_ESP32_CAMERA_SET_SENSOR_REGISTER" not in defines


def test_set_sensor_register_action(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    yaml = BASE.replace("  name: test\n", "  name: test\n" + ACTION, 1)
    main_cpp, defines = _generate(generate_main, tmp_path, yaml)

    assert "set_sensor_register(" in main_cpp
    assert "set_sensor_registers" not in main_cpp
    assert "USE_ESP32_CAMERA_SET_SENSOR_REGISTER" in defines
    assert "USE_ESP32_CAMERA_SENSOR_REGISTERS" not in defines


def test_sensor_registers_table_name_avoids_config_ids(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    yaml = (BASE + REGISTERS).replace("camera_bus", "cam_sensor_registers")
    main_cpp, _ = _generate(generate_main, tmp_path, yaml)

    assert "SensorRegister cam_sensor_registers[]" not in main_cpp
    assert "cam->set_sensor_registers(cam_sensor_registers_2, 2);" in main_cpp
