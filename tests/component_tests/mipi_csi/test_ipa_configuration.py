"""Tests for optional MIPI-CSI IPA configuration."""

from __future__ import annotations

from collections.abc import Callable
import json
from pathlib import Path

import pytest

from esphome.components.esp32 import KEY_EXTRA_BUILD_FILES, KEY_SDKCONFIG_OPTIONS
from esphome.components.mipi_csi import _validate_ipa_configuration
from esphome.components.mipi_csi.const import CONF_IPA_CONFIGURATION_FILE
import esphome.config_validation as cv
from esphome.const import CONF_SENSOR, KEY_ESP32
from esphome.core import CORE


@pytest.mark.parametrize(
    "source",
    [
        pytest.param(None, id="vendor_default"),
        pytest.param("sc202cs_calibrated", id="bundled_preset"),
        pytest.param("calibration/custom.json", id="local_file"),
    ],
)
def test_ipa_codegen(
    generate_main: Callable[[str | Path], str], tmp_path: Path, source: str | None
) -> None:
    """Check the real YAML-relative path and generated build settings."""
    config_dir = tmp_path / "device"
    config_dir.mkdir()
    yaml_path = config_dir / "camera.yaml"
    yaml_text = """\
esphome:
  name: p4-ipa-test

esp32:
  board: esp32-p4-evboard
  framework:
    type: esp-idf

psram:
  speed: 200MHz

i2c:
  scl: GPIO8
  sda: GPIO7

mipi_csi:
  name: Camera
  sensor: SC202CS
  resolution: 1280x720
  sccb_frequency: 100kHz
"""
    if source is not None:
        yaml_text += f"  ipa_configuration_file: {source}\n"
    if source == "calibration/custom.json":
        local_file = config_dir / source
        local_file.parent.mkdir()
        local_file.write_text(
            json.dumps({"version": 1, "SC202CS": {}}), encoding="utf-8"
        )
    yaml_path.write_text(yaml_text, encoding="utf-8")

    generate_main(yaml_path)
    data = CORE.data[KEY_ESP32]
    sdkconfig = data[KEY_SDKCONFIG_OPTIONS]
    files = data[KEY_EXTRA_BUILD_FILES]
    filename = "mipi_csi/sc202cs_ipa.json"
    prefix = "CONFIG_CAMERA_SC202CS"
    default = f"{prefix}_DEFAULT_IPA_JSON_CONFIGURATION_FILE"
    custom = f"{prefix}_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE"
    custom_path = f"{custom}_PATH"

    if source is None:
        assert default not in sdkconfig
        assert custom not in sdkconfig
        assert custom_path not in sdkconfig
        assert filename not in files
        return

    assert sdkconfig[default] is False
    assert sdkconfig[custom] is True
    assert sdkconfig[custom_path] == str(CORE.relative_build_path(filename))
    selected = files[filename]["path"]
    if source == "sc202cs_calibrated":
        assert selected.name == "sc202cs.json"
        assert selected.parent.name == "cfg"
        assert json.loads(selected.read_text(encoding="utf-8"))["version"] == 1
    else:
        assert selected == local_file


@pytest.mark.parametrize(
    ("sensor", "contents", "match"),
    [
        pytest.param(
            "OV5647", None, "currently supported for SC202CS", id="wrong_sensor"
        ),
        pytest.param("SC202CS", None, "Cannot read IPA configuration", id="missing"),
        pytest.param(
            "SC202CS", "{", "Cannot read IPA configuration", id="malformed_json"
        ),
        pytest.param(
            "SC202CS", "[]", "Expected a version 1 IPA JSON", id="not_an_object"
        ),
        pytest.param(
            "SC202CS",
            '{"SC202CS": {}}',
            "Expected a version 1 IPA JSON",
            id="missing_version",
        ),
        pytest.param(
            "SC202CS",
            '{"version": 2, "SC202CS": {}}',
            "Expected a version 1 IPA JSON",
            id="wrong_version",
        ),
        pytest.param(
            "SC202CS",
            '{"version": 1, "OV5647": {}}',
            "Expected a version 1 IPA JSON",
            id="missing_sensor",
        ),
        pytest.param(
            "SC202CS",
            '{"version": 1, "SC202CS": []}',
            "Expected a version 1 IPA JSON",
            id="invalid_sensor_object",
        ),
    ],
)
def test_invalid_ipa_configuration(
    tmp_path: Path, sensor: str, contents: str | None, match: str
) -> None:
    """Reject invalid inputs with an error on the new configuration key."""
    CORE.config_path = tmp_path / "camera.yaml"
    if contents is not None:
        (tmp_path / "custom.json").write_text(contents, encoding="utf-8")
    config = {CONF_SENSOR: sensor, CONF_IPA_CONFIGURATION_FILE: "custom.json"}
    with pytest.raises(cv.Invalid, match=match) as error:
        _validate_ipa_configuration(config)
    assert error.value.path == [CONF_IPA_CONFIGURATION_FILE]
